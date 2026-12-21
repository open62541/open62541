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

static UA_PubSubComponentHead *
componentParent(const UA_PubSubComponentHead *head) {
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return (UA_PubSubComponentHead*)((const UA_WriterGroup*)head)->linkedConnection;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return (UA_PubSubComponentHead*)((const UA_ReaderGroup*)head)->linkedConnection;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        return (UA_PubSubComponentHead*)((const UA_DataSetWriter*)head)->linkedWriterGroup;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return (UA_PubSubComponentHead*)((const UA_DataSetReader*)head)->linkedReaderGroup;
    default:
        return NULL;
    }
}

/* The configuration of every component begins with the same members */
typedef struct {
    UA_PUBSUBCOMPONENT_COMMON
} CommonConfig;

static const CommonConfig *
componentConfig(const UA_PubSubComponentHead *head) {
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        return (const CommonConfig*)&((const UA_PubSubConnection*)head)->config;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return (const CommonConfig*)&((const UA_WriterGroup*)head)->config;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return (const CommonConfig*)&((const UA_ReaderGroup*)head)->config;
    case UA_PUBSUBCOMPONENT_DATASETWRITER:
        return (const CommonConfig*)&((const UA_DataSetWriter*)head)->config;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return (const CommonConfig*)&((const UA_DataSetReader*)head)->config;
    default:
        return NULL; /* DataSets have no state machine */
    }
}

/* Visit the children in the order of state propagation. Begin with NULL. */
static UA_PubSubComponentHead *
nextChild(const UA_PubSubComponentHead *parent, const UA_PubSubComponentHead *child) {
    /* The head is the first member. So the casts are also valid for NULL. */
    switch(parent->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION: {
        const UA_PubSubConnection *c = (const UA_PubSubConnection*)parent;
        if(child && child->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP)
            return (UA_PubSubComponentHead*)LIST_NEXT((const UA_WriterGroup*)child, listEntry);
        UA_ReaderGroup *rg = child ? LIST_NEXT((const UA_ReaderGroup*)child, listEntry) :
            LIST_FIRST(&c->readerGroups);
        if(rg)
            return (UA_PubSubComponentHead*)rg;
        return (UA_PubSubComponentHead*)LIST_FIRST(&c->writerGroups);
    }
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        if(child)
            return (UA_PubSubComponentHead*)LIST_NEXT((const UA_DataSetWriter*)child, listEntry);
        return (UA_PubSubComponentHead*)LIST_FIRST(&((const UA_WriterGroup*)parent)->writers);
    case UA_PUBSUBCOMPONENT_READERGROUP:
        if(child)
            return (UA_PubSubComponentHead*)LIST_NEXT((const UA_DataSetReader*)child, listEntry);
        return (UA_PubSubComponentHead*)LIST_FIRST(&((const UA_ReaderGroup*)parent)->readers);
    default:
        return NULL;
    }
}

/* Resolve the live assignments before pushing anything. A linked DataSet
 * takes precedence over the group. A missing or inactive session inherits. */
UA_StatusCode
UA_PubSubComponent_pushSession(UA_Server *server, const UA_PubSubComponentHead *head) {
    UA_Session *session = NULL;
    for(; head && !session; head = componentParent(head)) {
        const CommonConfig *config = componentConfig(head);
        if(!config)
            return UA_STATUSCODE_BADNOTSUPPORTED;
        session = activeSession(server, &config->sessionId);
        if(session)
            break;
        if(head->componentType == UA_PUBSUBCOMPONENT_DATASETWRITER) {
            const UA_DataSetWriter *writer = (const UA_DataSetWriter*)head;
            if(writer->connectedDataSet)
                session = activeSession(server, &writer->connectedDataSet->config.sessionId);
        } else if(head->componentType == UA_PUBSUBCOMPONENT_DATASETREADER) {
            const UA_DataSetReader *reader = (const UA_DataSetReader*)head;
            if(reader->connectedDataSet)
                session = activeSession(server, &reader->connectedDataSet->config.sessionId);
        }
    }
    return pushSession(server, session ? session : currentSession(server));
}

/* Channels that are still open delay the deletion of the component */
static UA_Boolean
isPendingDeletion(const UA_PubSubComponentHead *head) {
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        return ((const UA_PubSubConnection*)head)->deleteFlag;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return ((const UA_WriterGroup*)head)->deleteFlag != UA_WG_DELETE_NONE;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return ((const UA_ReaderGroup*)head)->deleteFlag;
    default:
        return false;
    }
}

/* Select the state and acquire resources. Paused is a valid result. */
static UA_StatusCode
startComponent(UA_PubSubManager *psm, UA_PubSubComponentHead *head) {
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        return UA_PubSubConnection_start(psm, (UA_PubSubConnection*)head);
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        return UA_WriterGroup_start(psm, (UA_WriterGroup*)head);
    case UA_PUBSUBCOMPONENT_READERGROUP:
        return UA_ReaderGroup_start(psm, (UA_ReaderGroup*)head);
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        return UA_DataSetReader_start(psm, (UA_DataSetReader*)head);
    default: /* An enabled writer only follows its group */
        head->state = UA_PubSubState_fromParent(componentParent(head)->state);
        return UA_STATUSCODE_GOOD;
    }
}

/* Release the resources of a Disabled or Error component */
static void
stopComponent(UA_PubSubManager *psm, UA_PubSubComponentHead *head) {
    switch(head->componentType) {
    case UA_PUBSUBCOMPONENT_CONNECTION:
        UA_PubSubConnection_disconnect((UA_PubSubConnection*)head); break;
    case UA_PUBSUBCOMPONENT_WRITERGROUP:
        UA_WriterGroup_stop(psm, (UA_WriterGroup*)head); break;
    case UA_PUBSUBCOMPONENT_READERGROUP:
        UA_ReaderGroup_disconnect((UA_ReaderGroup*)head); break;
    case UA_PUBSUBCOMPONENT_DATASETREADER:
        UA_DataSetReader_stop(psm, (UA_DataSetReader*)head); break;
    default:
        UA_DataSetWriter_stop((UA_DataSetWriter*)head); break;
    }
}

static UA_StatusCode
runStateMachine(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                UA_PubSubState target) {
    UA_Server *server = psm->drv.server;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    const CommonConfig *config = componentConfig(head);
    if(config->customStateMachine) {
        /* The application manages the resources of the component itself */
        UA_SESSION_CALLBACK(server,
            res = config->customStateMachine(server, head->identifier, config->context,
                                             &head->state, target));
        return res;
    }

    if(target < UA_PUBSUBSTATE_DISABLED || target > UA_PUBSUBSTATE_PREOPERATIONAL) {
        res = UA_STATUSCODE_BADINTERNALERROR;
    } else if(!UA_PubSubState_isEnabled(target)) {
        head->state = target;
    } else {
        /* Avoid repeat warnings */
        if(psm->drv.state != UA_LIFECYCLESTATE_STARTED &&
           head->state != UA_PUBSUBSTATE_PAUSED &&
           (head->componentType == UA_PUBSUBCOMPONENT_CONNECTION ||
            head->componentType == UA_PUBSUBCOMPONENT_WRITERGROUP ||
            head->componentType == UA_PUBSUBCOMPONENT_READERGROUP))
            UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB,
                           "%SCannot enable while the server is not running "
                           "-> Paused State", head->logIdString);
        res = startComponent(psm, head);
    }
    if(res != UA_STATUSCODE_GOOD)
        head->state = UA_PUBSUBSTATE_ERROR;
    if(!UA_PubSubState_isEnabled(head->state))
        stopComponent(psm, head);
    return res;
}

/* Run the machine in the session of the component and notify the application.
 * Returns whether the children have to re-evaluate their state. */
static UA_Boolean
changeState(UA_PubSubManager *psm, UA_PubSubComponentHead *head, UA_PubSubState target,
            UA_StatusCode reason, UA_StatusCode *result) {
    if(target != UA_PUBSUBSTATE_DISABLED && isPendingDeletion(head)) {
        UA_LOG_WARNING(psm->logging, UA_LOGCATEGORY_PUBSUB, "%SCan only disable "
                       "a component pending deletion", head->logIdString);
        *result = UA_STATUSCODE_BADINTERNALERROR;
        return false;
    }

    UA_Server *server = psm->drv.server;
    UA_PubSubConfiguration *callbacks = &server->config.pubSubConfig;
    *result = UA_PubSubComponent_pushSession(server, head);
    if(*result != UA_STATUSCODE_GOOD) {
        /* No session was pushed. Leave disabled components alone. Otherwise
         * release resources locally and propagate only an outermost change to
         * Error. Never invoke callbacks or write targets in the wrong session. */
        if(head->state == UA_PUBSUBSTATE_DISABLED)
            return false;
        UA_Boolean changed = !head->stateChangeDepth && head->state != UA_PUBSUBSTATE_ERROR;
        head->state = UA_PUBSUBSTATE_ERROR;
        stopComponent(psm, head);
        return changed;
    }

    /* The application can change the target state and, if the component is
     * disabled, its configuration. Requests from this callback complete
     * before we take the state snapshot. */
    if(callbacks->beforeStateChangeCallback)
        UA_SESSION_CALLBACK(server, callbacks->
            beforeStateChangeCallback(server, head->identifier, &target));
    UA_PubSubState oldState = head->state;

    /* During the machine itself, synchronous transport callbacks only record
     * channel changes and nested transitions defer notification. */
    head->stateChangeDepth++;
    *result = runStateMachine(psm, head, target);
    if(*result != UA_STATUSCODE_GOOD)
        reason = *result;
    if(head->componentType == UA_PUBSUBCOMPONENT_DATASETWRITER) {
        UA_DataSetWriter_settle((UA_DataSetWriter*)head);
    } else if(head->componentType == UA_PUBSUBCOMPONENT_DATASETREADER) {
        /* Report the cause of the transition (e.g. a receive timeout) even
         * if a target write failed. Return the write error to the caller. */
        UA_StatusCode res = UA_DataSetReader_settle(psm, (UA_DataSetReader*)head, oldState);
        if(res != UA_STATUSCODE_GOOD)
            *result = res;
    }
    UA_assert(head->stateChangeDepth > 0);
    head->stateChangeDepth--;

    /* Notify after leaving the machine. A request from the notification
     * callback starts a new transition. */
    UA_Boolean changed = !head->stateChangeDepth && head->state != oldState;
    if(changed) {
        UA_LOG_INFO(psm->logging, UA_LOGCATEGORY_PUBSUB, "%S%s -> %s",
                    head->logIdString, UA_PubSubState_name(oldState),
                    UA_PubSubState_name(head->state));
        if(callbacks->stateChangeCallback)
            UA_SESSION_CALLBACK(server, callbacks->
                stateChangeCallback(server, head->identifier, head->state, reason));
    }

    /* Restore the caller before visiting children. Each child resolves
     * its own assignment and can fall back to the original caller. */
    popSession(server);
    return changed;
}

UA_StatusCode
UA_PubSubComponent_setState(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                            UA_PubSubState target, UA_StatusCode reason,
                            UA_StatusCode *result) {
    /* A callback can remove a writer or reader */
    UA_Boolean leaf = head->componentType == UA_PUBSUBCOMPONENT_DATASETWRITER ||
        head->componentType == UA_PUBSUBCOMPONENT_DATASETREADER;
    UA_StatusCode res;
    UA_Boolean changed = changeState(psm, head, target, reason, &res);
    recordFirstFailure(result, res);
    if(!changed || leaf)
        return res;

    /* Passing a child's current state preserves the application's choice. A
     * disabled child stays disabled. An enabled child can pause with its
     * parent and resume when it comes back. */
    UA_PubSubComponentHead *next;
    for(UA_PubSubComponentHead *child = nextChild(head, NULL); child; child = next) {
        next = nextChild(head, child); /* A callback can remove the child */
        UA_PubSubComponent_setState(psm, child, child->state, UA_STATUSCODE_GOOD, result);
    }

    /* During shutdown the last channel may just have closed. Recheck
     * whether the PubSubManager can move from STOPPING to STOPPED. */
    UA_PubSubManager_checkStopped(psm);
    return res;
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

/* The last channel close completes a pending shutdown. Only then can the
 * manager start again. */
static UA_StatusCode
checkNotStopping(const UA_PubSubManager *psm) {
    if(psm->drv.state != UA_LIFECYCLESTATE_STOPPING)
        return UA_STATUSCODE_GOOD;
    UA_LOG_ERROR(psm->drv.server->config.logging, UA_LOGCATEGORY_PUBSUB,
                 "The PubSubManager is still stopping");
    return UA_STATUSCODE_BADINTERNALERROR;
}

/* A running EventLoop can serve PubSub even before server startup.
 * Otherwise enabled components wait in PAUSED until the driver starts. */
static UA_Boolean
startIfReady(UA_PubSubManager *psm) {
    /* The server configuration may have changed since the last start. */
    psm->logging = psm->drv.server->config.logging;
    if(psm->drv.state != UA_LIFECYCLESTATE_STOPPED ||
       psm->drv.server->config.eventLoop->state != UA_EVENTLOOPSTATE_STARTED)
        return false;
    psm->drv.state = UA_LIFECYCLESTATE_STARTED;
    return true;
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

UA_PubSubComponentHead *
UA_PubSubComponent_findByType(UA_PubSubManager *psm, UA_NodeId id,
                              UA_PubSubComponentType type) {
    UA_PubSubComponentHead *head = psm ? UA_PubSubComponent_find(psm, &id) : NULL;
    return (head && head->componentType == type) ? head : NULL;
}

UA_StatusCode
UA_PubSubComponent_setEnabled(UA_PubSubManager *psm, UA_PubSubComponentHead *head,
                              UA_Boolean enabled) {
    UA_PubSubState target = enabled ? UA_PUBSUBSTATE_OPERATIONAL : UA_PUBSUBSTATE_DISABLED;
    return UA_PubSubComponent_setState(psm, head, target, UA_STATUSCODE_GOOD, NULL);
}

/* Native enable and disable are idempotent. Information-model methods
 * check the requested state separately before dispatching. */
static UA_StatusCode
setComponentEnabledById(UA_Server *server, UA_NodeId id,
                        UA_PubSubComponentType type, UA_Boolean enabled) {
    if(!server)
        return type == UA_PUBSUBCOMPONENT_CONNECTION ?
            UA_STATUSCODE_BADINTERNALERROR : UA_STATUSCODE_BADINVALIDARGUMENT;
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res;
    UA_PubSubComponentHead *head = UA_PubSubComponent_findByType(psm, id, type);
    if(head)
        res = UA_PubSubComponent_setEnabled(psm, head, enabled);
    else if(type == UA_PUBSUBCOMPONENT_WRITERGROUP ||
            (!psm && type == UA_PUBSUBCOMPONENT_CONNECTION))
        res = UA_STATUSCODE_BADINTERNALERROR; /* Preserve the native API results */
    else
        res = UA_STATUSCODE_BADNOTFOUND;
    unlockServer(server);
    return res;
}

UA_StatusCode
UA_Server_enablePubSubConnection(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_CONNECTION, true);
}

UA_StatusCode
UA_Server_disablePubSubConnection(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_CONNECTION, false);
}

UA_StatusCode
UA_Server_enableWriterGroup(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_WRITERGROUP, true);
}

UA_StatusCode
UA_Server_disableWriterGroup(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_WRITERGROUP, false);
}

UA_StatusCode
UA_Server_enableReaderGroup(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_READERGROUP, true);
}

UA_StatusCode
UA_Server_disableReaderGroup(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_READERGROUP, false);
}

UA_StatusCode
UA_Server_enableDataSetWriter(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_DATASETWRITER, true);
}

UA_StatusCode
UA_Server_disableDataSetWriter(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_DATASETWRITER, false);
}

UA_StatusCode
UA_Server_enableDataSetReader(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_DATASETREADER, true);
}

UA_StatusCode
UA_Server_disableDataSetReader(UA_Server *server, const UA_NodeId id) {
    return setComponentEnabledById(server, id, UA_PUBSUBCOMPONENT_DATASETREADER, false);
}

static void
enableSubtree(UA_PubSubManager *psm, UA_PubSubComponentHead *head, UA_StatusCode *result) {
    for(UA_PubSubComponentHead *child = nextChild(head, NULL); child;
        child = nextChild(head, child))
        enableSubtree(psm, child, result);
    UA_PubSubComponent_setState(psm, head, UA_PUBSUBSTATE_OPERATIONAL,
                                UA_STATUSCODE_GOOD, result);
}

UA_StatusCode
UA_Server_enableAllPubSubComponents(UA_Server *server) {
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode res = psm ? checkNotStopping(psm) : UA_STATUSCODE_BADINTERNALERROR;
    if(res != UA_STATUSCODE_GOOD) {
        unlockServer(server);
        return res;
    }

    /* This traversal enables every connection. Resuming paused connections
     * first would retry failed opens and hide the original error. */
    startIfReady(psm);

    /* Enable children before their parent groups and connections. Their state
     * machines wait for the parent to become operational. */
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry)
        enableSubtree(psm, &c->head, &res);

    unlockServer(server);
    return res;
}

/* Shutdown is best effort. Visit every child even if a custom state
 * machine rejects a request, stopping timers before their transports. */
static void
disableSubtree(UA_PubSubManager *psm, UA_PubSubComponentHead *head) {
    for(UA_PubSubComponentHead *child = nextChild(head, NULL); child;
        child = nextChild(head, child))
        disableSubtree(psm, child);
    UA_PubSubComponent_setState(psm, head, UA_PUBSUBSTATE_DISABLED,
                                UA_STATUSCODE_BADSHUTDOWN, NULL);
}

void
UA_Server_disableAllPubSubComponents(UA_Server *server) {
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    if(psm)
        UA_PubSubManager_setEnabled(psm, false);
    unlockServer(server);
}

static UA_PubSubComponentHead *
findInSubtree(UA_PubSubComponentHead *head, const UA_NodeId *id) {
    if(UA_NodeId_equal(id, &head->identifier))
        return head;
    UA_PubSubComponentHead *found = NULL;
    for(UA_PubSubComponentHead *child = nextChild(head, NULL); child && !found;
        child = nextChild(head, child))
        found = findInSubtree(child, id);
    return found;
}

UA_PubSubComponentHead *
UA_PubSubComponent_find(UA_PubSubManager *psm, const UA_NodeId *id) {
    UA_PubSubComponentHead *found = NULL;
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        found = findInSubtree(&c->head, id);
        if(found)
            break;
    }
    return found;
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

    if(head->componentType == UA_PUBSUBCOMPONENT_DATASETWRITER ||
       head->componentType == UA_PUBSUBCOMPONENT_DATASETREADER)
        return UA_STATUSCODE_BADNOTSUPPORTED;

    size_t count = 0;
    UA_PubSubComponentHead *child = NULL;
    while((child = nextChild(head, child)))
        count++;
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
    while((child = nextChild(head, child)))
        res |= UA_NodeId_copy(&child->identifier, &ids[pos++]);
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
UA_PubSubManager_asyncStop(UA_PubSubManager *psm) {
    psm->drv.state = UA_LIFECYCLESTATE_STOPPING;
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

/* Resume only enabled connections. A custom state machine may already
 * have advanced past PAUSED while the driver was stopped. */
static UA_StatusCode
resumeConnections(UA_PubSubManager *psm) {
    if(!startIfReady(psm))
        return UA_STATUSCODE_GOOD;

    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry) {
        if(UA_PubSubState_isEnabled(c->head.state))
            UA_PubSubComponent_setState(psm, &c->head, c->head.state,
                                        UA_STATUSCODE_GOOD, &res);
    }
    return res;
}

static UA_StatusCode
UA_PubSubManager_start(UA_Driver *drv) {
    if(!drv->server)
        return UA_STATUSCODE_BADINTERNALERROR;
    UA_PubSubManager *psm = (UA_PubSubManager*)drv;
    UA_StatusCode res = checkNotStopping(psm);
    UA_CHECK_STATUS(res, return res);
    /* Individual connection failures do not prevent driver startup. */
    resumeConnections(psm);
    return UA_STATUSCODE_GOOD;
}

static void
UA_PubSubManager_stop(UA_Driver *drv) {
    UA_PubSubManager *psm = (UA_PubSubManager*)drv;
    UA_PubSubConnection *c;
    TAILQ_FOREACH(c, &psm->connections, listEntry)
        disableSubtree(psm, &c->head);
    UA_PubSubManager_asyncStop(psm);
}

UA_StatusCode
UA_PubSubManager_setEnabled(UA_PubSubManager *psm, UA_Boolean enabled) {
    if(!enabled) {
        UA_PubSubManager_stop(&psm->drv);
        return UA_STATUSCODE_GOOD;
    }
    UA_StatusCode res = checkNotStopping(psm);
    UA_CHECK_STATUS(res, return res);
    return resumeConnections(psm);
}

UA_StatusCode
UA_PubSubManager_clear(UA_PubSubManager *psm) {
    /* The last channel close completes a pending shutdown. */
    if(psm->drv.state == UA_LIFECYCLESTATE_STOPPING)
        return UA_STATUSCODE_BADWOULDBLOCK;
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
