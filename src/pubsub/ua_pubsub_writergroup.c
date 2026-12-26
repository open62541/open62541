/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2019 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright (c) 2019 Kalycito Infotech Private Limited
 * Copyright (c) 2020 Yannick Wallerer, Siemens AG
 * Copyright (c) 2020 Thomas Fischer, Siemens AG
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025-2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

#include "ua_pubsub_networkmessage.h"

#ifdef UA_ENABLE_PUBSUB_SKS
#include "ua_pubsub_keystorage.h"
#endif

#define UA_DATASETMESSAGE_STACK_CAPACITY 16

static UA_StatusCode
encryptAndSign(UA_WriterGroup *wg, const UA_NetworkMessage *nm,
               UA_Byte *signStart, UA_Byte *encryptStart,
               UA_Byte *msgEnd);

static void
UA_WriterGroup_disconnect(UA_WriterGroup *wg);

static UA_StatusCode
UA_WriterGroup_connect(UA_PubSubManager *psm, UA_WriterGroup *wg,
                       UA_Boolean validate);

UA_StatusCode
UA_WriterGroup_addPublishCallback(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    /* Already registered */
    if(wg->publishCallbackId != 0)
        return UA_STATUSCODE_GOOD;

    const UA_DateTime *baseTime = (const UA_DateTime *)
        UA_KeyValueMap_getScalar(&wg->config.groupProperties,
                                 UA_QUALIFIEDNAME(0, "__publish-basetime"),
                                 &UA_TYPES[UA_TYPES_DATETIME]);
    UA_TimerPolicy timerPolicy = baseTime ?
        UA_TIMERPOLICY_BASETIME : UA_TIMERPOLICY_CURRENTTIME;

    /* Use EventLoop for cyclic callbacks */
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    return el->addTimer(el, UA_WriterGroup_publishCallback,
                        psm, wg, wg->config.publishingInterval,
                        baseTime, timerPolicy,
                        &wg->publishCallbackId);
}

void
UA_WriterGroup_removePublishCallback(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    if(wg->publishCallbackId == 0)
        return;
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    if(UA_LIKELY(el != NULL))
        el->removeTimer(el, wg->publishCallbackId);
    wg->publishCallbackId = 0;
}

#ifdef UA_ENABLE_PUBSUB_SKS
static UA_StatusCode
writerGroupAttachSKSKeystorage(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    /* KeyStorage already connected */
    if(wg->keyStorage)
        return UA_STATUSCODE_GOOD;
    return UA_PubSubKeyStorage_acquireForGroup(
        psm, &wg->config.securityGroupId, wg->config.securityPolicy,
        wg->config.securityMode, &wg->keyStorage);
}
#endif

static UA_StatusCode
validateWriterGroupConfig(UA_PubSubManager *psm, UA_PubSubComponentHead *logHead,
                          const UA_WriterGroupConfig *config) {
    const UA_ExtensionObject *ms = &config->messageSettings;
    if(ms->encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY)
        return UA_STATUSCODE_GOOD;

    if(config->encodingMimeType == UA_PUBSUB_ENCODING_JSON) {
        if(!UA_ExtensionObject_hasDecodedType(ms,
                &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE])) {
            UA_LOG_WARNING_PUBSUB(psm->logging, (UA_PubSubConnection*)logHead,
                                  "WriTerGroupConfig MessageSettings need to be "
                                  "of type JSONWriterGroupMessageDataType");
            return UA_STATUSCODE_BADTYPEMISMATCH;
        }

        /* Require both JSON headers and reject fields the encoder cannot
         * emit. The remaining mask bits select supported envelope layouts. */
        const UA_JsonWriterGroupMessageDataType *settings =
            (const UA_JsonWriterGroupMessageDataType*)ms->content.decoded.data;
        UA_UInt32 mask = (UA_UInt32)settings->networkMessageContentMask;
        UA_UInt32 required = UA_JSONNETWORKMESSAGECONTENTMASK_NETWORKMESSAGEHEADER |
            UA_JSONNETWORKMESSAGECONTENTMASK_DATASETMESSAGEHEADER;
        UA_UInt32 supported = required | UA_JSONNETWORKMESSAGECONTENTMASK_SINGLEDATASETMESSAGE |
            UA_JSONNETWORKMESSAGECONTENTMASK_PUBLISHERID | UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID;
        if((mask & required) != required || (mask & ~supported) != 0)
            return UA_STATUSCODE_BADNOTSUPPORTED;
    } else if(config->encodingMimeType == UA_PUBSUB_ENCODING_UADP) {
        if(!UA_ExtensionObject_hasDecodedType(ms,
                &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE])) {
            UA_LOG_WARNING_PUBSUB(psm->logging, (UA_PubSubConnection*)logHead,
                                  "WriTerGroupConfig MessageSettings need to be "
                                  "of type UADPWriterGroupMessageDataType");
            return UA_STATUSCODE_BADTYPEMISMATCH;
        }
    } else {
        UA_LOG_WARNING_PUBSUB(psm->logging, (UA_PubSubConnection*)logHead,
                              "Wrong encoding MIME-type");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_WriterGroup_create(UA_PubSubManager *psm, const UA_NodeId connection,
                      const UA_WriterGroupConfig *config,
                      UA_NodeId *writerGroupIdentifier) {
    /* Delete the reserved IDs if the related session no longer exists. */
    UA_PubSubManager_freeIds(psm);
    if(!config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Search the connection by the given connectionIdentifier */
    UA_PubSubConnection *c = UA_PubSubConnection_find(psm, connection);
    if(!c)
        return UA_STATUSCODE_BADNOTFOUND;
    if(c->deleteFlag)
        return UA_STATUSCODE_BADINVALIDSTATE;

    /* Validate messageSettings type */
    UA_StatusCode res = validateWriterGroupConfig(psm, &c->head, config);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    res = UA_PubSubSecurityPolicy_validate(config->securityPolicy,
                                            config->securityMode);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Allocate new WriterGroup */
    UA_WriterGroup *wg = (UA_WriterGroup*)UA_calloc(1, sizeof(UA_WriterGroup));
    if(!wg)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    wg->head.componentType = UA_PUBSUBCOMPONENT_WRITERGROUP;
    wg->linkedConnection = c;

    /* Deep copy of the config */
    res = UA_WriterGroupConfig_copy(config, &wg->config);
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(wg);
        return res;
    }

    /* Attach to the connection */
    LIST_INSERT_HEAD(&c->writerGroups, wg, listEntry);
    c->writerGroupsSize++;

    /* Add representation / create unique identifier */
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    UA_WITH_PUBSUB_OWNER(psm->drv.server, res,
        addWriterGroupRepresentation(psm->drv.server, wg));
    if(res != UA_STATUSCODE_GOOD) {
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &wg->head);
        return res;
    }
#else
    UA_PubSubManager_generateUniqueNodeId(psm, &wg->head.identifier);
#endif

    /* Cache the log string */
    char tmpLogIdStr[128];
    mp_snprintf(tmpLogIdStr, 128, "%SWriterGroup %N\t| ",
                c->head.logIdString, wg->head.identifier);
    wg->head.logIdString = UA_STRING_ALLOC(tmpLogIdStr);

    /* Validate the connection settings */
    res = UA_WriterGroup_connect(psm, wg, true);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Could not validate the connection parameters");
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &wg->head);
        return res;
    }

#ifdef UA_ENABLE_PUBSUB_SKS
    if(config->securityMode == UA_MESSAGESECURITYMODE_SIGN ||
       config->securityMode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT) {
        res = writerGroupAttachSKSKeystorage(psm, wg);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, wg, "Attaching the SKS KeyStorage failed");
            UA_PubSubComponent_freeWithoutLifecycleCallback(psm, &wg->head);
            return res;
        }
    }
#endif

    res = UA_PubSubComponent_finishCreate(psm, &wg->head);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_LOG_INFO_PUBSUB(psm->logging, wg, "WriterGroup created (State: %s)",
                       UA_PubSubState_name(wg->head.state));

    /* Trigger the connection state machine. It might open a socket only when
     * the first WriterGroup is attached. */
    if(config->enabled)
        UA_PubSubConnection_setPubSubState(psm, c, c->head.state);

    /* Copying a numeric NodeId always succeeds */
    if(writerGroupIdentifier)
        UA_NodeId_copy(&wg->head.identifier, writerGroupIdentifier);

    /* Enable the WriterGroup immediately if the enabled flag is set */
    if(config->enabled)
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_OPERATIONAL);

    return UA_STATUSCODE_GOOD;
}

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
UA_StatusCode
checkWriterGroupRemoval(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    UA_StatusCode res = checkPubSubNodeRemoval(psm, wg->head.identifier);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_DataSetWriter *dsw;
    LIST_FOREACH(dsw, &wg->writers, listEntry) {
        res = checkPubSubNodeRemoval(psm, dsw->head.identifier);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    return UA_STATUSCODE_GOOD;
}
#endif

UA_StatusCode
UA_WriterGroup_remove(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PubSubConnection *connection = wg->linkedConnection;
    UA_assert(connection);

    UA_StatusCode res;
    if(wg->deleteFlag == UA_WG_DELETE_WAIT_CHANNEL)
        goto finalize;
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    if(!connection->deleteFlag) {
        res = checkWriterGroupRemoval(psm, wg);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
#endif

    /* Ask only once for the group. Remaining writers still need to be removed
     * when a channel-close callback or an explicit retry resumes deletion. */
    if(!wg->deleteFlag) {
        res = UA_PubSubComponent_notifyLifecycle(psm->drv.server, &wg->head, true);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Disable (and disconnect) and set the deleteFlag. This prevents a
     * reconnect and triggers the deletion when the last open socket is
     * closed. */
    wg->deleteFlag = UA_WG_DELETE_WRITERS;
    res = UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_DISABLED);
    if(res != UA_STATUSCODE_GOOD) {
        wg->deleteFlag = UA_WG_DELETE_NONE;
        return res;
    }

    /* A veto must leave the group linked so the writer remains reachable and
     * can release its PublishedDataSet's configuration freeze on a later retry. */
    UA_DataSetWriter *dsw, *dsw_tmp;
    LIST_FOREACH_SAFE(dsw, &wg->writers, listEntry, dsw_tmp) {
        res = UA_DataSetWriter_remove(psm, dsw);
        if(res != UA_STATUSCODE_GOOD) {
            /* Only an admin request may retry a veto from a channel callback. */
            if(currentSession(psm->drv.server) != &psm->drv.server->adminSession)
                wg->deleteFlag = UA_WG_DELETE_NONE;
            return res;
        }
    }
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = deletePubSubNode(psm, wg->head.identifier);
    if(res != UA_STATUSCODE_GOOD) {
        wg->deleteFlag = UA_WG_DELETE_NONE;
        return res;
    }
#endif
    wg->deleteFlag = UA_WG_DELETE_WAIT_CHANNEL;

    if(wg->config.securityPolicy && wg->securityPolicyContext) {
        UA_PubSubSecurityPolicy *sp = wg->config.securityPolicy;
        sp->deleteGroupContext(sp, wg->securityPolicyContext);
        wg->securityPolicyContext = NULL;
    }

#ifdef UA_ENABLE_PUBSUB_SKS
    if(wg->keyStorage) {
        UA_PubSubKeyStorage_detachKeyStorage(psm, wg->keyStorage);
        wg->keyStorage = NULL;
    }
#endif

 finalize:
    if(wg->sendChannel == 0) {
        /* Unlink from the connection */
        LIST_REMOVE(wg, listEntry);
        connection->writerGroupsSize--;
        wg->linkedConnection = NULL;

        UA_LOG_INFO_PUBSUB(psm->logging, wg, "WriterGroup deleted");

        UA_WriterGroupConfig_clear(&wg->config);
        UA_PubSubComponentHead_clear(&wg->head);
        UA_free(wg);
    }

    /* Update the connection state */
    UA_PubSubConnection_setPubSubState(psm, connection, connection->head.state);

    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_WriterGroupConfig_copy(const UA_WriterGroupConfig *src,
                          UA_WriterGroupConfig *dst) {
    memcpy(dst, src, sizeof(UA_WriterGroupConfig));
    dst->name = UA_STRING_NULL;
    UA_ExtensionObject_init(&dst->transportSettings);
    UA_ExtensionObject_init(&dst->messageSettings);
    dst->groupProperties = UA_KEYVALUEMAP_NULL;
    dst->securityGroupId = UA_STRING_NULL;
    dst->securityKeyServices = NULL;
    dst->localeIds = NULL;
    dst->headerLayoutUri = UA_STRING_NULL;

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    res |= UA_String_copy(&src->name, &dst->name);
    res |= UA_NodeId_copy(&src->sessionId, &dst->sessionId);
    res |= UA_ExtensionObject_copy(&src->transportSettings, &dst->transportSettings);
    res |= UA_ExtensionObject_copy(&src->messageSettings, &dst->messageSettings);
    res |= UA_KeyValueMap_copy(&src->groupProperties, &dst->groupProperties);
    res |= UA_String_copy(&src->securityGroupId, &dst->securityGroupId);
    res |= UA_Array_copy(src->securityKeyServices,
                         src->securityKeyServicesSize,
                         (void**)&dst->securityKeyServices,
                         &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    res |= UA_Array_copy(src->localeIds, src->localeIdsSize,
                         (void**)&dst->localeIds, &UA_TYPES[UA_TYPES_STRING]);
    res |= UA_String_copy(&src->headerLayoutUri, &dst->headerLayoutUri);
    dst->securityKeyServicesSize =
        dst->securityKeyServices ? src->securityKeyServicesSize : 0;
    dst->localeIdsSize =
        dst->localeIds ? src->localeIdsSize : 0;
    if(res != UA_STATUSCODE_GOOD)
        UA_WriterGroupConfig_clear(dst);
    return res;
}

UA_WriterGroup *
UA_WriterGroup_find(UA_PubSubManager *psm, const UA_NodeId id) {
    if(!psm)
        return NULL;
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            if(UA_NodeId_equal(&id, &wg->head.identifier))
                return wg;
        }
    }
    return NULL;
}

UA_StatusCode
UA_WriterGroup_setEncryptionKeys(UA_PubSubManager *psm, UA_WriterGroup *wg,
                                 UA_UInt32 securityTokenId,
                                 const UA_ByteString signingKey,
                                 const UA_ByteString encryptingKey,
                                 const UA_ByteString keyNonce) {
    if(wg->config.encodingMimeType == UA_PUBSUB_ENCODING_JSON) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "JSON encoding is enabled. The message security "
                              "iis only defined for the UADP message mapping.");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    if(!wg->config.securityPolicy) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "No SecurityPolicy configured for the WriterGroup");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    if(securityTokenId != wg->securityTokenId) {
        wg->securityTokenId = securityTokenId;
        wg->nonceSequenceNumber = 1;
    }

    UA_PubSubSecurityPolicy *sp = wg->config.securityPolicy;
    UA_StatusCode res = UA_STATUSCODE_BAD;
    if(!wg->securityPolicyContext) {
        /* Create a new context */
        res = sp->newGroupContext(sp, &signingKey, &encryptingKey, &keyNonce,
                                  &wg->securityPolicyContext);
    } else {
        /* Update the context */
        res = sp->setSecurityKeys(sp, wg->securityPolicyContext, &signingKey,
                                  &encryptingKey, &keyNonce);
    }

    return (res == UA_STATUSCODE_GOOD) ?
        UA_WriterGroup_setPubSubState(psm, wg, wg->head.state) : res;
}

void
UA_WriterGroupConfig_clear(UA_WriterGroupConfig *writerGroupConfig) {
    UA_String_clear(&writerGroupConfig->name);
    UA_NodeId_clear(&writerGroupConfig->sessionId);
    UA_ExtensionObject_clear(&writerGroupConfig->transportSettings);
    UA_ExtensionObject_clear(&writerGroupConfig->messageSettings);
    UA_KeyValueMap_clear(&writerGroupConfig->groupProperties);
    UA_String_clear(&writerGroupConfig->securityGroupId);
    UA_Array_delete(writerGroupConfig->securityKeyServices,
                    writerGroupConfig->securityKeyServicesSize,
                    &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    UA_Array_delete(writerGroupConfig->localeIds,
                    writerGroupConfig->localeIdsSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    UA_String_clear(&writerGroupConfig->headerLayoutUri);
    memset(writerGroupConfig, 0, sizeof(UA_WriterGroupConfig));
}

static void
UA_WriterGroup_stop(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    UA_WriterGroup_disconnect(wg);
    UA_WriterGroup_removePublishCallback(psm, wg);
}

UA_StatusCode
UA_WriterGroup_setPubSubState(UA_PubSubManager *psm, UA_WriterGroup *wg,
                              UA_PubSubState targetState) {
    if(wg->deleteFlag != UA_WG_DELETE_NONE && targetState != UA_PUBSUBSTATE_DISABLED) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg, "Can only disable a component pending deletion");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Run beforeStateChangeCallback in the WriterGroup's session.
     * The application can change the target state and, if the component
     * is disabled, its configuration. Take the state snapshot afterwards. */
    UA_Server *server = psm->drv.server;
    UA_StatusCode ret =
        UA_PubSubComponent_beforeStateChange(server, &wg->head, &targetState);
    UA_PubSubState oldState = wg->head.state;
    UA_PubSubConnection *connection = wg->linkedConnection;

    /* Stack exhaustion still requires local cleanup. */
    if(ret != UA_STATUSCODE_GOOD) {
        UA_Boolean changed = UA_PubSubComponent_failStateChange(&wg->head);
        if(wg->head.state == UA_PUBSUBSTATE_ERROR)
            UA_WriterGroup_stop(psm, wg);
        if(changed)
            goto propagate;
        return ret;
    }

    /* A custom state machine manages the WriterGroup's own resources.
     * The common finalization below still takes care of its children. */
    if(wg->config.customStateMachine) {
        UA_SESSION_CALLBACK(server,
            ret = wg->config.customStateMachine(server, wg->head.identifier, wg->config.context,
                                                &wg->head.state, targetState));
        goto finalize_state_machine;
    }

    /* Internal state machine */
    switch(targetState) {
        /* Disabled or Error */
    case UA_PUBSUBSTATE_DISABLED:
    case UA_PUBSUBSTATE_ERROR:
        wg->head.state = targetState;
        UA_WriterGroup_stop(psm, wg);
        break;

        /* Enabled */
    case UA_PUBSUBSTATE_PAUSED:
    case UA_PUBSUBSTATE_PREOPERATIONAL:
    case UA_PUBSUBSTATE_OPERATIONAL:
        /* A paused group remains enabled. Stop the publish timer and
         * release the group's channel until the connection is ready. */
        if(!UA_PubSubConnection_isReady(psm, connection)) {
            if(psm->drv.state != UA_LIFECYCLESTATE_STARTED && oldState != UA_PUBSUBSTATE_PAUSED)
                UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                                      "Cannot enable the WriterGroup while the "
                                      "server is not running -> Paused State");
            wg->head.state = UA_PUBSUBSTATE_PAUSED;
            UA_WriterGroup_stop(psm, wg);
            break;
        }

        wg->head.state = UA_PUBSUBSTATE_OPERATIONAL;

        /* Open a separate channel only for group-specific transport settings. */
        ret = UA_WriterGroup_connect(psm, wg, false);
        if(ret != UA_STATUSCODE_GOOD)
            break;

        /* A secured group waits in PreOperational for its first security
         * token. Installing the keys runs this state machine again. */
        if(wg->config.securityMode > UA_MESSAGESECURITYMODE_NONE &&
           wg->securityTokenId == 0)
            wg->head.state = UA_PUBSUBSTATE_PREOPERATIONAL;

        /* Enable publish callback if operational */
        if(wg->head.state == UA_PUBSUBSTATE_OPERATIONAL)
            ret = UA_WriterGroup_addPublishCallback(psm, wg);
        break;

        /* Unknown case */
    default:
        ret = UA_STATUSCODE_BADINTERNALERROR;
        break;
    }

    /* Failure */
    if(ret != UA_STATUSCODE_GOOD) {
        wg->head.state = UA_PUBSUBSTATE_ERROR;
        UA_WriterGroup_stop(psm, wg);
    }

 finalize_state_machine:
    /* Only the outermost call reports a change to the application. Restore
     * the caller's session even on a recursive call or an unchanged state. */
    if(!UA_PubSubComponent_endStateChange(psm, &wg->head, oldState, ret))
        return ret;

 propagate: {
        /* Each writer runs in its own session. Use its current state as
         * the target so enabled writers can resume with the group while
         * explicitly disabled writers stay disabled. */
        UA_DataSetWriter *dsw, *next;
        LIST_FOREACH_SAFE(dsw, &wg->writers, listEntry, next)
            UA_DataSetWriter_setPubSubState(psm, dsw, dsw->head.state);
    }

    /* During shutdown the last channel may just have closed. Recheck
     * whether the PubSubManager can move from STOPPING to STOPPED. */
    UA_PubSubManager_checkStopped(psm);
    return ret;
}

static UA_StatusCode
encryptAndSign(UA_WriterGroup *wg, const UA_NetworkMessage *nm,
               UA_Byte *signStart, UA_Byte *encryptStart,
               UA_Byte *msgEnd) {
    UA_StatusCode rv;
    void *channelContext = wg->securityPolicyContext;

    UA_PubSubSecurityPolicy *sp = wg->config.securityPolicy;

    if(nm->securityHeader.networkMessageEncrypted) {
        /* Set the temporary MessageNonce in the SecurityPolicy */
        const UA_ByteString nonce = {
            (size_t)nm->securityHeader.messageNonceSize,
            (UA_Byte*)(uintptr_t)nm->securityHeader.messageNonce
        };
        rv = sp->setMessageNonce(sp, channelContext, &nonce);
        UA_CHECK_STATUS(rv, return rv);

        /* The encryption is done in-place, no need to encode again */
        UA_ByteString toBeEncrypted =
            {(uintptr_t)msgEnd - (uintptr_t)encryptStart, encryptStart};
        rv = sp->encrypt(sp, channelContext, &toBeEncrypted);
        UA_CHECK_STATUS(rv, return rv);
    }

    if(nm->securityHeader.networkMessageSigned) {
        UA_ByteString toBeSigned =
            {(uintptr_t)msgEnd - (uintptr_t)signStart, signStart};

        size_t sigSize = sp->getSignatureSize(sp, channelContext);
        UA_ByteString signature = {sigSize, msgEnd};

        rv = sp->sign(sp, channelContext, &toBeSigned, &signature);
        UA_CHECK_STATUS(rv, return rv);
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
encodeNetworkMessage(UA_WriterGroup *wg, PubSubEncodeCtx *ctx,
                     UA_NetworkMessage *nm, UA_ByteString *buf) {
    UA_Byte *networkMessageStart = buf->data;
    UA_StatusCode rv = UA_NetworkMessage_encodeHeaders(ctx, nm);
    UA_CHECK_STATUS(rv, return rv);

    UA_Byte *payloadStart = ctx->ctx.pos;
    rv = UA_NetworkMessage_encodePayload(ctx, nm);
    UA_CHECK_STATUS(rv, return rv);

    rv = UA_NetworkMessage_encodeFooters(ctx, nm);
    UA_CHECK_STATUS(rv, return rv);

    /* Encrypt and Sign the message */
    UA_Byte *footerEnd = ctx->ctx.pos;
    return encryptAndSign(wg, nm, networkMessageStart, payloadStart, footerEnd);
}

static void
sendNetworkMessageBuffer(UA_PubSubManager *psm, UA_WriterGroup *wg, 
                         UA_PubSubConnection *connection, uintptr_t connectionId,
                         UA_ByteString *buffer) {
    UA_StatusCode res = connection->cm->
        sendWithConnection(connection->cm, connectionId,
                           &UA_KEYVALUEMAP_NULL, buffer);

    /* Failure, set the WriterGroup into an error mode */
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Sending NetworkMessage failed");
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_ERROR);
        UA_PubSubConnection_setPubSubState(psm, connection, UA_PUBSUBSTATE_ERROR);
        return;
    }

    /* Sending successful - increase the sequence number */
    wg->sequenceNumber++;
}

static UA_DataSetMessage_EncodingMetaData *
allocEncodingMetaData(size_t count, UA_DataSetMessage_EncodingMetaData *stack) {
    if(count <= UA_PUBSUB_METADATA_STACK_CAPACITY) {
        memset(stack, 0, count * sizeof(*stack));
        return stack;
    }
    if(count > SIZE_MAX / sizeof(*stack))
        return NULL;
    return (UA_DataSetMessage_EncodingMetaData*)UA_calloc(count, sizeof(*stack));
}

static const UA_UadpDataSetWriterMessageDataType *
uadpWriterSettings(const UA_WriterGroup *wg, const UA_DataSetWriter *dsw) {
    const UA_ExtensionObject *settings = &dsw->config.messageSettings;
    if(wg->config.encodingMimeType != UA_PUBSUB_ENCODING_UADP ||
       !UA_ExtensionObject_hasDecodedType(settings,
           &UA_TYPES[UA_TYPES_UADPDATASETWRITERMESSAGEDATATYPE]))
        return NULL;
    return (const UA_UadpDataSetWriterMessageDataType*)settings->content.decoded.data;
}

static const UA_UadpWriterGroupMessageDataType *
uadpGroupSettings(const UA_WriterGroup *wg) {
    const UA_ExtensionObject *settings = &wg->config.messageSettings;
    if(!UA_ExtensionObject_hasDecodedType(settings,
           &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE]))
        return NULL;
    UA_assert(settings->content.decoded.data); /* Checked with the type */
    return (const UA_UadpWriterGroupMessageDataType*)settings->content.decoded.data;
}

/* Zero if the writer can use any NetworkMessage of the PublishingInterval */
static UA_UInt16
writerNumber(const UA_WriterGroup *wg, const UA_DataSetWriter *dsw) {
    const UA_UadpDataSetWriterMessageDataType *settings = uadpWriterSettings(wg, dsw);
    return settings ? settings->networkMessageNumber : 0;
}

static UA_Boolean
hasPromotedFields(const UA_DataSetWriter *dsw) {
    return dsw->connectedDataSet && dsw->connectedDataSet->promotedFieldsCount > 0;
}

/* Zero if the writer can use any position. This is always the case if a
 * PayloadHeader is used or if promoted fields prevent a shared message. */
static UA_UInt16
writerOffset(const UA_WriterGroup *wg, const UA_DataSetWriter *dsw) {
    const UA_UadpDataSetWriterMessageDataType *settings = uadpWriterSettings(wg, dsw);
    const UA_UadpWriterGroupMessageDataType *wgm = uadpGroupSettings(wg);
    if(!settings || hasPromotedFields(dsw) ||
       (wgm && (wgm->networkMessageContentMask &
                UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER)))
        return 0;
    return settings->dataSetOffset;
}

/* Use the DataSetWriterIds if the DataSetOrdering requires it. Otherwise follow
 * the number and offset of the writers (Part 14, 6.3.1.1.3). */
static UA_UInt32
payloadOrder(const UA_WriterGroup *wg, const UA_DataSetWriter *dsw) {
    const UA_UadpWriterGroupMessageDataType *wgm = uadpGroupSettings(wg);
    if(wgm && wgm->dataSetOrdering != UA_DATASETORDERINGTYPE_UNDEFINED)
        return dsw->config.dataSetWriterId;
    /* Zero wraps around and comes last */
    UA_UInt16 number = (UA_UInt16)(writerNumber(wg, dsw) - 1);
    UA_UInt16 offset = (UA_UInt16)(writerOffset(wg, dsw) - 1);
    return ((UA_UInt32)number << 16) | offset;
}

/* Insertion sort. Keeps the order of writers without a preference. */
static void
sortWriters(const UA_WriterGroup *wg, UA_DataSetWriter **writers, size_t count) {
    for(size_t i = 1; i < count; i++) {
        UA_DataSetWriter *key = writers[i];
        UA_UInt32 order = payloadOrder(wg, key);
        size_t j = i;
        for(; j > 0 && payloadOrder(wg, writers[j - 1]) > order; j--)
            writers[j] = writers[j - 1];
        writers[j] = key;
    }
}

/* Continue with the number of the writer. Numbers cannot be reused within a
 * PublishingInterval. */
static UA_Boolean
advanceMessageNumber(UA_PubSubManager *psm, UA_WriterGroup *wg,
                     const UA_DataSetWriter *dsw, UA_UInt32 *number) {
    UA_UInt16 assigned = writerNumber(wg, dsw);
    if(assigned == 0)
        return true;
    if(assigned < *number) {
        UA_LOG_ERROR_PUBSUB(psm->logging, dsw,
                            "The NetworkMessageNumber %u was already sent in this "
                            "PublishingInterval", (unsigned)assigned);
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_ERROR);
        return false;
    }
    *number = assigned;
    return true;
}

/* Use only writers in this batch, in payload order. A wire id alone
 * cannot distinguish writers when the id is unassigned. */
static void
setWriterMetaData(const UA_WriterGroup *wg, UA_NetworkMessage *nm,
                  UA_DataSetMessage_EncodingMetaData *emd,
                  UA_DataSetWriter *const *writers, size_t dsmCount) {
    for(size_t i = 0; i < dsmCount; i++) {
        UA_DataSetWriter *dsw = writers[i];
        nm->dataSetWriterIds[i] = dsw->config.dataSetWriterId;
        emd[i].dataSetWriterId = nm->dataSetWriterIds[i];
        const UA_UadpDataSetWriterMessageDataType *settings = uadpWriterSettings(wg, dsw);
        if(settings) {
            emd[i].configuredSize = settings->configuredSize;
            emd[i].dataSetOffset = settings->dataSetOffset;
        }
        UA_PublishedDataSet *pds = dsw->connectedDataSet;
        if(pds) {
            emd[i].fields = pds->dataSetMetaData.fields;
            emd[i].fieldsSize = pds->dataSetMetaData.fieldsSize;
        }
    }

    /* A message must not move the next one. Without a configured size, it can
     * use the space up to the next offset. */
    for(size_t i = 0; !nm->payloadHeaderEnabled && i + 1 < dsmCount; i++) {
        if(emd[i].dataSetOffset != 0 && emd[i].configuredSize == 0 &&
           emd[i + 1].dataSetOffset > emd[i].dataSetOffset)
            emd[i].configuredSize = (UA_UInt16)
                (emd[i + 1].dataSetOffset - emd[i].dataSetOffset);
    }
}

static UA_Guid
writerClassId(const UA_DataSetWriter *writer) {
    const UA_PublishedDataSet *pds = writer->connectedDataSet;
    return pds ? pds->dataSetMetaData.dataSetClassId : UA_GUID_NULL;
}

static UA_StatusCode
setDataSetClassId(UA_NetworkMessage *nm, UA_DataSetWriter *const *writers,
                  size_t dsmCount) {
    /* All writers in the envelope must share a class. Heartbeats use null. */
    if(!nm->dataSetClassIdEnabled || dsmCount == 0)
        return UA_STATUSCODE_GOOD;
    nm->dataSetClassId = writerClassId(writers[0]);
    for(size_t i = 1; i < dsmCount; i++) {
        UA_Guid id = writerClassId(writers[i]);
        if(!UA_Guid_equal(&nm->dataSetClassId, &id))
            return UA_STATUSCODE_BADCONFIGURATIONERROR;
    }
    return UA_STATUSCODE_GOOD;
}

#ifdef UA_ENABLE_JSON_ENCODING
static UA_StatusCode
sendNetworkMessageJson(UA_PubSubManager *psm, UA_PubSubConnection *connection, UA_WriterGroup *wg,
                       UA_DataSetMessage *dsm, UA_DataSetWriter *const *writers, UA_Byte dsmCount) {
    /* Prepare the NetworkMessage */
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(UA_NetworkMessage));
    nm.version = 1;
    nm.networkMessageType = UA_NETWORKMESSAGE_DATASET;
    nm.payloadHeaderEnabled = true;
    nm.payload.dataSetMessages = dsm;
    nm.messageCount = dsmCount;
    nm.publisherIdEnabled = true;
    nm.publisherId = connection->config.publisherId;

    /* Apply explicit JSON header and layout choices. Without message
     * settings, keep the default envelope with a PublisherId and Messages
     * array. */
    if(UA_ExtensionObject_hasDecodedType(&wg->config.messageSettings,
           &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE])) {
        const UA_JsonWriterGroupMessageDataType *settings =
            (const UA_JsonWriterGroupMessageDataType*)wg->config.messageSettings.content.decoded.data;
        UA_UInt32 mask = (UA_UInt32)settings->networkMessageContentMask;
        nm.publisherIdEnabled = (mask & UA_JSONNETWORKMESSAGECONTENTMASK_PUBLISHERID) != 0;
        nm.dataSetClassIdEnabled = (mask & UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID) != 0;
        nm.jsonSingleDataSetMessage = (mask & UA_JSONNETWORKMESSAGECONTENTMASK_SINGLEDATASETMESSAGE) != 0;
    }
    UA_StatusCode classResult = setDataSetClassId(&nm, writers, dsmCount);
    UA_CHECK_STATUS(classResult, return classResult);

    /* Use one globally unique identifier for this message, including both the
     * size calculation and encoding passes. */
    UA_Guid messageId = UA_Guid_random();
    UA_Byte messageIdBuffer[36];
    nm.messageId = UA_BYTESTRING_NULL;
    nm.messageId.data = messageIdBuffer;
    nm.messageId.length = sizeof(messageIdBuffer);
    UA_StatusCode idResult = UA_Guid_print(&messageId, &nm.messageId);
    UA_CHECK_STATUS(idResult, return idResult);

    PubSubEncodeJsonCtx ctx;
    memset(&ctx, 0, sizeof(PubSubEncodeJsonCtx));

    /* Collect field metadata for the DataSetMessages in this group. */
    UA_DataSetMessage_EncodingMetaData stackMetaData[UA_PUBSUB_METADATA_STACK_CAPACITY];
    UA_DataSetMessage_EncodingMetaData *emd =
        allocEncodingMetaData(dsmCount, stackMetaData);
    if(!emd)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    ctx.eo.metaData = emd;
    ctx.eo.metaDataSize = dsmCount;
    setWriterMetaData(wg, &nm, emd, writers, dsmCount);

    UA_StatusCode res = UA_STATUSCODE_GOOD;

    /* Compute the message length */
    size_t msgSize = UA_NetworkMessage_calcSizeJson(&nm, &ctx.eo, NULL);
    if(msgSize == 0) {
        res = UA_STATUSCODE_BADENCODINGERROR;
        goto cleanup;
    }
    if(wg->config.maxNetworkMessageSize > 0 &&
       msgSize > wg->config.maxNetworkMessageSize) {
        res = UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED;
        goto cleanup;
    }

    UA_ConnectionManager *cm = connection->cm;
    if(!cm) {
        res = UA_STATUSCODE_BADINTERNALERROR;
        goto cleanup;
    }

    /* Select the wg sendchannel if configured */
    uintptr_t sendChannel = connection->sendChannel;
    if(wg->sendChannel != 0)
        sendChannel = wg->sendChannel;
    if(sendChannel == 0) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg, "Cannot send, no open connection");
        res = UA_STATUSCODE_BADINTERNALERROR;
        goto cleanup;
    }

    /* Allocate the buffer */
    UA_ByteString buf;
    res = cm->allocNetworkBuffer(cm, sendChannel, &buf, msgSize);
    UA_CHECK_STATUS(res, goto cleanup);

    /* Encode the message */
    ctx.ctx.pos = buf.data;
    ctx.ctx.end = &buf.data[msgSize];
    res = UA_NetworkMessage_encodeJsonInternal(&ctx, &nm);
    if(res != UA_STATUSCODE_GOOD) {
        cm->freeNetworkBuffer(cm, sendChannel, &buf);
        goto cleanup;
    }
    UA_assert(ctx.ctx.pos == ctx.ctx.end);

    /* Send the prepared messages */
    sendNetworkMessageBuffer(psm, wg, connection, sendChannel, &buf);
 cleanup:
    freeEncodingMetaData(emd, stackMetaData);
    return res;
}
#endif

/* A writer with promoted fields always gets its own NetworkMessage. */
static UA_StatusCode
collectPromotedFields(const UA_DataSetWriter *dsw, UA_NetworkMessage *nm) {
    const UA_PublishedDataSet *pds = dsw->connectedDataSet;
    if(!pds || !pds->promotedFieldsCount)
        return UA_STATUSCODE_GOOD;

    /* Use the same values as the payload. Delta and keep-alive messages
     * omit unchanged fields, but the writer retains the complete image. */
    const UA_DataSetMessage *dsm = nm->payload.dataSetMessages;
    UA_Boolean keyFrame = dsm->header.dataSetMessageType == UA_DATASETMESSAGE_DATAKEYFRAME;
    if((keyFrame ? dsm->fieldCount : dsw->lastSamplesCount) != pds->fieldSize)
        return UA_STATUSCODE_BADCONFIGURATIONERROR;

    nm->promotedFields = (UA_Variant*)
        UA_calloc(pds->promotedFieldsCount, sizeof(UA_Variant));
    if(!nm->promotedFields)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    size_t index = 0;
    const UA_DataSetField *dsf;
    TAILQ_FOREACH(dsf, &pds->fields, listEntry) {
        if(dsf->config.field.variable.promotedField) {
            const UA_DataValue *value = keyFrame ?
                &dsm->data.keyFrameFields[index] : &dsw->lastSamples[index].value;
            UA_StatusCode res =
                UA_Variant_copy(&value->value, &nm->promotedFields[nm->promotedFieldsSize]);
            if(res != UA_STATUSCODE_GOOD)
                return res;
            nm->promotedFieldsSize++;
        }
        index++;
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
generateNetworkMessage(UA_PubSubManager *psm, UA_PubSubConnection *connection,
                       UA_WriterGroup *wg,
                       UA_DataSetMessage *dsm, UA_DataSetWriter *const *writers,
                       UA_Byte dsmCount, UA_UInt16 networkMessageNumber,
                       UA_NetworkMessage *nm) {
    /* Defense-in-depth: the dataSetWriterIds array in UA_NetworkMessage is
     * fixed at UA_NETWORKMESSAGE_MAXMESSAGECOUNT (32) entries. Reject callers
     * that would overflow it. */
    if(dsmCount > UA_NETWORKMESSAGE_MAXMESSAGECOUNT)
        return UA_STATUSCODE_BADINTERNALERROR;
    const UA_ExtensionObject *messageSettings = &wg->config.messageSettings;
    UA_UadpWriterGroupMessageDataType tmpWgm;
    UA_UadpWriterGroupMessageDataType *wgm;
    if(UA_ExtensionObject_hasDecodedType(messageSettings,
           &UA_TYPES[UA_TYPES_UADPWRITERGROUPMESSAGEDATATYPE])) {
        wgm = (UA_UadpWriterGroupMessageDataType*)messageSettings->content.decoded.data;
    } else {
        /* Use default settings */
        UA_UadpWriterGroupMessageDataType_init(&tmpWgm);
        wgm = &tmpWgm;
    }

    nm->publisherIdEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_PUBLISHERID) != 0;
    nm->groupHeaderEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_GROUPHEADER) != 0;
    nm->groupHeader.writerGroupIdEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_WRITERGROUPID) != 0;
    nm->groupHeader.groupVersionEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_GROUPVERSION) != 0;
    nm->groupHeader.networkMessageNumberEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_NETWORKMESSAGENUMBER) != 0;
    nm->groupHeader.sequenceNumberEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_SEQUENCENUMBER) != 0;
    nm->payloadHeaderEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_PAYLOADHEADER) != 0;
    nm->timestampEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_TIMESTAMP) != 0;
    if(nm->timestampEnabled) {
        UA_EventLoop *el = psm->drv.server->config.eventLoop;
        nm->timestamp = el->dateTime_now(el);
    }
    /* The EventLoop clock has 100 ns resolution, so the remainder is zero. */
    nm->picoseconds = 0;
    nm->picosecondsEnabled = nm->timestampEnabled &&
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_PICOSECONDS) != 0;
    nm->dataSetClassIdEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_DATASETCLASSID) != 0;
    nm->promotedFieldsEnabled =
        ((u64)wgm->networkMessageContentMask &
         (u64)UA_UADPNETWORKMESSAGECONTENTMASK_PROMOTEDFIELDS) != 0;

    UA_StatusCode classResult = setDataSetClassId(nm, writers, dsmCount);
    UA_CHECK_STATUS(classResult, return classResult);

    /* Set the SecurityHeader */
    if(wg->config.securityMode > UA_MESSAGESECURITYMODE_NONE) {
        nm->securityEnabled = true;
        nm->securityHeader.networkMessageSigned = true;
        if(wg->config.securityMode >= UA_MESSAGESECURITYMODE_SIGNANDENCRYPT)
            nm->securityHeader.networkMessageEncrypted = true;
        nm->securityHeader.securityTokenId = wg->securityTokenId;
        /* A wrapped nonce sequence requires the receiver to reset its key
         * nonce state before processing this message. */
        nm->securityHeader.forceKeyReset = (wg->nonceSequenceNumber == 0);

        /* Generate the MessageNonce. Key-material length and per-message
         * nonce length are distinct policy properties. The final four bytes
         * carry the monotonically increasing sequence component. */
        UA_PubSubSecurityPolicy *sp = wg->config.securityPolicy;
        if(!sp)
            return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;
        size_t nonceLen = sp->messageNonceLength;
        if(nonceLen < sizeof(UA_UInt32) ||
           nonceLen > UA_NETWORKMESSAGE_MAX_NONCE_LENGTH)
            return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;
        size_t randomLen = nonceLen - sizeof(UA_UInt32);
        UA_ByteString nonce = {randomLen, nm->securityHeader.messageNonce};
        UA_StatusCode rv = sp->generateNonce(sp, wg->securityPolicyContext, &nonce);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
        UA_Byte *pos = &nm->securityHeader.messageNonce[randomLen];
        const UA_Byte *end = &nm->securityHeader.messageNonce[nonceLen];
        rv = UA_UInt32_encodeBinary(&wg->nonceSequenceNumber, &pos, end);
        if(rv != UA_STATUSCODE_GOOD)
            return rv;
        nm->securityHeader.messageNonceSize = (UA_Byte)nonceLen;
        /* Spec 7.2.3: For a given security key a unique nonce shall be
         * generated for every NetworkMessage. The sequence part
         * must be incremented per message (the random bytes also change). */
        wg->nonceSequenceNumber++;
    }

    nm->version = 1;
    nm->networkMessageType = UA_NETWORKMESSAGE_DATASET;
    /* shallow copy of the PublisherId from connection configuration
        -> the configuration needs to be stable during publishing process
        -> it must not be cleaned after network message has been sent */
    nm->publisherId = connection->config.publisherId;

    if(nm->groupHeader.sequenceNumberEnabled)
        nm->groupHeader.sequenceNumber = wg->sequenceNumber;

    if(nm->groupHeader.groupVersionEnabled)
        nm->groupHeader.groupVersion = wgm->groupVersion;

    nm->groupHeader.writerGroupId = wg->config.writerGroupId;
    /* number of the NetworkMessage inside a PublishingInterval */
    nm->groupHeader.networkMessageNumber = networkMessageNumber;
    nm->payload.dataSetMessages = dsm;
    nm->messageCount = dsmCount;

    return UA_STATUSCODE_GOOD;
}

static void
warnOversized(UA_PubSubManager *psm, UA_WriterGroup *wg, const UA_DataSetWriter *dsw) {
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    if(now < wg->silenceWarningUntil)
        return;
    wg->silenceWarningUntil = now + 10 * UA_DATETIME_SEC;
    UA_LOG_WARNING_PUBSUB(psm->logging, dsw, "The DataSetMessage is larger than "
                          "the space reserved for it and is sent as invalid");
}

static UA_StatusCode
sendNetworkMessageBinary(UA_PubSubManager *psm, UA_PubSubConnection *connection,
                         UA_WriterGroup *wg, UA_DataSetMessage *dsm,
                         UA_DataSetWriter *const *writers, UA_Byte dsmCount,
                         UA_UInt16 networkMessageNumber) {
    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(UA_NetworkMessage));

    /* Fill the message structure */
    UA_StatusCode rv =
        generateNetworkMessage(psm, connection, wg, dsm, writers, dsmCount,
                               networkMessageNumber, &nm);
    UA_CHECK_STATUS(rv, return rv);

    PubSubEncodeCtx ctx;
    memset(&ctx, 0, sizeof(PubSubEncodeCtx));

    /* Pass each writer's field metadata and configured size to the encoder.
     * ConfiguredSize controls padding inside the NetworkMessage. */
    UA_DataSetMessage_EncodingMetaData stackMetaData[UA_PUBSUB_METADATA_STACK_CAPACITY];
    UA_DataSetMessage_EncodingMetaData *emd =
        allocEncodingMetaData(dsmCount, stackMetaData);
    if(!emd)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    ctx.eo.metaData = emd;
    ctx.eo.metaDataSize = dsmCount;
    setWriterMetaData(wg, &nm, emd, writers, dsmCount);

    /* Only writers without promoted fields can be batched together. */
    if(nm.promotedFieldsEnabled && dsmCount == 1) {
        rv = collectPromotedFields(writers[0], &nm);
        UA_CHECK_STATUS(rv, goto cleanup);
    }

    /* Compute the message size. Add the overhead for the security signature.
     * There is no padding and the encryption incurs no size overhead. */
    size_t msgSize = 0;
    rv = UA_NetworkMessage_calcSizeBinaryInternal(&ctx, &nm, &msgSize);
    if(rv == UA_STATUSCODE_BADCONFIGURATIONERROR)
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "The DataSetOffset of a DataSetWriter overlaps the "
                            "headers or the preceding DataSetMessage");
    UA_CHECK_STATUS(rv, goto cleanup);

    /* Add the overhead for the security signature.
     * There is no padding and the encryption incurs no size overhead.
     * Use the same context (wg->securityPolicyContext) that the actual
     * sign call in signEncrypt uses at line 582. Using sp->policyContext
     * here could report a different signature size and mis-size the buffer. */
    if(wg->config.securityMode > UA_MESSAGESECURITYMODE_NONE) {
        UA_PubSubSecurityPolicy *sp = wg->config.securityPolicy;
        msgSize += sp->getSignatureSize(sp, wg->securityPolicyContext);
    }
    if(wg->config.maxNetworkMessageSize > 0 &&
       msgSize > wg->config.maxNetworkMessageSize) {
        rv = UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED;
        goto cleanup;
    }

    UA_ConnectionManager *cm = connection->cm;
    if(!cm) {
        rv = UA_STATUSCODE_BADINTERNALERROR;
        goto cleanup;
    }

    /* Select the wg sendchannel if configured */
    uintptr_t sendChannel = connection->sendChannel;
    if(wg->sendChannel != 0)
        sendChannel = wg->sendChannel;
    if(sendChannel == 0) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg, "Cannot send, no open connection");
        rv = UA_STATUSCODE_BADINTERNALERROR;
        goto cleanup;
    }

    /* Allocate the buffer. Allocate on the stack if the buffer is small. */
    UA_ByteString buf = UA_BYTESTRING_NULL;
    rv = cm->allocNetworkBuffer(cm, sendChannel, &buf, msgSize);
    UA_CHECK_STATUS(rv, goto cleanup);

    /* Encode and encrypt the message */
    ctx.ctx.pos = buf.data;
    ctx.ctx.end = &buf.data[buf.length];
    rv = encodeNetworkMessage(wg, &ctx, &nm, &buf);
    if(rv != UA_STATUSCODE_GOOD) {
        cm->freeNetworkBuffer(cm, sendChannel, &buf);
        goto cleanup;
    }

    if(ctx.oversized)
        warnOversized(psm, wg, writers[ctx.oversized - emd]);

    /* Send out the message */
    sendNetworkMessageBuffer(psm, wg, connection, sendChannel, &buf);
 cleanup:
    freeEncodingMetaData(emd, stackMetaData);
    UA_Array_delete(nm.promotedFields, nm.promotedFieldsSize, &UA_TYPES[UA_TYPES_VARIANT]);
    return rv;
}

static void
sendNetworkMessage(UA_PubSubManager *psm, UA_WriterGroup *wg, UA_PubSubConnection *connection,
                   UA_DataSetMessage *dsm, UA_DataSetWriter *const *writers,
                   UA_Byte dsmCount, UA_UInt32 networkMessageNumber) {
    /* Stop publishing if the message number for this interval cannot fit in
     * the UADP header, or the batch exceeds the supported payload count. */
    if(networkMessageNumber > UA_UINT16_MAX) {
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_ERROR);
        return;
    }
    if(dsmCount > UA_NETWORKMESSAGE_MAXMESSAGECOUNT) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "More DataSetMessages than allowed in "
                            "UA_NETWORKMESSAGE_MAXMESSAGECOUNT");
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_ERROR);
        return;
    }

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    switch(wg->config.encodingMimeType) {
    case UA_PUBSUB_ENCODING_UADP:
        res = sendNetworkMessageBinary(psm, connection, wg, dsm, writers, dsmCount,
                                       (UA_UInt16)networkMessageNumber);
        break;
#ifdef UA_ENABLE_JSON_ENCODING
    case UA_PUBSUB_ENCODING_JSON:
        res = sendNetworkMessageJson(psm, connection, wg, dsm, writers, dsmCount);
        break;
#endif
    default:
        res = UA_STATUSCODE_BADNOTSUPPORTED;
        break;
    }

    /* If sending failed, disable all writer of the writergroup */
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "PubSub Publish: Could not send a NetworkMessage "
                            "with status code %s", UA_StatusCode_name(res));
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_ERROR);
    }
}

static void
publishWriterGroup(UA_PubSubManager *psm, UA_WriterGroup *wg) {
    /* Find the connection associated with the writer */
    UA_PubSubConnection *connection = wg->linkedConnection;
    if(!connection) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Publish failed. PubSubConnection invalid");
        UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_ERROR);
        return;
    }

    /* Read the ordering and layout settings that determine how writers can
     * share a NetworkMessage. */
    UA_Boolean includeClassId = false;
    UA_Boolean single = false;
    const UA_UadpWriterGroupMessageDataType *uadp = uadpGroupSettings(wg);
    const UA_ExtensionObject *ms = &wg->config.messageSettings;
    if(uadp) {
        includeClassId = (uadp->networkMessageContentMask &
                          UA_UADPNETWORKMESSAGECONTENTMASK_DATASETCLASSID) != 0;
        single = (uadp->dataSetOrdering == UA_DATASETORDERINGTYPE_ASCENDINGWRITERIDSINGLE);
    } else if(UA_ExtensionObject_hasDecodedType(ms,
                  &UA_TYPES[UA_TYPES_JSONWRITERGROUPMESSAGEDATATYPE])) {
        const UA_JsonWriterGroupMessageDataType *json =
            (const UA_JsonWriterGroupMessageDataType*)ms->content.decoded.data;
        includeClassId = (json->networkMessageContentMask &
                          UA_JSONNETWORKMESSAGECONTENTMASK_DATASETCLASSID) != 0;
        single = (json->networkMessageContentMask &
                  UA_JSONNETWORKMESSAGECONTENTMASK_SINGLEDATASETMESSAGE) != 0;
    }

    /* How many DSM can be sent in one NM? */
    UA_Byte maxDSM = (UA_Byte)wg->config.maxEncapsulatedDataSetMessageCount;
    if(wg->config.maxEncapsulatedDataSetMessageCount > UA_BYTE_MAX)
        maxDSM = UA_BYTE_MAX;
    if(maxDSM == 0)
        maxDSM = 1; /* Send at least one dsm */

    if(wg->writersCount == 0) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "Cannot publish -- No Writers are configured");
        return;
    }

    /* Collect the enabled writers and all writers with an offset */
    UA_DataSetWriter *stackWriters[UA_DATASETMESSAGE_STACK_CAPACITY];
    UA_DataSetWriter **writers = stackWriters;
    size_t writersCount = wg->writersCount;
    if(writersCount > UA_DATASETMESSAGE_STACK_CAPACITY) {
        if(writersCount > SIZE_MAX / sizeof(*writers)) {
            return;
        }
        writers = (UA_DataSetWriter**)UA_calloc(writersCount, sizeof(*writers));
        if(!writers) {
            return;
        }
    }
    size_t selectedWriters = 0;
    UA_Boolean enabled = false;
    UA_DataSetWriter *dsw;
    LIST_FOREACH(dsw, &wg->writers, listEntry) {
        if(dsw->head.state == UA_PUBSUBSTATE_OPERATIONAL)
            enabled = true;
        else if(writerOffset(wg, dsw) == 0)
            continue;
        writers[selectedWriters++] = dsw;
    }

    /* No enabled Writers */
    if(!enabled) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "Cannot publish -- No Writers are enabled");
        if(writers != stackWriters)
            UA_free(writers);
        return;
    }

    sortWriters(wg, writers, selectedWriters);

    /* Number all NetworkMessages in this publishing interval consecutively,
     * starting at one. Writers can request a number. */
    size_t dsmCount = 0;
    size_t failedSize = 0;
    UA_NodeId *failed = NULL;
    UA_UInt32 networkMessageNumber = 1;
    UA_DataSetMessage stackMessages[UA_DATASETMESSAGE_STACK_CAPACITY];
    UA_DataSetMessage *dsmStore = stackMessages;
    if(selectedWriters > UA_DATASETMESSAGE_STACK_CAPACITY) {
        if(selectedWriters > SIZE_MAX / sizeof(*dsmStore))
            goto cleanup;
        dsmStore = (UA_DataSetMessage*)UA_calloc(selectedWriters, sizeof(*dsmStore));
        if(!dsmStore)
            goto cleanup;
    }

    UA_Boolean valid = false;
    for(size_t i = 0; i < selectedWriters; i++) {
        dsw = writers[i];

        /* Compact in place. Writers with id zero still need distinct metadata. */
        writers[dsmCount] = dsw;
        UA_StatusCode res = UA_STATUSCODE_GOODNODATA;
        if(dsw->head.state == UA_PUBSUBSTATE_OPERATIONAL)
            res = UA_DataSetWriter_generateDataSetMessage(psm, dsw, &dsmStore[dsmCount]);
        if(res != UA_STATUSCODE_GOOD) {
            if(res != UA_STATUSCODE_GOODNODATA) {
                UA_LOG_ERROR_PUBSUB(psm->logging, dsw,
                                    "PubSub Publish: DataSetMessage creation failed");
                UA_Array_appendCopy((void**)&failed, &failedSize, &dsw->head.identifier,
                                    &UA_TYPES[UA_TYPES_NODEID]);
            }
            if(writerOffset(wg, dsw) == 0)
                continue;
            /* Subscribers expect a message at the offset. An empty message is
             * marked as invalid. */
            memset(&dsmStore[dsmCount], 0, sizeof(UA_DataSetMessage));
        }
        valid |= (res == UA_STATUSCODE_GOOD);
        dsmCount++;
    }

    /* Empty slots are only sent if the interval has other messages */
    if(!valid)
        goto cleanup;

    /* Send the NetworkMessages with batched DataSetMessages */
    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    UA_Byte nmDsmCount = 0;
    for(size_t i = 0; i < dsmCount; i += nmDsmCount) {
        if(!advanceMessageNumber(psm, wg, writers[i], &networkMessageNumber))
            goto cleanup;

        /* How many dsm are batched in this iteration? Preserve the order of the
         * writers. Promoted fields and a different DataSetClass require a new
         * NetworkMessage. */
        UA_Boolean alone = single || hasPromotedFields(writers[i]);
        UA_Guid classId = writerClassId(writers[i]);
        for(nmDsmCount = 1; !alone && i + nmDsmCount < dsmCount &&
            nmDsmCount < UA_BYTE_MAX; nmDsmCount++) {
            const UA_DataSetWriter *next = writers[i + nmDsmCount];
            UA_Guid nextClassId = writerClassId(next);
            if(hasPromotedFields(next) ||
               (includeClassId && !UA_Guid_equal(&classId, &nextClassId)))
                break;

            /* A requested number overrides the configured batch size */
            UA_UInt16 number = writerNumber(wg, next);
            if(number != 0) {
                if(number != networkMessageNumber)
                    break;
                continue;
            }

            /* The offset can already be used in this NetworkMessage */
            UA_UInt16 offset = writerOffset(wg, next);
            if(nmDsmCount >= maxDSM ||
               (offset != 0 && offset <= writerOffset(wg, writers[i + nmDsmCount - 1])))
                break;
        }

        /* Send the batched messages */
        wg->lastPublishTimeStamp = el->dateTime_nowMonotonic(el);
        sendNetworkMessage(psm, wg, connection, &dsmStore[i],
                           &writers[i], nmDsmCount, networkMessageNumber++);
    }

 cleanup:
    /* Clean up DSM */
    for(size_t i = 0; i < dsmCount; i++) {
        UA_DataSetMessage_clear(&dsmStore[i]);
    }
    if(dsmStore != stackMessages)
        UA_free(dsmStore);
    if(writers != stackWriters)
        UA_free(writers);

    /* Report failures last. The application can remove the writers and the
     * WriterGroup in the notification. */
    for(size_t i = 0; i < failedSize; i++) {
        dsw = UA_DataSetWriter_find(psm, failed[i]);
        if(dsw && UA_PubSubState_isEnabled(dsw->head.state))
            UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_ERROR);
    }
    UA_Array_delete(failed, failedSize, &UA_TYPES[UA_TYPES_NODEID]);
}

/* This callback triggers the collection and publish of NetworkMessages and the
 * contained DataSetMessages. */
void
UA_WriterGroup_publishCallback(void *application /* UA_PubSubManager */,
                               void *context /* UA_WriterGroup */) {
    UA_PubSubManager *psm = (UA_PubSubManager*)application;
    UA_WriterGroup *wg = (UA_WriterGroup*)context;
    UA_assert(wg != NULL);
    UA_assert(psm != NULL);

    UA_LOG_DEBUG_PUBSUB(psm->logging, wg, "Publish Callback");

    lockServer(psm->drv.server);
    publishWriterGroup(psm, wg);
    unlockServer(psm->drv.server);
}

/***********************/
/* Connection Handling */
/***********************/

static UA_StatusCode
UA_WriterGroup_connectMQTT(UA_PubSubManager *psm, UA_WriterGroup *wg,
                           UA_Boolean validate);

static UA_StatusCode
UA_WriterGroup_connectUDPUnicast(UA_PubSubManager *psm, UA_WriterGroup *wg,
                                 UA_Boolean validate);

typedef struct  {
    UA_String profileURI;
    UA_String protocol;
    UA_Boolean json;
    UA_StatusCode (*connectWriterGroup)(UA_PubSubManager *psm, UA_WriterGroup *wg,
                                        UA_Boolean validate);
} WriterGroupProfileMapping;

static WriterGroupProfileMapping writerGroupProfiles[UA_PUBSUB_PROFILES_SIZE] = {
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp"),
     UA_STRING_STATIC("udp"), false, UA_WriterGroup_connectUDPUnicast},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp"),
     UA_STRING_STATIC("mqtt"), false, UA_WriterGroup_connectMQTT},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-json"),
     UA_STRING_STATIC("mqtt"), true, UA_WriterGroup_connectMQTT},
    {UA_STRING_STATIC("http://opcfoundation.org/UA-Profile/Transport/pubsub-eth-uadp"),
     UA_STRING_STATIC("eth"), false, NULL}
};

static void
WriterGroupChannelCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                          void *application, void **connectionContext,
                          UA_ConnectionState state, const UA_KeyValueMap *params,
                          UA_ByteString msg) {
    if(!connectionContext)
        return;

    /* Get the context pointers */
    UA_WriterGroup *wg = (UA_WriterGroup*)*connectionContext;
    UA_PubSubManager *psm = (UA_PubSubManager*)application;
    UA_Server *server = psm->drv.server;

    lockServer(server);

    /* This is the last callback for the channel. Detach it before checking
     * whether a pending deletion can complete. */
    if(state == UA_CONNECTIONSTATE_CLOSING) {
        UA_Boolean closing = wg->sendChannel == connectionId;
        if(closing)
            wg->sendChannel = 0;

        /* Complete pending removal, or recover an unexpected close. A
         * synchronous close is already part of the current transition. */
        if(closing && wg->deleteFlag)
            UA_WriterGroup_remove(psm, wg);
        else if(!wg->head.stateChangeDepth &&
                wg->head.state == UA_PUBSUBSTATE_OPERATIONAL)
            UA_WriterGroup_setPubSubState(psm, wg, wg->head.state);

        /* The last socket is closed even if a child veto kept the group alive. */
        UA_PubSubManager_checkStopped(psm);

        unlockServer(server);
        return;
    }

    /* Store the connectionId (if a new connection) */
    if(wg->sendChannel && wg->sendChannel != connectionId) {
        UA_LOG_WARNING_PUBSUB(psm->logging, wg,
                              "WriterGroup is already bound to a different channel");
        unlockServer(server);
        return;
    }
    wg->sendChannel = connectionId;

    /* A synchronous open is already part of the current transition. */
    if(!wg->head.stateChangeDepth)
        UA_WriterGroup_setPubSubState(psm, wg, wg->head.state);
    
    /* Send-channels don't receive messages */
    unlockServer(server);
}

static UA_StatusCode
UA_WriterGroup_connectUDPUnicast(UA_PubSubManager *psm, UA_WriterGroup *wg,
                                 UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    /* Already connected? */
    if(wg->sendChannel != 0 && !validate)
        return UA_STATUSCODE_GOOD;

    /* Check if address is available in TransportSettings */
    if(((wg->config.transportSettings.encoding == UA_EXTENSIONOBJECT_DECODED ||
         wg->config.transportSettings.encoding == UA_EXTENSIONOBJECT_DECODED_NODELETE) &&
        wg->config.transportSettings.content.decoded.type ==
        &UA_TYPES[UA_TYPES_DATAGRAMWRITERGROUPTRANSPORTDATATYPE]))
        return UA_STATUSCODE_GOOD;

    /* Unpack the TransportSettings */
    if((wg->config.transportSettings.encoding != UA_EXTENSIONOBJECT_DECODED &&
        wg->config.transportSettings.encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       wg->config.transportSettings.content.decoded.type !=
       &UA_TYPES[UA_TYPES_DATAGRAMWRITERGROUPTRANSPORT2DATATYPE]) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Invalid TransportSettings for a UDP Connection");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_DatagramWriterGroupTransport2DataType *ts =
        (UA_DatagramWriterGroupTransport2DataType*)
        wg->config.transportSettings.content.decoded.data;

    /* Unpack the address */
    if((ts->address.encoding != UA_EXTENSIONOBJECT_DECODED &&
        ts->address.encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       ts->address.content.decoded.type != &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Invalid TransportSettings Address for a UDP Connection");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_NetworkAddressUrlDataType *addressUrl = (UA_NetworkAddressUrlDataType *)
        ts->address.content.decoded.data;

    /* Extract hostname and port */
    UA_String address;
    UA_UInt16 port = 0;
    UA_StatusCode res = UA_parseEndpointUrl(&addressUrl->url, &address, &port, NULL);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Could not parse the UDP network URL");
        return res;
    }
    if(port == 0) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "UDP network URL requires a non-zero port");
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }

    /* A fresh ConnectionManager cannot open even a validation-only
     * connection. Defer the transport validation until server startup. */
    if(psm->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_GOOD;

    /* Set up the connection parameters */
    UA_Boolean listen = false;
    UA_KeyValuePair kvp[5];
    UA_KeyValueMap kvm = {4, kvp};
    kvp[0].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&kvp[0].value, &address, &UA_TYPES[UA_TYPES_STRING]);
    kvp[1].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&kvp[1].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    kvp[2].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&kvp[2].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[3].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&kvp[3].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(!UA_String_isEmpty(&addressUrl->networkInterface)) {
        kvp[4].key = UA_QUALIFIEDNAME(0, "interface");
        UA_Variant_setScalar(&kvp[4].value, &addressUrl->networkInterface,
                             &UA_TYPES[UA_TYPES_STRING]);
        kvm.mapSize++;
    }

    /* Connect */
    UA_ConnectionManager *cm = wg->linkedConnection->cm;
    res = cm->openConnection(cm, &kvm, psm, wg, WriterGroupChannelCallback);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg, "Could not open a UDP send channel");
    }
    return res;
}

static UA_StatusCode
UA_WriterGroup_connectMQTT(UA_PubSubManager *psm, UA_WriterGroup *wg,
                           UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    UA_PubSubConnection *c = wg->linkedConnection;
    UA_NetworkAddressUrlDataType *addressUrl = (UA_NetworkAddressUrlDataType*)
        c->config.address.data;

    /* Get the TransportSettings */
    UA_ExtensionObject *ts = &wg->config.transportSettings;
    if((ts->encoding != UA_EXTENSIONOBJECT_DECODED &&
        ts->encoding != UA_EXTENSIONOBJECT_DECODED_NODELETE) ||
       ts->content.decoded.type !=
       &UA_TYPES[UA_TYPES_BROKERWRITERGROUPTRANSPORTDATATYPE]) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg, "Wrong TransportSettings type for MQTT");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_BrokerWriterGroupTransportDataType *transportSettings =
        (UA_BrokerWriterGroupTransportDataType*)ts->content.decoded.data;

    /* Extract hostname and port */
    UA_String address;
    UA_UInt16 port = 1883; /* Default */
    UA_StatusCode res = UA_parseEndpointUrl(&addressUrl->url, &address, &port, NULL);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c, "Could not parse the MQTT network URL");
        return res;
    }

    /* See the UDP path above. A fresh ConnectionManager cannot perform the
     * validation open, so defer it until server startup. */
    if(psm->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_GOOD;

    /* Set up the connection parameters.
     * TODO: Complete the MQTT parameters. */
    UA_Boolean listen = false;
    UA_KeyValuePair kvp[5];
    UA_KeyValueMap kvm = {5, kvp};
    kvp[0].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&kvp[0].value, &address, &UA_TYPES[UA_TYPES_STRING]);
    kvp[1].key = UA_QUALIFIEDNAME(0, "subscribe");
    UA_Variant_setScalar(&kvp[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    kvp[2].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&kvp[2].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    kvp[3].key = UA_QUALIFIEDNAME(0, "topic");
    UA_Variant_setScalar(&kvp[3].value, &transportSettings->queueName,
                         &UA_TYPES[UA_TYPES_STRING]);
    kvp[4].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&kvp[4].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);

    /* Connect */
    res = c->cm->openConnection(c->cm, &kvm, psm, wg, WriterGroupChannelCallback);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg, "Could not open the MQTT connection");
    }
    return res;
}

static void
UA_WriterGroup_disconnect(UA_WriterGroup *wg) {
    if(wg->sendChannel == 0)
        return;
    UA_PubSubConnection *c = wg->linkedConnection;
    if(!c || !c->cm)
        return;
    c->cm->closeConnection(c->cm, wg->sendChannel);
}

static UA_StatusCode
UA_WriterGroup_connect(UA_PubSubManager *psm, UA_WriterGroup *wg,
                       UA_Boolean validate) {
    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    /* Shared transports are managed by the connection. */
    if(wg->config.transportSettings.encoding == UA_EXTENSIONOBJECT_ENCODED_NOBODY ||
       (!validate && wg->sendChannel))
        return UA_STATUSCODE_GOOD;

    UA_EventLoop *el = psm->drv.server->config.eventLoop;
    if(!el) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg, "No EventLoop configured");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_PubSubConnection *c = wg->linkedConnection;
    if(!c)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Look up the connection manager for the connection */
    WriterGroupProfileMapping *profile = NULL;
    for(size_t i = 0; i < UA_PUBSUB_PROFILES_SIZE; i++) {
        if(!UA_String_equal(&c->config.transportProfileUri,
                            &writerGroupProfiles[i].profileURI))
            continue;
        profile = &writerGroupProfiles[i];
        break;
    }

    UA_ConnectionManager *cm = (profile) ? getCM(el, profile->protocol) : NULL;
    if(!cm || (c->cm && cm != c->cm)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, c,
                            "The requested profile \"%S\"is not supported",
                            c->config.transportProfileUri);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    c->cm = cm;
    c->json = profile->json;

    /* Connect */
    return (profile->connectWriterGroup) ?
        profile->connectWriterGroup(psm, wg, validate) : UA_STATUSCODE_GOOD;
}

/**************/
/* Server API */
/**************/

UA_StatusCode
UA_Server_addWriterGroup(UA_Server *server, const UA_NodeId connection,
                         const UA_WriterGroupConfig *writerGroupConfig,
                         UA_NodeId *writerGroupIdentifier) {
    if(!server || !writerGroupConfig)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    UA_StatusCode res = UA_WriterGroup_create(psm, connection, writerGroupConfig,
                                              writerGroupIdentifier);
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_removeWriterGroup(UA_Server *server, const UA_NodeId writerGroup) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    if(wg)
        res = UA_WriterGroup_remove(psm, wg);
    else
        res = UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_enableWriterGroup(UA_Server *server, const UA_NodeId writerGroup)  {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_StatusCode res =
        (wg) ? UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_OPERATIONAL)
             :  UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_disableWriterGroup(UA_Server *server,
                             const UA_NodeId writerGroup) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_StatusCode res =
        (wg) ? UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_DISABLED)
             :  UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

#ifdef UA_ENABLE_PUBSUB_SKS
UA_StatusCode
UA_Server_setWriterGroupActivateKey(UA_Server *server,
                                    const UA_NodeId writerGroup) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_StatusCode res = UA_STATUSCODE_BADNOTFOUND;
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    if(wg) {
        if(wg->keyStorage && wg->keyStorage->currentItem) {
            res = UA_PubSubKeyStorage_activateKeyToChannelContext(
                psm, wg->head.identifier, wg->config.securityGroupId);
        } else {
            res = UA_STATUSCODE_BADINTERNALERROR;
        }
    }
    unlockServer(server);
    return res;
}
#endif

UA_StatusCode
UA_Server_getWriterGroupConfig(UA_Server *server, const UA_NodeId writerGroup,
                               UA_WriterGroupConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_StatusCode res = (wg) ?
        UA_WriterGroupConfig_copy(&wg->config, config) : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_getWriterGroupState(UA_Server *server, const UA_NodeId wgId,
                              UA_PubSubState *state) {
    if(!server || !state)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), wgId);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(wg)
        *state = wg->head.state;
    else
        res = UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_triggerWriterGroupPublish(UA_Server *server,
                                    const UA_NodeId wgId) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    if(!wg) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    publishWriterGroup(psm, wg);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_getWriterGroupLastPublishTimestamp(UA_Server *server,
                                             const UA_NodeId wgId,
                                             UA_DateTime *timestamp) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), wgId);
    if(!wg) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    *timestamp = wg->lastPublishTimeStamp;
    unlockServer(server);
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_setWriterGroupEncryptionKeys(UA_Server *server, const UA_NodeId writerGroup,
                                       UA_UInt32 securityTokenId,
                                       const UA_ByteString signingKey,
                                       const UA_ByteString encryptingKey,
                                       const UA_ByteString keyNonce) {
    if(!server)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_StatusCode res =
        (wg) ? UA_WriterGroup_setEncryptionKeys(psm, wg, securityTokenId,
                                                 signingKey, encryptingKey, keyNonce)
              : UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_updateWriterGroupConfig(UA_Server *server, const UA_NodeId wgId,
                                  const UA_WriterGroupConfig *config) {
    if(!server || !config)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    if(!wg) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    if(UA_PubSubState_isEnabled(wg->head.state)) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "The WriterGroup must be disabled to update the config");
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Validate the new configuration */
    UA_StatusCode res = validateWriterGroupConfig(psm, &wg->head, config);
    if(res != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return res;
    }

    /* Store the old configuration */
    UA_WriterGroupConfig oldConfig = wg->config;
    memset(&wg->config, 0, sizeof(UA_WriterGroupConfig));
#ifdef UA_ENABLE_PUBSUB_SKS
    UA_PubSubKeyStorage *oldKeyStorage = wg->keyStorage;
    UA_PubSubKeyStorage *replacementKeyStorage = oldKeyStorage;
    UA_Boolean replacementAcquired = false;
#endif

    /* Deep copy the new config */
    res = UA_WriterGroupConfig_copy(config, &wg->config);
    if(res != UA_STATUSCODE_GOOD)
        goto errout;

    /* Validate the connection settings */
    res = UA_WriterGroup_connect(psm, wg, true);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                            "Could not validate the connection parameters");
        goto errout;
    }

#ifdef UA_ENABLE_PUBSUB_SKS
    if(!UA_String_equal(&wg->config.securityGroupId, &oldConfig.securityGroupId) ||
       wg->config.securityMode != oldConfig.securityMode ||
       wg->config.securityPolicy != oldConfig.securityPolicy) {
        res = UA_PubSubKeyStorage_acquireForGroup(
            psm, &wg->config.securityGroupId, wg->config.securityPolicy,
            wg->config.securityMode, &replacementKeyStorage);
        if(res != UA_STATUSCODE_GOOD) {
            UA_LOG_ERROR_PUBSUB(psm->logging, wg,
                                "Attaching the SKS KeyStorage failed");
            goto errout;
        }
        replacementAcquired = (replacementKeyStorage != NULL);
        wg->keyStorage = replacementKeyStorage;
        if(oldKeyStorage)
            UA_PubSubKeyStorage_detachKeyStorage(psm, oldKeyStorage);
    }
#endif

    /* Clean up and return */
    UA_WriterGroupConfig_clear(&oldConfig);
    unlockServer(server);
    return UA_STATUSCODE_GOOD;

 errout:
#ifdef UA_ENABLE_PUBSUB_SKS
    if(replacementAcquired)
        UA_PubSubKeyStorage_detachKeyStorage(psm, replacementKeyStorage);
    wg->keyStorage = oldKeyStorage;
#endif
    UA_WriterGroupConfig_clear(&wg->config);
    wg->config = oldConfig; /* Restore the old config */
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_computeWriterGroupOffsetTable(UA_Server *server,
                                        const UA_NodeId writerGroupId,
                                        UA_PubSubOffsetTable *ot) {
    if(!server || !ot)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    lockServer(server);

    /* Get the Writer Group */
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = (psm) ? UA_WriterGroup_find(psm, writerGroupId) : NULL;
    if(!wg) {
        unlockServer(server);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    /* Initialize variables so we can goto cleanup below */
    UA_DataSetField *field = NULL;
    UA_NetworkMessage networkMessage;
    memset(&networkMessage, 0, sizeof(networkMessage));
    memset(ot, 0, sizeof(UA_PubSubOffsetTable));

    /* An offset table describes one NetworkMessage. Reject oversized groups
     * before allocating or generating DataSetMessages. */
    if(wg->writersCount > UA_NETWORKMESSAGE_MAXMESSAGECOUNT) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    PubSubEncodeCtx ctx;
    memset(&ctx, 0, sizeof(PubSubEncodeCtx));
    ctx.ot = ot;
    UA_DataSetMessage_EncodingMetaData emd[UA_NETWORKMESSAGE_MAXMESSAGECOUNT] = {0};
    ctx.eo.metaData = emd;
    ctx.eo.metaDataSize = wg->writersCount;

    /* Validate the DataSetWriters and generate their DataSetMessage */
    size_t msgSize;
    size_t dsmCount = 0;
    UA_UInt16 messageNumber = 0;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_DataSetWriter *dsw;
    UA_DataSetWriter *writers[UA_NETWORKMESSAGE_MAXMESSAGECOUNT];
    UA_DataSetMessage dsmStore[UA_NETWORKMESSAGE_MAXMESSAGECOUNT] = {0};
    size_t writersCount = 0;
    LIST_FOREACH(dsw, &wg->writers, listEntry)
        writers[writersCount++] = dsw;
    sortWriters(wg, writers, writersCount);
    while(dsmCount < writersCount) {
        dsw = writers[dsmCount];

        /* All writers must be able to share the NetworkMessage */
        UA_UInt16 number = writerNumber(wg, dsw);
        if(messageNumber == 0)
            messageNumber = number;
        if(number != 0 && number != messageNumber) {
            res = UA_STATUSCODE_BADCONFIGURATIONERROR;
            goto cleanup;
        }
        res = UA_DataSetWriter_generateDataSetMessage(psm, dsw, &dsmStore[dsmCount]);
        dsmCount++;
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Generate the NetworkMessage */
    res = generateNetworkMessage(psm, wg->linkedConnection, wg, dsmStore, writers,
                                 (UA_Byte)dsmCount,
                                 messageNumber != 0 ? messageNumber : 1, &networkMessage);
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;
    setWriterMetaData(wg, &networkMessage, emd, writers, dsmCount);

    /* Compute the message length and generate the old format offset-table (done
     * inside calcSizeBinary) */
    res = UA_NetworkMessage_calcSizeBinaryInternal(&ctx, &networkMessage, &msgSize);
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* A message that does not fit has no fields to describe */
    if(ctx.oversized) {
        res = UA_STATUSCODE_BADCONFIGURATIONERROR;
        goto cleanup;
    }

    /* Create the encoded network message */
    res = UA_NetworkMessage_encodeBinary(&networkMessage, &ot->networkMessage, &ctx.eo);
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;

    /* Pick up the component NodeIds */
    dsw = NULL;
    size_t writerIndex = 0;
    for(size_t i = 0; i < ot->offsetsSize; i++) {
        UA_PubSubOffset *o = &ot->offsets[i];
        switch(o->offsetType) {
        case UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_SEQUENCENUMBER:
        case UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_TIMESTAMP:
        case UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_PICOSECONDS:
        case UA_PUBSUBOFFSETTYPE_NETWORKMESSAGE_GROUPVERSION:
            res |= UA_NodeId_copy(&wg->head.identifier, &o->component);
            break;
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE:
            UA_assert(writerIndex < dsmCount); /* One entry per DataSetMessage */
            dsw = writers[writerIndex++];
            field = NULL;
            /* fall through */
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_SEQUENCENUMBER:
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_STATUS:
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_TIMESTAMP:
        case UA_PUBSUBOFFSETTYPE_DATASETMESSAGE_PICOSECONDS:
            UA_assert(dsw);
            res |= UA_NodeId_copy(&dsw->head.identifier, &o->component);
            break;
        case UA_PUBSUBOFFSETTYPE_DATASETFIELD_DATAVALUE:
            /* Guard against heartbeat writers with no connectedDataSet.
             * Spec 7.2.4.5.5: heartbeat messages contain only header info,
             * so DATASETFIELD offsets are not applicable. */
            if(!dsw || !dsw->connectedDataSet) {
                res |= UA_STATUSCODE_BADINTERNALERROR;
                break;
            }
            field = (field == NULL) ?
                TAILQ_FIRST(&dsw->connectedDataSet->fields) : TAILQ_NEXT(field, listEntry);
            if(field)
                res |= UA_NodeId_copy(&field->identifier, &o->component);
            break;
        case UA_PUBSUBOFFSETTYPE_DATASETFIELD_VARIANT:
            UA_assert(dsw && dsw->connectedDataSet);
            field = (field == NULL) ?
                TAILQ_FIRST(&dsw->connectedDataSet->fields) : TAILQ_NEXT(field, listEntry);
            res |= UA_NodeId_copy(&field->identifier, &o->component);
            break;
        case UA_PUBSUBOFFSETTYPE_DATASETFIELD_RAW:
            UA_assert(dsw && dsw->connectedDataSet);
            field = (field == NULL) ?
                TAILQ_FIRST(&dsw->connectedDataSet->fields) : TAILQ_NEXT(field, listEntry);
            res |= UA_NodeId_copy(&field->identifier, &o->component);
            break;
        default:
            break;
        }
    }

    /* Clean up */
 cleanup:
    if(res != UA_STATUSCODE_GOOD)
        UA_PubSubOffsetTable_clear(ot);

    for(size_t i = 0; i < dsmCount; i++) {
        UA_DataSetMessage_clear(&dsmStore[i]);
    }

    unlockServer(server);

    return res;
}

void
UA_PubSubOffsetTable_clear(UA_PubSubOffsetTable *ot) {
    for(size_t i = 0; i < ot->offsetsSize; i++) {
        UA_NodeId_clear(&ot->offsets[i].component);
    }
    UA_ByteString_clear(&ot->networkMessage);
    UA_free(ot->offsets);
    memset(ot, 0, sizeof(UA_PubSubOffsetTable));
}

#endif /* UA_ENABLE_PUBSUB */
