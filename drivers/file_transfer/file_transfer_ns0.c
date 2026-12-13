/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "file_transfer_internal.h"
#include <open62541/plugin/nodestore.h>

static UA_StatusCode
getChildId(UA_Server *server, const UA_NodeId parent, const char *name,
            UA_NodeId *out) {
    UA_QualifiedName qn = UA_QUALIFIEDNAME(0, (char*)(uintptr_t)name);
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server, parent, 1, &qn);
    if(bpr.statusCode != UA_STATUSCODE_GOOD || bpr.targetsSize < 1) {
        UA_BrowsePathResult_clear(&bpr);
        return UA_STATUSCODE_BADNOTFOUND;
    }
    UA_StatusCode res = UA_NodeId_copy(&bpr.targets[0].targetId.nodeId, out);
    UA_BrowsePathResult_clear(&bpr);
    return res;
}

FileTransferDriver *
findEntryOwner(UA_Server *server, const UA_NodeId *objectId) {
    for(UA_Driver *drv = UA_Server_getDrivers(server); drv; drv = drv->next) {
        if(isFileTransferDriver(drv) &&
           findFTEntry((FileTransferDriver*)drv, objectId))
            return (FileTransferDriver*)drv;
    }
    return NULL;
}

FTEntry *
resolveFTEntry(UA_Server *server, const UA_NodeId *objectId) {
    const void *owner;
    if(UA_Server_getNodeOwner(server, *objectId, &owner) != UA_STATUSCODE_GOOD || !owner)
        return NULL;
    for(UA_Driver *drv = UA_Server_getDrivers(server); drv; drv = drv->next) {
        if(owner == drv && isFileTransferDriver(drv) &&
           drv->state == UA_LIFECYCLESTATE_STARTED)
            return findFTEntry((FileTransferDriver*)drv, objectId);
    }
    return NULL;
}

FTEntry *
findFTEntry(FileTransferDriver *ftd, const UA_NodeId *nodeId) {
    return ZIP_FIND(FTEntriesById, &ftd->entriesByNodeId, nodeId);
}

static void
removeFTEntry(FileTransferDriver *ftd, FTEntry *node) {
    UA_assert(!ZIP_ROOT(&node->children));
    UA_assert(node->subtreeHandleCount == 0);
    if(node->parent)
        ZIP_REMOVE(FTChildrenByName, &node->parent->children, node);
    ZIP_REMOVE(FTEntriesById, &ftd->entriesByNodeId, node);
    ftd->entryCount--;
    if(node->transfer) {
        UA_NodeId_clear(&node->transfer->sessionId);
        UA_Variant_clear(&node->transfer->generateOptions);
        UA_free(node->transfer);
    }
    if(ftd->root == node)
        ftd->root = NULL;
    UA_NodeId_clear(&node->nodeId);
    UA_String_clear(&node->path);
    UA_free(node);
}

#define UA_FTMETHODS_SIZE(methods) (sizeof(methods) / sizeof(methods[0]))
#define UA_FTMETHODS_MAX 16 /* Methods installed in one call */

typedef struct {
    const FTMethod *methods;
    size_t size;
} FTMethodTable;

typedef struct {
    UA_NodeId id;
    UA_MethodCallback callback;
    UA_NodeLockMask locks;
} FTMethodSnapshot;

/* File Methods can be shared. Keep their context lock and leave a callback
 * replaced by the application in place when releasing the Method. */
static UA_StatusCode
setFileMethodCallback(UA_Server *server, UA_NodeId id, UA_MethodCallback callback,
                      UA_Boolean install, FTMethodSnapshot *previous) {
    previous->id = id;
    UA_StatusCode res = UA_Server_getMethodNodeCallback(server, id, &previous->callback);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = UA_Server_getNodeLocks(server, id, &previous->locks);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    if(!install) {
        if(previous->callback != callback)
            return UA_STATUSCODE_GOOD;
        res = UA_Server_setNodeLocks(server, id, previous->locks & ~UA_NODELOCK_CALLBACKS);
        if(res == UA_STATUSCODE_GOOD) {
            res = UA_Server_setMethodNodeCallback(server, id, NULL);
            if(res != UA_STATUSCODE_GOOD)
                UA_Server_setNodeLocks(server, id, previous->locks);
        }
        return res;
    }

    if(previous->callback != callback) {
        res = UA_Server_setMethodNodeCallback(server, id, callback);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    res = UA_Server_setNodeLocks(server, id, previous->locks | UA_NODELOCK_CALLBACKS);
    if(res != UA_STATUSCODE_GOOD && previous->callback != callback)
        UA_Server_setMethodNodeCallback(server, id, previous->callback);
    return res;
}

/* Subtype declarations and copies can belong to a different owner. */
static UA_StatusCode
setObjectMethod(UA_Server *server, UA_NodeId id, UA_MethodCallback callback, UA_Boolean install) {
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(server, id, &owner);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    FTMethodSnapshot previous;
    UA_DRIVER_WITH_OWNER(server, owner, res,
        setFileMethodCallback(server, id, callback, install, &previous));
    return res;
}

/* File and directory declarations are shared by all started drivers.
 * Temporary transfer declarations are shared by temporary drivers only. */
UA_StatusCode
setFileTransferMethods(FileTransferDriver *ftd, UA_Boolean install) {
    if(!install && !ftd->sharedMethods)
        return UA_STATUSCODE_GOOD;
    UA_Server *server = ftd->driver.server;
    static const FTMethodTable tables[] = {
        {fileTypeMethods, UA_FTMETHODS_SIZE(fileTypeMethods)},
        {fileDirectoryTypeMethods, UA_FTMETHODS_SIZE(fileDirectoryTypeMethods)},
        {temporaryFileTransferTypeMethods, UA_FTMETHODS_SIZE(temporaryFileTransferTypeMethods)}
    };
    size_t first = 0;
    size_t end = (ftd->root->kind == FT_ENTRY_TEMPORARY) ? 3 : 2;
    if(!install) {
        for(UA_Driver *other = UA_Server_getDrivers(server); other; other = other->next) {
            if(other == &ftd->driver || !isFileTransferDriver(other) ||
               other->state != UA_LIFECYCLESTATE_STARTED)
                continue;
            first = 2;
            if(((FileTransferDriver*)other)->root->kind == FT_ENTRY_TEMPORARY) {
                first = 3;
                break;
            }
        }
        if(first >= end) {
            ftd->sharedMethods = false;
            return UA_STATUSCODE_GOOD;
        }
    }

    FTMethodSnapshot changed[UA_FTMETHODS_MAX];
    size_t changedSize = 0;
    UA_StatusCode res = UA_Server_pushNodeOwner(server, server);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    for(size_t t = first; t < end && res == UA_STATUSCODE_GOOD; t++) {
        for(size_t i = 0; i < tables[t].size; i++) {
            const FTMethod *method = &tables[t].methods[i];
            UA_NodeId id = UA_NODEID_NUMERIC(0, method->methodId);
            UA_assert(changedSize < UA_FTMETHODS_MAX);
            res = setFileMethodCallback(server, id, method->callback, install, &changed[changedSize]);
            if(!install && res == UA_STATUSCODE_BADINVALIDSTATE)
                res = setObjectMethod(server, id, method->callback, false);
            if(!install && res == UA_STATUSCODE_BADNODEIDUNKNOWN)
                res = UA_STATUSCODE_GOOD;
            if(res != UA_STATUSCODE_GOOD)
                break;
            changedSize++;
        }
    }
    if(install && res != UA_STATUSCODE_GOOD) {
        for(size_t i = 0; i < changedSize; i++) {
            /* A locked callback was already in use by another driver. */
            if(!(changed[i].locks & UA_NODELOCK_CALLBACKS)) {
                UA_Server_setNodeLocks(server, changed[i].id, changed[i].locks);
                UA_Server_setMethodNodeCallback(server, changed[i].id, changed[i].callback);
            }
        }
    }
    if(res == UA_STATUSCODE_GOOD)
        ftd->sharedMethods = install;
    UA_Server_popNodeOwner(server);
    return res;
}

static const FTMethod *
entryMethods(const FTEntry *node, size_t *size) {
    if(node->kind == FT_ENTRY_TEMPORARY) {
        *size = UA_FTMETHODS_SIZE(temporaryFileTransferTypeMethods);
        return temporaryFileTransferTypeMethods;
    }
    if(node->kind == FT_ENTRY_STORAGE && node->isDirectory) {
        *size = UA_FTMETHODS_SIZE(fileDirectoryTypeMethods);
        return fileDirectoryTypeMethods;
    }
    *size = UA_FTMETHODS_SIZE(fileTypeMethods);
    return fileTypeMethods;
}

/* Subtype Method declarations can be shared across Objects and drivers.
 * Bound ids are cached, so releasing a binding needs no repeated browsing. */
static void *
entryUsesMethod(void *context, FTEntry *node) {
    if(!node->methods)
        return NULL;
    const UA_NodeId *methodId = (const UA_NodeId*)context;
    size_t count;
    entryMethods(node, &count);
    for(size_t i = 0; i < count; i++) {
        if(UA_NodeId_equal(&node->methods[i], methodId))
            return node;
    }
    return NULL;
}

static UA_Boolean
methodInUse(UA_Server *server, const UA_NodeId *methodId) {
    for(UA_Driver *drv = UA_Server_getDrivers(server); drv; drv = drv->next) {
        if(isFileTransferDriver(drv) &&
           ZIP_ITER(FTEntriesById, &((FileTransferDriver*)drv)->entriesByNodeId,
                    entryUsesMethod, (void*)(uintptr_t)methodId))
            return true;
    }
    return false;
}

UA_StatusCode
captureFileObject(UA_Server *server, FTEntry *node) {
    const void *owner;
    UA_StatusCode res = UA_Server_getNodeOwner(server, node->nodeId, &owner);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(owner == &node->driver->driver)
        return UA_STATUSCODE_GOOD;
    return UA_Server_transferNodeOwnership(server, node->nodeId, NULL);
}

UA_StatusCode
bindObjectMethods(UA_Server *server, FTEntry *node) {
    if(node->driver->driver.state != UA_LIFECYCLESTATE_STARTED || node->methodsBound)
        return UA_STATUSCODE_GOOD;
    if(node->methods) {
        UA_StatusCode res = unbindObjectMethods(server, node);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    node->methodsBound = true;
    size_t count;
    const FTMethod *methods = entryMethods(node, &count);
    for(size_t i = 0; i < count; i++) {
        UA_NodeId id = UA_NODEID_NULL;
        UA_StatusCode res = getChildId(server, node->nodeId, methods[i].name, &id);
        if(res == UA_STATUSCODE_BADNOTFOUND)
            continue;
        UA_NodeId typeId = UA_NODEID_NUMERIC(0, methods[i].methodId);
        if(res == UA_STATUSCODE_GOOD && !UA_NodeId_equal(&id, &typeId)) {
            /* Standard declarations are bound once for all drivers. Allocate
             * per-Object storage only for copied or subtype Methods. */
            if(!node->methods)
                node->methods = (UA_NodeId*)UA_calloc(count, sizeof(UA_NodeId));
            if(!node->methods) {
                res = UA_STATUSCODE_BADOUTOFMEMORY;
            } else {
                res = setObjectMethod(server, id, methods[i].callback, true);
                if(res == UA_STATUSCODE_GOOD) {
                    node->methods[i] = id;
                    id = UA_NODEID_NULL;
                }
            }
        }
        UA_NodeId_clear(&id);
        if(res != UA_STATUSCODE_GOOD) {
            unbindObjectMethods(server, node);
            return res;
        }
    }
    return UA_STATUSCODE_GOOD;
}

UA_StatusCode
unbindObjectMethods(UA_Server *server, FTEntry *node) {
    node->methodsBound = false;
    if(!node->methods)
        return UA_STATUSCODE_GOOD;
    UA_NodeId *ids = node->methods;
    node->methods = NULL;
    size_t count;
    const FTMethod *methods = entryMethods(node, &count);
    for(size_t i = 0; i < count; i++) {
        if(!UA_NodeId_isNull(&ids[i]) && !methodInUse(server, &ids[i])) {
            UA_StatusCode res = setObjectMethod(server, ids[i], methods[i].callback, false);
            if(res != UA_STATUSCODE_GOOD && res != UA_STATUSCODE_BADNODEIDUNKNOWN) {
                node->methods = ids;
                return res;
            }
        }
        UA_NodeId_clear(&ids[i]);
    }
    UA_free(ids);
    return UA_STATUSCODE_GOOD;
}

FTEntry *
newFTEntry(FileTransferDriver *ftd, FTEntry *parent, const UA_NodeId nodeId,
          const UA_String path, UA_Boolean isDirectory) {
    FTEntry *node = (FTEntry*)UA_calloc(1, sizeof(FTEntry));
    if(!node)
        return NULL;
    if(UA_NodeId_copy(&nodeId, &node->nodeId) != UA_STATUSCODE_GOOD ||
       UA_String_copy(&path, &node->path) != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&node->nodeId);
        UA_String_clear(&node->path);
        UA_free(node);
        return NULL;
    }
    node->driver = ftd;
    node->isDirectory = isDirectory;
    node->parent = parent;
    node->name = pathLastSegment(node->path);
    ZIP_INIT(&node->children);
    if(parent)
        ZIP_INSERT(FTChildrenByName, &parent->children, node);
    ZIP_INSERT(FTEntriesById, &ftd->entriesByNodeId, node);
    ftd->entryCount++;
    return node;
}

/* Both ObjectType and DataType validation follow inverse HasSubtype links. */
static UA_StatusCode
hasSupertype(UA_Server *server, const UA_NodeId type, const UA_NodeId base,
             UA_NodeClass nodeClass, UA_Boolean *found) {
    *found = UA_NodeId_equal(&type, &base);
    if(*found)
        return UA_STATUSCODE_GOOD;
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = type;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = UA_NS0ID(HASSUBTYPE);
    bd.nodeClassMask = nodeClass;
    size_t count = 0;
    UA_ExpandedNodeId *types = NULL;
    UA_StatusCode res = UA_Server_browseRecursive(server, &bd, &count, &types);
    for(size_t i = 0; i < count; i++) {
        if(UA_ExpandedNodeId_isLocal(&types[i]) &&
           UA_NodeId_equal(&types[i].nodeId, &base)) {
            *found = true;
            break;
        }
    }
    UA_Array_delete(types, count, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    return res;
}

UA_StatusCode
checkFileTransferType(UA_Server *server, const UA_NodeId typeDefinition,
                      const UA_NodeId base) {
    UA_Boolean found;
    UA_StatusCode res = hasSupertype(server, typeDefinition, base,
                                      UA_NODECLASS_OBJECTTYPE, &found);
    return (res == UA_STATUSCODE_GOOD && !found) ?
        UA_STATUSCODE_BADTYPEDEFINITIONINVALID : res;
}

UA_StatusCode
checkFileTransferObject(UA_Server *server, const UA_NodeId nodeId,
                        const UA_NodeId base) {
    UA_NodeClass cls;
    UA_StatusCode res = UA_Server_readNodeClass(server, nodeId, &cls);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(cls != UA_NODECLASS_OBJECT)
        return UA_STATUSCODE_BADNODECLASSINVALID;
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = nodeId;
    bd.referenceTypeId = UA_NS0ID(HASTYPEDEFINITION);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    res = br.statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        res = UA_STATUSCODE_BADTYPEDEFINITIONINVALID;
        if(br.referencesSize == 1 && UA_ExpandedNodeId_isLocal(&br.references[0].nodeId))
            res = checkFileTransferType(server, br.references[0].nodeId.nodeId, base);
    }
    UA_BrowseResult_clear(&br);
    return res;
}

static UA_StatusCode
readScalar(const void *scalar, const UA_DataType *type,
           UA_Boolean includeSourceTimeStamp, UA_DataValue *value) {
    UA_StatusCode res = UA_Variant_setScalarCopy(&value->value, scalar, type);
    value->hasValue = (res == UA_STATUSCODE_GOOD);
    if(includeSourceTimeStamp) {
        value->hasSourceTimestamp = true;
        value->sourceTimestamp = UA_DateTime_now();
    }
    return res;
}

typedef enum {
    FT_FILEINFO_SIZE,
    FT_FILEINFO_LASTMODIFIED
} FTFileInfoField;

/* The Size, Writable and LastModifiedTime Properties are computed from the
 * backend on demand. They stay correct when the file changes behind the
 * server. Writable is the storage writability within the mount configuration
 * (Part 20, 4.2.1). */
static UA_StatusCode
readFileInfo(void *nodeContext, UA_Boolean includeSourceTimeStamp,
             FTFileInfoField field, UA_DataValue *value) {
    FTEntry *node = (FTEntry*)nodeContext;
    UA_FileTransferFileBackend *b = &node->driver->backend.file;
    UA_FileTransferFileInfo info;
    UA_StatusCode res = backendGetInfo(b, node->path, &info);
    if(res == UA_STATUSCODE_GOOD && field == FT_FILEINFO_SIZE && info.sizeUnknown)
        res = UA_STATUSCODE_BADNOTSUPPORTED;
    if(res != UA_STATUSCODE_GOOD) {
        value->hasStatus = true;
        value->status = res;
        return UA_STATUSCODE_GOOD;
    }
    if(field == FT_FILEINFO_SIZE)
        return readScalar(&info.size, &UA_TYPES[UA_TYPES_UINT64], includeSourceTimeStamp, value);
    return readScalar(&info.lastModified, &UA_TYPES[UA_TYPES_DATETIME],
                       includeSourceTimeStamp, value);
}

/* The Properties are scalars, an IndexRange selects nothing (Part 4, 7.27) */
static UA_StatusCode
readSizeCallback(UA_Server *server, const UA_NodeId *sessionId,
                 void *sessionContext, const UA_NodeId *nodeId,
                 void *nodeContext, UA_Boolean includeSourceTimeStamp,
                 const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    return readFileInfo(nodeContext, includeSourceTimeStamp, FT_FILEINFO_SIZE,
                        value);
}

static UA_StatusCode
readLastModifiedCallback(UA_Server *server, const UA_NodeId *sessionId,
                         void *sessionContext, const UA_NodeId *nodeId,
                         void *nodeContext, UA_Boolean includeSourceTimeStamp,
                         const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    return readFileInfo(nodeContext, includeSourceTimeStamp,
                        FT_FILEINFO_LASTMODIFIED, value);
}

/* These Properties read the authoritative state, including while stopped.
 * Open/Close and configuration changes need no separate Property writes. */
static UA_StatusCode
readOpenCountCallback(UA_Server *server, const UA_NodeId *sessionId,
                      void *sessionContext, const UA_NodeId *nodeId,
                      void *nodeContext, UA_Boolean includeSourceTimeStamp,
                      const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    FTEntry *node = (FTEntry*)nodeContext;
    UA_UInt16 count = (UA_UInt16)node->subtreeHandleCount;
    return readScalar(&count, &UA_TYPES[UA_TYPES_UINT16], includeSourceTimeStamp, value);
}

static UA_StatusCode
readMaxLengthCallback(UA_Server *server, const UA_NodeId *sessionId,
                      void *sessionContext, const UA_NodeId *nodeId,
                      void *nodeContext, UA_Boolean includeSourceTimeStamp,
                      const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    FTEntry *node = (FTEntry*)nodeContext;
    return readScalar(&node->driver->config.maxReadLength, &UA_TYPES[UA_TYPES_UINT32],
                       includeSourceTimeStamp, value);
}

static UA_StatusCode
readTimeoutCallback(UA_Server *server, const UA_NodeId *sessionId,
                    void *sessionContext, const UA_NodeId *nodeId,
                    void *nodeContext, UA_Boolean includeSourceTimeStamp,
                    const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    FTEntry *node = (FTEntry*)nodeContext;
    return readScalar(&node->driver->config.activityTimeout,
                      &UA_TYPES[UA_TYPES_DURATION], includeSourceTimeStamp, value);
}

static UA_StatusCode
readWritable(UA_Server *server, const UA_NodeId *sessionId, void *sessionContext,
              FTEntry *node, UA_Boolean includeSourceTimeStamp, UA_DataValue *value) {
    UA_FileAccessRights rights = 0;
    UA_StatusCode res =
        getFTAccessRights(server, node, sessionId, sessionContext, &rights);
    if(res != UA_STATUSCODE_GOOD) {
        value->hasStatus = true;
        value->status = res;
        return UA_STATUSCODE_GOOD;
    }
    UA_Boolean writable = (rights & UA_FILEACCESS_WRITE) != 0;
    return readScalar(&writable, &UA_TYPES[UA_TYPES_BOOLEAN], includeSourceTimeStamp, value);
}

static UA_StatusCode
readWritableCallback(UA_Server *server, const UA_NodeId *sessionId,
                     void *sessionContext, const UA_NodeId *nodeId,
                     void *nodeContext, UA_Boolean includeSourceTimeStamp,
                     const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    return readWritable(server, NULL, NULL, (FTEntry*)nodeContext,
                         includeSourceTimeStamp, value);
}

static UA_StatusCode
readUserWritableCallback(UA_Server *server, const UA_NodeId *sessionId,
                         void *sessionContext, const UA_NodeId *nodeId,
                         void *nodeContext, UA_Boolean includeSourceTimeStamp,
                         const UA_NumericRange *range, UA_DataValue *value) {
    if(range)
        return UA_STATUSCODE_BADINDEXRANGENODATA;
    return readWritable(server, sessionId, sessionContext, (FTEntry*)nodeContext,
                         includeSourceTimeStamp, value);
}

typedef struct FTProperty {
    UA_NodeId nodeId;
    UA_Boolean added;
    UA_NodeLockMask installed;
} FTProperty;

typedef struct {
    const char *name;
    UA_UInt16 typeIndex;
    UA_CallbackValueSource source;
    UA_Boolean optional;  /* Added to the Object when missing */
    UA_Boolean checkType; /* The Variable has to accept the value type */
} FTPropertyDesc;

static const FTPropertyDesc fileProperties[] = {
    {"Size", UA_TYPES_UINT64, {readSizeCallback, NULL}, false, false},
    {"Writable", UA_TYPES_BOOLEAN, {readWritableCallback, NULL}, false, false},
    {"UserWritable", UA_TYPES_BOOLEAN, {readUserWritableCallback, NULL}, false, false},
    {"OpenCount", UA_TYPES_UINT16, {readOpenCountCallback, NULL}, false, true},
    {"LastModifiedTime", UA_TYPES_DATETIME, {readLastModifiedCallback, NULL}, true, false},
    {"MaxByteStringLength", UA_TYPES_UINT32, {readMaxLengthCallback, NULL}, true, true},
    {"MimeType", UA_TYPES_STRING, {NULL, NULL}, true, false}
};

static const FTPropertyDesc temporaryProperties[1] = {
    {"ClientProcessingTimeout", UA_TYPES_DURATION, {readTimeoutCallback, NULL}, false, true}
};

static const FTPropertyDesc *
entryProperties(const FTEntry *node, size_t *size) {
    if(node->kind == FT_ENTRY_TEMPORARY) {
        *size = 1;
        return temporaryProperties;
    }
    *size = sizeof(fileProperties) / sizeof(fileProperties[0]);
    return fileProperties;
}

/* Installing a callback does not validate its result against the Variable's
 * attributes. Retain the validation previously performed by Property writes,
 * without invoking an application's old value source. */
static UA_StatusCode
checkScalarProperty(UA_Server *server, const UA_NodeId *nodeId,
                     const UA_DataType *type) {
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    const UA_Node *node = ns->getNode(ns, nodeId,
        UA_NODEATTRIBUTESMASK_DATATYPE | UA_NODEATTRIBUTESMASK_VALUERANK |
        UA_NODEATTRIBUTESMASK_ARRAYDIMENSIONS, UA_REFERENCETYPESET_NONE,
        UA_BROWSEDIRECTION_INVALID);
    if(!node)
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_StatusCode res = UA_STATUSCODE_BADNODECLASSINVALID;
    if(node->head.nodeClass != UA_NODECLASS_VARIABLE)
        goto cleanup;
    const UA_VariableNode *v = &node->variableNode;
    res = UA_STATUSCODE_BADTYPEMISMATCH;
    if(v->valueRank < UA_VALUERANK_SCALAR_OR_ONE_DIMENSION ||
       v->valueRank > UA_VALUERANK_SCALAR || v->arrayDimensionsSize != 0)
        goto cleanup;
    if(UA_NodeId_equal(&v->dataType, &type->typeId) || UA_NodeId_isNull(&v->dataType)) {
        res = UA_STATUSCODE_GOOD;
        goto cleanup;
    }

    /* Accept a supertype constraint or a subtype represented by this scalar
     * type, just as a normal Value write does. */
    UA_Boolean found;
    res = hasSupertype(server, type->typeId, v->dataType, UA_NODECLASS_DATATYPE, &found);
    if(res == UA_STATUSCODE_GOOD && !found)
        res = hasSupertype(server, v->dataType, type->typeId, UA_NODECLASS_DATATYPE, &found);
    if(res == UA_STATUSCODE_GOOD && !found)
        res = UA_STATUSCODE_BADTYPEMISMATCH;
 cleanup:
    ns->releaseNode(ns, node);
    return res;
}

static UA_StatusCode releaseFileNode(UA_Server *server, FTEntry *node, UA_Boolean rollback);

static UA_StatusCode
installProperty(UA_Server *server, FTEntry *node, FTProperty *property,
                UA_CallbackValueSource source) {
    UA_NodeId id = property->nodeId;
    UA_NodeLockMask locks;
    UA_StatusCode res = UA_Server_getNodeLocks(server, id, &locks);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(locks & (UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS))
        return UA_STATUSCODE_BADNOTWRITABLE;
    res = UA_Server_setNodeContext(server, id, node);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    property->installed = UA_NODELOCK_CONTEXT;
    res = UA_Server_setVariableNode_callbackValueSource(server, id, source);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    property->installed |= UA_NODELOCK_CALLBACKS;
    return UA_Server_setNodeLocks(server, id, locks | property->installed);
}

/* Validate existing Properties before capture. */
UA_StatusCode
setupFileNode(UA_Server *server, FTEntry *node,
              const UA_FileTransferFileInfo *info) {
    if(node->properties) {
        if(!node->cleanupPending)
            return UA_STATUSCODE_GOOD;
        UA_StatusCode retry = releaseFileNode(server, node, true);
        if(retry != UA_STATUSCODE_GOOD)
            return retry;
    }
    size_t count;
    const FTPropertyDesc *props = entryProperties(node, &count);
    FTProperty *properties = (FTProperty*)UA_calloc(count, sizeof(FTProperty));
    if(!properties)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    node->properties = properties;
    const void *owners[sizeof(fileProperties) / sizeof(fileProperties[0])];
    memset((void*)owners, 0, sizeof(owners));
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < count; i++) {
        FTProperty *property = &properties[i];
        res = getChildId(server, node->nodeId, props[i].name, &property->nodeId);
        if(res == UA_STATUSCODE_BADNOTFOUND && props[i].optional)
            continue;
        if(res == UA_STATUSCODE_GOOD)
            res = UA_Server_getNodeOwner(server, property->nodeId, &owners[i]);
        if(res == UA_STATUSCODE_GOOD && owners[i] && owners[i] != &node->driver->driver)
            res = UA_STATUSCODE_BADNODEIDEXISTS;
        if(res == UA_STATUSCODE_GOOD && props[i].checkType)
            res = checkScalarProperty(server, &property->nodeId, &UA_TYPES[props[i].typeIndex]);
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
    }

    /* Only files carry a MimeType */
    UA_String mimeType = UA_STRING_NULL;
    if(info && props == fileProperties) {
        const char *mtEnd = (const char*)memchr(info->mimeType, 0, sizeof(info->mimeType));
        mimeType.length = mtEnd ? (size_t)(mtEnd - info->mimeType) : sizeof(info->mimeType);
        mimeType.data = (UA_Byte*)(uintptr_t)info->mimeType;
    }
    for(size_t i = 0; i < count; i++) {
        FTProperty *property = &properties[i];
        /* MimeType is the only stored Property. */
        UA_Boolean isMimeType = !props[i].source.read;
        if(isMimeType && mimeType.length == 0)
            continue;
        UA_Variant value;
        UA_Variant_init(&value);
        if(isMimeType)
            UA_Variant_setScalar(&value, &mimeType, &UA_TYPES[UA_TYPES_STRING]);
        if(UA_NodeId_isNull(&property->nodeId)) {
            UA_VariableAttributes attr = UA_VariableAttributes_default;
            attr.displayName = UA_LOCALIZEDTEXT("", (char*)(uintptr_t)props[i].name);
            attr.dataType = UA_TYPES[props[i].typeIndex].typeId;
            attr.valueRank = UA_VALUERANK_SCALAR;
            attr.value = value;
            UA_UInt64 zero = 0;
            if(props[i].source.read)
                UA_Variant_setScalar(&attr.value, &zero, &UA_TYPES[props[i].typeIndex]);
            res = UA_Server_addVariableNode(server, UA_NODEID_NULL, node->nodeId,
                UA_NS0ID(HASPROPERTY), UA_QUALIFIEDNAME(0, (char*)(uintptr_t)props[i].name),
                UA_NS0ID(PROPERTYTYPE), attr, NULL, &property->nodeId);
            property->added = (res == UA_STATUSCODE_GOOD);
        } else {
            res = UA_Server_transferNodeOwnership(server, property->nodeId, owners[i]);
            if(res == UA_STATUSCODE_GOOD && value.type)
                res = UA_Server_writeValue(server, property->nodeId, value);
        }
        if(res != UA_STATUSCODE_GOOD)
            goto cleanup;
        if(props[i].source.read) {
            res = installProperty(server, node, property, props[i].source);
            if(res != UA_STATUSCODE_GOOD)
                goto cleanup;
        }
    }
    return UA_STATUSCODE_GOOD;

 cleanup:
    releaseFileNode(server, node, true);
    return res;
}

/* A transferred Property can outlive the entry. Detach only fields
 * still pointing at this driver, preserving application changes. */
static UA_StatusCode
detachProperty(UA_Server *server, FTEntry *node, FTProperty *property,
               const FTPropertyDesc *desc) {
    UA_NodeId id = property->nodeId;
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    const UA_Node *n = ns->getNode(ns, &id, UA_NODEATTRIBUTESMASK_VALUE,
                                   UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID);
    if(!n)
        return UA_STATUSCODE_GOOD;
    UA_NodeLockMask fields = property->installed;
    if(n->head.context != node)
        fields = 0;
    if(n->head.nodeClass != UA_NODECLASS_VARIABLE ||
       n->variableNode.valueSourceType != UA_VALUESOURCETYPE_CALLBACK ||
       n->variableNode.valueSource.callback.read != desc->source.read ||
       n->variableNode.valueSource.callback.write != desc->source.write)
        fields &= (UA_NodeLockMask)~UA_NODELOCK_CALLBACKS;
    ns->releaseNode(ns, n);
    if(!fields)
        return UA_STATUSCODE_GOOD;
    UA_NodeLockMask locks;
    UA_StatusCode res = UA_Server_getNodeLocks(server, id, &locks);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setNodeLocks(server, id, locks & ~fields);
    /* Keep the context alive until the value source no longer uses it. */
    if(res == UA_STATUSCODE_GOOD && (fields & UA_NODELOCK_CALLBACKS)) {
        UA_UInt64 zero = 0;
        UA_DataValue value;
        UA_DataValue_init(&value);
        if(desc->source.read == readSizeCallback) {
            /* Without a backend the file size is unknown (Part 20, 4.2.1). */
            value.hasStatus = true;
            value.status = UA_STATUSCODE_BADNOTSUPPORTED;
        } else {
            UA_Variant_setScalar(&value.value, &zero, &UA_TYPES[desc->typeIndex]);
            value.hasValue = true;
        }
        res = UA_Server_setVariableNode_internalValueSource(server, id, &value, NULL);
    }
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setNodeContext(server, id, NULL);
    return res;
}

static UA_StatusCode
releaseFileNode(UA_Server *server, FTEntry *node, UA_Boolean rollback) {
    FTProperty *properties = node->properties;
    if(!properties)
        return UA_STATUSCODE_GOOD;
    node->properties = NULL;
    node->cleanupPending = true;
    size_t count;
    const FTPropertyDesc *props = entryProperties(node, &count);
    for(size_t i = 0; i < count; i++) {
        FTProperty *property = &properties[i];
        UA_NodeId id = property->nodeId;
        const void *owner;
        if(UA_NodeId_isNull(&id))
            goto clear;
        UA_StatusCode res = UA_Server_getNodeOwner(server, id, &owner);
        if(res == UA_STATUSCODE_BADNODEIDUNKNOWN)
            goto clear;
        if(res == UA_STATUSCODE_GOOD) {
            /* Rollback removes only newly added Properties. */
            if(owner == &node->driver->driver && (!rollback || property->added))
                res = UA_Server_deleteNode(server, id, true);
            else if(property->installed)
                UA_DRIVER_WITH_OWNER(server, owner, res,
                    detachProperty(server, node, property, &props[i]));
        }
        if(res != UA_STATUSCODE_GOOD && res != UA_STATUSCODE_BADNODEIDUNKNOWN) {
            node->properties = properties;
            return res;
        }
 clear:
        UA_NodeId_clear(&property->nodeId);
    }
    UA_free(properties);
    node->cleanupPending = false;
    return UA_STATUSCODE_GOOD;
}

UA_Boolean
isBelow(const FTEntry *node, const FTEntry *root) {
    for(const FTEntry *parent = node->parent; parent; parent = parent->parent) {
        if(parent == root)
            return true;
    }
    return false;
}

/* Match storage names to an existing information-model structure. Namespace
 * indices need not match the namespace used for newly mirrored Objects. */
static UA_StatusCode
findExistingChild(UA_Server *server, FileTransferDriver *ftd,
                   const UA_NodeId parent, const UA_String name,
                   UA_NodeId *outNodeId) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = parent;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NS0ID(HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.nodeClassMask = UA_NODECLASS_OBJECT;
    bd.resultMask = UA_BROWSERESULTMASK_BROWSENAME;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    UA_Boolean found = false;
    while(true) {
        if(br.statusCode != UA_STATUSCODE_GOOD) {
            res = br.statusCode;
            break;
        }
        for(size_t i = 0; i < br.referencesSize; i++) {
            UA_ReferenceDescription *ref = &br.references[i];
            if(!UA_String_equal(&ref->browseName.name, &name) ||
               !UA_ExpandedNodeId_isLocal(&ref->nodeId))
                continue;
            FTEntry *managed = findFTEntry(ftd, &ref->nodeId.nodeId);
            if(managed && managed->zombie)
                continue;
            if(found && UA_NodeId_equal(outNodeId, &ref->nodeId.nodeId))
                continue; /* The same Object can have multiple references. */
            if(found) {
                res = UA_STATUSCODE_BADBROWSENAMEDUPLICATED;
                break;
            }
            res = UA_NodeId_copy(&ref->nodeId.nodeId, outNodeId);
            if(res != UA_STATUSCODE_GOOD)
                break;
            found = true;
        }
        if(res != UA_STATUSCODE_GOOD || br.continuationPoint.length == 0)
            break;
        UA_BrowseResult next = UA_Server_browseNext(server, false, &br.continuationPoint);
        UA_BrowseResult_clear(&br);
        br = next;
    }
    if(br.continuationPoint.length > 0) {
        UA_BrowseResult released = UA_Server_browseNext(server, true, &br.continuationPoint);
        UA_BrowseResult_clear(&released);
    }
    UA_BrowseResult_clear(&br);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(outNodeId);
        return res;
    }
    return found ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOTFOUND;
}

/* Create a FileType Object (with info) or a FileDirectoryType Object (info
 * NULL) with its FTEntry below a directory node */
UA_StatusCode
mirrorObject(UA_Server *server, FTEntry *dirNode,
             const UA_String name, const UA_FileTransferFileInfo *info,
             FTEntry **outNode) {
    FileTransferDriver *ftd = dirNode->driver;
    UA_String path = UA_STRING_NULL;
    UA_StatusCode res = joinPath(dirNode->path, name, &path);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    res = UA_Server_pushNodeOwner(server, &ftd->driver);
    if(res != UA_STATUSCODE_GOOD) {
        UA_String_clear(&path);
        return res;
    }

    /* The generated NodeId (and those of the instantiated children) are in
     * the namespace of the mount as well */
    UA_UInt16 nsIndex = dirNode->driver->config.namespaceIndex;
    UA_QualifiedName browseName = {nsIndex, name};
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName.text = name;
    UA_NodeId newNodeId = UA_NODEID_NULL;
    res = findExistingChild(server, ftd, dirNode->nodeId, name, &newNodeId);
    UA_Boolean created = (res == UA_STATUSCODE_BADNOTFOUND);
    if(created) {
        res = UA_Server_addObjectNode(server, UA_NODEID_NUMERIC(nsIndex, 0), dirNode->nodeId,
                                      UA_NS0ID(ORGANIZES), browseName,
                                      info ? UA_NS0ID(FILETYPE) : UA_NS0ID(FILEDIRECTORYTYPE),
                                      attr, NULL, &newNodeId);
    } else if(res == UA_STATUSCODE_GOOD) {
        if(findEntryOwner(server, &newNodeId) || findFTEntry(ftd, &newNodeId))
            res = UA_STATUSCODE_BADNODEIDEXISTS;
        else
            res = checkFileTransferObject(server, newNodeId, info ? UA_NS0ID(FILETYPE) :
                                          UA_NS0ID(FILEDIRECTORYTYPE));
    }
    if(res != UA_STATUSCODE_GOOD)
        goto cleanup;

    FTEntry *node = newFTEntry(ftd, dirNode, newNodeId, path, !info);
    if(!node) {
        res = UA_STATUSCODE_BADOUTOFMEMORY;
    } else {
        res = captureFileObject(server, node);
        if(res == UA_STATUSCODE_GOOD && info)
            res = setupFileNode(server, node, info);
    }
    if(res == UA_STATUSCODE_GOOD)
        res = bindObjectMethods(server, node);
    if(res != UA_STATUSCODE_GOOD) {
        if(node)
            removeSubtree(server, node);
        else if(created)
            driverDeleteNode(&ftd->driver, newNodeId);
    } else if(outNode) {
        *outNode = node;
    }
 cleanup:
    UA_Server_popNodeOwner(server);
    UA_NodeId_clear(&newNodeId);
    UA_String_clear(&path);
    return res;
}

/* The storage tree can differ from the address space. A node with just
 * the expected parent is covered by that parent's recursive check. */
static UA_Boolean
hasOnlyParent(UA_Server *server, UA_NodeId id, const UA_NodeId *parent) {
    UA_Nodestore *ns = UA_Server_getConfig(server)->nodestore;
    const UA_Node *n = ns->getNode(ns, &id, 0, UA_REFERENCETYPESET_ALL,
                                   UA_BROWSEDIRECTION_INVERSE);
    if(!n)
        return false;
    UA_ExpandedNodeId target = UA_EXPANDEDNODEID_NODEID(*parent);
    UA_Boolean found = false;
    for(size_t i = 0; i < n->head.referencesSize; i++) {
        const UA_NodeReferenceKind *rk = &n->head.references[i];
        if(!rk->isInverse)
            continue;
        if(found || rk->targetsSize != 1 ||
           (rk->referenceTypeIndex != UA_REFERENCETYPEINDEX_ORGANIZES &&
            rk->referenceTypeIndex != UA_REFERENCETYPEINDEX_HASPROPERTY) ||
           !UA_NodeReferenceKind_findTarget(rk, &target)) {
            found = false;
            break;
        }
        found = true;
    }
    ns->releaseNode(ns, n);
    return found;
}

typedef struct {
    const UA_NodeId *parent;
    UA_StatusCode res;
} FTCheckRemoval;

/* Only check independent roots. Rechecking the entire subtree for every
 * directory would be quadratic for a deep hierarchy. */
static UA_StatusCode
checkRemovalRoot(UA_Driver *driver, UA_NodeId id, const UA_NodeId *parent,
                 const void **owner) {
    *owner = NULL;
    UA_StatusCode res = UA_Server_getNodeOwner(driver->server, id, owner);
    if(res == UA_STATUSCODE_BADNODEIDUNKNOWN)
        return UA_STATUSCODE_GOOD;
    if(res != UA_STATUSCODE_GOOD || *owner != driver)
        return res;
    if(parent && hasOnlyParent(driver->server, id, parent))
        return UA_STATUSCODE_GOOD;
    return UA_Server_checkDeleteNode(driver->server, id, true);
}

static void *
checkEntryRemoval(void *context, FTEntry *node) {
    FTCheckRemoval *ctx = (FTCheckRemoval*)context;
    UA_Driver *driver = &node->driver->driver;
    const void *owner;
    ctx->res = checkRemovalRoot(driver, node->nodeId, ctx->parent, &owner);
    if(ctx->res != UA_STATUSCODE_GOOD)
        return ctx;
    FTCheckRemoval children = {owner == driver ? &node->nodeId : NULL, UA_STATUSCODE_GOOD};
    if(node->properties) {
        size_t count;
        entryProperties(node, &count);
        for(size_t i = 0; i < count; i++) {
            UA_NodeId id = node->properties[i].nodeId;
            if(UA_NodeId_isNull(&id))
                continue;
            ctx->res = checkRemovalRoot(driver, id, children.parent, &owner);
            if(ctx->res != UA_STATUSCODE_GOOD)
                return ctx;
        }
    }
    ZIP_ITER(FTChildrenByName, &node->children, checkEntryRemoval, &children);
    ctx->res = children.res;
    return ctx->res == UA_STATUSCODE_GOOD ? NULL : ctx;
}

UA_StatusCode
checkRemoveSubtree(FTEntry *root) {
    FTCheckRemoval ctx = {NULL, UA_STATUSCODE_GOOD};
    checkEntryRemoval(&ctx, root);
    return ctx.res;
}

/* Keep the entries alive through recursive deletion. A shared child or a
 * child below a transferred Object starts a separate tree.
 * driverDeleteNode skips missing nodes and nodes owned by someone else. */
UA_StatusCode
removeSubtree(UA_Server *server, FTEntry *node) {
    UA_StatusCode res = driverDeleteNode(&node->driver->driver, node->nodeId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    FTEntry *child;
    while((child = ZIP_ROOT(&node->children))) {
        UA_assert(child->parent == node);
        res = removeSubtree(server, child);
        if(res != UA_STATUSCODE_GOOD)
            return res;
    }
    res = releaseFileNode(server, node, false);
    if(res == UA_STATUSCODE_GOOD)
        res = unbindObjectMethods(server, node);
    if(res == UA_STATUSCODE_GOOD)
        removeFTEntry(node->driver, node);
    return res;
}
