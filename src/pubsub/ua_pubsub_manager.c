/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017-2025 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright (c) 2018 Fraunhofer IOSB (Author: Julius Pfrommer)
 * Copyright (c) 2021 Fraunhofer IOSB (Author: Jan Hermes)
 * Copyright (c) 2022 Siemens AG (Author: Thomas Fischer)
 * Copyright (c) 2022 Fraunhofer IOSB (Author: Noel Graf)
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 * Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "ua_pubsub_internal.h"

#ifdef UA_ENABLE_PUBSUB /* conditional compilation */

#ifdef UA_ENABLE_PUBSUB_SKS
#include "ua_pubsub_keystorage.h"
#endif

#define UA_DATETIMESTAMP_2000 125911584000000000
#define UA_RESERVEID_FIRST_ID 0x8000

static const char *pubSubStateNames[6] = {
    "Disabled", "Paused", "Operational", "Error", "PreOperational", "Invalid"
};

static void
UA_PubSubManager_stop(UA_Driver *drv);

static UA_StatusCode
UA_PubSubManager_start(UA_Driver *drv);

const char *
UA_PubSubState_name(UA_PubSubState state) {
    if(state < UA_PUBSUBSTATE_DISABLED || state > UA_PUBSUBSTATE_PREOPERATIONAL)
        return pubSubStateNames[5];
    return pubSubStateNames[state];
}

void
UA_PubSubComponentHead_clear(UA_PubSubComponentHead *psch) {
    UA_NodeId_clear(&psch->identifier);
    UA_String_clear(&psch->logIdString);
    memset(psch, 0, sizeof(UA_PubSubComponentHead));
}

static UA_Session *
activeSession(UA_Server *server, const UA_NodeId *id) {
    if(UA_NodeId_isNull(id))
        return NULL;
    UA_Session *session = getSessionById(server, id);
    return (session && session->state == UA_SESSIONSTATE_ACTIVATED) ? session : NULL;
}

static UA_Session *
writerGroupSession(UA_Server *server, const UA_WriterGroup *wg) {
    UA_Session *session = activeSession(server, &wg->config.sessionId);
    if(session || !wg->linkedConnection)
        return session;
    return activeSession(server, &wg->linkedConnection->config.sessionId);
}

static UA_Session *
readerGroupSession(UA_Server *server, const UA_ReaderGroup *rg) {
    UA_Session *session = activeSession(server, &rg->config.sessionId);
    if(session || !rg->linkedConnection)
        return session;
    return activeSession(server, &rg->linkedConnection->config.sessionId);
}

/* Resolve the live assignments before pushing anything. A linked DataSet
 * takes precedence over the group. A missing or inactive session inherits. */
UA_StatusCode
UA_PubSubComponent_pushSession(UA_Server *server, const UA_PubSubComponentHead *head) {
    UA_Session *session;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_DATASETWRITER: {
        const UA_DataSetWriter *writer = (const UA_DataSetWriter*)head;
        session = activeSession(server, &writer->config.sessionId);
        if(!session && writer->connectedDataSet)
            session = activeSession(server, &writer->connectedDataSet->config.sessionId);
        if(!session)
            session = writerGroupSession(server, writer->linkedWriterGroup);
        break;
    }
    case UA_PUBSUBCOMPONENT_DATASETREADER: {
        const UA_DataSetReader *reader = (const UA_DataSetReader*)head;
        session = activeSession(server, &reader->config.sessionId);
        if(!session && reader->connectedDataSet)
            session = activeSession(server, &reader->connectedDataSet->config.sessionId);
        if(!session)
            session = readerGroupSession(server, reader->linkedReaderGroup);
        break;
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        session = writerGroupSession(server, (const UA_WriterGroup*)head);
        break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        session = readerGroupSession(server, (const UA_ReaderGroup*)head);
        break;
    case UA_PUBSUBCOMPONENT_CONNECTION:
        session = activeSession(server, &((const UA_PubSubConnection*)head)->config.sessionId);
        break;
    default:
        return UA_STATUSCODE_BADNOTSUPPORTED;
    }
    return pushSession(server, session ? session : currentSession(server));
}

UA_StatusCode
UA_PubSubComponent_beforeStateChange(UA_Server *server, UA_PubSubComponentHead *head,
                                     UA_PubSubState *target) {
    /* Select the session once for the whole transition. A callback can
     * change the assignment, which takes effect on the next lookup. */
    UA_StatusCode res = UA_PubSubComponent_pushSession(server, head);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(server->config.pubSubConfig.beforeStateChangeCallback)
        UA_SESSION_CALLBACK(server, server->config.pubSubConfig.
            beforeStateChangeCallback(server, head->identifier, target));

    /* Requests from the before callback complete before we take the state
     * snapshot. During the machine itself, synchronous transport callbacks
     * only record channel changes and nested transitions defer notification. */
    head->stateChangeDepth++;
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
UA_PubSubComponent_endStateChange(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                                  UA_PubSubState oldState, UA_StatusCode reason) {
    UA_Server *server = psm->drv.server;
    /* Notify after leaving the machine. A request from the notification
     * callback starts a new transition. */
    UA_assert(head->stateChangeDepth > 0);
    head->stateChangeDepth--;
    UA_Boolean changed = !head->stateChangeDepth && head->state != oldState;
    if(changed) {
        UA_LOG_INFO(psm->logging, UA_LOGCATEGORY_PUBSUB, "%S%s -> %s",
                    head->logIdString, UA_PubSubState_name(oldState),
                    UA_PubSubState_name(head->state));
        if(server->config.pubSubConfig.stateChangeCallback)
            UA_SESSION_CALLBACK(server, server->config.pubSubConfig.
                stateChangeCallback(server, head->identifier, head->state, reason));
    }

    /* Restore the caller before visiting children. Each child resolves
     * its own assignment and can fall back to the original caller. */
    popSession(server);
    return changed;
}

UA_StatusCode
UA_PubSubComponent_notifyLifecycle(UA_Server *server, const UA_PubSubComponentHead *head,
                                   UA_Boolean removing) {
    if(!server->config.pubSubConfig.componentLifecycleCallback)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res;
    UA_SESSION_CALLBACK(server, res = server->config.pubSubConfig.
        componentLifecycleCallback(server, head->identifier, head->componentType, removing));
    return res;
}

UA_StatusCode
UA_PubSubComponent_finishCreate(UA_PubSubManager *psm, UA_PubSubComponentHead *head) {
    UA_StatusCode res = UA_PubSubComponent_notifyLifecycle(psm->drv.server, head, false);
    if(res != UA_STATUSCODE_GOOD)
        UA_PubSubComponent_freeWithoutLifecycleCallback(psm, head);
    return res;
}

/* See declaration in ua_pubsub_internal.h for full documentation. */
void
UA_PubSubComponent_freeWithoutLifecycleCallback(UA_PubSubManager *psm,
                                                UA_PubSubComponentHead *head) {
    /* Suppress application lifecycle vetoes while rolling back partial
     * creation, then restore the callback after releasing the component. */
    UA_Server *server = psm->drv.server;
    UA_StatusCode (*savedCb)(UA_Server*, const UA_NodeId,
                             const UA_PubSubComponentType, UA_Boolean) =
        server->config.pubSubConfig.componentLifecycleCallback;
    server->config.pubSubConfig.componentLifecycleCallback = NULL;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        UA_PubSubConnection_delete(psm, (UA_PubSubConnection*)head);
        break;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        UA_WriterGroup_remove(psm, (UA_WriterGroup*)head);
        break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        UA_ReaderGroup_remove(psm, (UA_ReaderGroup*)head);
        break;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        UA_DataSetWriter_remove(psm, (UA_DataSetWriter*)head);
        break;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        UA_DataSetReader_remove(psm, (UA_DataSetReader*)head);
        break;
    default:
        break;
    }
    server->config.pubSubConfig.componentLifecycleCallback = savedCb;
}

UA_StatusCode
UA_PublisherId_copy(const UA_PublisherId *src,
                    UA_PublisherId *dst) {
    memcpy(dst, src, sizeof(UA_PublisherId));
    if(src->idType == UA_PUBLISHERIDTYPE_STRING)
        return UA_String_copy(&src->id.string, &dst->id.string);
    return UA_STATUSCODE_GOOD;
}

void
UA_PublisherId_clear(UA_PublisherId *p) {
    if(p->idType == UA_PUBLISHERIDTYPE_STRING)
        UA_String_clear(&p->id.string);
    memset(p, 0, sizeof(UA_PublisherId));
}

UA_StatusCode
UA_PublisherId_fromVariant(UA_PublisherId *p, const UA_Variant *src) {
    if(!UA_Variant_isScalar(src))
        return UA_STATUSCODE_BADINTERNALERROR;

    memset(p, 0, sizeof(UA_PublisherId));

    const void *data = (const void*)src->data;
    if(src->type == &UA_TYPES[UA_TYPES_BYTE]) {
        p->idType = UA_PUBLISHERIDTYPE_BYTE;
        p->id.byte = *(const UA_Byte*)data;
    } else if(src->type == &UA_TYPES[UA_TYPES_UINT16]) {
        p->idType  = UA_PUBLISHERIDTYPE_UINT16;
        p->id.uint16 = *(const UA_UInt16*)data;
    } else if(src->type == &UA_TYPES[UA_TYPES_UINT32]) {
        p->idType  = UA_PUBLISHERIDTYPE_UINT32;
        p->id.uint32 = *(const UA_UInt32*)data;
    } else if(src->type == &UA_TYPES[UA_TYPES_UINT64]) {
        p->idType  = UA_PUBLISHERIDTYPE_UINT64;
        p->id.uint64 = *(const UA_UInt64*)data;
    } else if(src->type == &UA_TYPES[UA_TYPES_STRING]) {
        p->idType  = UA_PUBLISHERIDTYPE_STRING;
        return UA_String_copy((const UA_String *)data, &p->id.string);
    } else {
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
UA_PublisherId_equal(const UA_PublisherId *a, const UA_PublisherId *b) {
    if(a->idType != b->idType)
        return false;
    switch(a->idType) {
    case UA_PUBLISHERIDTYPE_BYTE:   return a->id.byte == b->id.byte;
    case UA_PUBLISHERIDTYPE_UINT16: return a->id.uint16 == b->id.uint16;
    case UA_PUBLISHERIDTYPE_UINT32: return a->id.uint32 == b->id.uint32;
    case UA_PUBLISHERIDTYPE_UINT64: return a->id.uint64 == b->id.uint64;
    case UA_PUBLISHERIDTYPE_STRING: return UA_String_equal(&a->id.string, &b->id.string);
    default: return false;
    }
}

void
UA_PublisherId_toVariant(const UA_PublisherId *p, UA_Variant *dst) {
    UA_PublisherId *p2 = (UA_PublisherId*)(uintptr_t)p;
    switch(p->idType) {
    case UA_PUBLISHERIDTYPE_BYTE:
        UA_Variant_setScalar(dst, &p2->id.byte, &UA_TYPES[UA_TYPES_BYTE]); break;
    case UA_PUBLISHERIDTYPE_UINT16:
        UA_Variant_setScalar(dst, &p2->id.uint16, &UA_TYPES[UA_TYPES_UINT16]); break;
    case UA_PUBLISHERIDTYPE_UINT32:
        UA_Variant_setScalar(dst, &p2->id.uint32, &UA_TYPES[UA_TYPES_UINT32]); break;
    case UA_PUBLISHERIDTYPE_UINT64:
        UA_Variant_setScalar(dst, &p2->id.uint64, &UA_TYPES[UA_TYPES_UINT64]); break;
    case UA_PUBLISHERIDTYPE_STRING:
        UA_Variant_setScalar(dst, &p2->id.string, &UA_TYPES[UA_TYPES_STRING]); break;
    default: break; /* This is not possible if the PublisherId is well-defined */
    }
}

UA_ConnectionManager *
getCM(UA_EventLoop *el, UA_String protocol) {
    for(UA_EventSource *es = el->eventSources; es != NULL; es = es->next) {
        if(es->eventSourceType != UA_EVENTSOURCETYPE_CONNECTIONMANAGER)
            continue;
        UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
        if(UA_String_equal(&protocol, &cm->protocol))
            return cm;
    }
    return NULL;
}

static enum ZIP_CMP
cmpReserveId(const void *a, const void *b) {
    const UA_ReserveId *aa = (const UA_ReserveId*)a;
    const UA_ReserveId *bb = (const UA_ReserveId*)b;
    if(aa->id != bb->id)
        return (aa->id < bb->id) ? ZIP_CMP_LESS : ZIP_CMP_MORE;
    if(aa->reserveIdType != bb->reserveIdType)
        return (aa->reserveIdType < bb->reserveIdType) ? ZIP_CMP_LESS : ZIP_CMP_MORE;
    return (enum ZIP_CMP)UA_order(&aa->transportProfileUri,
                                  &bb->transportProfileUri, &UA_TYPES[UA_TYPES_STRING]);
}

ZIP_FUNCTIONS(UA_ReserveIdTree, UA_ReserveId, treeEntry, UA_ReserveId, id, cmpReserveId)

static UA_ReserveId *
UA_ReserveId_new(UA_UInt16 id, UA_String transportProfileUri,
                 UA_ReserveIdType reserveIdType, UA_NodeId sessionId) {
    UA_ReserveId *reserveId = (UA_ReserveId *)UA_calloc(1, sizeof(UA_ReserveId));
    if(!reserveId)
        return NULL;
    reserveId->id = id;
    reserveId->reserveIdType = reserveIdType;
    UA_String_copy(&transportProfileUri, &reserveId->transportProfileUri);
    reserveId->sessionId = sessionId;
    return reserveId;
}

static UA_Boolean
UA_ReserveId_isFree(UA_PubSubManager *psm, UA_UInt16 id, UA_String transportProfileUri,
                    UA_ReserveIdType reserveIdType) {
    /* Is the id already in use? */
    UA_ReserveId compare;
    compare.id = id;
    compare.reserveIdType = reserveIdType;
    compare.transportProfileUri = transportProfileUri;
    if(ZIP_FIND(UA_ReserveIdTree, &psm->reserveIds, &compare))
        return false;

    UA_PubSubConnection *tmpConnection;
    TAILQ_FOREACH(tmpConnection, &psm->connections, listEntry) {
        UA_WriterGroup *writerGroup;
        LIST_FOREACH(writerGroup, &tmpConnection->writerGroups, listEntry) {
            if(reserveIdType == UA_WRITER_GROUP) {
                if(UA_String_equal(&tmpConnection->config.transportProfileUri,
                                   &transportProfileUri) &&
                   writerGroup->config.writerGroupId == id)
                    return false;
            /* reserveIdType == UA_DATA_SET_WRITER */
            } else {
                UA_DataSetWriter *currentWriter;
                LIST_FOREACH(currentWriter, &writerGroup->writers, listEntry) {
                    if(UA_String_equal(&tmpConnection->config.transportProfileUri,
                                       &transportProfileUri) &&
                       currentWriter->config.dataSetWriterId == id)
                        return false;
                }
            }
        }
    }
    return true;
}

static UA_UInt16
UA_ReserveId_createId(UA_PubSubManager *psm,  UA_NodeId sessionId,
                      UA_String transportProfileUri, UA_ReserveIdType reserveIdType) {
    /* Total number of possible Ids */
    UA_UInt16 numberOfIds = 0x8000;
    /* Contains next possible free Id */
    static UA_UInt16 next_id_writerGroup = UA_RESERVEID_FIRST_ID;
    static UA_UInt16 next_id_writer = UA_RESERVEID_FIRST_ID;
    UA_UInt16 next_id;
    UA_Boolean is_free = false;

    if(reserveIdType == UA_WRITER_GROUP)
        next_id = next_id_writerGroup;
    else
        next_id = next_id_writer;

    for(;numberOfIds > 0;numberOfIds--) {
        if(next_id < UA_RESERVEID_FIRST_ID)
            next_id = UA_RESERVEID_FIRST_ID;
        is_free = UA_ReserveId_isFree(psm, next_id, transportProfileUri, reserveIdType);
        if(is_free)
            break;
        next_id++;
    }
    if(!is_free) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PubSub ReserveId creation failed. No free ID could be found.");
        return 0;
    }

    if(reserveIdType == UA_WRITER_GROUP)
        next_id_writerGroup = (UA_UInt16)(next_id + 1);
    else
        next_id_writer = (UA_UInt16)(next_id + 1);

    UA_ReserveId *reserveId =
        UA_ReserveId_new(next_id, transportProfileUri, reserveIdType, sessionId);
    if(!reserveId)
        return 0;

    ZIP_INSERT(UA_ReserveIdTree, &psm->reserveIds, reserveId);
    psm->reserveIdsSize++;
    return next_id;
}

static void *
removeReserveId(void *context, UA_ReserveId *elem) {
    UA_String_clear(&elem->transportProfileUri);
    UA_free(elem);
    return NULL;
}

struct RemoveInactiveReserveIdContext {
    UA_PubSubManager *psm;
    UA_ReserveIdTree newTree;
};

/* Remove ReserveIds that are not attached to any session */
static void *
removeInactiveReserveId(void *context, UA_ReserveId *elem) {
    struct RemoveInactiveReserveIdContext *ctx =
        (struct RemoveInactiveReserveIdContext*)context;

    if(findSessionById(ctx->psm->drv.server, &elem->sessionId)) {
        ZIP_INSERT(UA_ReserveIdTree, &ctx->newTree, elem);
    } else {
        ctx->psm->reserveIdsSize--;
        UA_String_clear(&elem->transportProfileUri);
        UA_free(elem);
    }
    return NULL;
}

void
UA_PubSubManager_freeIds(UA_PubSubManager *psm) {
    struct RemoveInactiveReserveIdContext removeCtx;
    removeCtx.psm = psm;
    removeCtx.newTree.root = NULL;
    ZIP_ITER(UA_ReserveIdTree, &psm->reserveIds,
             removeInactiveReserveId, &removeCtx);
    psm->reserveIds = removeCtx.newTree;
}

UA_StatusCode
UA_PubSubManager_reserveIds(UA_PubSubManager *psm, UA_NodeId sessionId, UA_UInt16 numRegWriterGroupIds,
                            UA_UInt16 numRegDataSetWriterIds, UA_String transportProfileUri,
                            UA_UInt16 **writerGroupIds, UA_UInt16 **dataSetWriterIds) {
    UA_PubSubManager_freeIds(psm);

    /* Check the validation of the transportProfileUri */
    UA_String profile_1 = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-uadp");
    UA_String profile_2 = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-mqtt-json");
    UA_String profile_3 = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    if(!UA_String_equal(&transportProfileUri, &profile_1) &&
       !UA_String_equal(&transportProfileUri, &profile_2) &&
       !UA_String_equal(&transportProfileUri, &profile_3)) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "PubSub ReserveId creation failed. No valid transport profile uri.");
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    }
    *writerGroupIds = (UA_UInt16*)UA_Array_new(numRegWriterGroupIds, &UA_TYPES[UA_TYPES_UINT16]);
    *dataSetWriterIds = (UA_UInt16*)UA_Array_new(numRegDataSetWriterIds, &UA_TYPES[UA_TYPES_UINT16]);

    for(int i = 0; i < numRegWriterGroupIds; i++) {
        (*writerGroupIds)[i] =
            UA_ReserveId_createId(psm, sessionId, transportProfileUri, UA_WRITER_GROUP);
    }
    for(int i = 0; i < numRegDataSetWriterIds; i++) {
        (*dataSetWriterIds)[i] =
            UA_ReserveId_createId(psm, sessionId, transportProfileUri, UA_DATA_SET_WRITER);
    }
    return UA_STATUSCODE_GOOD;
}

/* Calculate the time difference between current time and UTC (00:00) on January
 * 1, 2000. */
UA_UInt32
UA_PubSubConfigurationVersionTimeDifference(UA_DateTime now) {
    UA_UInt32 timeDiffSince2000 = (UA_UInt32)(now - UA_DATETIMESTAMP_2000);
    return timeDiffSince2000;
}

UA_StatusCode
UA_PubSubSecurityPolicy_validate(const UA_PubSubSecurityPolicy *policy,
                                 UA_MessageSecurityMode securityMode) {
    if(securityMode != UA_MESSAGESECURITYMODE_SIGN &&
       securityMode != UA_MESSAGESECURITYMODE_SIGNANDENCRYPT)
        return UA_STATUSCODE_GOOD;

    if(!policy || !policy->newGroupContext || !policy->deleteGroupContext ||
       !policy->verify || !policy->sign || !policy->getSignatureSize ||
       !policy->getSignatureKeyLength || !policy->getEncryptionKeyLength ||
       !policy->setSecurityKeys ||
       !policy->generateNonce || !policy->clear ||
       policy->keyMaterialLength == 0)
        return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;

    if(securityMode == UA_MESSAGESECURITYMODE_SIGNANDENCRYPT) {
        size_t nonceLength = policy->messageNonceLength;
        if(!policy->encrypt || !policy->decrypt || !policy->setMessageNonce ||
           nonceLength < sizeof(UA_UInt32) ||
           nonceLength > UA_NETWORKMESSAGE_MAX_NONCE_LENGTH)
            return UA_STATUSCODE_BADSECURITYPOLICYREJECTED;
    }

    return UA_STATUSCODE_GOOD;
}

/* Generate a new unique NodeId. This NodeId will be used for the information
 * model representation of PubSub entities. */
#ifndef UA_ENABLE_PUBSUB_INFORMATIONMODEL
void
UA_PubSubManager_generateUniqueNodeId(UA_PubSubManager *psm, UA_NodeId *nodeId) {
    *nodeId = UA_NODEID_NUMERIC(1, ++psm->uniqueIdCount);
}
#endif

UA_Guid
UA_PubSubManager_generateUniqueGuid(UA_PubSubManager *psm) {
    while(true) {
        UA_NodeId testId = UA_NODEID_GUID(1, UA_Guid_random());
        const UA_Node *testNode = UA_NODESTORE_GET(psm->drv.server, &testId);
        if(!testNode)
            return testId.identifier.guid;
        UA_NODESTORE_RELEASE(psm->drv.server, testNode);
    }
}

static UA_UInt64
generateRandomUInt64(void) {
    UA_UInt64 id = 0;
    UA_Guid ident = UA_Guid_random();

    id = id + ident.data1;
    id = (id << 32) + ident.data2;
    id = (id << 16) + ident.data3;
    return id;
}

UA_StatusCode
UA_Server_enableAllPubSubComponents(UA_Server *server) {
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(!psm) {
        unlockServer(server);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Start the PubSubManager only if the server is running. Before startup the
     * EventLoop and its ConnectionManagers are not started, so the components
     * go to PAUSED here and to OPERATIONAL when the server startup starts the
     * PubSubManager. Starting it here would make the connections open their
     * transport on a ConnectionManager that is not started. */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(server->state == UA_LIFECYCLESTATE_STARTED) {
        res = UA_PubSubManager_start(&psm->drv);
        if(res != UA_STATUSCODE_GOOD) {
            unlockServer(server);
            return res;
        }
    }

    /* Enable children before their parent groups and connections. Their state
     * machines wait for the parent to become operational. */
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry) {
                res |= UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_OPERATIONAL);
            }
            res |= UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_OPERATIONAL);
        }

        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry) {
            UA_DataSetReader *dsr;
            LIST_FOREACH(dsr, &rg->readers, listEntry) {
                res |= UA_DataSetReader_setPubSubState(psm, dsr, UA_PUBSUBSTATE_OPERATIONAL,
                                                       UA_STATUSCODE_GOOD);
            }
            res |= UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_OPERATIONAL);
        }

        res |= UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_OPERATIONAL);
    }

    unlockServer(server);
    return res;
}

static void
disableAllPubSubComponents(UA_PubSubManager *psm) {
    /* Disable readers and writers before shutting down their groups and
     * connections so target updates and publish timers stop first. */
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry) {
            UA_DataSetReader *dsr;
            LIST_FOREACH(dsr, &rg->readers, listEntry) {
                UA_DataSetReader_setPubSubState(psm, dsr, UA_PUBSUBSTATE_DISABLED,
                                                UA_STATUSCODE_BADSHUTDOWN);
            }
            UA_ReaderGroup_setPubSubState(psm, rg, UA_PUBSUBSTATE_DISABLED);
        }

        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry) {
                UA_DataSetWriter_setPubSubState(psm, dsw, UA_PUBSUBSTATE_DISABLED);
            }
            UA_WriterGroup_setPubSubState(psm, wg, UA_PUBSUBSTATE_DISABLED);
        }

        UA_PubSubConnection_setPubSubState(psm, c, UA_PUBSUBSTATE_DISABLED);
    }
}

void
UA_Server_disableAllPubSubComponents(UA_Server *server) {
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(psm)
        UA_PubSubManager_stop(&psm->drv); /* Calls disableAll internally */
    unlockServer(server);
}

UA_PubSubComponentHead *
UA_PubSubComponent_find(UA_PubSubManager *psm, const UA_NodeId *id) {
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        if(UA_NodeId_equal(id, &c->head.identifier))
            return &c->head;

        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            if(UA_NodeId_equal(id, &wg->head.identifier))
                return &wg->head;
            UA_DataSetWriter *dsw;
            LIST_FOREACH(dsw, &wg->writers, listEntry) {
                if(UA_NodeId_equal(id, &dsw->head.identifier))
                    return &dsw->head;
            }
        }

        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry) {
            if(UA_NodeId_equal(id, &rg->head.identifier))
                return &rg->head;
            UA_DataSetReader *dsr;
            LIST_FOREACH(dsr, &rg->readers, listEntry) {
                if(UA_NodeId_equal(id, &dsr->head.identifier))
                    return &dsr->head;
            }
        }
    }
    return NULL;
}

UA_StatusCode
UA_Server_getPubSubComponentType(UA_Server *server, UA_NodeId componentId,
                                 UA_PubSubComponentType *outType) {
    if(!outType)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = UA_STATUSCODE_BADINTERNALERROR;
    if(psm) {
        UA_PubSubComponentHead *head = UA_PubSubComponent_find(psm, &componentId);
        if(head)
            *outType = head->componentType;
        res = head ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTFOUND;
    }
    unlockServer(server);
    return res;
}

static UA_StatusCode
getPubSubComponentParent(UA_PubSubManager *psm, UA_NodeId componentId,
                         UA_NodeId *outParent) {
    UA_PubSubComponentHead *head = UA_PubSubComponent_find(psm, &componentId);
    if(!head)
        return UA_STATUSCODE_BADNOTFOUND;

    const UA_PubSubComponentHead *parent;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        parent = &((UA_WriterGroup*)head)->linkedConnection->head;
        break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        parent = &((UA_ReaderGroup*)head)->linkedConnection->head;
        break;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        parent = &((UA_DataSetWriter*)head)->linkedWriterGroup->head;
        break;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        parent = &((UA_DataSetReader*)head)->linkedReaderGroup->head;
        break;
    default:
        return UA_STATUSCODE_BADNOTSUPPORTED; /* Connections have no parent */
    }
    return UA_NodeId_copy(&parent->identifier, outParent);
}

UA_StatusCode
UA_Server_getPubSubComponentParent(UA_Server *server, UA_NodeId componentId,
                                   UA_NodeId *outParent) {
    if(!outParent)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = (psm) ?
        getPubSubComponentParent(psm, componentId, outParent) : UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

static UA_StatusCode
getPubSubComponentChildren(UA_PubSubManager *psm, UA_NodeId componentId,
                           size_t *outChildrenSize, UA_NodeId **outChildren) {
    UA_PubSubComponentHead *head = UA_PubSubComponent_find(psm, &componentId);
    if(!head)
        return UA_STATUSCODE_BADNOTFOUND;

    size_t count;
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION: {
        UA_PubSubConnection *c = (UA_PubSubConnection*)head;
        count = c->writerGroupsSize + c->readerGroupsSize;
        break;
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        count = ((UA_WriterGroup*)head)->writersCount;
        break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        count = ((UA_ReaderGroup*)head)->readersCount;
        break;
    default:
        return UA_STATUSCODE_BADNOTSUPPORTED;
    }

    if(count == 0) {
        *outChildrenSize = 0;
        *outChildren = NULL;
        return UA_STATUSCODE_GOOD;
    }
    UA_NodeId *ids = (UA_NodeId*)UA_Array_new(count, &UA_TYPES[UA_TYPES_NODEID]);
    if(!ids)
        return UA_STATUSCODE_BADOUTOFMEMORY;

    size_t pos = 0;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    if(head->componentType == UA_PUBSUBCOMPONENT_CONNECTION) {
        UA_PubSubConnection *c = (UA_PubSubConnection*)head;
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry)
            res |= UA_NodeId_copy(&wg->head.identifier, &ids[pos++]);
        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry)
            res |= UA_NodeId_copy(&rg->head.identifier, &ids[pos++]);
    } else if(head->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP) {
        UA_DataSetWriter *dsw;
        LIST_FOREACH(dsw, &((UA_WriterGroup*)head)->writers, listEntry)
            res |= UA_NodeId_copy(&dsw->head.identifier, &ids[pos++]);
    } else {
        UA_DataSetReader *dsr;
        LIST_FOREACH(dsr, &((UA_ReaderGroup*)head)->readers, listEntry)
            res |= UA_NodeId_copy(&dsr->head.identifier, &ids[pos++]);
    }
    UA_assert(pos == count);
    if(res != UA_STATUSCODE_GOOD) {
        UA_Array_delete(ids, count, &UA_TYPES[UA_TYPES_NODEID]);
        return res;
    }
    *outChildrenSize = count;
    *outChildren = ids;
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
UA_Server_getPubSubComponentChildren(UA_Server *server, UA_NodeId componentId,
                                     size_t *outChildrenSize, UA_NodeId **outChildren) {
    if(!outChildrenSize || !outChildren)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = (psm) ?
        getPubSubComponentChildren(psm, componentId,
                                   outChildrenSize, outChildren) : UA_STATUSCODE_BADINTERNALERROR;
    unlockServer(server);
    return res;
}

/* Channel closure can be asynchronous. Only the last close completes a
 * pending shutdown. A channel can also close during normal operation. */
void
UA_PubSubManager_checkStopped(UA_PubSubManager *psm) {
    if(psm->drv.state != UA_LIFECYCLESTATE_STOPPING)
        return;

    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        if(c->sendChannel || c->recvChannels.size)
            return;
        UA_WriterGroup *wg;
        LIST_FOREACH(wg, &c->writerGroups, listEntry) {
            if(wg->sendChannel)
                return;
        }
        UA_ReaderGroup *rg;
        LIST_FOREACH(rg, &c->readerGroups, listEntry) {
            if(rg->recvChannels.size)
                return;
        }
    }
    psm->drv.state = UA_LIFECYCLESTATE_STOPPED;
}

void
UA_PubSubManager_setState(UA_PubSubManager *psm, UA_LifecycleState state) {
    psm->drv.state = (state == UA_LIFECYCLESTATE_STOPPED) ?
        UA_LIFECYCLESTATE_STOPPING : state;
    UA_PubSubManager_checkStopped(psm);
}

UA_PubSubState
UA_PubSubManager_getPubSubState(const UA_PubSubManager *psm) {
    if(psm->drv.state == UA_LIFECYCLESTATE_STOPPED)
        return UA_PUBSUBSTATE_DISABLED;
    if(psm->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_PUBSUBSTATE_PAUSED;

    UA_PubSubState state = UA_PUBSUBSTATE_OPERATIONAL;
    UA_PubSubConnection *connection;
    TAILQ_FOREACH(connection, &psm->connections, listEntry) {
        UA_PubSubState childState = connection->head.state;
        if(childState == UA_PUBSUBSTATE_ERROR)
            return childState;
        if(childState == UA_PUBSUBSTATE_PREOPERATIONAL)
            state = childState;
        else if(childState == UA_PUBSUBSTATE_PAUSED &&
                state == UA_PUBSUBSTATE_OPERATIONAL)
            state = childState;
    }
    return state;
}

static UA_StatusCode
UA_PubSubManager_start(UA_Driver *drv) {
    /* Check that the server backpointer is set */
    UA_Server *server = drv->server;
    if(!server)
        return UA_STATUSCODE_BADINTERNALERROR;

    /* Re-cache logging for the case that the configuration has been updated */
    UA_PubSubManager *psm = (UA_PubSubManager*)drv;
    psm->logging = server->config.logging;

    /* Cannot start an already started PubSubManager */
    if(psm->drv.state == UA_LIFECYCLESTATE_STOPPING) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "The PubSubManager is still stopping");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    if(psm->drv.state == UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_GOOD;
    UA_PubSubManager_setState(psm, UA_LIFECYCLESTATE_STARTED);

    /* Resume connections paused before server startup. File loading starts
     * with a new, disabled hierarchy and applies the saved flags instead. */
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry)
        UA_PubSubConnection_setPubSubState(psm, c, c->head.state);

    return UA_STATUSCODE_GOOD;
}

static void
UA_PubSubManager_stop(UA_Driver *drv) {
    UA_PubSubManager *psm = (UA_PubSubManager*)drv;
    disableAllPubSubComponents(psm);
    UA_PubSubManager_setState(psm, UA_LIFECYCLESTATE_STOPPED);
}

UA_StatusCode
UA_PubSubManager_clear(UA_PubSubManager *psm) {
    if(psm->drv.state != UA_LIFECYCLESTATE_STOPPED) {
        UA_LOG_ERROR(psm->logging, UA_LOGCATEGORY_PUBSUB,
                     "Cannot delete the PubSubManager because "
                     "it is not stopped");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_LOCK_ASSERT(&psm->drv.server->serviceMutex);

    /* Remove Connections - this also remove WriterGroups and ReaderGroups */
    UA_PubSubConnection *c, *tmpC;
    TAILQ_FOREACH_SAFE(c, &psm->connections, listEntry, tmpC) {
        UA_StatusCode res = UA_PubSubConnection_delete(psm, c);
        if(res == UA_STATUSCODE_GOODCOMPLETESASYNCHRONOUSLY)
            return UA_STATUSCODE_BADWOULDBLOCK;
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Remove the DataSets */
    UA_PublishedDataSet *tmpPDS1, *tmpPDS2;
    TAILQ_FOREACH_SAFE(tmpPDS1, &psm->publishedDataSets, listEntry, tmpPDS2) {
        UA_StatusCode res = UA_PublishedDataSet_remove(psm, tmpPDS1);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Remove the ReserveIds*/
    ZIP_ITER(UA_ReserveIdTree, &psm->reserveIds, removeReserveId, NULL);
    ZIP_INIT(&psm->reserveIds);
    psm->reserveIdsSize = 0;

    /* Delete subscribed datasets */
    UA_SubscribedDataSet *tmpSDS1, *tmpSDS2;
    TAILQ_FOREACH_SAFE(tmpSDS1, &psm->subscribedDataSets, listEntry, tmpSDS2) {
        UA_StatusCode res = UA_SubscribedDataSet_remove(psm, tmpSDS1);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

#ifdef UA_ENABLE_PUBSUB_SKS
    /* Remove the SecurityGroups */
    UA_SecurityGroup *tmpSG1, *tmpSG2;
    TAILQ_FOREACH_SAFE(tmpSG1, &psm->securityGroups, listEntry, tmpSG2) {
        UA_StatusCode res = UA_SecurityGroup_remove(psm, tmpSG1);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }

    /* Remove the keyStorages */
    UA_PubSubKeyStorage *ks, *ksTmp;
    LIST_FOREACH_SAFE(ks, &psm->pubSubKeyList, keyStorageList, ksTmp) {
        UA_PubSubKeyStorage_delete(psm, ks);
    }
    if(!LIST_EMPTY(&psm->pubSubKeyList))
        return UA_STATUSCODE_BADWOULDBLOCK;
#endif

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
UA_PubSubManager_free(UA_Driver *drv) {
    UA_PubSubManager *psm = (UA_PubSubManager *)drv;
    UA_Server *server = drv->server;
    lockServer(server);
    UA_StatusCode res;
#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    res = clearPubSubNodes(psm);
#else
    res = UA_PubSubManager_clear(psm);
#endif
    if(res == UA_STATUSCODE_GOOD) {
        drv->server->pubSubDriver = NULL;
        UA_free(psm);
    }
    unlockServer(server);
    return res;
}

UA_Driver *
UA_PubSubManager_new(UA_Server *server) {
    UA_PubSubManager *psm = (UA_PubSubManager*)UA_calloc(1, sizeof(UA_PubSubManager));
    if(!psm)
        return NULL;

    psm->drv.server = server;
    psm->drv.name = UA_STRING("pubsub");
    psm->drv.start = UA_PubSubManager_start;
    psm->drv.stop = UA_PubSubManager_stop;
    psm->drv.free = UA_PubSubManager_free;

    /* Set the logging shortcut */
    psm->logging = server->config.logging;

    /* TODO: Using the Mac address to generate the defaultPublisherId.
     * In the future, this can be retrieved from the Eventloop. */
    psm->defaultPublisherId = generateRandomUInt64();

    TAILQ_INIT(&psm->connections);
    TAILQ_INIT(&psm->publishedDataSets);
    TAILQ_INIT(&psm->subscribedDataSets);

#ifdef UA_ENABLE_PUBSUB_SKS
    TAILQ_INIT(&psm->securityGroups);
#endif

    return &psm->drv;
}

#endif /* UA_ENABLE_PUBSUB */
