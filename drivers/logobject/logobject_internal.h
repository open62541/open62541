/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#ifndef UA_LOGOBJECT_INTERNAL_H_
#define UA_LOGOBJECT_INTERNAL_H_

#include <open62541/driver/logobject.h>
#include "open62541_queue.h"
#include "../driver_util.h"

_UA_BEGIN_DECLS

#ifdef UA_ENABLE_DRIVER_LOGOBJECT

#define UA_DRIVER_LOGOBJECT_NAME "logobject"

/* A LogObject served by the driver */
typedef struct LogObjectEntry {
    LIST_ENTRY(LogObjectEntry) pointers;
    UA_NodeId nodeId;
    UA_LogObjectSettings settings;
    UA_Boolean isServerLog;
    UA_Boolean logsReferenceAdded;    /* Organizes from the Logs Folder */
    UA_Boolean releaseReferenceAdded; /* HasComponent to the type's
                                       * ReleaseContinuationPoint Method */
} LogObjectEntry;

/* A continuation point of the GetRecords Method. It stores the filter of the
 * original call together with the cursor of the backend. */
typedef struct LogObjectContinuationPoint {
    LIST_ENTRY(LogObjectContinuationPoint) pointers;
    UA_NodeId sessionId;
    UA_UInt32 requestNumber; /* The request that returned it to the client */
    UA_Guid identifier; /* Returned to the client as a 16-byte ByteString */
    UA_NodeId logObjectId;
    UA_DateTime startTime;
    UA_DateTime endTime;
    UA_UInt16 minimumSeverity;
    UA_LogRecordMask requestMask;
    UA_UInt32 maxReturnRecords;
    UA_LogObjectCursor cursor;
} LogObjectContinuationPoint;

/* A Method node of an instance or a subtype. The previous callback is restored
 * when the driver stops. */
typedef struct {
    UA_NodeId methodId;
    UA_MethodCallback callback;
    UA_MethodCallback previous;
} LogObjectBoundMethod;

typedef struct LogObjectDriver {
    UA_Driver driver; /* Must be the first member */
    UA_LogObjectBackend backend;

    /* Parameters, read on every start */
    UA_Boolean serverLogEnabled;
    UA_LogObjectSettings serverLogSettings;
    UA_UInt32 maxRecordsPerCall;
    UA_UInt16 maxContinuationPoints;

    /* The LogObjects. The ServerLog entry is part of the driver. */
    LIST_HEAD(, LogObjectEntry) logObjects;
    LogObjectEntry serverLog;
    UA_Boolean serverLogRegistered;

    /* The Methods of the LogObjectType and the own Methods of the instances */
    UA_SavedMethod savedTypeMethods[2];
    size_t installedTypeMethods;
    LogObjectBoundMethod *boundMethods;
    size_t boundMethodsSize;
    UA_Boolean cleanupPending; /* Stop could not release all nodes */

    /* Value of a MaxLogObjectContinuationPoints Property that the application
     * had added. Restored when the driver stops. */
    UA_Variant previousMaxContinuationPoints;

    LIST_HEAD(, LogObjectContinuationPoint) continuationPoints; /* Newest first */

    /* The Service call that is being processed. The results of all its
     * GetRecords operations have to fit into one response message. */
    UA_UInt32 requestChannelId; /* Zero between the calls */
    UA_UInt32 requestNumber;    /* Counts the requests, never zero */
    UA_NodeId requestSessionId; /* Shallow copy, a Guid */
    size_t requestResultSize;   /* Size of the records returned so far */
} LogObjectDriver;

/* Identify the driver before casting a generic UA_Driver */
UA_Boolean
isLogObjectDriver(const UA_Driver *driver);

/* The LogObject driver of the server, also when it is not started */
LogObjectDriver *
findLogObjectDriver(UA_Server *server);

UA_DateTime
logObjectNow(LogObjectDriver *lod);

/* A Duration in ms of at least one DateTime tick that fits into an Int64 tick
 * count (rejects NaN and infinity) */
UA_Boolean
logObjectValidDuration(UA_Double ms);

LogObjectEntry *
findLogObjectEntry(LogObjectDriver *lod, const UA_NodeId *logObjectId);

/* Append a record to a LogObject and, per Part 26 7.2, also to the ServerLog.
 * Returns the result of the LogObject. The driver lock must be held. */
UA_StatusCode
addLogObjectRecord(LogObjectDriver *lod, LogObjectEntry *entry,
                   const UA_LogRecord *record);

/* Namespace zero: create the ServerLog and register the LogObjects. The driver
 * owns the nodes it creates and deletes them when it stops. */
UA_StatusCode
createServerLogNodes(LogObjectDriver *lod);

UA_StatusCode
deleteServerLogNodes(LogObjectDriver *lod);

UA_StatusCode
registerLogObjectNode(LogObjectDriver *lod, LogObjectEntry *entry);

/* Register the ServerLog with the settings of the parameters */
UA_StatusCode
registerServerLog(LogObjectDriver *lod);

void
unregisterLogObjectNode(LogObjectDriver *lod, LogObjectEntry *entry,
                        UA_Boolean deleteRecords);

/* The Methods of the LogObjectType. They are referenced from the instances that
 * do not have own Methods. */
UA_StatusCode
setLogObjectTypeMethods(LogObjectDriver *lod, UA_Boolean install);

void
unbindLogObjectMethods(LogObjectDriver *lod);

/* Methods and continuation points */
UA_StatusCode
logObjectGetRecordsMethod(UA_Server *server, const UA_NodeId *sessionId,
                          void *sessionContext, const UA_NodeId *methodId,
                          void *methodContext, const UA_NodeId *objectId,
                          void *objectContext, size_t inputSize,
                          const UA_Variant *input, size_t outputSize,
                          UA_Variant *output);

UA_StatusCode
logObjectReleaseContinuationPointMethod(UA_Server *server, const UA_NodeId *sessionId,
                                        void *sessionContext, const UA_NodeId *methodId,
                                        void *methodContext, const UA_NodeId *objectId,
                                        void *objectContext, size_t inputSize,
                                        const UA_Variant *input, size_t outputSize,
                                        UA_Variant *output);

/* Release the continuation points of a Session (NULL for all Sessions) and of
 * a LogObject (NULL for all LogObjects) */
void
releaseContinuationPoints(LogObjectDriver *lod, const UA_NodeId *sessionId,
                          const UA_NodeId *logObjectId);

#endif /* UA_ENABLE_DRIVER_LOGOBJECT */

_UA_END_DECLS

#endif /* UA_LOGOBJECT_INTERNAL_H_ */
