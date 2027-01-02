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

/* FileType nodes transfer to FileTransfer. The receiver manages
 * LastUpdateTime and ActivityTimeout. */
enum {
    GDS_FILE_OBJECT, GDS_FILE_SIZE, GDS_FILE_WRITABLE, GDS_FILE_USERWRITABLE,
    GDS_FILE_OPENCOUNT, GDS_FILE_LASTMODIFIED, GDS_FILE_MAXLENGTH, GDS_FILE_MIMETYPE,
    GDS_FILE_NODES
};

#define GDS_LIST_ID(GROUP, SUFFIX) \
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_##GROUP##_TRUSTLIST##SUFFIX
#define GDS_LIST_NODES(GROUP) {                                              \
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_##GROUP,                    \
    GDS_LIST_ID(GROUP, _ACTIVITYTIMEOUT), {                                   \
        GDS_LIST_ID(GROUP, ), GDS_LIST_ID(GROUP, _SIZE),                      \
        GDS_LIST_ID(GROUP, _WRITABLE), GDS_LIST_ID(GROUP, _USERWRITABLE),     \
        GDS_LIST_ID(GROUP, _OPENCOUNT), GDS_LIST_ID(GROUP, _LASTMODIFIEDTIME),\
        GDS_LIST_ID(GROUP, _MAXBYTESTRINGLENGTH), GDS_LIST_ID(GROUP, _MIMETYPE)}}

static const struct {
    UA_UInt32 groupId;
    UA_UInt32 activityTimeoutId;
    UA_UInt32 fileNodes[GDS_FILE_NODES];
} gdsTrustListNodes[UA_GDSRECEIVER_TRUSTLISTS] = {
    GDS_LIST_NODES(DEFAULTAPPLICATIONGROUP),
    GDS_LIST_NODES(DEFAULTUSERTOKENGROUP)
};

#undef GDS_LIST_NODES
#undef GDS_LIST_ID

/* The default of Part 12, 7.8.2.1 */
#define GDS_TRUSTLIST_ACTIVITYTIMEOUT_DEFAULT 60000.0

void
UA_GDSReceiver_initTrustLists(UA_GDSReceiverContext *ctx) {
    UA_UtcTime now = UA_DateTime_now();
    for(size_t i = 0; i < UA_GDSRECEIVER_TRUSTLISTS; i++) {
        UA_GDSTrustList *tl = &ctx->trustLists[i];
        tl->receiver = ctx;
        tl->objectId = UA_NODEID_NUMERIC(0, gdsTrustListNodes[i].fileNodes[GDS_FILE_OBJECT]);
        tl->certificateGroupId = UA_NODEID_NUMERIC(0, gdsTrustListNodes[i].groupId);
        tl->lastUpdateTime = now;
        LIST_INIT(&tl->handles);
    }
}

UA_GDSTrustList *
UA_GDSReceiver_getTrustList(UA_GDSReceiverContext *ctx, const UA_NodeId *id) {
    for(size_t i = 0; i < UA_GDSRECEIVER_TRUSTLISTS; i++) {
        UA_GDSTrustList *tl = &ctx->trustLists[i];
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

UA_Boolean
UA_GDSReceiver_trustListOpenForWrite(UA_GDSReceiverContext *ctx) {
    for(size_t i = 0; i < UA_GDSRECEIVER_TRUSTLISTS; i++) {
        UA_GDSTrustListHandle *h;
        LIST_FOREACH(h, &ctx->trustLists[i].handles, entry) {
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
    UA_StatusCode res =
        UA_GDSReceiver_checkSecurityMode(ctx->drv.server, sessionId, false);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* A TrustList is read or replaced completely (Part 12, 7.8.2.2) */
    if(mode != UA_OPENFILEMODE_READ && mode != GDS_TRUSTLIST_WRITEMODE)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    UA_CertificateGroup *certGroup = getCertGroup(ctx->drv.server, &tl->objectId);
    if(!certGroup)
        return UA_STATUSCODE_BADINTERNALERROR;
    if(!UA_GDSReceiver_hasTrustList(certGroup))
        return UA_STATUSCODE_BADNOTSUPPORTED;

    /* Only an Open for writing from the Session of the transaction continues
     * it (Part 12, 7.8.2.2), unless ApplyChanges is already queued */
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(transaction->state == UA_GDSTRANSACTIONSTATE_PENDING &&
       (mode != GDS_TRUSTLIST_WRITEMODE || transaction->applyChangesQueued ||
        !UA_NodeId_equal(&transaction->sessionId, sessionId)))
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
        res = certGroup->getTrustList(certGroup, &trustList);
        if(res == UA_STATUSCODE_GOOD)
            res = UA_encodeBinary(&trustList, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                                  &h->data, NULL);
        UA_TrustListDataType_clear(&trustList);
    } else if(transaction->state == UA_GDSTRANSACTIONSTATE_FRESH) {
        /* Writing starts a transaction. A failed open closes the handle again,
         * which ends the transaction without changes. */
        res = UA_GDSTransaction_init(transaction, ctx->drv.server, *sessionId);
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
    UA_ServerConfig *sc = UA_Server_getConfig(tl->receiver->drv.server);
    size_t end = h->position + data.length;
    size_t length = (end > h->data.length) ? end : h->data.length;
    if(sc->maxTrustListSize != 0 && length > sc->maxTrustListSize) {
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
    outInfo->accessRights = UA_FILEACCESS_READ | UA_FILEACCESS_WRITE;
    return UA_STATUSCODE_GOOD;
}

/* The driver closes all handles before it is freed */
static void
gdsTrustListClear(UA_FileTransferFileBackend *b) {
    UA_GDSTrustList *tl = (UA_GDSTrustList*)b->context;
    UA_GDSTrustListHandle *h, *tmp;
    LIST_FOREACH_SAFE(h, &tl->handles, entry, tmp)
        gdsTrustListRemoveHandle(tl, h);
    tl->driver = NULL;
}

/**************************************
 * File Transfer Drivers
 **************************************/

/* The optional FileType Properties of the TrustList Objects are not in the
 * Namespace Zero nodeset. They are created once with their standard NodeIds
 * and the AccessRestrictions of the Object. */
static UA_StatusCode
gdsTrustListAddProperty(UA_GDSTrustList *tl,
                        UA_UInt32 propertyId, char *name, const void *value,
                        const UA_DataType *type, UA_Boolean *fromServer) {
    UA_Server *server = tl->receiver->drv.server;
    UA_NodeId id = UA_NODEID_NUMERIC(0, propertyId);
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(server, id, &owner);
    if(res == UA_STATUSCODE_GOOD) {
        if(owner == UA_Server_getCurrentNodeOwner(server))
            return UA_STATUSCODE_GOOD;
        if(owner != server || !fromServer)
            return UA_Server_transferNodeOwnership(server, id, NULL);
        res = UA_Server_transferNodeOwnership(server, id, server);
        *fromServer = (res == UA_STATUSCODE_GOOD);
        return res;
    }
    if(res != UA_STATUSCODE_BADNODEIDUNKNOWN)
        return res;
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", name);
    attr.dataType = type->typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ;
    UA_Variant_setScalar(&attr.value, (void*)(uintptr_t)value, type);
    res = UA_Server_addVariableNode(server, id, tl->objectId, UA_NS0ID(HASPROPERTY),
                                    UA_QUALIFIEDNAME(0, name), UA_NS0ID(PROPERTYTYPE),
                                    attr, NULL, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_AccessRestrictionType restrictions = 0;
    if(UA_Server_readAccessRestrictions(server, tl->objectId, &restrictions) ==
       UA_STATUSCODE_GOOD && restrictions != 0)
        res = UA_Server_writeAccessRestrictions(server, id, restrictions);
    return res;
}

/* An idle TrustList is closed after the ActivityTimeout, the Property shows
 * it. Without a timeout, the Property is removed again. */
static UA_StatusCode
gdsTrustListSetActivityTimeout(UA_GDSTrustList *tl, size_t index,
                               UA_Double timeout) {
    UA_Server *server = tl->receiver->drv.server;
    UA_NodeId id = UA_NODEID_NUMERIC(0, gdsTrustListNodes[index].activityTimeoutId);
    if(timeout == 0.0)
        return driverDeleteNode(&tl->receiver->drv, id);
    UA_StatusCode res = gdsTrustListAddProperty(tl, id.identifier.numeric,
                                              "ActivityTimeout", &timeout,
                                              &UA_TYPES[UA_TYPES_DURATION],
                                              &tl->serverActivityTimeout);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    UA_Variant value;
    UA_Variant_setScalar(&value, &timeout, &UA_TYPES[UA_TYPES_DURATION]);
    return UA_Server_writeValue(server, id, value);
}

/* The child is registered but hasn't started yet. Remember which standard
 * nodes came from the server, including any pre-existing optional Properties. */
static UA_StatusCode
gdsTrustListPrepareFile(UA_GDSTrustList *tl, size_t index) {
    UA_Server *server = tl->receiver->drv.server;
    const UA_UInt32 *ids = gdsTrustListNodes[index].fileNodes;
    for(size_t i = 0; i < GDS_FILE_NODES; i++) {
        UA_NodeId id = UA_NODEID_NUMERIC(0, ids[i]);
        if(i >= GDS_FILE_LASTMODIFIED) {
            const void *owner;
            UA_StatusCode res = UA_Server_getNodeOwner(server, id, &owner);
            if(res == UA_STATUSCODE_BADNODEIDUNKNOWN ||
               (res == UA_STATUSCODE_GOOD && !owner))
                continue; /* Create or capture optional Properties below. */
            if(res != UA_STATUSCODE_GOOD)
                return res;
        }
        UA_StatusCode res = UA_Server_transferNodeOwnership(server, id, server);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        tl->serverNodes |= (UA_Byte)(1u << i);
    }

    UA_StatusCode res =
        gdsTrustListAddProperty(tl, ids[GDS_FILE_LASTMODIFIED], "LastModifiedTime",
                                &tl->lastUpdateTime, &UA_TYPES[UA_TYPES_DATETIME], NULL);
    UA_UInt32 maxLength = 0;
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListAddProperty(tl, ids[GDS_FILE_MAXLENGTH],
                                      "MaxByteStringLength", &maxLength,
                                      &UA_TYPES[UA_TYPES_UINT32], NULL);
    return res;
}

/* Also handles partial startup. Leave nodes transferred to a third owner
 * alone. A failed start may not have reached FileTransfer's Property setup. */
static UA_StatusCode
gdsTrustListReleaseFile(UA_GDSTrustList *tl, size_t index) {
    UA_Server *server = tl->receiver->drv.server;
    const UA_UInt32 *ids = gdsTrustListNodes[index].fileNodes;
    for(size_t i = 0; i < GDS_FILE_NODES; i++) {
        if(!(tl->serverNodes & (1u << i)))
            continue;
        UA_NodeId id = UA_NODEID_NUMERIC(0, ids[i]);
        UA_StatusCode res = UA_Server_transferNodeOwnership(server, id, tl->driver);
        if(res != UA_STATUSCODE_GOOD && res != UA_STATUSCODE_BADNODEIDUNKNOWN &&
           res != UA_STATUSCODE_BADINVALIDSTATE)
            return res;
    }
    UA_StatusCode res =
        driverDeleteNode(tl->driver, UA_NODEID_NUMERIC(0, ids[GDS_FILE_MAXLENGTH]));
    if(res == UA_STATUSCODE_GOOD)
        res = driverDeleteNode(tl->driver, UA_NODEID_NUMERIC(0, ids[GDS_FILE_LASTMODIFIED]));
    if(res == UA_STATUSCODE_GOOD)
        tl->serverNodes = 0;
    return res;
}

static UA_StatusCode
gdsTrustListStartDriver(UA_GDSTrustList *tl, size_t index, UA_Double timeout) {
    UA_Server *server = tl->receiver->drv.server;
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
    UA_StatusCode res = UA_FileTransferDriver_newFile(server, &backend, UA_STRING_NULL,
                                                       &description, NULL, &drv);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* A TrustList up to MaxTrustListSize fits into one Write */
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    if(sc->maxTrustListSize > GDS_TRUSTLIST_READLENGTH_DEFAULT)
        res = UA_KeyValueMap_setScalar(&drv->params, UA_QUALIFIEDNAME(0, "max-read-length"),
                                       &sc->maxTrustListSize, &UA_TYPES[UA_TYPES_UINT32]);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_KeyValueMap_setScalar(&drv->params, UA_QUALIFIEDNAME(0, "activity-timeout"),
                                       &timeout, &UA_TYPES[UA_TYPES_DOUBLE]);
    tl->driver = drv; /* stopTrustLists also cleans up a failed registration. */
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* On a running server addDriver would start the driver immediately.
     * Register first so it can own the nodes before its first start. */
    UA_StatusCode (*start)(UA_Driver*) = drv->start;
    drv->start = NULL;
    res = UA_Server_addDriver(server, drv);
    drv->start = start;
    if(res == UA_STATUSCODE_GOOD)
        UA_DRIVER_WITH_OWNER(server, drv, res, gdsTrustListPrepareFile(tl, index));
    if(res == UA_STATUSCODE_GOOD)
        res = drv->start(drv);
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListSetActivityTimeout(tl, index, timeout);
    return res;
}

UA_StatusCode
UA_GDSReceiver_startTrustLists(UA_GDSReceiverContext *ctx) {
    /* Retry release of a child left by a failed stop before replacing it. */
    for(size_t i = 0; i < UA_GDSRECEIVER_TRUSTLISTS; i++) {
        UA_GDSTrustList *tl = &ctx->trustLists[i];
        if(tl->driver || tl->serverActivityTimeout) {
            UA_StatusCode res = UA_GDSReceiver_stopTrustLists(ctx);
            if(res != UA_STATUSCODE_GOOD)
                return res;
            break;
        }
    }
    UA_Double timeout = GDS_TRUSTLIST_ACTIVITYTIMEOUT_DEFAULT;
    const UA_Variant *param =
        UA_KeyValueMap_get(&ctx->drv.params, UA_QUALIFIEDNAME(0, "activity-timeout"));
    if(param) {
        if(!UA_Variant_hasScalarType(param, &UA_TYPES[UA_TYPES_DOUBLE]))
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        timeout = *(const UA_Double*)param->data;
    }
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < UA_GDSRECEIVER_TRUSTLISTS && res == UA_STATUSCODE_GOOD; i++)
        UA_DRIVER_WITH_OWNER(ctx->drv.server, &ctx->drv, res,
            gdsTrustListStartDriver(&ctx->trustLists[i], i, timeout));
    if(res != UA_STATUSCODE_GOOD)
        UA_GDSReceiver_stopTrustLists(ctx);
    return res;
}

/* The file transfer drivers were added after the receiver and are before it in
 * the list of the server. Removing them during the stop of the receiver keeps
 * the iteration of the server over the drivers intact. */
UA_StatusCode
UA_GDSReceiver_stopTrustLists(UA_GDSReceiverContext *ctx) {
    UA_Server *server = ctx->drv.server;
    if(!server)
        return UA_STATUSCODE_GOOD;
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    el->lock(el);
    UA_StatusCode result = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < UA_GDSRECEIVER_TRUSTLISTS; i++) {
        UA_GDSTrustList *tl = &ctx->trustLists[i];
        UA_Driver *drv = tl->driver;
        if(drv) {
            if(drv->state != UA_LIFECYCLESTATE_STOPPED)
                drv->stop(drv);
            UA_StatusCode res = UA_STATUSCODE_GOOD;
            if(tl->serverNodes)
                UA_DRIVER_WITH_OWNER(server, server, res, gdsTrustListReleaseFile(tl, i));
            if(res == UA_STATUSCODE_GOOD) {
                res = UA_Server_removeDriver(server, drv);
                if(res == UA_STATUSCODE_GOOD || res == UA_STATUSCODE_BADNOTFOUND)
                    res = drv->free(drv);
            }
            if(res != UA_STATUSCODE_GOOD) {
                result = res;
                continue;
            }
            tl->driver = NULL;
        }
        /* ActivityTimeout belongs to the receiver. */
        UA_NodeId id = UA_NODEID_NUMERIC(0, gdsTrustListNodes[i].activityTimeoutId);
        UA_StatusCode res;
        if(tl->serverActivityTimeout) {
            UA_Double zero = 0;
            UA_Variant value;
            UA_Variant_setScalar(&value, &zero, &UA_TYPES[UA_TYPES_DURATION]);
            UA_DRIVER_WITH_OWNER(server, server, res, returnServerVariable(ctx, id, value));
            if(res == UA_STATUSCODE_GOOD)
                tl->serverActivityTimeout = false;
        } else {
            res = driverDeleteNode(&ctx->drv, id);
        }
        if(res != UA_STATUSCODE_GOOD)
            result = res;
    }
    el->unlock(el);
    return result;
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
