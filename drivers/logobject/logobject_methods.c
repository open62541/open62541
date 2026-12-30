/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "logobject_internal.h"

#ifdef UA_ENABLE_DRIVER_LOGOBJECT

#include <string.h>

/* The GetRecords and ReleaseContinuationPoint Methods of Part 26 (5.3, 5.4).
 * The Method callbacks run under the server lock, which includes the driver
 * lock. Access is checked by the AccessControl plugin (Part 26, 5.11). */

#define UA_LOGRECORDMASK_ALL                                            \
    (UA_LOGRECORDMASK_EVENTTYPE | UA_LOGRECORDMASK_SOURCENODE |         \
     UA_LOGRECORDMASK_SOURCENAME | UA_LOGRECORDMASK_TRACECONTEXT |      \
     UA_LOGRECORDMASK_ADDITIONALDATA)

static UA_StatusCode
checkOutputArguments(size_t outputSize, size_t expected) {
    return (outputSize == expected) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADINTERNALERROR;
}

static UA_Boolean
scalarInput(const UA_Variant *v, const UA_DataType *type) {
    return v->data != NULL && UA_Variant_hasScalarType(v, type);
}

/***********************/
/* Continuation points */
/***********************/

static void
deleteContinuationPoint(LogObjectContinuationPoint *cp) {
    LIST_REMOVE(cp, pointers);
    UA_NodeId_clear(&cp->sessionId);
    UA_NodeId_clear(&cp->logObjectId);
    UA_free(cp);
}

void
releaseContinuationPoints(LogObjectDriver *lod, const UA_NodeId *sessionId,
                          const UA_NodeId *logObjectId) {
    LogObjectContinuationPoint *cp, *tmp;
    LIST_FOREACH_SAFE(cp, &lod->continuationPoints, pointers, tmp) {
        if(sessionId && !UA_NodeId_equal(&cp->sessionId, sessionId))
            continue;
        if(logObjectId && !UA_NodeId_equal(&cp->logObjectId, logObjectId))
            continue;
        deleteContinuationPoint(cp);
    }
}

static LogObjectContinuationPoint *
findContinuationPoint(LogObjectDriver *lod, const UA_NodeId *sessionId,
                      const UA_ByteString *identifier) {
    if(identifier->length != sizeof(UA_Guid))
        return NULL;
    LogObjectContinuationPoint *cp;
    LIST_FOREACH(cp, &lod->continuationPoints, pointers) {
        if(UA_NodeId_equal(&cp->sessionId, sessionId) &&
           memcmp(identifier->data, &cp->identifier, sizeof(UA_Guid)) == 0)
            return cp;
    }
    return NULL;
}

/* The number of the client request the call belongs to. Zero for a local call,
 * which is a request of its own. */
static UA_UInt32
currentRequest(LogObjectDriver *lod, const UA_NodeId *sessionId) {
    if(lod->requestChannelId == 0 ||
       !UA_NodeId_equal(&lod->requestSessionId, sessionId))
        return 0;
    return lod->requestNumber;
}

/* Find the continuation point that makes room for a new one. Below the limit
 * that is none. At the limit it is the oldest one of the Session that was
 * returned by an earlier request. The client does not have those of the current
 * request yet (Part 4, 7.9). */
static UA_StatusCode
findReplaced(LogObjectDriver *lod, const UA_NodeId *sessionId,
             LogObjectContinuationPoint **replaced) {
    UA_UInt32 request = currentRequest(lod, sessionId);
    size_t count = 0;
    LogObjectContinuationPoint *cp, *oldest = NULL;
    LIST_FOREACH(cp, &lod->continuationPoints, pointers) {
        if(!UA_NodeId_equal(&cp->sessionId, sessionId))
            continue;
        if(request == 0 || cp->requestNumber != request)
            oldest = cp;
        count++;
    }
    *replaced = NULL;
    if(lod->maxContinuationPoints == 0 || count < lod->maxContinuationPoints)
        return UA_STATUSCODE_GOOD;
    *replaced = oldest;
    return (oldest) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNOCONTINUATIONPOINTS;
}

static LogObjectContinuationPoint *
newContinuationPoint(const UA_NodeId *sessionId, const UA_NodeId *logObjectId) {
    LogObjectContinuationPoint *cp = (LogObjectContinuationPoint*)
        UA_calloc(1, sizeof(LogObjectContinuationPoint));
    if(!cp)
        return NULL;
    UA_StatusCode res = UA_NodeId_copy(logObjectId, &cp->logObjectId);
    if(res == UA_STATUSCODE_GOOD)
        res = UA_NodeId_copy(sessionId, &cp->sessionId);
    if(res == UA_STATUSCODE_GOOD)
        return cp;
    UA_NodeId_clear(&cp->logObjectId);
    UA_free(cp);
    return NULL;
}

/* Remove the optional fields that were not requested (Part 26, 5.8) */
static void
applyRequestMask(UA_LogRecord *r, UA_LogRecordMask mask) {
    if(!(mask & UA_LOGRECORDMASK_EVENTTYPE) && r->eventType) {
        UA_NodeId_delete(r->eventType);
        r->eventType = NULL;
    }
    if(!(mask & UA_LOGRECORDMASK_SOURCENODE) && r->sourceNode) {
        UA_NodeId_delete(r->sourceNode);
        r->sourceNode = NULL;
    }
    if(!(mask & UA_LOGRECORDMASK_SOURCENAME) && r->sourceName) {
        UA_String_delete(r->sourceName);
        r->sourceName = NULL;
    }
    if(!(mask & UA_LOGRECORDMASK_TRACECONTEXT) && r->traceContext) {
        UA_TraceContextDataType_delete(r->traceContext);
        r->traceContext = NULL;
    }
    if(!(mask & UA_LOGRECORDMASK_ADDITIONALDATA) && r->additionalData) {
        UA_Array_delete(r->additionalData, r->additionalDataSize,
                        &UA_TYPES[UA_TYPES_NAMEVALUEPAIR]);
        r->additionalData = NULL;
        r->additionalDataSize = 0;
    }
}

/*************/
/* Page size */
/*************/

/* Reserved for the message header and the security of every chunk */
#define RESPONSE_OVERHEAD 1024
#define CHUNK_OVERHEAD 256

/* Reserved for every result of the request without its records: the status, the
 * status of six arguments, two Variants and the continuation point are 75
 * bytes. A Method does not know the number of calls in the request. */
#define RESULT_OVERHEAD 80
#define RESULTS_DEFAULT 100 /* Without maxNodesPerMethodCall */

static UA_UInt32
channelLimit(LogObjectDriver *lod, const char *key) {
    UA_UInt32 value = 0;
    UA_StatusCode res =
        UA_Server_getSecureChannelAttribute_scalar(
            lod->driver.server, lod->requestChannelId,
            UA_QUALIFIEDNAME(0, (char*)(uintptr_t)key), &UA_TYPES[UA_TYPES_UINT32], &value);
    return (res == UA_STATUSCODE_GOOD) ? value : 0;
}

static size_t
minLimit(size_t limit, size_t other) {
    return (other > 0 && other < limit) ? other : limit;
}

/* The size of the records that still fit into the response. Both sides can
 * limit the size of a message. The space reserved for the other results is
 * returned as well. */
static size_t
remainingResponseSize(LogObjectDriver *lod, const UA_NodeId *sessionId,
                      size_t *reserved) {
    *reserved = 0;
    if(currentRequest(lod, sessionId) == 0)
        return SIZE_MAX; /* A local call */
    size_t limit = SIZE_MAX;
    limit = minLimit(limit, channelLimit(lod, "recv-max-message-size"));
    limit = minLimit(limit, channelLimit(lod, "send-max-message-size"));
    size_t chunks = minLimit(minLimit(SIZE_MAX, channelLimit(lod, "recv-max-chunk-count")),
                             channelLimit(lod, "send-max-chunk-count"));
    size_t chunkSize = channelLimit(lod, "send-buffer-size");
    if(chunkSize > CHUNK_OVERHEAD && chunks < SIZE_MAX / chunkSize)
        limit = minLimit(limit, chunks * (chunkSize - CHUNK_OVERHEAD));
    if(limit == SIZE_MAX)
        return SIZE_MAX;

    size_t results = UA_Server_getConfig(lod->driver.server)->maxNodesPerMethodCall;
    if(results == 0)
        results = RESULTS_DEFAULT;
    *reserved = (results < limit / 2 / RESULT_OVERHEAD) ?
        results * RESULT_OVERHEAD : limit / 2;
    size_t used = lod->requestResultSize + RESPONSE_OVERHEAD + *reserved;
    return (limit > used) ? limit - used : 0;
}

/* The arguments of the original call */
typedef struct {
    UA_DateTime startTime;
    UA_DateTime endTime;
    UA_UInt32 maxReturnRecords;
    UA_UInt16 minimumSeverity;
    UA_LogRecordMask requestMask;
} GetRecordsFilter;

/* The records of one call */
typedef struct {
    size_t recordsSize;
    UA_LogRecord *records;
    size_t encodedSize; /* Of the records */
    UA_LogObjectCursor nextCursor;
    UA_Boolean moreAvailable;
} RecordsPage;

/* Read the records from the backend. Returns only as many records as fit into
 * the response, the others are left for the next call (Part 26, 5.3). Then the
 * backend is asked again for the smaller number to get the matching cursor. The
 * first record of a request can use the space reserved for the other results. A
 * large record could not be read at all otherwise. */
static UA_StatusCode
readPage(LogObjectDriver *lod, const LogObjectEntry *entry, const UA_NodeId *sessionId,
         const GetRecordsFilter *f, UA_LogObjectCursor cursor, RecordsPage *page) {
    /* The server can impose a limit below MaxReturnRecords */
    size_t limit = f->maxReturnRecords;
    UA_UInt32 cap = lod->maxRecordsPerCall;
    if(cap > 0 && (limit == 0 || limit > cap))
        limit = cap;
    if(limit == 0)
        limit = entry->settings.maxRecords;

    size_t reserved;
    size_t maxSize = remainingResponseSize(lod, sessionId, &reserved);
    size_t maxFirst = (lod->requestResultSize == 0) ? maxSize + reserved : maxSize;
    page->encodedSize = 0;
    while(limit > 0) {
        page->recordsSize = 0;
        page->records = NULL;
        page->nextCursor = cursor;
        page->moreAvailable = false;
        UA_StatusCode res =
            lod->backend.getRecords(lod->driver.server, lod->backend.context,
                                    &entry->nodeId, f->startTime, f->endTime,
                                    f->minimumSeverity, cursor, limit,
                                    logObjectNow(lod), &page->recordsSize,
                                    &page->records, &page->nextCursor,
                                    &page->moreAvailable);
        if(res != UA_STATUSCODE_GOOD)
            return res;

        /* Remove the optional fields that were not requested */
        size_t size = 0;
        size_t fitting = 0;
        for(size_t i = 0; i < page->recordsSize; i++) {
            applyRequestMask(&page->records[i], f->requestMask);
            size += UA_calcSizeBinary(&page->records[i], &UA_TYPES[UA_TYPES_LOGRECORD], NULL);
            if(size <= ((i == 0) ? maxFirst : maxSize))
                fitting++;
        }
        if(fitting == page->recordsSize) {
            page->encodedSize = size;
            return UA_STATUSCODE_GOOD;
        }
        UA_Array_delete(page->records, page->recordsSize, &UA_TYPES[UA_TYPES_LOGRECORD]);
        limit = fitting;
    }

    /* Not even one record fits. An earlier GetRecords of the same request took
     * the space: the client continues with the next call. */
    page->recordsSize = 0;
    page->records = NULL;
    page->nextCursor = cursor;
    page->moreAvailable = true;
    return (lod->requestResultSize > 0) ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADRESPONSETOOLARGE;
}

/**************/
/* GetRecords */
/**************/

UA_StatusCode
logObjectGetRecordsMethod(UA_Server *server, const UA_NodeId *sessionId,
                          void *sessionContext, const UA_NodeId *methodId,
                          void *methodContext, const UA_NodeId *objectId,
                          void *objectContext, size_t inputSize,
                          const UA_Variant *input, size_t outputSize,
                          UA_Variant *output) {
    UA_StatusCode res = checkOutputArguments(outputSize, 2);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(inputSize < 6)
        return UA_STATUSCODE_BADARGUMENTSMISSING;

    /* The Call service checked the argument types. The RequestMask arrives as
     * LogRecordMask or UInt32, both are backed by UInt32. */
    if(!scalarInput(&input[0], &UA_TYPES[UA_TYPES_DATETIME]) ||
       !scalarInput(&input[1], &UA_TYPES[UA_TYPES_DATETIME]) ||
       !scalarInput(&input[2], &UA_TYPES[UA_TYPES_UINT32]) ||
       !scalarInput(&input[3], &UA_TYPES[UA_TYPES_UINT16]) ||
       !input[4].data || !UA_Variant_isScalar(&input[4]) ||
       input[4].type->typeKind != UA_DATATYPEKIND_UINT32)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    GetRecordsFilter f;
    f.startTime = *(UA_DateTime*)input[0].data;
    f.endTime = *(UA_DateTime*)input[1].data;
    f.maxReturnRecords = *(UA_UInt32*)input[2].data;
    f.minimumSeverity = *(UA_UInt16*)input[3].data;
    f.requestMask = *(UA_UInt32*)input[4].data;
    const UA_ByteString *cpIn = NULL;
    if(input[5].data && UA_Variant_hasScalarType(&input[5], &UA_TYPES[UA_TYPES_BYTESTRING]))
        cpIn = (const UA_ByteString*)input[5].data;
    UA_Boolean continuation = (cpIn && cpIn->length > 0);

    /* Validate the arguments of a new request (Part 26, Table 3). A
     * continuation uses the arguments of the original call. The text of 5.3
     * names Bad_InvalidArgument for the MinimumSeverity, but Table 3 lists
     * Bad_OutOfRange for exactly this case. */
    if(!continuation) {
        if(f.minimumSeverity < 1 || f.minimumSeverity > 1000)
            return UA_STATUSCODE_BADOUTOFRANGE;
        if(f.startTime != 0 && f.endTime != 0 && f.startTime > f.endTime)
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        if(f.requestMask & ~(UA_LogRecordMask)UA_LOGRECORDMASK_ALL)
            return UA_STATUSCODE_BADINVALIDARGUMENT;
        /* Zero is the null value of a DateTime (Part 6, 5.1.2). It denotes an
         * unbounded time range. */
        if(f.startTime == 0)
            f.startTime = UA_INT64_MIN;
        if(f.endTime == 0)
            f.endTime = UA_INT64_MAX;
    }

    LogObjectDriver *lod = findLogObjectDriver(server);
    if(!lod || lod->driver.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_BADINVALIDSTATE;
    LogObjectEntry *entry = findLogObjectEntry(lod, objectId);
    if(!entry)
        return UA_STATUSCODE_BADNOTSUPPORTED; /* Not served by the driver */

    /* Continue a previous call */
    UA_LogObjectCursor cursor = 0;
    LogObjectContinuationPoint *cp = NULL;
    if(continuation) {
        cp = findContinuationPoint(lod, sessionId, cpIn);
        if(!cp || !UA_NodeId_equal(&cp->logObjectId, objectId))
            return UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
        f.startTime = cp->startTime;
        f.endTime = cp->endTime;
        f.minimumSeverity = cp->minimumSeverity;
        f.requestMask = cp->requestMask;
        f.maxReturnRecords = cp->maxReturnRecords;
        cursor = cp->cursor;
    }

    RecordsPage page;
    res = readPage(lod, entry, sessionId, &f, cursor, &page);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    /* Allocate the output arguments and the continuation point. The state does
     * not change before that has succeeded: the client can repeat a failed call
     * with the same continuation point. */
    LogObjectContinuationPoint *newCp = NULL, *replaced = NULL;
    if(page.moreAvailable && !cp)
        res = findReplaced(lod, sessionId, &replaced);
    UA_LogRecordsDataType *results = UA_LogRecordsDataType_new();
    UA_ByteString *cpOut = UA_ByteString_new();
    if(res == UA_STATUSCODE_GOOD && (!results || !cpOut))
        res = UA_STATUSCODE_BADOUTOFMEMORY;
    if(res == UA_STATUSCODE_GOOD && page.moreAvailable)
        res = UA_ByteString_allocBuffer(cpOut, sizeof(UA_Guid));
    if(res == UA_STATUSCODE_GOOD && page.moreAvailable && !cp) {
        newCp = newContinuationPoint(sessionId, objectId);
        if(!newCp)
            res = UA_STATUSCODE_BADOUTOFMEMORY;
    }
    if(res != UA_STATUSCODE_GOOD) {
        if(results)
            UA_LogRecordsDataType_delete(results);
        if(cpOut)
            UA_ByteString_delete(cpOut);
        UA_Array_delete(page.records, page.recordsSize, &UA_TYPES[UA_TYPES_LOGRECORD]);
        return res;
    }

    if(currentRequest(lod, sessionId) != 0)
        lod->requestResultSize += page.encodedSize;

    /* Keep a continuation point for the remaining records. Every identifier can
     * be used only once. */
    if(!page.moreAvailable) {
        if(cp)
            deleteContinuationPoint(cp);
    } else {
        if(cp) {
            LIST_REMOVE(cp, pointers);
        } else {
            cp = newCp;
            cp->startTime = f.startTime;
            cp->endTime = f.endTime;
            cp->minimumSeverity = f.minimumSeverity;
            cp->requestMask = f.requestMask;
            cp->maxReturnRecords = f.maxReturnRecords;
        }
        cp->requestNumber = currentRequest(lod, sessionId);
        cp->cursor = page.nextCursor;
        cp->identifier = UA_Guid_random();
        memcpy(cpOut->data, &cp->identifier, sizeof(UA_Guid));
        LIST_INSERT_HEAD(&lod->continuationPoints, cp, pointers);
        if(replaced)
            deleteContinuationPoint(replaced);
    }

    /* Set the output arguments. An empty result is an empty array. */
    results->logRecordArraySize = page.recordsSize;
    results->logRecordArray = page.records;
    if(!page.records)
        results->logRecordArray = (UA_LogRecord*)UA_EMPTY_ARRAY_SENTINEL;
    UA_Variant_setScalar(&output[0], results, &UA_TYPES[UA_TYPES_LOGRECORDSDATATYPE]);
    UA_Variant_setScalar(&output[1], cpOut, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return UA_STATUSCODE_GOOD;
}

/****************************/
/* ReleaseContinuationPoint */
/****************************/

UA_StatusCode
logObjectReleaseContinuationPointMethod(UA_Server *server, const UA_NodeId *sessionId,
                                        void *sessionContext, const UA_NodeId *methodId,
                                        void *methodContext, const UA_NodeId *objectId,
                                        void *objectContext, size_t inputSize,
                                        const UA_Variant *input, size_t outputSize,
                                        UA_Variant *output) {
    UA_StatusCode res = checkOutputArguments(outputSize, 0);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    if(inputSize < 1)
        return UA_STATUSCODE_BADARGUMENTSMISSING;
    if(!scalarInput(&input[0], &UA_TYPES[UA_TYPES_BYTESTRING]))
        return UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
    const UA_ByteString *identifier = (const UA_ByteString*)input[0].data;

    LogObjectDriver *lod = findLogObjectDriver(server);
    if(!lod || lod->driver.state != UA_LIFECYCLESTATE_STARTED)
        return UA_STATUSCODE_BADINVALIDSTATE;
    LogObjectContinuationPoint *cp = findContinuationPoint(lod, sessionId, identifier);
    if(!cp || !UA_NodeId_equal(&cp->logObjectId, objectId))
        return UA_STATUSCODE_BADCONTINUATIONPOINTINVALID;
    deleteContinuationPoint(cp);
    return UA_STATUSCODE_GOOD;
}

#endif /* UA_ENABLE_DRIVER_LOGOBJECT */
