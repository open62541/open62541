/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "logobject_internal.h"

#ifdef UA_ENABLE_DRIVER_LOGOBJECT

#include <string.h>

/* The nodes of OPC UA Part 26. The driver creates the well-known ServerLog
 * (7.2) and serves the LogObjects in the information model. Everything it
 * changes is undone when it stops. The functions run in the admin session. */

/* Lock the callbacks the driver has installed on a node or release the lock.
 * Only the owner of a node can change its locks. */
static UA_StatusCode
lockCallbacks(UA_Server *server, const UA_NodeId *nodeId, UA_Boolean lock) {
    const void *owner;
    UA_NodeLockMask locks;
    UA_StatusCode res = UA_Server_getNodeOwner(server, *nodeId, &owner);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_getNodeLocks(server, *nodeId, &locks);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(lock)
        locks |= UA_NODELOCK_CALLBACKS;
    else
        locks &= (UA_NodeLockMask)~UA_NODELOCK_CALLBACKS;
    UA_DRIVER_WITH_OWNER(server, owner, res,
                         UA_Server_setNodeLocks(server, *nodeId, locks));
    return res;
}

/*************/
/* ServerLog */
/*************/

static UA_StatusCode
addProperty(UA_Server *server, const UA_NodeId propertyId, const UA_NodeId parentId,
            char *name, void *value, const UA_DataType *type, UA_Byte accessLevel) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", name);
    attr.dataType = type->typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = accessLevel;
    UA_Variant_setScalar(&attr.value, value, type);
    return UA_Server_addVariableNode(server, propertyId, parentId,
                                     UA_NS0ID(HASPROPERTY), UA_QUALIFIEDNAME(0, name),
                                     UA_NS0ID(PROPERTYTYPE), attr, NULL, NULL);
}

/* The Server instance of the MaxLogObjectContinuationPoints Property (Part 5,
 * 6.3.2) is not part of the standard nodeset */
static UA_StatusCode
createMaxContinuationPoints(LogObjectDriver *lod) {
    UA_Server *server = lod->driver.server;
    UA_UInt16 max = lod->maxContinuationPoints;
    UA_NodeId propertyId = UA_NS0ID(SERVER_SERVERCAPABILITIES_MAXLOGOBJECTCONTINUATIONPOINTS);
    UA_StatusCode res =
        addProperty(server, propertyId, UA_NS0ID(SERVER_SERVERCAPABILITIES),
                    "MaxLogObjectContinuationPoints", &max, &UA_TYPES[UA_TYPES_UINT16],
                    UA_ACCESSLEVELMASK_READ);
    if(res != UA_STATUSCODE_BADNODEIDEXISTS)
        return res;
    if(UA_Variant_isEmpty(&lod->previousMaxContinuationPoints))
        UA_Server_readValue(server, propertyId, &lod->previousMaxContinuationPoints);
    UA_Variant v;
    UA_Variant_setScalar(&v, &max, &UA_TYPES[UA_TYPES_UINT16]);
    return UA_Server_writeValue(server, propertyId, v);
}

/* Restore the value of the application if it was not changed in the meantime */
static void
restoreMaxContinuationPoints(LogObjectDriver *lod) {
    if(UA_Variant_isEmpty(&lod->previousMaxContinuationPoints))
        return;
    UA_Server *server = lod->driver.server;
    UA_NodeId propertyId = UA_NS0ID(SERVER_SERVERCAPABILITIES_MAXLOGOBJECTCONTINUATIONPOINTS);
    UA_Variant v;
    if(UA_Server_readValue(server, propertyId, &v) == UA_STATUSCODE_GOOD) {
        if(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_UINT16]) &&
           *(UA_UInt16*)v.data == lod->maxContinuationPoints)
            UA_Server_writeValue(server, propertyId, lod->previousMaxContinuationPoints);
        UA_Variant_clear(&v);
    }
    UA_Variant_clear(&lod->previousMaxContinuationPoints);
}

/* Create the ServerLog with the NodeIds of the standard nodeset. Its GetRecords
 * Method and the Properties are added before the Object is finished, so the
 * instantiation of the LogObjectType does not create them again. */
static UA_StatusCode
createServerLog(LogObjectDriver *lod) {
    UA_Server *server = lod->driver.server;
    UA_LogObjectSettings *s = &lod->serverLogSettings;
    UA_ObjectAttributes oa = UA_ObjectAttributes_default;
    oa.displayName = UA_LOCALIZEDTEXT("", "ServerLog");
    UA_StatusCode res =
        UA_Server_addNode_begin(server, UA_NODECLASS_OBJECT, UA_NS0ID(SERVERLOG),
                                UA_NS0ID(SERVER), UA_NS0ID(HASCOMPONENT),
                                UA_QUALIFIEDNAME(0, "ServerLog"), UA_NS0ID(LOGOBJECTTYPE),
                                &oa, &UA_TYPES[UA_TYPES_OBJECTATTRIBUTES], NULL, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* The GetRecords Method with the Arguments of the type */
    UA_Variant in, out;
    UA_Variant_init(&in);
    UA_Variant_init(&out);
    res = UA_Server_readValue(server, UA_NS0ID(LOGOBJECTTYPE_GETRECORDS_INPUTARGUMENTS), &in);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_readValue(server, UA_NS0ID(LOGOBJECTTYPE_GETRECORDS_OUTPUTARGUMENTS),
                                  &out);
    if(res == UA_STATUSCODE_GOOD &&
       (in.type != &UA_TYPES[UA_TYPES_ARGUMENT] || out.type != &UA_TYPES[UA_TYPES_ARGUMENT]))
        res = UA_STATUSCODE_BADINTERNALERROR;
    if(res == UA_STATUSCODE_GOOD) {
        UA_MethodAttributes ma = UA_MethodAttributes_default;
        ma.displayName = UA_LOCALIZEDTEXT("", "GetRecords");
        ma.executable = true;
        ma.userExecutable = true;
        res = UA_Server_addMethodNodeEx(server, UA_NS0ID(SERVERLOG_GETRECORDS),
                                        UA_NS0ID(SERVERLOG), UA_NS0ID(HASCOMPONENT),
                                        UA_QUALIFIEDNAME(0, "GetRecords"), ma, NULL,
                                        in.arrayLength, (const UA_Argument*)in.data,
                                        UA_NS0ID(SERVERLOG_GETRECORDS_INPUTARGUMENTS), NULL,
                                        out.arrayLength, (const UA_Argument*)out.data,
                                        UA_NS0ID(SERVERLOG_GETRECORDS_OUTPUTARGUMENTS), NULL,
                                        NULL, NULL);
    }
    UA_Variant_clear(&in);
    UA_Variant_clear(&out);

    /* The Properties. Zero is not a valid MaxStorageDuration (Part 26, 5.2).
     * Without a time-based limit the optional Property is not exposed. */
    if(res == UA_STATUSCODE_GOOD)
        res = addProperty(server, UA_NS0ID(SERVERLOG_MAXRECORDS), UA_NS0ID(SERVERLOG),
                          "MaxRecords", &s->maxRecords, &UA_TYPES[UA_TYPES_UINT32],
                          UA_ACCESSLEVELMASK_READ);
    if(res == UA_STATUSCODE_GOOD && s->maxStorageDuration > 0.0)
        res = addProperty(server, UA_NS0ID(SERVERLOG_MAXSTORAGEDURATION), UA_NS0ID(SERVERLOG),
                          "MaxStorageDuration", &s->maxStorageDuration,
                          &UA_TYPES[UA_TYPES_DURATION], UA_ACCESSLEVELMASK_READ);
    if(res == UA_STATUSCODE_GOOD)
        res = addProperty(server, UA_NS0ID(SERVERLOG_MINIMUMSEVERITY), UA_NS0ID(SERVERLOG),
                          "MinimumSeverity", &s->minimumSeverity, &UA_TYPES[UA_TYPES_UINT16],
                          UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_addNode_finish(server, UA_NS0ID(SERVERLOG));
    return res;
}

UA_StatusCode
createServerLogNodes(LogObjectDriver *lod) {
    UA_Server *server = lod->driver.server;
    UA_NodeClass nc = UA_NODECLASS_UNSPECIFIED;
    UA_StatusCode res = UA_Server_readNodeClass(server, UA_NS0ID(LOGOBJECTTYPE), &nc);
    if(res != UA_STATUSCODE_GOOD || nc != UA_NODECLASS_OBJECTTYPE)
        return UA_STATUSCODE_BADNOTSUPPORTED;
    res = createMaxContinuationPoints(lod);
    if(res != UA_STATUSCODE_GOOD || !lod->serverLogEnabled)
        return res;
    /* An existing ServerLog of the application is served as it is */
    if(UA_Server_readNodeClass(server, UA_NS0ID(SERVERLOG), &nc) == UA_STATUSCODE_GOOD)
        return UA_STATUSCODE_GOOD;
    return createServerLog(lod);
}

/* Nodes of the application stay in place */
UA_StatusCode
deleteServerLogNodes(LogObjectDriver *lod) {
    restoreMaxContinuationPoints(lod);
    UA_StatusCode res = driverDeleteNode(&lod->driver, UA_NS0ID(SERVERLOG));
    if(res == UA_STATUSCODE_GOOD)
        res = driverDeleteNode(&lod->driver,
            UA_NS0ID(SERVER_SERVERCAPABILITIES_MAXLOGOBJECTCONTINUATIONPOINTS));
    return res;
}

/*****************/
/* Bound Methods */
/*****************/

static const UA_DriverMethod typeMethods[2] = {
    {UA_NS0ID_LOGOBJECTTYPE_GETRECORDS, logObjectGetRecordsMethod},
    {UA_NS0ID_LOGOBJECTTYPE_RELEASECONTINUATIONPOINT, logObjectReleaseContinuationPointMethod}
};

UA_StatusCode
setLogObjectTypeMethods(LogObjectDriver *lod, UA_Boolean install) {
    return driverSetMethods(lod->driver.server, typeMethods, install ? 2 : 0, NULL,
                            lod->savedTypeMethods, &lod->installedTypeMethods);
}

static UA_Boolean
isTypeMethod(const UA_NodeId *methodId) {
    for(size_t i = 0; i < 2; i++) {
        UA_NodeId id = UA_NODEID_NUMERIC(0, typeMethods[i].id);
        if(UA_NodeId_equal(&id, methodId))
            return true;
    }
    return false;
}

/* Forget the Methods that were deleted together with their LogObject */
static void
pruneBoundMethods(LogObjectDriver *lod) {
    UA_Server *server = lod->driver.server;
    size_t i = 0;
    while(i < lod->boundMethodsSize) {
        UA_NodeClass nc = UA_NODECLASS_UNSPECIFIED;
        if(UA_Server_readNodeClass(server, lod->boundMethods[i].methodId, &nc) !=
           UA_STATUSCODE_BADNODEIDUNKNOWN) {
            i++;
            continue;
        }
        UA_NodeId_clear(&lod->boundMethods[i].methodId);
        lod->boundMethods[i] = lod->boundMethods[lod->boundMethodsSize - 1];
        lod->boundMethodsSize--;
    }
}

/* Make room for more Methods. The deleted ones are only searched when the array
 * is full, and then it is at most half full: that keeps the effort per LogObject
 * constant. */
static UA_StatusCode
reserveBoundMethods(LogObjectDriver *lod, size_t count) {
    if(lod->boundMethodsSize + count <= lod->boundMethodsCapacity)
        return UA_STATUSCODE_GOOD;
    pruneBoundMethods(lod);
    size_t capacity = 2 * (lod->boundMethodsSize + count);
    if(capacity <= lod->boundMethodsCapacity)
        return UA_STATUSCODE_GOOD;
    LogObjectBoundMethod *methods = (LogObjectBoundMethod*)
        UA_realloc(lod->boundMethods, capacity * sizeof(LogObjectBoundMethod));
    if(!methods)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    lod->boundMethods = methods;
    lod->boundMethodsCapacity = capacity;
    return UA_STATUSCODE_GOOD;
}

/* Set and lock the callback of an own Method of an instance or a subtype. The
 * space in the array was reserved before. */
static UA_StatusCode
bindMethod(LogObjectDriver *lod, const UA_NodeId *methodId, UA_MethodCallback callback) {
    if(isTypeMethod(methodId))
        return UA_STATUSCODE_GOOD;
    UA_Server *server = lod->driver.server;
    UA_MethodCallback previous = NULL;
    UA_StatusCode res = UA_Server_getMethodNodeCallback(server, *methodId, &previous);
    if(res == UA_STATUSCODE_BADNODECLASSINVALID)
        return UA_STATUSCODE_GOOD; /* Not a Method */
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* A Method that was deleted and created again with the same NodeId is
     * bound anew. The old entry is left without a NodeId. */
    for(size_t i = 0; i < lod->boundMethodsSize; i++) {
        if(!UA_NodeId_equal(&lod->boundMethods[i].methodId, methodId))
            continue;
        if(previous == lod->boundMethods[i].callback)
            return UA_STATUSCODE_GOOD;
        UA_NodeId_clear(&lod->boundMethods[i].methodId);
        break;
    }

    /* A copy of the Method of the type (copyMethodsOnInstances) inherits the
     * callback of the driver. That is not restored when the driver stops. */
    if(previous == logObjectGetRecordsMethod ||
       previous == logObjectReleaseContinuationPointMethod)
        previous = NULL;

    LogObjectBoundMethod *bm = &lod->boundMethods[lod->boundMethodsSize];
    res = UA_NodeId_copy(methodId, &bm->methodId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    bm->callback = callback;
    bm->previous = previous;
    res = UA_Server_setMethodNodeCallback(server, *methodId, callback);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&bm->methodId);
        return res;
    }
    lod->boundMethodsSize++;
    return lockCallbacks(server, methodId, true);
}

/* Restore the previous callbacks of the Methods from first on where the
 * driver's callback is still set */
static void
unbindMethods(LogObjectDriver *lod, size_t first) {
    UA_Server *server = lod->driver.server;
    for(size_t i = first; i < lod->boundMethodsSize; i++) {
        LogObjectBoundMethod *bm = &lod->boundMethods[i];
        UA_MethodCallback current = NULL;
        if(UA_Server_getMethodNodeCallback(server, bm->methodId, &current) ==
           UA_STATUSCODE_GOOD && current == bm->callback) {
            lockCallbacks(server, &bm->methodId, false);
            UA_Server_setMethodNodeCallback(server, bm->methodId, bm->previous);
        }
        UA_NodeId_clear(&bm->methodId);
    }
    if(lod->boundMethodsSize > first)
        lod->boundMethodsSize = first;
}

void
unbindLogObjectMethods(LogObjectDriver *lod) {
    unbindMethods(lod, 0);
    UA_free(lod->boundMethods);
    lod->boundMethods = NULL;
    lod->boundMethodsCapacity = 0;
}

/* The components of a LogObject with the BrowseName. Unlike Browse, the result
 * is not limited by maxReferencesPerNode. */
static UA_BrowsePathResult
findComponents(UA_Server *server, const UA_NodeId *logObjectId, char *name) {
    UA_RelativePathElement element;
    UA_RelativePathElement_init(&element);
    element.referenceTypeId = UA_NS0ID(HASCOMPONENT);
    element.includeSubtypes = true;
    element.targetName = UA_QUALIFIEDNAME(0, name);
    UA_BrowsePath path;
    UA_BrowsePath_init(&path);
    path.startingNode = *logObjectId;
    path.relativePath.elements = &element;
    path.relativePath.elementsSize = 1;
    return UA_Server_translateBrowsePathToNodeIds(server, &path);
}

/* Serve the GetRecords and ReleaseContinuationPoint Methods of the LogObject.
 * The Methods are either own nodes of the instance or the nodes of the type
 * that are referenced from the instance. Either all of them are bound or none. */
static UA_StatusCode
bindLogObjectMethods(LogObjectDriver *lod, const UA_NodeId *logObjectId) {
    UA_Server *server = lod->driver.server;
    UA_MethodCallback callbacks[2] = {logObjectGetRecordsMethod,
                                      logObjectReleaseContinuationPointMethod};
    UA_BrowsePathResult found[2];
    found[0] = findComponents(server, logObjectId, "GetRecords");
    found[1] = findComponents(server, logObjectId, "ReleaseContinuationPoint");
    UA_StatusCode res =
        reserveBoundMethods(lod, found[0].targetsSize + found[1].targetsSize);
    size_t first = lod->boundMethodsSize;
    for(size_t i = 0; i < 2; i++) {
        if(res == UA_STATUSCODE_GOOD && found[i].statusCode != UA_STATUSCODE_BADNOMATCH)
            res = found[i].statusCode;
        for(size_t j = 0; res == UA_STATUSCODE_GOOD && j < found[i].targetsSize; j++) {
            const UA_ExpandedNodeId *target = &found[i].targets[j].targetId;
            if(UA_ExpandedNodeId_isLocal(target))
                res = bindMethod(lod, &target->nodeId, callbacks[i]);
        }
        UA_BrowsePathResult_clear(&found[i]);
    }
    if(res != UA_STATUSCODE_GOOD)
        unbindMethods(lod, first);
    return res;
}

/****************/
/* Registration */
/****************/

/* Read the MaxStorageDuration Property. Returns false if the LogObject does not
 * have it. The duration is zero if the value is not valid. */
static UA_Boolean
readMaxStorageDuration(UA_Server *server, const UA_NodeId *logObjectId,
                       UA_Double *duration) {
    *duration = 0.0;
    UA_Variant v;
    UA_Variant_init(&v);
    UA_StatusCode res =
        UA_Server_readObjectProperty(server, *logObjectId,
                                     UA_QUALIFIEDNAME(0, "MaxStorageDuration"), &v);
    if(res == UA_STATUSCODE_GOOD && v.data && UA_Variant_isScalar(&v) &&
       v.type->typeKind == UA_DATATYPEKIND_DOUBLE &&
       logObjectValidDuration(*(UA_Double*)v.data))
        *duration = *(UA_Double*)v.data;
    UA_Variant_clear(&v);
    return (res == UA_STATUSCODE_GOOD);
}

static UA_Boolean
hasChild(UA_Server *server, const UA_NodeId *nodeId, char *name) {
    UA_QualifiedName qn = UA_QUALIFIEDNAME(0, name);
    UA_BrowsePathResult bpr = UA_Server_browseSimplifiedBrowsePath(server, *nodeId, 1, &qn);
    UA_Boolean found = (bpr.statusCode == UA_STATUSCODE_GOOD && bpr.targetsSize > 0);
    UA_BrowsePathResult_clear(&bpr);
    return found;
}

/* The ServerLog was created by the driver and not by the application */
static UA_Boolean
ownsServerLog(LogObjectDriver *lod) {
    const void *owner = NULL;
    return UA_Server_getNodeOwner(lod->driver.server, UA_NS0ID(SERVERLOG), &owner) ==
        UA_STATUSCODE_GOOD && owner == &lod->driver;
}

/* A Property that cannot be written, e.g. because the value source of the
 * application rejects the value, shows a wrong setting */
static void
warnNotMirrored(LogObjectDriver *lod, const LogObjectEntry *entry, const char *name,
                UA_StatusCode res) {
    if(res != UA_STATUSCODE_GOOD && !entry->removed)
        UA_LOG_WARNING(UA_Server_getConfig(lod->driver.server)->logging,
                       UA_LOGCATEGORY_SERVER,
                       "LogObject: Could not update the %s Property of %N (%s)",
                       name, entry->nodeId, UA_StatusCode_name(res));
}

/* The ServerLog created by the driver exposes the optional MaxStorageDuration
 * Property only with a time limit */
static void
mirrorServerLogMaxStorageDuration(LogObjectDriver *lod, LogObjectEntry *entry) {
    UA_Server *server = lod->driver.server;
    UA_NodeId propertyId = UA_NS0ID(SERVERLOG_MAXSTORAGEDURATION);
    if(entry->settings.maxStorageDuration == 0.0) {
        UA_Server_deleteNode(server, propertyId, true);
        return;
    }
    UA_Variant v;
    UA_Variant_setScalar(&v, &entry->settings.maxStorageDuration,
                         &UA_TYPES[UA_TYPES_DURATION]);
    UA_StatusCode res = UA_Server_writeValue(server, propertyId, v);
    if(res != UA_STATUSCODE_GOOD)
        UA_DRIVER_WITH_OWNER(server, &lod->driver, res,
            addProperty(server, propertyId, UA_NS0ID(SERVERLOG), "MaxStorageDuration",
                        &entry->settings.maxStorageDuration, &UA_TYPES[UA_TYPES_DURATION],
                        UA_ACCESSLEVELMASK_READ));
    warnNotMirrored(lod, entry, "MaxStorageDuration", res);
}

/* All Properties are optional */
static void
mirrorProperty(LogObjectDriver *lod, const LogObjectEntry *entry, char *name,
               const void *value, const UA_DataType *type) {
    UA_StatusCode res =
        UA_Server_writeObjectProperty_scalar(lod->driver.server, entry->nodeId,
                                             UA_QUALIFIEDNAME(0, name), value, type);
    if(res != UA_STATUSCODE_BADNOMATCH)
        warnNotMirrored(lod, entry, name, res);
}

void
mirrorLogObjectProperties(LogObjectDriver *lod, LogObjectEntry *entry) {
    mirrorProperty(lod, entry, "MaxRecords", &entry->settings.maxRecords,
                   &UA_TYPES[UA_TYPES_UINT32]);
    if(UA_NodeId_isNull(&entry->minimumSeverityId))
        mirrorProperty(lod, entry, "MinimumSeverity", &entry->settings.minimumSeverity,
                       &UA_TYPES[UA_TYPES_UINT16]);
    if(entry->isServerLog && ownsServerLog(lod))
        mirrorServerLogMaxStorageDuration(lod, entry);
    else if(entry->settings.maxStorageDuration > 0.0)
        mirrorProperty(lod, entry, "MaxStorageDuration", &entry->settings.maxStorageDuration,
                       &UA_TYPES[UA_TYPES_DURATION]);
}

UA_Boolean
hasMaxStorageDurationValue(LogObjectDriver *lod, LogObjectEntry *entry) {
    if(entry->isServerLog && ownsServerLog(lod))
        return false;
    UA_Double duration;
    readMaxStorageDuration(lod->driver.server, &entry->nodeId, &duration);
    return duration > 0.0;
}

/****************************/
/* Writable MinimumSeverity */
/****************************/

/* The server may allow clients to change the MinimumSeverity (Part 26, 5.2). The
 * Property becomes a locked callback value source while the driver serves the
 * LogObject. Its AccessLevel is left to the owner of the node. */

static LogObjectEntry *
findEntryOfMinimumSeverity(LogObjectDriver *lod, const UA_NodeId *propertyId) {
    LogObjectEntry *entry;
    LIST_FOREACH(entry, &lod->logObjects, pointers) {
        if(UA_NodeId_equal(&entry->minimumSeverityId, propertyId))
            return entry;
    }
    return NULL;
}

static UA_StatusCode
readMinimumSeverity(UA_Server *server, const UA_NodeId *sessionId,
                    void *sessionContext, const UA_NodeId *nodeId, void *nodeContext,
                    UA_Boolean includeSourceTimeStamp, const UA_NumericRange *range,
                    UA_DataValue *value) {
    LogObjectDriver *lod = findLogObjectDriver(server);
    LogObjectEntry *entry = (lod) ? findEntryOfMinimumSeverity(lod, nodeId) : NULL;
    if(!entry) {
        value->hasStatus = true;
        value->status = UA_STATUSCODE_BADINTERNALERROR;
        return UA_STATUSCODE_GOOD;
    }
    if(range) {
        value->hasStatus = true;
        value->status = UA_STATUSCODE_BADINDEXRANGEINVALID;
        return UA_STATUSCODE_GOOD;
    }
    UA_StatusCode res = UA_Variant_setScalarCopy(&value->value,
                                                 &entry->settings.minimumSeverity,
                                                 &UA_TYPES[UA_TYPES_UINT16]);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    value->hasValue = true;
    if(includeSourceTimeStamp) {
        value->hasSourceTimestamp = true;
        value->sourceTimestamp = logObjectNow(lod);
    }
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeMinimumSeverity(UA_Server *server, const UA_NodeId *sessionId,
                     void *sessionContext, const UA_NodeId *nodeId, void *nodeContext,
                     const UA_NumericRange *range, const UA_DataValue *value) {
    LogObjectDriver *lod = findLogObjectDriver(server);
    LogObjectEntry *entry = (lod) ? findEntryOfMinimumSeverity(lod, nodeId) : NULL;
    if(!entry)
        return UA_STATUSCODE_BADINTERNALERROR;
    if(range)
        return UA_STATUSCODE_BADINDEXRANGEINVALID;
    if(!value->hasValue || !UA_Variant_hasScalarType(&value->value, &UA_TYPES[UA_TYPES_UINT16]))
        return UA_STATUSCODE_BADTYPEMISMATCH;
    UA_UInt16 severity = *(UA_UInt16*)value->value.data;
    if(severity < 1 || severity > 1000)
        return UA_STATUSCODE_BADOUTOFRANGE;
    setMinimumSeverity(lod, entry, severity);
    return UA_STATUSCODE_GOOD;
}

/* Back to an internal value with the current setting */
static void
unbindMinimumSeverity(LogObjectDriver *lod, LogObjectEntry *entry) {
    if(UA_NodeId_isNull(&entry->minimumSeverityId))
        return;
    UA_Server *server = lod->driver.server;
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    UA_Variant_setScalar(&dv.value, &entry->settings.minimumSeverity,
                         &UA_TYPES[UA_TYPES_UINT16]);
    dv.hasValue = true;
    lockCallbacks(server, &entry->minimumSeverityId, false);
    UA_Server_setVariableNode_internalValueSource(server, entry->minimumSeverityId, &dv, NULL);
    UA_NodeId_clear(&entry->minimumSeverityId);
}

static void
bindMinimumSeverity(LogObjectDriver *lod, LogObjectEntry *entry) {
    UA_Server *server = lod->driver.server;
    UA_QualifiedName qn = UA_QUALIFIEDNAME(0, "MinimumSeverity");
    UA_BrowsePathResult bpr = UA_Server_browseSimplifiedBrowsePath(server, entry->nodeId, 1, &qn);
    if(bpr.statusCode != UA_STATUSCODE_GOOD || bpr.targetsSize == 0) {
        UA_BrowsePathResult_clear(&bpr);
        return;
    }
    UA_NodeId propertyId = bpr.targets[0].targetId.nodeId;
    UA_CallbackValueSource source = {readMinimumSeverity, writeMinimumSeverity};
    UA_StatusCode res = UA_NodeId_copy(&propertyId, &entry->minimumSeverityId);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_setVariableNode_callbackValueSource(server, propertyId, source);
    if(res == UA_STATUSCODE_GOOD) {
        if(lockCallbacks(server, &propertyId, true) != UA_STATUSCODE_GOOD)
            unbindMinimumSeverity(lod, entry);
    } else {
        UA_NodeId_clear(&entry->minimumSeverityId);
    }
    UA_BrowsePathResult_clear(&bpr);
}

UA_StatusCode
registerLogObjectNode(LogObjectDriver *lod, LogObjectEntry *entry) {
    UA_Server *server = lod->driver.server;
    UA_StatusCode res =
        lod->backend.registerLogObject(server, lod->backend.context,
                                       &entry->nodeId, &entry->settings);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    LIST_INSERT_HEAD(&lod->logObjects, entry, pointers);

    /* The Logs Folder resolves to all LogObjects of the Server (Part 26, 7.3) */
    UA_NodeClass nc = UA_NODECLASS_UNSPECIFIED;
    if(UA_Server_readNodeClass(server, UA_NS0ID(LOGS), &nc) == UA_STATUSCODE_GOOD) {
        res = UA_Server_addReference(server, UA_NS0ID(LOGS), UA_NS0ID(ORGANIZES),
                                     UA_EXPANDEDNODEID_NODEID(entry->nodeId), true);
        if(res == UA_STATUSCODE_GOOD)
            entry->logsReferenceAdded = true;
        else if(res == UA_STATUSCODE_BADDUPLICATEREFERENCENOTALLOWED)
            res = UA_STATUSCODE_GOOD;
    }

    /* The optional ReleaseContinuationPoint Method is not instantiated by
     * default. Reference the Method of the type, as done for the Methods of
     * instantiated Objects. */
    if(res == UA_STATUSCODE_GOOD && !hasChild(server, &entry->nodeId, "ReleaseContinuationPoint")) {
        res = UA_Server_addReference(server, entry->nodeId, UA_NS0ID(HASCOMPONENT),
            UA_EXPANDEDNODEID_NODEID(UA_NS0ID(LOGOBJECTTYPE_RELEASECONTINUATIONPOINT)), true);
        if(res == UA_STATUSCODE_GOOD)
            entry->releaseReferenceAdded = true;
    }

    /* The Properties mirror the settings. Writing them can run application code
     * that deletes the LogObject again. Then there is nothing left to do. */
    useLogObjectEntries(lod);
    if(res == UA_STATUSCODE_GOOD)
        mirrorLogObjectProperties(lod, entry);
    if(entry->removed) {
        releaseLogObjectEntries(lod);
        return UA_STATUSCODE_GOOD;
    }
    if(res == UA_STATUSCODE_GOOD) {
        bindMinimumSeverity(lod, entry);
        res = bindLogObjectMethods(lod, &entry->nodeId);
    }

    /* The LogObject may have records from before. They are deleted together with
     * the node. */
    if(res != UA_STATUSCODE_GOOD) {
        unregisterLogObjectNode(lod, entry, false);
        rememberClosedLogObject(lod, &entry->nodeId);
    }
    releaseLogObjectEntries(lod);
    return res;
}

UA_StatusCode
registerServerLog(LogObjectDriver *lod) {
    LogObjectEntry *entry = &lod->serverLog;
    memset(entry, 0, sizeof(LogObjectEntry));
    entry->nodeId = UA_NS0ID(SERVERLOG);
    entry->settings = lod->serverLogSettings;
    entry->isServerLog = true;
    UA_StatusCode res = registerLogObjectNode(lod, entry);
    lod->serverLogRegistered = (res == UA_STATUSCODE_GOOD && !entry->removed);
    return res;
}

void
unregisterLogObjectNode(LogObjectDriver *lod, LogObjectEntry *entry,
                        UA_Boolean deleteRecords) {
    UA_Server *server = lod->driver.server;
    releaseContinuationPoints(lod, NULL, &entry->nodeId);
    unbindMinimumSeverity(lod, entry);
    if(entry->logsReferenceAdded)
        UA_Server_deleteReference(server, UA_NS0ID(LOGS), UA_NS0ID(ORGANIZES), true,
                                  UA_EXPANDEDNODEID_NODEID(entry->nodeId), true);
    if(entry->releaseReferenceAdded)
        UA_Server_deleteReference(server, entry->nodeId, UA_NS0ID(HASCOMPONENT), true,
            UA_EXPANDEDNODEID_NODEID(UA_NS0ID(LOGOBJECTTYPE_RELEASECONTINUATIONPOINT)), true);
    entry->logsReferenceAdded = false;
    entry->releaseReferenceAdded = false;
    lod->backend.unregisterLogObject(server, lod->backend.context, &entry->nodeId,
                                     deleteRecords);
    LIST_REMOVE(entry, pointers);
}

/*************/
/* Instances */
/*************/

/* Every instance of the LogObjectType and its subtypes is a LogObject: also
 * the instances of companion specifications loaded from a nodeset. The driver
 * installs the lifecycle of the types to register new instances and scans for
 * the existing ones when it starts. */

/* An InstanceDeclaration below an ObjectType or VariableType describes the
 * instances of that type and is not a LogObject itself */
static UA_Boolean
isInstanceDeclaration(UA_Server *server, const UA_NodeId *nodeId) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *nodeId;
    bd.browseDirection = UA_BROWSEDIRECTION_INVERSE;
    bd.referenceTypeId = UA_NS0ID(HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.nodeClassMask = UA_NODECLASS_OBJECTTYPE | UA_NODECLASS_VARIABLETYPE;
    size_t resultsSize = 0;
    UA_ExpandedNodeId *results = NULL;
    UA_StatusCode res = UA_Server_browseRecursive(server, &bd, &resultsSize, &results);
    UA_Array_delete(results, resultsSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    return res == UA_STATUSCODE_GOOD && resultsSize > 0;
}

/* The settings of an instance come from its Properties if they are present
 * and valid. Otherwise the defaults of the driver apply. */
static UA_LogObjectSettings
readInstanceSettings(LogObjectDriver *lod, const UA_NodeId *nodeId) {
    UA_Server *server = lod->driver.server;
    UA_LogObjectSettings s = lod->defaultSettings;
    UA_Variant v;
    UA_Variant_init(&v);
    if(UA_Server_readObjectProperty(server, *nodeId, UA_QUALIFIEDNAME(0, "MaxRecords"),
                                    &v) == UA_STATUSCODE_GOOD &&
       UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_UINT32]) &&
       *(UA_UInt32*)v.data > 0)
        s.maxRecords = *(UA_UInt32*)v.data;
    UA_Variant_clear(&v);
    /* Zero is invalid (Part 26, 5.2). It is also the initial value of a Property
     * without a value. Only a limit from the default can replace it. */
    UA_Double duration;
    if(readMaxStorageDuration(server, nodeId, &duration)) {
        if(duration > 0.0)
            s.maxStorageDuration = duration;
        else if(s.maxStorageDuration == 0.0)
            UA_LOG_WARNING(UA_Server_getConfig(server)->logging, UA_LOGCATEGORY_SERVER,
                           "LogObject: The MaxStorageDuration of %N is not valid. "
                           "The LogObject has no time limit.", *nodeId);
    }
    if(UA_Server_readObjectProperty(server, *nodeId,
                                    UA_QUALIFIEDNAME(0, "MinimumSeverity"),
                                    &v) == UA_STATUSCODE_GOOD &&
       UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_UINT16])) {
        UA_UInt16 severity = *(UA_UInt16*)v.data;
        if(severity >= 1 && severity <= 1000)
            s.minimumSeverity = severity;
    }
    UA_Variant_clear(&v);
    return s;
}

static UA_StatusCode
registerInstance(LogObjectDriver *lod, const UA_NodeId *nodeId) {
    UA_Server *server = lod->driver.server;
    if(findLogObjectEntry(lod, nodeId) || isInstanceDeclaration(server, nodeId))
        return UA_STATUSCODE_GOOD;

    /* A ServerLog that was deleted and created again while the driver runs */
    const UA_NodeId serverLogId = UA_NS0ID(SERVERLOG);
    if(lod->serverLogEnabled && UA_NodeId_equal(nodeId, &serverLogId)) {
        UA_StatusCode slRes = registerServerLog(lod);
        if(lod->serverLogRegistered)
            activateLogCapture(lod, true);
        return slRes;
    }

    LogObjectEntry *entry = (LogObjectEntry*)UA_calloc(1, sizeof(LogObjectEntry));
    if(!entry)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_StatusCode res = UA_NodeId_copy(nodeId, &entry->nodeId);
    if(res == UA_STATUSCODE_GOOD) {
        entry->settings = readInstanceSettings(lod, nodeId);
        res = registerLogObjectNode(lod, entry);
    }
    if(res != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&entry->nodeId);
        UA_free(entry);
    }
    return res;
}

static LogObjectTypeLifecycle *
findTypeLifecycle(LogObjectDriver *lod, const UA_NodeId *typeId) {
    for(size_t i = 0; i < lod->typesSize; i++) {
        if(UA_NodeId_equal(&lod->types[i].typeId, typeId))
            return &lod->types[i];
    }
    return NULL;
}

/* A LogObject that cannot be registered stays in place, unserved */
static UA_StatusCode
serveInstance(LogObjectDriver *lod, const UA_NodeId *nodeId) {
    UA_StatusCode res = registerInstance(lod, nodeId);
    if(res != UA_STATUSCODE_GOOD)
        UA_LOG_WARNING(UA_Server_getConfig(lod->driver.server)->logging, UA_LOGCATEGORY_SERVER,
                       "LogObject: Could not serve the LogObject %N (%s)",
                       *nodeId, UA_StatusCode_name(res));
    return res;
}

/* The lifecycle callbacks run in the session that adds or deletes the node.
 * The constructor of the application runs first, it may replace the context.
 * The driver then continues in the admin session: the access rights of a client
 * do not apply to the changes the driver makes. */
static UA_StatusCode
logObjectConstructor(UA_Server *server, const UA_NodeId *sessionId,
                     void *sessionContext, const UA_NodeId *typeNodeId,
                     void *typeNodeContext, const UA_NodeId *nodeId,
                     void **nodeContext) {
    LogObjectDriver *lod = findLogObjectDriver(server);
    if(!lod)
        return UA_STATUSCODE_GOOD;
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    LogObjectTypeLifecycle *tl = findTypeLifecycle(lod, typeNodeId);
    if(tl && tl->application.constructor)
        res = tl->application.constructor(server, sessionId, sessionContext, typeNodeId,
                                          typeNodeContext, nodeId, nodeContext);
    if(res != UA_STATUSCODE_GOOD || lod->driver.state != UA_LIFECYCLESTATE_STARTED)
        return res;
    res = UA_Server_pushAdminSession(server);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    serveInstance(lod, nodeId);
    UA_Server_popSession(server);
    return UA_STATUSCODE_GOOD;
}

/* A deleted LogObject loses its records. The destructor of the application
 * runs last. */
static void
logObjectDestructor(UA_Server *server, const UA_NodeId *sessionId,
                    void *sessionContext, const UA_NodeId *typeNodeId,
                    void *typeNodeContext, const UA_NodeId *nodeId,
                    void **nodeContext) {
    LogObjectDriver *lod = findLogObjectDriver(server);
    if(!lod)
        return;
    LogObjectEntry *entry = findLogObjectEntry(lod, nodeId);
    if(entry) {
        if(entry->isServerLog) {
            activateLogCapture(lod, false);
            lod->serverLogRegistered = false;
        }
        UA_Boolean admin = (UA_Server_pushAdminSession(server) == UA_STATUSCODE_GOOD);
        unregisterLogObjectNode(lod, entry, true);
        if(admin)
            UA_Server_popSession(server);
        freeLogObjectEntry(lod, entry);
    } else {
        /* The LogObject was not served. It may have records from before. */
        lod->backend.unregisterLogObject(server, lod->backend.context, nodeId, true);
    }
    LogObjectTypeLifecycle *tl = findTypeLifecycle(lod, typeNodeId);
    if(tl && tl->application.destructor)
        tl->application.destructor(server, sessionId, sessionContext, typeNodeId,
                                   typeNodeContext, nodeId, nodeContext);
}

/* Forget the types that were deleted */
static void
pruneTypeLifecycles(LogObjectDriver *lod) {
    size_t i = 0;
    while(i < lod->typesSize) {
        UA_NodeClass nc = UA_NODECLASS_UNSPECIFIED;
        if(UA_Server_readNodeClass(lod->driver.server, lod->types[i].typeId, &nc) !=
           UA_STATUSCODE_BADNODEIDUNKNOWN) {
            i++;
            continue;
        }
        UA_NodeId_clear(&lod->types[i].typeId);
        lod->types[i] = lod->types[--lod->typesSize];
    }
}

/* Install and lock the lifecycle on a type that is not served yet. A type that
 * was deleted and created again with the same NodeId is served anew. */
static UA_StatusCode
installTypeLifecycle(LogObjectDriver *lod, const UA_NodeId *typeId) {
    UA_Server *server = lod->driver.server;
    UA_NodeTypeLifecycle application;
    UA_StatusCode res = UA_Server_getNodeTypeLifecycle(server, *typeId, &application);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    LogObjectTypeLifecycle *tl = findTypeLifecycle(lod, typeId);
    if(tl && application.constructor == logObjectConstructor)
        return UA_STATUSCODE_GOOD;
    if(!tl) {
        LogObjectTypeLifecycle *types = (LogObjectTypeLifecycle*)
            UA_realloc(lod->types, (lod->typesSize + 1) * sizeof(LogObjectTypeLifecycle));
        if(!types)
            return UA_STATUSCODE_BADOUTOFMEMORY;
        lod->types = types;
        tl = &lod->types[lod->typesSize];
        res = UA_NodeId_copy(typeId, &tl->typeId);
        if(res != UA_STATUSCODE_GOOD)
            return res;
        lod->typesSize++;
    }
    tl->application = application;
    UA_NodeTypeLifecycle lifecycle = application;
    lifecycle.constructor = logObjectConstructor;
    lifecycle.destructor = logObjectDestructor;
    res = UA_Server_setNodeTypeLifecycle(server, *typeId, lifecycle);
    if(res != UA_STATUSCODE_GOOD)
        return res; /* Not restored later, the constructor is not the driver's */
    return lockCallbacks(server, typeId, true);
}

/* Restore the previous lifecycles where the driver's lifecycle is still set */
void
restoreLogObjectTypeLifecycles(LogObjectDriver *lod) {
    UA_Server *server = lod->driver.server;
    for(size_t i = 0; i < lod->typesSize; i++) {
        LogObjectTypeLifecycle *tl = &lod->types[i];
        UA_NodeTypeLifecycle current;
        if(UA_Server_getNodeTypeLifecycle(server, tl->typeId, &current) ==
           UA_STATUSCODE_GOOD && current.constructor == logObjectConstructor) {
            lockCallbacks(server, &tl->typeId, false);
            UA_Server_setNodeTypeLifecycle(server, tl->typeId, tl->application);
        }
        UA_NodeId_clear(&tl->typeId);
    }
    UA_free(lod->types);
    lod->types = NULL;
    lod->typesSize = 0;
}

static UA_StatusCode
logObjectBrowseAll(UA_Server *server, const UA_NodeId *start, UA_BrowseDirection direction,
                   const UA_NodeId referenceType, UA_UInt32 nodeClassMask,
                   size_t *resultsSize, UA_ExpandedNodeId **results) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *start;
    bd.browseDirection = direction;
    bd.referenceTypeId = referenceType;
    bd.includeSubtypes = false;
    bd.nodeClassMask = nodeClassMask;
    return UA_Server_browseRecursive(server, &bd, resultsSize, results);
}

UA_StatusCode
serveLogObjectInstances(LogObjectDriver *lod) {
    UA_Server *server = lod->driver.server;
    pruneTypeLifecycles(lod);

    /* The LogObjectType and its subtypes. Lifecycles are not inherited, every
     * type gets its own. */
    size_t subtypesSize = 0;
    UA_ExpandedNodeId *subtypes = NULL;
    UA_NodeId logObjectType = UA_NS0ID(LOGOBJECTTYPE);
    UA_StatusCode res =
        logObjectBrowseAll(server, &logObjectType, UA_BROWSEDIRECTION_FORWARD,
                           UA_NS0ID(HASSUBTYPE), UA_NODECLASS_OBJECTTYPE,
                           &subtypesSize, &subtypes);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = installTypeLifecycle(lod, &logObjectType);
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < subtypesSize; i++) {
        if(UA_ExpandedNodeId_isLocal(&subtypes[i]))
            res = installTypeLifecycle(lod, &subtypes[i].nodeId);
    }
    UA_Array_delete(subtypes, subtypesSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);

    /* Register the existing instances of every type */
    for(size_t i = 0; res == UA_STATUSCODE_GOOD && i < lod->typesSize; i++) {
        size_t instancesSize = 0;
        UA_ExpandedNodeId *instances = NULL;
        res = logObjectBrowseAll(server, &lod->types[i].typeId, UA_BROWSEDIRECTION_INVERSE,
                                 UA_NS0ID(HASTYPEDEFINITION), UA_NODECLASS_OBJECT,
                                 &instancesSize, &instances);
        for(size_t j = 0; res == UA_STATUSCODE_GOOD && j < instancesSize; j++) {
            if(UA_ExpandedNodeId_isLocal(&instances[j]))
                serveInstance(lod, &instances[j].nodeId);
        }
        UA_Array_delete(instances, instancesSize, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    }
    return res;
}

#endif /* UA_ENABLE_DRIVER_LOGOBJECT */
