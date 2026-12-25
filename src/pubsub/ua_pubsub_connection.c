/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019, 2022, 2024 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Siemens AG (Author: Thomas Fischer)
 * Copyright (c) 2022 Fraunhofer IOSB (Author: Noel Graf)
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

static UA_StatusCode
UA_PubSubConnection_connect(UA_PubSubManager *psm, UA_PubSubConnection *c,
                            UA_Boolean validate);

UA_StatusCode
UA_PubSubConnectionConfig_copy(const UA_PubSubConnectionConfig *src,
                               UA_PubSubConnectionConfig *dst) {
    memcpy(dst, src, sizeof(UA_PubSubConnectionConfig));
    memset(&dst->publisherId, 0, sizeof(dst->publisherId));
    dst->name = UA_STRING_NULL;
    UA_Variant_init(&dst->address);
    dst->transportProfileUri = UA_STRING_NULL;
    UA_Variant_init(&dst->connectionTransportSettings);
    dst->connectionProperties = UA_KEYVALUEMAP_NULL;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    res |= UA_PublisherId_copy(&src->publisherId, &dst->publisherId);
    res |= UA_String_copy(&src->name, &dst->name);
    res |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    res |= UA_Variant_copy(&src->address, &dst->address);
    res |= UA_String_copy(&src->transportProfileUri, &dst->transportProfileUri);
    res |= UA_Variant_copy(&src->connectionTransportSettings,
                           &dst->connectionTransportSettings);
    res |= UA_KeyValueMap_copy(&src->connectionProperties,
                               &dst->connectionProperties);
    if(res != UA_STATUSCODE_GOOD)
        UA_PubSubConnectionConfig_clear(dst);
    return res;
}

UA_PubSubConnection *
UA_PubSubConnection_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        if(UA_NodeId_equal(&id, &c->head.identifier))
            break;
    }
    return c;
}

void
UA_PubSubConnectionConfig_clear(UA_PubSubConnectionConfig *connectionConfig) {
    UA_PublisherId_clear(&connectionConfig->publisherId);
    UA_String_clear(&connectionConfig->name);
    UA_NodeId_clear(&connectionConfig->sessionId);
    UA_String_clear(&connectionConfig->transportProfileUri);
    UA_Variant_clear(&connectionConfig->connectionTransportSettings);
    UA_Variant_clear(&connectionConfig->address);
    UA_KeyValueMap_clear(&connectionConfig->connectionProperties);
    memset(connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
}

UA_StatusCode
UA_PubSubConnection_create(UA_PubSubManager *psm, const UA_PubSubConnectionConfig *cc,
                           UA_NodeId *cId) {
    if(!cc)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(!UA_Variant_hasScalarType(&cc->address,
                                 &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]))
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Allocate */
    UA_PubSubConnection *c = (UA_PubSubConnection*)
        UA_calloc(1, sizeof(UA_PubSubConnection));
    if(!c)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    c->head.componentType = UA_PUBSUBCOMPONENT_CONNECTION;

    /* Copy the connection config */
    UA_StatusCode ret = UA_PubSubConnectionConfig_copy(cc, &c->config);
    UA_CHECK_STATUS(ret, UA_free(c); return ret);

    /* Assign the connection identifier */
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* Internally create a unique id */
    UA_WITH_PUBSUB_OWNER(psm->drv.server, ret,
        addPubSubConnectionRepresentation(psm->drv.server, c));
    if(ret != UA_STATUSCODE_GOOD && UA_NodeId_isNull(&c->head.identifier)) {
        UA_PubSubConnectionConfig_clear(&c->config);
        UA_free(c);
        return ret;
    }
#else
    /* Create a unique NodeId that does not correspond to a Node */
    UA_PubSubManager_generateUniqueNodeId(psm, &c->head.identifier);
#endif

    /* Register */
    TAILQ_INSERT_HEAD(&psm->connections, c, listEntry);
    psm->connectionsSize++;

    /* Validate-connect to check the parameters */
    ret = UA_PubSubConnection_connect(psm, c, true);
    if(ret != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Could not create the PubSubConnection. "
                     "The connection parameters did not validate.");
        /* The lifecycle callback has not run yet; free without invoking it. */
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &c->head);
        return ret;
    }

    /* Cache the log string */
    char tmpLogIdStr[128];
    mp_snprintf(tmpLogIdStr, 128, "PubSubConnection %N\t| ", c->head.identifier);
    c->head.logIdString = UA_STRING_ALLOC(tmpLogIdStr);

    ret = UA_PubSubComponent_finishCreate(psm, &c->head);
    if(ret != UA_STATUSCODE_GOOD)
        return ret;

    UA_LOG_INFO_PUBSUB(psm->logging, c, "Connection created (State: %s)",
                       UA_PubSubState_name(c->head.state));

    /* Copy the created NodeId to the output. Cannot fail as we create a
     * numerical NodeId. */
    if(cId)
        UA_NodeId_copy(&c->head.identifier, cId);

    /* Enable the Connection immediately if the enabled flag is set */
    if(cc->enabled)
        UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_OPERATIONAL);

    return UA_STATUSCODE_GOOD;
}

static void
delayedPubSubConnection_delete(void *application, void *context) {
    UA_PubSubManager *psm = (UA_PubSubManager*)application;
    UA_Server *server = psm->drv.server;
    UA_PubSubConnection *c = (UA_PubSubConnection*)context;
    lockServer(server);
    c->dc.callback = NULL;
    UA_PubSubConnection_delete(psm, c);
    unlockServer(server);
}

/* Clean up the PubSubConnection. If no EventLoop connection is attached we can
 * immediately free. Otherwise we close the EventLoop connections and free in
 * the connection callback. */
UA_StatusCode
UA_PubSubConnection_delete(UA_PubSubManager *psm, UA_PubSubConnection *c) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    if(c->dc.callback)
        return UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY;

    if(c->receiveQueue)
        return UA_STATUSCODE_BADINVALIDSTATE;

    /* The caller removes the information model. Channel callbacks only
     * complete the teardown after the last socket and group have gone. */
    UA_StatusCode res;
    if(c->deleteFlag)
        goto finalize;
    UA_ReaderGroup *rg, *tmpRg;
    UA_WriterGroup *wg, *tmpWg;
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* Check every component before disabling the connection. Another
     * hierarchical parent can keep it out of the parent's deletion set. */
    res = checkPubSubNodeRemoval(psm, c->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    LIST_FOREACH(rg, &c->readerGroups, listEntry) {
        res = checkReaderGroupRemoval(psm, rg);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    LIST_FOREACH(wg, &c->writerGroups, listEntry) {
        res = checkWriterGroupRemoval(psm, wg);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
#endif
    res = UA_PubSubComponent_notifyLifecycle(psm->drv.server, &c->head, true);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Disable (and disconnect) and set the deleteFlag. This prevents a
     * reconnect and triggers the deletion when the last open socket is
     * closed. */
    c->deleteFlag = true;
    UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_DISABLED);

    /* Disable all groups before removing them. */
    LIST_FOREACH(rg, &c->readerGroups, listEntry)
        UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_DISABLED);
    LIST_FOREACH(wg, &c->writerGroups, listEntry)
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_DISABLED);

    LIST_FOREACH_SAFE(rg, &c->readerGroups, listEntry, tmpRg) {
        res = UA_ReaderGroup_remove(psm, rg);
        if(res != UA_STATUSCODE_GOOD)
            goto failed;
    }
    LIST_FOREACH_SAFE(wg, &c->writerGroups, listEntry, tmpWg) {
        res = UA_WriterGroup_remove(psm, wg);
        if(res != UA_STATUSCODE_GOOD)
            goto failed;
    }
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = deletePubSubNode(psm, c->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        goto failed;
#endif

 finalize:
    /* Not all sockets are closed. This method will be called again */
    if(c->sendChannel != 0 || c->recvChannels.size > 0)
        return UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY;

    /* The WriterGroups / ReaderGroups are not deleted. Try again in the next
     * iteration of the event loop.*/
    if(!LIST_EMPTY(&c->writerGroups) || !LIST_EMPTY(&c->readerGroups)) {
        UA_EventLoop *el = psm->drv.server->config.eventLoop;
        c->dc.callback = delayedPubSubConnection_delete;
        c->dc.application = psm;
        c->dc.context = c;
        el->addDelayedCallback(el, &c->dc);
        return UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY;
    }

    /* Unlink from the server */
    TAILQ_REMOVE(&psm->connections, c, listEntry);
    psm->connectionsSize--;

    UA_LOG_INFO_PUBSUB(psm->logging, c, "Connection deleted");

    UA_PubSubConnectionConfig_clear(&c->config);
    UA_PubSubComponentHead_clear(&c->head);
    UA_free(c);

    /* Complete a pending manager shutdown after the last connection is gone */
    UA_PubSubManager_checkStopped(psm);

    return UA_STATUSCODE_GOOD;

 failed:
    c->deleteFlag = false;
    return res;
}

/* Bound the total work per dispatch, even if each callback queues only
 * one more packet. This is independent of the session stack depth. */
#define UA_PUBSUB_MAXDEFERREDPACKETS 16

/* Any callback can inject another packet. Keep its original bytes and
 * caller until every reader has finished the current NetworkMessage and
 * committed its sequence number. The common path allocates nothing. */
typedef struct UA_PendingPacket {
    struct UA_PendingPacket *next;
    UA_ByteString buffer;
    UA_NodeId callerId;
    UA_ReaderGroup *target; /* NULL for a shared channel */
} UA_PendingPacket;

struct UA_ReceiveQueue {
    UA_PendingPacket *first;
    UA_PendingPacket **tail;
    size_t count;
};

static UA_StatusCode
deferPacket(struct UA_ReceiveQueue *queue, UA_Session *caller,
            UA_ReaderGroup *target, UA_ByteString buffer) {
    if(queue->count >= UA_PUBSUB_MAXDEFERREDPACKETS)
        return UA_STATUSCODE_BADTOOMANYOPERATIONS;
    UA_PendingPacket *packet = (UA_PendingPacket*)UA_calloc(1, sizeof(UA_PendingPacket));
    if(!packet)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_StatusCode res = UA_ByteString_copy(&buffer, &packet->buffer);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(packet);
        return res;
    }
    /* Session ids are GUIDs (or Null). A callback can close its session
     * before we drain the queue, so look it up again by value. */
    packet->target = target;
    packet->callerId = caller->sessionId;
    *queue->tail = packet;
    queue->tail = &packet->next;
    queue->count++;
    return UA_STATUSCODE_GOOD;
}

static void
processPacket(UA_PubSubManager *psm, UA_PubSubConnection *c,
              UA_ReaderGroup *target, UA_ByteString msg) {
    /* A dedicated transport (e.g. an MQTT topic) addresses only its group. */
    if(target) {
        if(target->head.state != UA_PUBSUBSTATE_OPERATIONAL &&
           target->head.state != UA_PUBSUBSTATE_PREOPERATIONAL)
            return;
        UA_StatusCode res = UA_ReaderGroup_receive(psm, target, msg);
        if(UA_StatusCode_isBad(res))
            UA_LOG_WARNING_PUBSUB(psm->logging, target,
                                  "Verify, decrypt and decode network message failed");
        return;
    }

    UA_LOG_TRACE_PUBSUB(psm->logging, c, "Processing a received buffer");

#ifdef UA_DEBUG_DUMP_PKGS
    UA_dump_hex_pkg(msg.data, msg.length);
#endif

    UA_Boolean processed = false;
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    /* Each ReaderGroup must authenticate and decode with its own settings.
     * Decryption is in-place, so retain the received ciphertext for the others. */
    UA_ReaderGroup *rg;
    LIST_FOREACH(rg, &c->readerGroups, listEntry) {
        if(rg->head.state != UA_PUBSUBSTATE_OPERATIONAL &&
           rg->head.state != UA_PUBSUBSTATE_PREOPERATIONAL)
            continue;
        UA_ByteString copy = UA_BYTESTRING_NULL;
        UA_ByteString buffer = msg;
        if(rg->config.securityMode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT) {
            if(UA_ByteString_copy(&msg, &copy) != UA_STATUSCODE_GOOD)
                continue;
            buffer = copy;
        }
        res = UA_ReaderGroup_receive(psm, rg, buffer);
        if(res == UA_STATUSCODE_GOOD)
            processed = true;
        UA_ByteString_clear(&copy);
    }

    if(!processed) {
        UA_DateTime nowM = UA_DateTime_nowMonotonic();
        if(c->silenceErrorUntil < nowM) {
            UA_LOG_WARNING_PUBSUB(psm->logging, c,
                                  "Message received that could not be processed "
                                  "with StatusCode %s. Check PublisherId, "
                                  "WriterGroupId and DatasetWriterId",
                                  UA_StatusCode_name(res));
            c->silenceErrorUntil = nowM + (UA_DateTime)(10.0 * UA_DATETIME_SEC);
        }
    }
}

void
UA_PubSubConnection_process(UA_PubSubManager *psm, UA_PubSubConnection *c,
                            UA_ReaderGroup *target, UA_ByteString msg) {
    UA_Server *server = psm->drv.server;
    if(c->receiveQueue) {
        UA_StatusCode res = deferPacket(c->receiveQueue, currentSession(server), target, msg);
        if(res != UA_STATUSCODE_GOOD)
            UA_LOG_WARNING_PUBSUB(psm->logging, c, "Dropping nested packet: %s",
                                  UA_StatusCode_name(res));
        return;
    }

    /* Complete delivery to all groups before any callback can start the
     * next packet. The removal guards also keep queued targets alive. */
    struct UA_ReceiveQueue queue = {0};
    queue.tail = &queue.first;
    c->receiveQueue = &queue;
    processPacket(psm, c, target, msg);

    /* Drain in arrival order, including packets injected while draining. */
    while(queue.first) {
        UA_PendingPacket *packet = queue.first;
        queue.first = packet->next;
        if(!queue.first)
            queue.tail = &queue.first;
        UA_Session *caller = UA_NodeId_isNull(&packet->callerId) ?
            &server->nullSession : getSessionById(server, &packet->callerId);
        UA_Boolean push = currentSession(server) != caller;
        if(caller && (!push || pushSession(server, caller) == UA_STATUSCODE_GOOD)) {
            processPacket(psm, c, packet->target, packet->buffer);
            if(push)
                popSession(server);
        }
        UA_ByteString_clear(&packet->buffer);
        UA_free(packet);
    }
    c->receiveQueue = NULL;
}

static void
UA_PubSubConnection_disconnect(UA_PubSubConnection *c);

UA_StatusCode
UA_PubSubConnection_setPubSubState(UA_PubSubManager *psm, UA_PubSubConnection *c,
                                   UA_PubSubState targetState) {
    if(c->deleteFlag && targetState != UA_PUBSUBSTATE_DISABLED) {
        UA_LOG_WARNING_PUBSUB(psm->logging, c, "Can only disable a component pending deletion");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Run beforeStateChangeCallback in the PubSubConnection's session.
     * The application can change the target state and, if the component
     * is disabled, its configuration. Take the state snapshot afterwards. */
    UA_Server *server = psm->drv.server;
    UA_StatusCode ret =
        UA_PubSubComponent_beforeStateChange(server, &c->head, &targetState);
    UA_PubSubState oldState = c->head.state;

    /* Stack exhaustion still requires local cleanup. */
    if(ret != UA_STATUSCODE_GOOD) {
        UA_Boolean changed = UA_PubSubComponent_failStateChange(&c->head);
        if(c->head.state == UA_PUBSUBSTATE_ERROR)
            UA_PubSubConnection_disconnect(c);
        if(changed)
            goto propagate;
        return ret;
    }

    /* A custom state machine manages the PubSubConnection's own resources.
     * The common finalization below still takes care of its children. */
    if(c->config.customStateMachine) {
        UA_SESSION_CALLBACK(server,
            ret = c->config.customStateMachine(server, c->head.identifier, c->config.context,
                                               &c->head.state, targetState));
        goto finalize_state_machine;
    }

    /* Internal state machine */
    switch(targetState) {
        /* Disabled or Error */
        case UA_PUBSUBSTATE_ERROR:
        case UA_PUBSUBSTATE_DISABLED:
            UA_PubSubConnection_disconnect(c);
            c->head.state = targetState;
            break;

        case UA_PUBSUBSTATE_PAUSED:
        case UA_PUBSUBSTATE_PREOPERATIONAL:
        case UA_PUBSUBSTATE_OPERATIONAL:
            /* Cannot go operational if the PubSubManager is not started */
            if(psm->drv.state != UA_LIFECYCLESTATE_STARTED) {
                /* Avoid repeat warnings */
                if(oldState != UA_PUBSUBSTATE_PAUSED) {
                    UA_LOG_WARNING_PUBSUB(psm->logging, c,
                                          "Cannot enable the connection while the "
                                          "server is not running -> Paused State");
                }
                c->head.state = UA_PUBSUBSTATE_PAUSED;
                UA_PubSubConnection_disconnect(c);
                break;
            }

            /* A connection can be Operational even with no groups attached.
             * Open send or receive channels only when a group needs them.
             * The transport may report completion after this call returns. */
            c->head.state = UA_PUBSUBSTATE_OPERATIONAL;
            ret = UA_PubSubConnection_connect(psm, c, false);
            break;

            /* Unknown case */
        default:
            ret = UA_STATUSCODE_BADINTERNALERROR;
            break;
    }

    /* Failure */
    if(ret != UA_STATUSCODE_GOOD) {
        c->head.state = UA_PUBSUBSTATE_ERROR;
        UA_PubSubConnection_disconnect(c);
    }

 finalize_state_machine:
    /* Only the outermost call reports a change to the application. Restore
     * the caller's session even on a recursive call or an unchanged state. */
    if(!UA_PubSubComponent_endStateChange(psm, &c->head, oldState, ret))
        return ret;

 propagate: {
        /* Ask each group to re-evaluate its own state in its own session.
         * Passing the group's current state preserves the application's
         * choice. A disabled group stays disabled. An enabled group can
         * pause with the connection and resume when it comes back. */
        UA_ReaderGroup *rg, *rgNext;
        LIST_FOREACH_SAFE(rg, &c->readerGroups, listEntry, rgNext)
            UA_ReaderGroup_setPubSubState(psm, rg, rg->head.state);
        UA_WriterGroup *wg, *wgNext;
        LIST_FOREACH_SAFE(wg, &c->writerGroups, listEntry, wgNext)
            UA_WriterGroup_setPubSubState(psm, wg, wg->head.state);
    }

    /* During shutdown the last channel may just have closed. Recheck
     * whether the PubSubManager can move from STOPPING to STOPPED. */
    UA_PubSubManager_checkStopped(psm);
    return ret;
}

static UA_StatusCode
enablePubSubConnection(UA_PubSubManager *psm, const UA_NodeId connectionId) {
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connectionId);
    return (c) ? UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_OPERATIONAL)
        : UA_STATUSCODE_BADNOTFOUND;
}

static UA_StatusCode
disablePubSubConnection(UA_PubSubManager *psm, const UA_NodeId connectionId) {
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connectionId);
    return (c) ? UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_DISABLED)
        : UA_STATUSCODE_BADNOTFOUND;
}

/***********************/
/* Connection Handling */
/***********************/

static UA_StatusCode
UA_PubSubConnection_connectUDP(UA_PubSubManager *psm, UA_PubSubConnection *c,
                               UA_Boolean validate);

static UA_StatusCode
UA_PubSubConnection_connectETH(UA_PubSubManager *psm, UA_PubSubConnection *c,
                               UA_Boolean validate);

typedef struct  {
    UA_String profileURI;
    UA_String protocol;
    UA_Boolean json;
    UA_StatusCode (*connect)(UA_PubSubManager *psm, UA_PubSubConnection *c,
                             UA_Boolean validate);
} ConnectionProfileMapping;

/* Map each transport profile to its protocol and message encoding. A null
 * connection callback leaves channel setup to the reader or writer groups. */
static ConnectionProfileMapping connectionProfiles[UA_PUBSUB_PROFILES_SIZE] = {
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp"),
     UA_STRING_STATIC("udp"), false, UA_PubSubConnection_connectUDP},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp"),
     UA_STRING_STATIC("mqtt"), false, NULL},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-json"),
     UA_STRING_STATIC("mqtt"), true, NULL},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-eth-uadp"),
     UA_STRING_STATIC("eth"), false, UA_PubSubConnection_connectETH}
};

/* A receive callback can report the same channel many times. Look for an
 * existing id even if an earlier slot was released or the array is full. */
UA_StatusCode
UA_PubSubRecvChannels_attach(UA_PubSubRecvChannels *channels, uintptr_t id,
                              UA_Boolean *added) {
    *added = false;
    if(!id)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    size_t slot = UA_PUBSUB_MAXCHANNELS;
    for(size_t i = 0; i < UA_PUBSUB_MAXCHANNELS; i++) {
        if(channels->ids[i] == id)
            return UA_STATUSCODE_GOOD;
        if(!channels->ids[i] && slot == UA_PUBSUB_MAXCHANNELS)
            slot = i;
    }
    if(slot == UA_PUBSUB_MAXCHANNELS)
        return UA_STATUSCODE_BADINTERNALERROR;
    channels->ids[slot] = id;
    channels->size++;
    *added = true;
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
UA_PubSubRecvChannels_detach(UA_PubSubRecvChannels *channels, uintptr_t id) {
    if(!id)
        return false;
    for(size_t i = 0; i < UA_PUBSUB_MAXCHANNELS; i++) {
        if(channels->ids[i] != id)
            continue;
        channels->ids[i] = 0;
        channels->size--;
        return true;
    }
    return false;
}

static UA_StatusCode
UA_PubSubConnection_attachSendConnection(UA_PubSubManager *psm,
                                         UA_ConnectionManager *cm,
                                         UA_PubSubConnection *c,
                                         uintptr_t connectionId) {
    if(c->sendChannel != 0 && c->sendChannel != connectionId)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_LOG_INFO_PUBSUB(psm->logging, c, "Attach send-connection %S %u",
                       cm->protocol, (unsigned)connectionId);
    c->sendChannel = connectionId;
    return UA_STATUSCODE_GOOD;
}

static void
UA_PubSubConnection_disconnect(UA_PubSubConnection *c) {
    if(!c->cm)
        return;

    /* Request closure of every channel. Closing callbacks detach the channels
     * and complete any pending connection deletion. */
    if(c->sendChannel != 0)
        c->cm->closeConnection(c->cm, c->sendChannel);
    for(size_t i = 0; i < UA_PUBSUB_MAXCHANNELS; i++) {
        if(c->recvChannels.ids[i] != 0)
            c->cm->closeConnection(c->cm, c->recvChannels.ids[i]);
    }
}

static void
PubSubChannelCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                      void *application, void **connectionContext,
                      UA_ConnectionState state, const UA_KeyValueMap *params,
                      UA_ByteString msg, UA_Boolean recv) {
    if(!connectionContext)
        return;

    /* Get the context pointers */
    UA_PubSubConnection *psc = (UA_PubSubConnection*)*connectionContext;
    UA_PubSubManager *psm = (UA_PubSubManager*)application;
    UA_Server *server = psm->drv.server;

    UA_LOG_TRACE_PUBSUB(psm->logging, psc,
                        "Connection Callback with state %i", state);

    lockServer(server);

    /* This is the last callback for the channel. Detach it before checking
     * whether a pending deletion can complete. */
    if(state == UA_CONNECTIONSTATE_CLOSING) {
        if(psc->sendChannel == connectionId) {
            UA_LOG_INFO_PUBSUB(psm->logging, psc, "Detach send-connection %S %u",
                               cm->protocol, (unsigned)connectionId);
            psc->sendChannel = 0;
        } else if(UA_PubSubRecvChannels_detach(&psc->recvChannels, connectionId)) {
            UA_LOG_INFO_PUBSUB(psm->logging, psc, "Detach receive-connection %S %u",
                               cm->protocol, (unsigned)connectionId);
        }

        /* Complete pending removal, or recover an unexpected close. Do not
         * reopen a channel closed synchronously by the state machine. */
        if(psc->deleteFlag && psc->recvChannels.size == 0 && psc->sendChannel == 0)
            UA_PubSubConnection_delete(psm, psc);
        else if(!psc->head.stateChangeDepth &&
                psc->head.state == UA_PUBSUBSTATE_OPERATIONAL)
            UA_PubSubConnection_setPubSubState(psm, psc, psc->head.state);

        UA_PubSubManager_checkStopped(psm);

        unlockServer(server);
        return;
    }

    /* Store the connectionId (if a new connection) */
    UA_Boolean added = false;
    UA_StatusCode res = recv ?
        UA_PubSubRecvChannels_attach(&psc->recvChannels, connectionId, &added) :
        UA_PubSubConnection_attachSendConnection(psm, cm, psc, connectionId);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING_PUBSUB(psm->logging, psc,
                              "No more space for an additional EventLoop connection");
        if(psc->cm)
            psc->cm->closeConnection(psc->cm, connectionId);
        unlockServer(server);
        return;
    }

    if(added)
        UA_LOG_INFO_PUBSUB(psm->logging, psc, "Attach receive-connection %S %u",
                           cm->protocol, (unsigned)connectionId);

    /* A synchronous open is part of the current transition. A packet on an
     * established receive channel needs delivery only. Keep explicit transport
     * notifications, even when the channel id has not changed. */
    if(!psc->head.stateChangeDepth && (!recv || added || !msg.length ||
       state != UA_CONNECTIONSTATE_ESTABLISHED))
        UA_PubSubConnection_setPubSubState(psm, psc, psc->head.state);

    /* Message received */
    if(UA_LIKELY(recv && msg.length > 0))
        UA_PubSubConnection_process(psm, psc, NULL, msg);
    
    unlockServer(server);
}

static void
PubSubRecvChannelCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                         void *application, void **connectionContext,
                         UA_ConnectionState state, const UA_KeyValueMap *params,
                         UA_ByteString msg) {
    PubSubChannelCallback(cm, connectionId, application, connectionContext,
                         state, params, msg, true);
}

static void
PubSubSendChannelCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                         void *application, void **connectionContext,
                         UA_ConnectionState state, const UA_KeyValueMap *params,
                         UA_ByteString msg) {
    PubSubChannelCallback(cm, connectionId, application, connectionContext,
                         state, params, msg, false);
}

static UA_StatusCode
UA_PubSubConnection_connectUDP(UA_PubSubManager *psm, UA_PubSubConnection *c,
                               UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_NetworkAddressUrlDataType *addressUrl = (UA_NetworkAddressUrlDataType*)
        c->config.address.data;

    /* UDP endpoints require an explicit non-zero port. */
    UA_String address;
    UA_UInt16 port = 0;
    UA_StatusCode res = UA_parseEndpointUrl(&addressUrl->url, &address, &port, NULL);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "Could not parse the UDP network URL");
        return res;
    }
    if(port == 0) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c,
                            "UDP network URL requires a non-zero port");
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    /* Validation via a ConnectionManager is an EventLoop operation. Before
     * server startup the ConnectionManager is intentionally still fresh and
     * cannot open even a validation-only connection. The static parts of the
     * configuration have been checked above; defer transport validation and
     * socket creation until the PubSubManager becomes operational. */
    if(psm->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_GOOD;

    /* Detect a wildcard address for unicast receiving. The individual
     * DataSetWriters then contain additional target hostnames for sending.
     *
     * "localhost" and the empty hostname are used as a special "receive all"
     * wildcard for PubSub UDP. All other addresses (also the 127.0.0/8 and ::1
     * range) are handled differently. For them we only receive messages that
     * originate from these addresses.
     *
     * The EventLoop backend detects whether an address is multicast capable and
     * registers it for the multicast group in the background. */
    UA_String localhostAddr = UA_STRING_STATIC("localhost");
    UA_Boolean receive_all =
        (address.length == 0) || UA_String_equal(&localhostAddr, &address);

    /* Set up the connection parameters */
    UA_Boolean listen = true;
    UA_Boolean reuse = true;
    UA_Boolean loopback = true;
    UA_KeyValuePair kvp[7];
    UA_KeyValueMap kvm = {5, kvp};
    kvp[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&kvp[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    kvp[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&kvp[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[2].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&kvp[2].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[3].key = UA_QUALIFIEDNAME(0, "reuse");
    UA_Variant_setScalar(&kvp[3].value, &reuse, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[4].key = UA_QUALIFIEDNAME(0, "loopback");
    UA_Variant_setScalar(&kvp[4].value, &loopback, &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(!receive_all) {
        /* The "receive all" wildcard is different in the eventloop UDP layer.
         * Omit the address entirely to receive all.*/
        kvp[5].key = UA_QUALIFIEDNAME(0, "address");
        UA_Variant_setScalar(&kvp[5].value, &address, &UA_TYPES[UA_TYPES_STRING]);
        kvm.mapSize++;
    }
    if(!UA_String_isEmpty(&addressUrl->networkInterface)) {
        kvp[kvm.mapSize].key = UA_QUALIFIEDNAME(0, "interface");
        UA_Variant_setScalar(&kvp[kvm.mapSize].value, &addressUrl->networkInterface,
                             &UA_TYPES[UA_TYPES_STRING]);
        kvm.mapSize++;
    }

    /* Open a recv connection */
    if(validate || (c->recvChannels.size == 0 && c->readerGroupsSize > 0)) {
        res = c->cm->openConnection(c->cm, &kvm, psm, c, PubSubRecvChannelCallback);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, c,
                                "Could not open an UDP channel for receiving");
            return res;
        }
    }

    /* Receive all -- sending is handled in the DataSetWriter */
    if(receive_all) {
        UA_LOG_INFO_PUBSUB(psm->logging, c,
                           "Localhost address - don't open UDP send connection");
        return UA_STATUSCODE_GOOD;
    }

    /* Open a send connection */
    if(validate || (c->sendChannel == 0 && c->writerGroupsSize > 0)) {
        listen = false;
        res = c->cm->openConnection(c->cm, &kvm, psm, c, PubSubSendChannelCallback);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, c, "Could not open a UDP send channel");
            return res;
        }
    }

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
UA_PubSubConnection_connectETH(UA_PubSubManager *psm, UA_PubSubConnection *c,
                               UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_NetworkAddressUrlDataType *addressUrl = (UA_NetworkAddressUrlDataType*)
        c->config.address.data;

    /* Extract hostname and port */
    UA_String address;

    UA_UInt16 vid = 0;
    UA_Byte pcp = 0;

    UA_StatusCode res = UA_parseEndpointUrlEthernet(&addressUrl->url, &address, &vid, &pcp);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "Could not parse the ETH network URL");
        return res;
    }

    /* See the UDP path above. A fresh ConnectionManager cannot perform the
     * validation open, so defer it until server startup. */
    if(psm->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_GOOD;

    UA_Boolean listen = true;
    UA_KeyValuePair kvp[7];
    UA_KeyValueMap kvm = {7, kvp};
    
    kvp[0].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&kvp[0].value, &address, &UA_TYPES[UA_TYPES_STRING]);
    kvp[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&kvp[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[2].key = UA_QUALIFIEDNAME(0, "interface");
    UA_Variant_setScalar(&kvp[2].value, &addressUrl->networkInterface,
                         &UA_TYPES[UA_TYPES_STRING]);
    kvp[3].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&kvp[3].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_UInt16 ether_type = 0xB62C;
    kvp[4].key = UA_QUALIFIEDNAME(0, "ethertype");
    UA_Variant_setScalar(&kvp[4].value, &ether_type, &UA_TYPES[UA_TYPES_UINT16]);
    
    kvp[5].key = UA_QUALIFIEDNAME(0,"vid");
    UA_Variant_setScalar(&kvp[5].value, &vid, &UA_TYPES[UA_TYPES_UINT16]);

    kvp[6].key = UA_QUALIFIEDNAME(0,"pcp");
    UA_Variant_setScalar(&kvp[6].value, &pcp, &UA_TYPES[UA_TYPES_BYTE]);

    /* Open recv channels */
    if(validate || (c->recvChannels.size == 0 && c->readerGroupsSize > 0)) {
        res = c->cm->openConnection(c->cm, &kvm, psm, c, PubSubRecvChannelCallback);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, c, "Could not open an ETH recv channel");
            return res;
        }
    }

    /* Open send channels */
    if(validate || (c->sendChannel == 0 && c->writerGroupsSize > 0)) {
        listen = false;
        res = c->cm->openConnection(c->cm, &kvm, psm, c, PubSubSendChannelCallback);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, c,
                                "Could not open an ETH channel for sending");
        }
    }

    return res;
}

static UA_StatusCode
UA_PubSubConnection_connect(UA_PubSubManager *psm, UA_PubSubConnection *c,
                            UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    /* Validation checks both directions even before groups are attached. */
    if(!validate && (c->sendChannel || !c->writerGroupsSize) &&
       (c->recvChannels.size || !c->readerGroupsSize))
        return UA_STATUSCODE_GOOD;

    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    if(!el) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "No EventLoop configured");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Look up the connection manager for the connection */
    ConnectionProfileMapping *profile = NULL;
    for(size_t i = 0; i < UA_PUBSUB_PROFILES_SIZE; i++) {
        if(!UA_String_equal(&c->config.transportProfileUri,
                            &connectionProfiles[i].profileURI))
            continue;
        profile = &connectionProfiles[i];
        break;
    }

    UA_ConnectionManager *cm = (profile) ? getCM(el, profile->protocol) : NULL;
    if(!cm || (c->cm && cm != c->cm)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c,
                            "The requested profile \"%S\"is not supported",
                            c->config.transportProfileUri);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Check the configuration address type */
    if(!UA_Variant_hasScalarType(&c->config.address,
                                 &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE])) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "No NetworkAddressUrlDataType "
                            "for the address configuration");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Update the connection settings from the profile information */
    c->cm = cm;
    c->json = profile->json;

    /* Some protocols (such as MQTT) don't connect at this level */
    return (profile->connect) ?
        profile->connect(psm, c, validate) : UA_STATUSCODE_GOOD;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_getPubSubConnectionConfig(UA_Server *server, const UA_NodeId connection,
                                    UA_PubSubConnectionConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubConnection *c = UA_PubSubConnection_find(getPSM(server), connection);
    UA_StatusCode res = (c) ?
        UA_PubSubConnectionConfig_copy(&c->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_addPubSubConnection(UA_Server *server,
                              const UA_PubSubConnectionConfig *cc,
                              UA_NodeId *cId) {
    if(!server || !cc)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = (psm) ?
        UA_PubSubConnection_create(psm, cc, cId) : UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

UA_StatusCode
removePubSubConnection(UA_Server *server, const UA_NodeId cId) {
    UA_LOCK_ASSERT(&server->serviceMutex);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, cId);
    if(!c)
        return UA_STATUSCODE_BADNOTFOUND;
    UA_StatusCode res = UA_PubSubConnection_delete(psm, c);
    return res == UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY ? UA_STATUSCODE_GOOD : res;
}

UA_StatusCode
UA_Server_removePubSubConnection(UA_Server *server, const UA_NodeId cId) {
    if(!server)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_StatusCode res = removePubSubConnection(server, cId);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_enablePubSubConnection(UA_Server *server, const UA_NodeId cId) {
    if(!server)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = (psm) ?
        enablePubSubConnection(psm, cId) : UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_disablePubSubConnection(UA_Server *server, const UA_NodeId cId) {
    if(!server)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = (psm) ?
        disablePubSubConnection(psm, cId) : UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_processPubSubConnectionReceive(UA_Server *server,
                                         const UA_NodeId connectionId,
                                         const UA_ByteString packet) {
    if(!server)
        return UA_STATUSCODE_BADINTERNALERROR;
    lockServer(server);
    UA_StatusCode res = UA_STATUSCODE_BADINTERNALERROR;
    UA_PubSubManager *psm = getPSM(server);
    if(psm) {
        UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connectionId);
        if(c) {
            res = UA_STATUSCODE_GOOD;
            UA_PubSubConnection_process(psm, c, NULL, packet);
        } else {
            res = UA_STATUSCODE_BADNOTFOUND;
        }
    }
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_updatePubSubConnectionConfig(UA_Server *server,
                                       const UA_NodeId connectionId,
                                       const UA_PubSubConnectionConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);

    /* Find the connection */
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connectionId);
    if(!c) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    /* Verify the connection is disabled */
    if(UA_PubSubState_isEnabled(c->head.state)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c,
                            "The PubSubConnection must be disabled to update the config");
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Store the old config */
    UA_PubSubConnectionConfig oldConfig = c->config;
    memset(&c->config, 0, sizeof(UA_PubSubConnectionConfig));

    /* Copy the connection config */
    UA_StatusCode res = UA_PubSubConnectionConfig_copy(config, &c->config);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Validate-connect to check the parameters */
    res = UA_PubSubConnection_connect(psm, c, true);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "The connection parameters did not validate");
        goto errout;
    }

    UA_PubSubConnectionConfig_clear(&oldConfig);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;

 errout:
    /* Restore the old config */
    UA_PubSubConnectionConfig_clear(&c->config);
    c->config = oldConfig;
    unlockServer(server);
    return res;
}

#endif /* UA_ENABLE_PUBSUB */
