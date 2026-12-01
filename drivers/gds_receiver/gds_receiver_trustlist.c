/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "gds_receiver_internal.h"

#ifdef UA_ENABLE_DRIVER_GDS_RECEIVER

#include <open62541/driver/file_transfer.h>

/* The TrustList Objects (Part 12, 7.8.2) are served by file transfer drivers.
 * The driver provides the FileType Methods and Properties; the backend below
 * encodes a snapshot of the TrustList for each read and stages the bytes of a
 * write until CloseAndUpdate. */

/* The nodes of the TrustLists of the ServerConfiguration. The optional
 * Properties have standard NodeIds. */
static const struct {
    UA_UInt32 objectId;
    UA_UInt32 groupId;
    UA_UInt32 lastUpdateTimeId;
    UA_UInt32 lastModifiedTimeId;
    UA_UInt32 maxByteStringLengthId;
    UA_UInt32 activityTimeoutId;
} serverTrustListNodes[UA_GDSRECEIVER_SERVERTRUSTLISTS] = {
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTUPDATETIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTMODIFIEDTIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_MAXBYTESTRINGLENGTH,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ACTIVITYTIMEOUT},
    {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_LASTUPDATETIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_LASTMODIFIEDTIME,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_MAXBYTESTRINGLENGTH,
     UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_ACTIVITYTIMEOUT}
};

/* The default of Part 12, 7.8.2.1 */
#define GDS_TRUSTLIST_ACTIVITYTIMEOUT_DEFAULT 60000.0

void
UA_GDSReceiver_initTrustLists(UA_GDSReceiverContext *ctx) {
    LIST_INIT(&ctx->trustLists);
    UA_UtcTime now = UA_DateTime_now();
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        UA_GDSTrustList *tl = &ctx->serverTrustLists[i];
        tl->receiver = ctx;
        tl->objectId = UA_NODEID_NUMERIC(0, serverTrustListNodes[i].objectId);
        tl->certificateGroupId =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].groupId);
        tl->lastUpdateTimeId =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].lastUpdateTimeId);
        tl->lastModifiedTimeId =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].lastModifiedTimeId);
        tl->maxByteStringLengthId =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].maxByteStringLengthId);
        tl->activityTimeoutId =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].activityTimeoutId);
        tl->lastUpdateTime = now;
        LIST_INIT(&tl->handles);
    }
}

UA_GDSTrustList *
UA_GDSReceiver_getTrustList(UA_GDSReceiverContext *ctx, const UA_NodeId *id) {
    UA_GDSTrustList *tl;
    LIST_FOREACH(tl, &ctx->trustLists, pointers) {
        if(UA_NodeId_equal(id, &tl->objectId) ||
           UA_NodeId_equal(id, &tl->certificateGroupId))
            return tl;
    }
    return NULL;
}

UA_GDSTrustListHandle *
UA_GDSTrustList_findHandle(UA_GDSTrustList *tl, UA_UInt32 id) {
    UA_GDSTrustListHandle *h;
    LIST_FOREACH(h, &tl->handles, entry) {
        if(h->id == id)
            return h;
    }
    return NULL;
}

UA_StatusCode
UA_GDSTrustList_checkSource(const UA_GDSTrustList *tl) {
    if(tl->application)
        return tl->application->app.getTrustList ?
            UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTSUPPORTED;
    if(!tl->certGroup)
        return UA_STATUSCODE_BADINTERNALERROR;
    return UA_GDSReceiver_hasTrustList(tl->certGroup) ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTSUPPORTED;
}

UA_StatusCode
UA_GDSTrustList_getTrustList(UA_GDSTrustList *tl,
                             UA_TrustListDataType *trustList) {
    UA_StatusCode res = UA_GDSTrustList_checkSource(tl);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(tl->application)
        return UA_GDSManagedApplication_getTrustList(tl->receiver->drv.server,
                                                     tl->application,
                                                     tl->groupIndex, trustList);
    return tl->certGroup->getTrustList(tl->certGroup, trustList);
}

UA_Boolean
UA_GDSTrustList_writable(const UA_GDSTrustList *tl) {
    return !tl->application || tl->application->app.applyChanges;
}

UA_Boolean
UA_GDSReceiver_trustListOpenForWrite(UA_GDSReceiverContext *ctx) {
    UA_GDSTrustList *tl;
    LIST_FOREACH(tl, &ctx->trustLists, pointers) {
        UA_GDSTrustListHandle *h;
        LIST_FOREACH(h, &tl->handles, entry) {
            if(h->mode != UA_OPENFILEMODE_READ)
                return true;
        }
    }
    return false;
}

static void
gdsTrustListRemoveHandle(UA_GDSTrustList *tl, UA_GDSTrustListHandle *h) {
    LIST_REMOVE(h, entry);
    tl->handlesSize--;
    UA_ByteString_clear(&h->data);
    UA_free(h);
}

/**************************************
 * File Transfer Backend
 **************************************/

#define GDS_TRUSTLIST_WRITEMODE \
    (UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING)

/* Default max-read-length of the file transfer driver */
#define GDS_TRUSTLIST_READLENGTH_DEFAULT (1u << 20)

UA_UInt32
UA_GDSTrustList_maxSize(const UA_GDSTrustList *tl) {
    if(tl->application)
        return tl->application->app.maxTrustListSize;
    return UA_Server_getConfig(tl->receiver->drv.server)->maxTrustListSize;
}

/* The TrustList is opened for the Session of a Method call. OpenWithMasks
 * passes the masks as the openContext. */
static UA_StatusCode
gdsTrustListOpen(UA_FileTransferFileBackend *b, const UA_String path, UA_Byte mode,
                 const UA_FileTransferOpenContext *context, UA_UInt32 *handle) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSReceiverContext *ctx = tl->receiver;
    if(!context || !context->sessionId)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    const UA_NodeId *sessionId = context->sessionId;
    UA_UInt32 masks = context->openContext ?
        *(const UA_UInt32*)context->openContext : UA_TRUSTLISTMASKS_ALL;
    if(path.length > 0)
        return UA_STATUSCODE_BADNOTFOUND;
    if(ctx->drv.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_BADINVALIDSTATE;
    /* A TrustList is read or replaced completely (Part 12, 7.8.2.2) */
    if(mode != UA_OPENFILEMODE_READ && mode != GDS_TRUSTLIST_WRITEMODE)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    UA_StatusCode res = UA_GDSTrustList_checkSource(tl);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(mode != UA_OPENFILEMODE_READ && !UA_GDSTrustList_writable(tl))
        return UA_STATUSCODE_BADNOTWRITABLE;

    /* Only an Open for writing from the Session of the transaction continues
     * it (Part 12, 7.8.2.2), unless ApplyChanges is already queued. The
     * TrustList must belong to the Object of the transaction. */
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->state == UA_GDSTRANSACTIONSTATE_PENDING &&
       (mode != GDS_TRUSTLIST_WRITEMODE || transaction->applyChangesQueued ||
        !UA_NodeId_equal(&transaction->sessionId, sessionId) ||
        transaction->application != tl->application))
        return UA_STATUSCODE_BADTRANSACTIONPENDING;

    UA_GDSTrustListHandle *h = (UA_GDSTrustListHandle*)
        UA_calloc(1, sizeof(UA_GDSTrustListHandle));
    if(!h)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    if(mode == UA_OPENFILEMODE_READ) {
        /* The reads of a handle see the TrustList at the time of the Open. The
         * CertificateGroup returns only the lists of the masks (Part 12,
         * 7.8.2.3). */
        UA_TrustListDataType trustList;
        UA_TrustListDataType_init(&trustList);
        trustList.specifiedLists = masks;
        res = UA_GDSTrustList_getTrustList(tl, &trustList);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_encodeBinary(&trustList, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                                  &h->data, NULL);
        UA_TrustListDataType_clear(&trustList);
    } else if(transaction->state == UA_GDSTRANSACTIONSTATE_FRESH) {
        /* Writing starts a transaction. A failed open closes the handle again,
         * which ends the transaction without changes. */
        res = UA_GDSTransaction_init(transaction, ctx->drv.server, *sessionId,
                                     tl->application);
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_ByteString_clear(&h->data);
        UA_free(h);
        return res;
    }

    do {
        tl->nextHandle++;
        if(tl->nextHandle == 0)
            tl->nextHandle = 1;
    } while(UA_GDSTrustList_findHandle(tl, tl->nextHandle));
    h->id = tl->nextHandle;
    h->mode = mode;
    LIST_INSERT_HEAD(&tl->handles, h, entry);
    tl->handlesSize++;
    *handle = h->id;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
gdsTrustListClose(UA_FileTransferFileBackend *b, UA_UInt32 handle) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h = UA_GDSTrustList_findHandle(tl, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    /* Close discards the written data (Part 12, 7.8.2.1). It is not staged in
     * the transaction yet. Other changes of the transaction are kept; a
     * transaction without changes ends with its last TrustList open for
     * writing. */
    UA_Boolean written = (h->mode == GDS_TRUSTLIST_WRITEMODE);
    gdsTrustListRemoveHandle(tl, h);
    UA_GDSTransaction *transaction = &tl->receiver->transaction;
    if(written && transaction->state == UA_GDSTRANSACTIONSTATE_PENDING &&
       transaction->certGroupSize == 0 && transaction->certificateInfosSize == 0 &&
       !UA_GDSReceiver_trustListOpenForWrite(tl->receiver))
        UA_GDSTransaction_clear(transaction);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
gdsTrustListRead(UA_FileTransferFileBackend *b, UA_UInt32 handle,
                 UA_Int32 length, UA_ByteString *out) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h = UA_GDSTrustList_findHandle(tl, handle);
    if(!h || length < 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    size_t remaining = h->data.length - h->position;
    size_t count = ((size_t)length < remaining) ? (size_t)length : remaining;
    if(count == 0)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = UA_ByteString_allocBuffer(out, count);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    memcpy(out->data, h->data.data + h->position, count);
    h->position += count;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
gdsTrustListWrite(UA_FileTransferFileBackend *b, UA_UInt32 handle,
                  const UA_ByteString data) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h = UA_GDSTrustList_findHandle(tl, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    if(data.length == 0)
        return UA_STATUSCODE_GOOD;

    /* Abort when the TrustList would exceed the maximum size (0 = unlimited) */
    size_t end = h->position + data.length;
    size_t length = (end > h->data.length) ? end : h->data.length;
    UA_UInt32 maxSize = UA_GDSTrustList_maxSize(tl);
    if(maxSize != 0 && length > maxSize) {
        UA_ServerConfig *sc = UA_Server_getConfig(tl->receiver->drv.server);
        UA_LOG_WARNING(sc->logging, UA_LOGCATEGORY_SERVER,
                       "Write on trust list exceeds limit");
        return UA_STATUSCODE_BADREQUESTTOOLARGE;
    }
    if(length > h->data.length) {
        UA_Byte *grown = (UA_Byte*)UA_realloc(h->data.data, length);
        if(!grown)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        h->data.data = grown;
        h->data.length = length;
    }
    memcpy(h->data.data + h->position, data.data, data.length);
    h->position = end;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
gdsTrustListGetPosition(UA_FileTransferFileBackend *b, UA_UInt32 handle,
                        UA_UInt64 *outPosition) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h = UA_GDSTrustList_findHandle(tl, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    *outPosition = h->position;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
gdsTrustListSetPosition(UA_FileTransferFileBackend *b, UA_UInt32 handle,
                        UA_UInt64 position) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h = UA_GDSTrustList_findHandle(tl, handle);
    if(!h)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    h->position = (position < h->data.length) ? (size_t)position : h->data.length;
    return UA_STATUSCODE_GOOD;
}

/* The Size of a TrustList has no meaning (Part 12, 7.8.2.1). LastUpdateTime
 * is the time of the last change. */
static UA_StatusCode
gdsTrustListGetInfo(UA_FileTransferFileBackend *b, const UA_String path,
                    UA_FileTransferFileInfo *outInfo) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    if(path.length > 0)
        return UA_STATUSCODE_BADNOTFOUND;
    memcpy(outInfo->name, "TrustList", sizeof("TrustList"));
    outInfo->sizeUnknown = true;
    outInfo->lastModified = tl->lastUpdateTime;
    outInfo->accessRights = UA_FILEACCESS_READ;
    if(UA_GDSTrustList_writable(tl))
        outInfo->accessRights |= UA_FILEACCESS_WRITE;
    return UA_STATUSCODE_GOOD;
}

/* The driver closes all handles before it is freed. The TrustList is no
 * longer served. */
static void
gdsTrustListClear(UA_FileTransferFileBackend *b) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h, *tmp;
    LIST_FOREACH_SAFE(h, &tl->handles, entry, tmp)
        gdsTrustListRemoveHandle(tl, h);
    if(tl->driver) {
        LIST_REMOVE(tl, pointers);
        tl->driver = NULL;
    }
}

/**************************************
 * File Transfer Drivers
 **************************************/

/* Add an optional FileType Property to the TrustList Object. An existing
 * node with the NodeId is used. A numeric NodeId with identifier 0 is
 * replaced by the new NodeId. The Property gets the AccessRestrictions of the
 * Object. The Namespace Zero nodeset leaves out these Properties for the
 * TrustLists of the ServerConfiguration, so they are created with their
 * standard NodeIds. */
static UA_StatusCode
gdsTrustListAddProperty(UA_Server *server, const UA_NodeId objectId,
                        UA_NodeId *id, char *name, const void *value,
                        const UA_DataType *type, UA_Boolean *created) {
    if(created)
        *created = false;
    UA_NodeClass nodeClass;
    if(UA_Server_readNodeClass(server, *id, &nodeClass) == UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_GOOD;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", name);
    attr.dataType = type->typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ;
    UA_Variant_setScalar(&attr.value, (void*)(uintptr_t)value, type);
    UA_NodeId newId;
    UA_StatusCode res =
        UA_Server_addVariableNode(server, *id, objectId, UA_NS0ID(HASPROPERTY),
                                  UA_QUALIFIEDNAME(0, name), UA_NS0ID(PROPERTYTYPE),
                                  attr, NULL, &newId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_NodeId_clear(id);
    *id = newId;
    if(created)
        *created = true;
    UA_AccessRestrictionType restrictions = 0;
    if(UA_Server_readAccessRestrictions(server, objectId, &restrictions) ==
       UA_STATUSCODE_GOOD && restrictions != 0)
        res = UA_Server_writeAccessRestrictions(server, *id, restrictions);
    return res;
}

/* An idle TrustList is closed after the ActivityTimeout, the Property shows
 * it. Without a timeout, the Property is removed again. */
static UA_StatusCode
gdsTrustListSetActivityTimeout(UA_GDSTrustList *tl, UA_Double timeout) {
    UA_Server *server = tl->receiver->drv.server;
    if(timeout == 0.0) {
        UA_NodeClass nodeClass;
        if(tl->activityTimeoutCreated &&
           UA_Server_readNodeClass(server, tl->activityTimeoutId,
                                   &nodeClass) == UA_STATUSCODE_GOOD)
            UA_Server_deleteNode(server, tl->activityTimeoutId, true);
        tl->activityTimeoutCreated = false;
        return UA_STATUSCODE_GOOD;
    }
    UA_Boolean created = false;
    UA_StatusCode res =
        gdsTrustListAddProperty(server, tl->objectId, &tl->activityTimeoutId,
                                "ActivityTimeout", &timeout,
                                &UA_TYPES[UA_TYPES_DURATION], &created);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(created)
        tl->activityTimeoutCreated = true;
    UA_Variant value;
    UA_Variant_setScalar(&value, &timeout, &UA_TYPES[UA_TYPES_DURATION]);
    return UA_Server_writeValue(server, tl->activityTimeoutId, value);
}

static UA_StatusCode
gdsTrustListStartDriver(UA_GDSTrustList *tl, UA_Double timeout) {
    UA_Server *server = tl->receiver->drv.server;
    UA_DateTime lastModified = tl->lastUpdateTime;
    UA_UInt32 maxLength = 0;
    UA_StatusCode res =
        gdsTrustListAddProperty(server, tl->objectId, &tl->lastModifiedTimeId,
                                "LastModifiedTime", &lastModified,
                                &UA_TYPES[UA_TYPES_DATETIME], NULL);
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListAddProperty(server, tl->objectId,
                                      &tl->maxByteStringLengthId,
                                      "MaxByteStringLength", &maxLength,
                                      &UA_TYPES[UA_TYPES_UINT32], NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    UA_FileTransferFileBackend backend;
    memset(&backend, 0, sizeof(backend));
    backend.context = tl;
    backend.open = gdsTrustListOpen;
    backend.close = gdsTrustListClose;
    backend.read = gdsTrustListRead;
    backend.write = gdsTrustListWrite;
    backend.getPosition = gdsTrustListGetPosition;
    backend.setPosition = gdsTrustListSetPosition;
    backend.getInfo = gdsTrustListGetInfo;
    backend.clear = gdsTrustListClear;
    UA_FileTransferNodeDescription description;
    memset(&description, 0, sizeof(description));
    description.nodeId = tl->objectId;
    UA_Driver *drv = NULL;
    res = UA_FileTransferDriver_newFile(server, &backend, UA_STRING_NULL,
                                        &description, NULL, &drv);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* A TrustList up to the maximum size fits into one Write */
    UA_UInt32 maxSize = UA_GDSTrustList_maxSize(tl);
    if(maxSize > GDS_TRUSTLIST_READLENGTH_DEFAULT)
        res = UA_KeyValueMap_setScalar(&drv->params, UA_QUALIFIEDNAME(0, "max-read-length"),
                                       &maxSize, &UA_TYPES[UA_TYPES_UINT32]);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_KeyValueMap_setScalar(&drv->params, UA_QUALIFIEDNAME(0, "activity-timeout"),
                                       &timeout, &UA_TYPES[UA_TYPES_DOUBLE]);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_addDriver(server, drv);
    if(res != UA_STATUSCODE_GOOD) {
        drv->free(drv);
        return res;
    }
    tl->driver = drv;
    LIST_INSERT_HEAD(&tl->receiver->trustLists, tl, pointers);

    /* The startup of the server does not start the drivers that other
     * drivers add during their start */
    if(drv->state != UA_LIFECYCLESTATE_STARTED)
        res = drv->start(drv);
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListSetActivityTimeout(tl, timeout);
    return res;
}

UA_StatusCode
UA_GDSTrustList_start(UA_GDSTrustList *tl, UA_Double activityTimeout) {
    UA_StatusCode res = gdsTrustListStartDriver(tl, activityTimeout);
    if(res != UA_STATUSCODE_GOOD)
        UA_GDSTrustList_stop(tl);
    return res;
}

/* The file transfer driver was added after the receiver and is before it in
 * the list of the server. Removing it during the stop of the receiver keeps
 * the iteration of the server over the drivers intact. Freeing the driver
 * removes the TrustList from the served TrustLists. */
void
UA_GDSTrustList_stop(UA_GDSTrustList *tl) {
    UA_Driver *drv = tl->driver;
    if(!drv)
        return;
    if(drv->state != UA_LIFECYCLESTATE_STOPPED)
        drv->stop(drv);
    UA_Server_removeDriver(tl->receiver->drv.server, drv);
    drv->free(drv);
    /* A driver that is not stopped is not freed */
    if(tl->driver) {
        LIST_REMOVE(tl, pointers);
        tl->driver = NULL;
    }
}

UA_StatusCode
UA_GDSReceiver_startTrustLists(UA_GDSReceiverContext *ctx) {
    UA_Double timeout = GDS_TRUSTLIST_ACTIVITYTIMEOUT_DEFAULT;
    const UA_Variant *param =
        UA_KeyValueMap_get(&ctx->drv.params, UA_QUALIFIEDNAME(0, "activity-timeout"));
    if(param) {
        if(!UA_Variant_hasScalarType(param, &UA_TYPES[UA_TYPES_DOUBLE]))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        timeout = *(const UA_Double*)param->data;
    }
    ctx->activityTimeout = timeout;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS &&
            res == UA_STATUSCODE_GOOD; i++) {
        UA_GDSTrustList *tl = &ctx->serverTrustLists[i];
        tl->certGroup = getCertGroup(ctx->drv.server, &tl->objectId);
        /* Only the DefaultApplicationGroup has the Purpose
         * ApplicationCertificateType */
        UA_ServerConfig *sc = UA_Server_getConfig(ctx->drv.server);
        tl->applicationPurpose = (tl->certGroup == &sc->secureChannelPKI);
        res = UA_GDSTrustList_start(tl, timeout);
    }
    if(res != UA_STATUSCODE_GOOD)
        UA_GDSReceiver_stopTrustLists(ctx);
    return res;
}

void
UA_GDSReceiver_stopTrustLists(UA_GDSReceiverContext *ctx) {
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++)
        UA_GDSTrustList_stop(&ctx->serverTrustLists[i]);
}

/**************************************
 * TrustListType Methods
 **************************************/

/* OpenWithMasks opens the TrustList for reading with a snapshot of the lists
 * in the masks (Part 12, 7.8.2.3) */
UA_StatusCode
UA_GDSReceiver_openTrustListWithMask(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl,
                                    const UA_NodeId *sessionId, void *sessionContext,
                                    UA_UInt32 mask, UA_Variant *output) {
    if(ctx->transaction.state == UA_GDSTRANSACTIONSTATE_PENDING)
        return UA_STATUSCODE_BADTRANSACTIONPENDING;
    if(!tl->driver)
        return UA_STATUSCODE_BADINVALIDSTATE;
    UA_UInt32 fileHandle = 0;
    UA_StatusCode res =
        UA_FileTransferDriver_openHandle(tl->driver, tl->objectId, sessionId,
                                         sessionContext, UA_OPENFILEMODE_READ,
                                         &mask, &fileHandle, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = UA_Variant_setScalarCopy(output, &fileHandle, &UA_TYPES[UA_TYPES_UINT32]);
    if(res != UA_STATUSCODE_GOOD)
        UA_FileTransferDriver_closeHandle(tl->driver, tl->objectId, sessionId,
                                          fileHandle);
    return res;
}

#endif /* UA_ENABLE_DRIVER_GDS_RECEIVER */
