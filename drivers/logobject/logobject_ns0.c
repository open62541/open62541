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
            char *name, void *value, const UA_DataType *type) {
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", name);
    attr.dataType = type->typeId;
    attr.valueRank = UA_VALUERANK_SCALAR;
    attr.accessLevel = UA_ACCESSLEVELMASK_READ;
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
                    "MaxLogObjectContinuationPoints", &max, &UA_TYPES[UA_TYPES_UINT16]);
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
                          "MaxRecords", &s->maxRecords, &UA_TYPES[UA_TYPES_UINT32]);
    if(res == UA_STATUSCODE_GOOD && s->maxStorageDuration > 0.0)
        res = addProperty(server, UA_NS0ID(SERVERLOG_MAXSTORAGEDURATION), UA_NS0ID(SERVERLOG),
                          "MaxStorageDuration", &s->maxStorageDuration,
                          &UA_TYPES[UA_TYPES_DURATION]);
    if(res == UA_STATUSCODE_GOOD)
        res = addProperty(server, UA_NS0ID(SERVERLOG_MINIMUMSEVERITY), UA_NS0ID(SERVERLOG),
                          "MinimumSeverity", &s->minimumSeverity, &UA_TYPES[UA_TYPES_UINT16]);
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

/* Set and lock the callback of an own Method of an instance or a subtype */
static UA_StatusCode
bindMethod(LogObjectDriver *lod, const UA_NodeId *methodId, UA_MethodCallback callback) {
    if(isTypeMethod(methodId))
        return UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < lod->boundMethodsSize; i++) {
        if(UA_NodeId_equal(&lod->boundMethods[i].methodId, methodId))
            return UA_STATUSCODE_GOOD;
    }
    UA_Server *server = lod->driver.server;
    UA_MethodCallback previous = NULL;
    UA_StatusCode res = UA_Server_getMethodNodeCallback(server, *methodId, &previous);
    if(res == UA_STATUSCODE_BADNODECLASSINVALID)
        return UA_STATUSCODE_GOOD; /* Not a Method */
    if(res != UA_STATUSCODE_GOOD)
        return res;
    LogObjectBoundMethod *bm = (LogObjectBoundMethod*)
        UA_realloc(lod->boundMethods,
                   (lod->boundMethodsSize + 1) * sizeof(LogObjectBoundMethod));
    if(!bm)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    lod->boundMethods = bm;
    bm = &lod->boundMethods[lod->boundMethodsSize];
    res = UA_NodeId_copy(methodId, &bm->methodId);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = UA_Server_setMethodNodeCallback(server, *methodId, callback);
    if(res != UA_STATUSCODE_GOOD) {
        UA_NodeId_clear(&bm->methodId);
        return res;
    }
    bm->callback = callback;
    bm->previous = previous;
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
    UA_StatusCode res = UA_STATUSCODE_GOOD;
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

static UA_Boolean
hasChild(UA_Server *server, const UA_NodeId *nodeId, char *name) {
    UA_QualifiedName qn = UA_QUALIFIEDNAME(0, name);
    UA_BrowsePathResult bpr = UA_Server_browseSimplifiedBrowsePath(server, *nodeId, 1, &qn);
    UA_Boolean found = (bpr.statusCode == UA_STATUSCODE_GOOD && bpr.targetsSize > 0);
    UA_BrowsePathResult_clear(&bpr);
    return found;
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

    /* The Properties mirror the settings */
    if(res == UA_STATUSCODE_GOOD) {
        UA_Server_writeObjectProperty_scalar(server, entry->nodeId,
                                             UA_QUALIFIEDNAME(0, "MaxRecords"),
                                             &entry->settings.maxRecords,
                                             &UA_TYPES[UA_TYPES_UINT32]);
        UA_Server_writeObjectProperty_scalar(server, entry->nodeId,
                                             UA_QUALIFIEDNAME(0, "MinimumSeverity"),
                                             &entry->settings.minimumSeverity,
                                             &UA_TYPES[UA_TYPES_UINT16]);
        if(entry->settings.maxStorageDuration > 0.0)
            UA_Server_writeObjectProperty_scalar(server, entry->nodeId,
                                                 UA_QUALIFIEDNAME(0, "MaxStorageDuration"),
                                                 &entry->settings.maxStorageDuration,
                                                 &UA_TYPES[UA_TYPES_DURATION]);
        res = bindLogObjectMethods(lod, &entry->nodeId);
    }

    if(res != UA_STATUSCODE_GOOD)
        unregisterLogObjectNode(lod, entry, false);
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
    lod->serverLogRegistered = (res == UA_STATUSCODE_GOOD);
    return res;
}

void
unregisterLogObjectNode(LogObjectDriver *lod, LogObjectEntry *entry,
                        UA_Boolean deleteRecords) {
    UA_Server *server = lod->driver.server;
    releaseContinuationPoints(lod, NULL, &entry->nodeId);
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

#endif /* UA_ENABLE_DRIVER_LOGOBJECT */
