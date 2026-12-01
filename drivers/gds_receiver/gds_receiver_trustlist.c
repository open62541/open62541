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
 * Properties have standard NodeIds. The Namespace Zero nodeset leaves them
 * out, so the receiver adds them with these NodeIds. */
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
        tl->propertyIds.lastUpdateTime =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].lastUpdateTimeId);
        tl->propertyIds.lastModifiedTime =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].lastModifiedTimeId);
        tl->propertyIds.maxByteStringLength =
            UA_NODEID_NUMERIC(0, serverTrustListNodes[i].maxByteStringLengthId);
        tl->propertyIds.activityTimeout =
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
        return UA_GDSManagedApplication_getTrustList(
            tl->receiver->drv.server, tl->application,
            UA_GDSTrustList_groupIndex(tl), trustList);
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

UA_Boolean
UA_GDSTrustList_inTransaction(const UA_GDSTrustList *tl) {
    const UA_GDSTransaction *transaction = &tl->receiver->transaction;
    if(transaction->state != UA_GDSTRANSACTIONSTATE_PENDING)
        return false;
    /* Opening for writing starts or continues the transaction */
    UA_GDSTrustListHandle *h;
    LIST_FOREACH(h, &tl->handles, entry) {
        if(h->mode != UA_OPENFILEMODE_READ)
            return true;
    }
    for(size_t i = 0; i < transaction->certGroupSize; i++) {
        if(UA_NodeId_equal(&transaction->certGroups[i].certificateGroupId,
                           &tl->certificateGroupId))
            return true;
    }
    return false;
}

static void
gdsTrustListRemoveHandle(UA_GDSTrustList *tl, UA_GDSTrustListHandle *h) {
    LIST_REMOVE(h, entry);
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

UA_Boolean
UA_GDSTrustList_hasApplicationPurpose(const UA_GDSTrustList *tl) {
    UA_Server *server = tl->receiver->drv.server;
    if(tl->application)
        return UA_GDSManagedApplication_hasApplicationPurpose(
            server, tl->application, UA_GDSTrustList_groupIndex(tl));
    /* Of the ServerConfiguration, only the DefaultApplicationGroup */
    return tl->certGroup == &UA_Server_getConfig(server)->secureChannelPKI;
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

    /* A TrustList that is part of the transaction cannot be read. The other
     * TrustLists stay readable (Part 12, 7.8.2.2). Only an Open for writing
     * from the Session of the transaction continues it, unless ApplyChanges
     * is already queued. The TrustList must belong to the Object of the
     * transaction. */
    UA_GDSTransaction *transaction = &ctx->transaction;
    if(mode == UA_OPENFILEMODE_READ) {
        if(UA_GDSTrustList_inTransaction(tl))
            return UA_STATUSCODE_BADTRANSACTIONPENDING;
    } else if(transaction->state == UA_GDSTRANSACTIONSTATE_PENDING &&
              (transaction->applyChangesQueued ||
               !UA_NodeId_equal(&transaction->sessionId, sessionId) ||
               transaction->application != tl->application)) {
        return UA_STATUSCODE_BADTRANSACTIONPENDING;
    }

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

/* The FileType nodes of a TrustList Object that its file transfer driver
 * manages. The receiver manages LastUpdateTime and ActivityTimeout. */
enum {
    GDS_FILE_OBJECT, GDS_FILE_SIZE, GDS_FILE_WRITABLE, GDS_FILE_USERWRITABLE,
    GDS_FILE_OPENCOUNT, GDS_FILE_LASTMODIFIED, GDS_FILE_MAXLENGTH, GDS_FILE_MIMETYPE,
    GDS_FILE_NODES
};

static const char *gdsFilePropertyNames[GDS_FILE_NODES] = {
    NULL, "Size", "Writable", "UserWritable", "OpenCount", NULL, NULL, "MimeType"
};

/* The NodeId of a FileType node of the TrustList Object. The receiver keeps
 * the NodeIds of the optional Properties that it adds. Returns
 * Bad_NodeIdUnknown if the Object has no such Property. */
static UA_StatusCode
gdsTrustListFileNode(const UA_GDSTrustList *tl, size_t index, UA_NodeId *id) {
    if(index == GDS_FILE_OBJECT)
        return UA_NodeId_copy(&tl->objectId, id);
    if(index == GDS_FILE_LASTMODIFIED)
        return UA_NodeId_copy(&tl->propertyIds.lastModifiedTime, id);
    if(index == GDS_FILE_MAXLENGTH)
        return UA_NodeId_copy(&tl->propertyIds.maxByteStringLength, id);
    UA_QualifiedName name =
        UA_QUALIFIEDNAME(0, (char*)(uintptr_t)gdsFilePropertyNames[index]);
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(tl->receiver->drv.server,
                                             tl->objectId, 1, &name);
    UA_StatusCode res = UA_STATUSCODE_BADNODEIDUNKNOWN;
    if(bpr.statusCode == UA_STATUSCODE_GOOD && bpr.targetsSize > 0)
        res = UA_NodeId_copy(&bpr.targets[0].targetId.nodeId, id);
    UA_BrowsePathResult_clear(&bpr);
    return res;
}

/* Add an optional FileType Property to the TrustList Object. An existing
 * node with the NodeId is used: one of the current owner, one captured from
 * the application or, with fromServer, one transferred from the server. */
static UA_StatusCode
gdsTrustListAddProperty(UA_GDSTrustList *tl, UA_NodeId *id, char *name,
                        const UA_Variant *value, UA_Boolean *fromServer) {
    UA_Server *server = tl->receiver->drv.server;
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(server, *id, &owner);
    if(res == UA_STATUSCODE_BADNODEIDUNKNOWN)
        return UA_GDSReceiver_addProperty(server, &tl->objectId, id, name,
                                          value, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(owner == UA_Server_getCurrentNodeOwner(server))
        return UA_STATUSCODE_GOOD;
    if(owner != server || !fromServer)
        return UA_Server_transferNodeOwnership(server, *id, NULL);
    res = UA_Server_transferNodeOwnership(server, *id, server);
    *fromServer = (res == UA_STATUSCODE_GOOD);
    return res;
}

/* An idle TrustList is closed after the ActivityTimeout, the Property shows
 * it. Without a timeout, the Property is removed again. Called with the
 * receiver as current owner. */
static UA_StatusCode
gdsTrustListSetActivityTimeout(UA_GDSTrustList *tl, UA_Double timeout) {
    UA_Server *server = tl->receiver->drv.server;
    if(timeout == 0.0)
        return driverDeleteNode(&tl->receiver->drv, tl->propertyIds.activityTimeout);
    UA_Variant value;
    UA_Variant_setScalar(&value, &timeout, &UA_TYPES[UA_TYPES_DURATION]);
    UA_StatusCode res = gdsTrustListAddProperty(tl, &tl->propertyIds.activityTimeout,
                                              "ActivityTimeout", &value,
                                              &tl->serverActivityTimeout);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return UA_Server_writeValue(server, tl->propertyIds.activityTimeout, value);
}

/* The driver is registered but hasn't started yet. Transfer the nodes of the
 * owner of the TrustList Object to the driver, including pre-existing optional
 * Properties. Called with the driver as current owner. */
static UA_StatusCode
gdsTrustListPrepareFile(UA_GDSTrustList *tl) {
    UA_Server *server = tl->receiver->drv.server;
    UA_StatusCode res = UA_Server_getNodeOwner(server, tl->objectId, &tl->fileOwner);
    for(size_t i = 0; i < GDS_FILE_NODES && res == UA_STATUSCODE_GOOD; i++) {
        UA_NodeId id;
        res = gdsTrustListFileNode(tl, i, &id);
        if(res == UA_STATUSCODE_GOOD && i >= GDS_FILE_LASTMODIFIED) {
            const void *owner;
            res = UA_Server_getNodeOwner(server, id, &owner);
            if(res == UA_STATUSCODE_GOOD && !owner && tl->fileOwner) {
                UA_NodeId_clear(&id);
                continue; /* Capture optional Properties below. */
            }
        }
        if(res == UA_STATUSCODE_BADNODEIDUNKNOWN && i >= GDS_FILE_LASTMODIFIED) {
            res = UA_STATUSCODE_GOOD;
            continue; /* Create optional Properties below. */
        }
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Server_transferNodeOwnership(server, id, tl->fileOwner);
        if(res == UA_STATUSCODE_GOOD)
            tl->fileNodes |= (UA_Byte)(1u << i);
        UA_NodeId_clear(&id);
    }

    UA_DateTime lastModified = tl->lastUpdateTime;
    UA_UInt32 maxLength = 0;
    UA_Variant value;
    UA_Variant_setScalar(&value, &lastModified, &UA_TYPES[UA_TYPES_DATETIME]);
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListAddProperty(tl, &tl->propertyIds.lastModifiedTime,
                                      "LastModifiedTime", &value, NULL);
    UA_Variant_setScalar(&value, &maxLength, &UA_TYPES[UA_TYPES_UINT32]);
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListAddProperty(tl, &tl->propertyIds.maxByteStringLength,
                                      "MaxByteStringLength", &value, NULL);
    return res;
}

/* Also handles partial startup. Leave nodes transferred to a third owner
 * alone. A failed start may not have reached FileTransfer's Property setup.
 * Called with fileOwner as current owner. */
static UA_StatusCode
gdsTrustListReleaseFile(UA_GDSTrustList *tl) {
    UA_Server *server = tl->receiver->drv.server;
    for(size_t i = 0; i < GDS_FILE_NODES; i++) {
        if(!(tl->fileNodes & (1u << i)))
            continue;
        UA_NodeId id;
        UA_StatusCode res = gdsTrustListFileNode(tl, i, &id);
        if(res == UA_STATUSCODE_GOOD) {
            res = UA_Server_transferNodeOwnership(server, id, tl->driver);
            UA_NodeId_clear(&id);
        }
        if(res != UA_STATUSCODE_GOOD && res != UA_STATUSCODE_BADNODEIDUNKNOWN &&
           res != UA_STATUSCODE_BADINVALIDSTATE)
            return res;
    }
    UA_StatusCode res = driverDeleteNode(tl->driver, tl->propertyIds.maxByteStringLength);
    if(res == UA_STATUSCODE_GOOD)
        res = driverDeleteNode(tl->driver, tl->propertyIds.lastModifiedTime);
    if(res == UA_STATUSCODE_GOOD)
        tl->fileNodes = 0;
    return res;
}

/* Called with the receiver as current owner */
static UA_StatusCode
gdsTrustListStartDriver(UA_GDSTrustList *tl, UA_Double timeout) {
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
    /* A TrustList up to the maximum size fits into one Write */
    UA_UInt32 maxSize = UA_GDSTrustList_maxSize(tl);
    if(maxSize > GDS_TRUSTLIST_READLENGTH_DEFAULT)
        res = UA_KeyValueMap_setScalar(&drv->params, UA_QUALIFIEDNAME(0, "max-read-length"),
                                       &maxSize, &UA_TYPES[UA_TYPES_UINT32]);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_KeyValueMap_setScalar(&drv->params, UA_QUALIFIEDNAME(0, "activity-timeout"),
                                       &timeout, &UA_TYPES[UA_TYPES_DOUBLE]);
    /* UA_GDSTrustList_stop also cleans up a failed registration. */
    tl->driver = drv;
    LIST_INSERT_HEAD(&tl->receiver->trustLists, tl, pointers);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* On a running server addDriver would start the driver immediately.
     * Register first so it can own the nodes before its first start. */
    UA_StatusCode (*start)(UA_Driver*) = drv->start;
    drv->start = NULL;
    res = UA_Server_addDriver(server, drv);
    drv->start = start;
    if(res == UA_STATUSCODE_GOOD)
        UA_DRIVER_WITH_OWNER(server, drv, res, gdsTrustListPrepareFile(tl));
    if(res == UA_STATUSCODE_GOOD)
        res = drv->start(drv);
    if(res == UA_STATUSCODE_GOOD)
        res = gdsTrustListSetActivityTimeout(tl, timeout);
    return res;
}

UA_StatusCode
UA_GDSTrustList_start(UA_GDSTrustList *tl, UA_Double activityTimeout) {
    UA_StatusCode res;
    UA_DRIVER_WITH_OWNER(tl->receiver->drv.server, &tl->receiver->drv, res,
                         gdsTrustListStartDriver(tl, activityTimeout));
    if(res != UA_STATUSCODE_GOOD)
        UA_GDSTrustList_stop(tl);
    return res;
}

/* The file transfer driver was added after the receiver and is before it in
 * the list of the server. Removing it during the stop of the receiver keeps
 * the iteration of the server over the drivers intact. Freeing the driver
 * removes the TrustList from the served TrustLists. */
UA_StatusCode
UA_GDSTrustList_stop(UA_GDSTrustList *tl) {
    UA_GDSReceiverContext *ctx = tl->receiver;
    UA_Server *server = ctx->drv.server;
    if(!server)
        return UA_STATUSCODE_GOOD;
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    el->lock(el);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_Driver *drv = tl->driver;
    if(drv) {
        if(drv->state != UA_LIFECYCLESTATE_STOPPED)
            drv->stop(drv);
        if(tl->fileNodes)
            UA_DRIVER_WITH_OWNER(server, tl->fileOwner, res, gdsTrustListReleaseFile(tl));
        /* The nodes of a managed application are removed with its Object.
         * Its TrustList is freed in any case. */
        if(res != UA_STATUSCODE_GOOD && tl->application) {
            UA_LOG_WARNING(UA_Server_getConfig(server)->logging, UA_LOGCATEGORY_SERVER,
                           "Could not return the TrustList %N of a managed "
                           "application (%s)", tl->objectId, UA_StatusCode_name(res));
            res = UA_STATUSCODE_GOOD;
        }
        if(res == UA_STATUSCODE_GOOD) {
            res = UA_Server_removeDriver(server, drv);
            if(res == UA_STATUSCODE_GOOD || res == UA_STATUSCODE_BADNOTFOUND)
                res = drv->free(drv);
        }
        if(res != UA_STATUSCODE_GOOD) {
            el->unlock(el);
            return res;
        }
        /* The backend is cleared when the driver is freed */
        if(tl->driver) {
            LIST_REMOVE(tl, pointers);
            tl->driver = NULL;
        }
    }

    /* ActivityTimeout belongs to the receiver. */
    if(tl->serverActivityTimeout) {
        UA_Double zero = 0;
        UA_Variant value;
        UA_Variant_setScalar(&value, &zero, &UA_TYPES[UA_TYPES_DURATION]);
        UA_DRIVER_WITH_OWNER(server, server, res,
                             returnServerVariable(ctx, tl->propertyIds.activityTimeout, value));
        if(res == UA_STATUSCODE_GOOD)
            tl->serverActivityTimeout = false;
    } else {
        res = driverDeleteNode(&ctx->drv, tl->propertyIds.activityTimeout);
    }
    el->unlock(el);
    return res;
}

UA_StatusCode
UA_GDSReceiver_startTrustLists(UA_GDSReceiverContext *ctx) {
    /* Retry release of a child left by a failed stop before replacing it. */
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        UA_GDSTrustList *tl = &ctx->serverTrustLists[i];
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
    ctx->activityTimeout = timeout;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS &&
            res == UA_STATUSCODE_GOOD; i++) {
        UA_GDSTrustList *tl = &ctx->serverTrustLists[i];
        tl->certGroup = getCertGroup(ctx->drv.server, &tl->objectId);
        res = UA_GDSTrustList_start(tl, timeout);
    }
    if(res != UA_STATUSCODE_GOOD)
        UA_GDSReceiver_stopTrustLists(ctx);
    return res;
}

UA_StatusCode
UA_GDSReceiver_stopTrustLists(UA_GDSReceiverContext *ctx) {
    UA_StatusCode result = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < UA_GDSRECEIVER_SERVERTRUSTLISTS; i++) {
        UA_StatusCode res = UA_GDSTrustList_stop(&ctx->serverTrustLists[i]);
        if(res != UA_STATUSCODE_GOOD)
            result = res;
    }
    return result;
}

/**************************************
 * TrustListType Methods
 **************************************/

/* OpenWithMasks opens the TrustList for reading with a snapshot of the lists
 * in the masks (Part 12, 7.8.2.3). A TrustList that is part of the
 * transaction is refused before the file locking, which would refuse a
 * TrustList open for writing with Bad_NotReadable. */
UA_StatusCode
UA_GDSReceiver_openTrustListWithMask(UA_GDSReceiverContext *ctx, UA_GDSTrustList *tl,
                                    const UA_NodeId *sessionId, void *sessionContext,
                                    UA_UInt32 mask, UA_Variant *output) {
    if(UA_GDSTrustList_inTransaction(tl))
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
