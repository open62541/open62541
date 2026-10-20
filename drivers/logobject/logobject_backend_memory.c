/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include <open62541/driver/logobject.h>

#ifdef UA_ENABLE_DRIVER_LOGOBJECT

#include <string.h>

/* Ring buffer of one LogObject. The records are kept in the order of their
 * Time, records with the same Time in the order they were added. The record i
 * (counted from the oldest) lives in slots[(head + i) % maxRecords]. The cursor
 * handed out to the driver is the number of the last record that was examined,
 * 0 starts with the oldest record. */
typedef struct {
    UA_UInt64 cursor; /* Unique number of the record in the slot. A record that
                       * takes the place of another one inherits its number, so
                       * that a reader continues at the same position. */
    UA_UInt64 added;  /* Order in which the records were added */
} UA_LogObjectSlotInfo;

typedef struct {
    UA_NodeId logObjectId;
    UA_LogObjectSettings settings;
    UA_LogRecord *slots; /* settings.maxRecords entries */
    UA_LogObjectSlotInfo *infos; /* Info for the record in the same slot */
    size_t head;         /* Index of the oldest record */
    size_t count;
    UA_UInt64 lastAdded; /* Number of the last added record */
    UA_Boolean open;     /* Closed stores keep their records until the
                          * LogObject is registered again */
} UA_LogObjectMemoryStore;

typedef struct {
#if UA_MULTITHREADING >= 100
    UA_Lock lock;
#endif
    size_t storesSize;
    UA_LogObjectMemoryStore *stores;
} UA_LogObjectMemoryContext;

static UA_LogObjectMemoryStore *
findStore(UA_LogObjectMemoryContext *ctx, const UA_NodeId *logObjectId) {
    for(size_t i = 0; i < ctx->storesSize; i++) {
        if(UA_NodeId_equal(&ctx->stores[i].logObjectId, logObjectId))
            return &ctx->stores[i];
    }
    return NULL;
}

/* Only registered LogObjects take and return records */
static UA_LogObjectMemoryStore *
findOpenStore(UA_LogObjectMemoryContext *ctx, const UA_NodeId *logObjectId) {
    UA_LogObjectMemoryStore *store = findStore(ctx, logObjectId);
    return (store && store->open) ? store : NULL;
}

/* The slot of the i-th record counted from the oldest */
static size_t
slotIndex(const UA_LogObjectMemoryStore *store, size_t i) {
    return (store->head + i) % store->settings.maxRecords;
}

static UA_LogRecord *
slotAt(UA_LogObjectMemoryStore *store, size_t i) {
    return &store->slots[slotIndex(store, i)];
}

static void
evictOldest(UA_LogObjectMemoryStore *store) {
    UA_LogRecord_clear(&store->slots[store->head]);
    memset(&store->infos[store->head], 0, sizeof(UA_LogObjectSlotInfo));
    store->head = (store->head + 1) % store->settings.maxRecords;
    store->count--;
}

/* Is the record older than maxStorageDuration? */
static UA_Boolean
isExpired(const UA_LogObjectMemoryStore *store, UA_DateTime time, UA_DateTime now) {
    if(store->settings.maxStorageDuration <= 0.0)
        return false;
    return time < now -
        (UA_DateTime)(store->settings.maxStorageDuration * UA_DATETIME_MSEC);
}

/* Drop the records that are older than maxStorageDuration */
static void
pruneExpired(UA_LogObjectMemoryStore *store, UA_DateTime now) {
    while(store->count > 0 && isExpired(store, store->slots[store->head].time, now))
        evictOldest(store);
}

/* Apply new settings. A smaller ring keeps the newest records. The cursors of
 * the retained records stay valid. */
static UA_StatusCode
resizeStore(UA_LogObjectMemoryStore *store, const UA_LogObjectSettings *settings) {
    UA_UInt32 newMax = settings->maxRecords;
    if(newMax == store->settings.maxRecords) {
        store->settings = *settings;
        return UA_STATUSCODE_GOOD;
    }
    UA_LogRecord *slots = (UA_LogRecord*)
        UA_Array_new(newMax, &UA_TYPES[UA_TYPES_LOGRECORD]);
    UA_LogObjectSlotInfo *infos = (UA_LogObjectSlotInfo*)
        UA_calloc(newMax, sizeof(UA_LogObjectSlotInfo));
    if(!slots || !infos) {
        UA_free(slots); /* Still empty */
        UA_free(infos);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    while(store->count > newMax)
        evictOldest(store);
    /* Move the records, the ownership moves along */
    for(size_t i = 0; i < store->count; i++) {
        size_t from = slotIndex(store, i);
        slots[i] = store->slots[from];
        infos[i] = store->infos[from];
    }
    UA_free(store->slots);
    UA_free(store->infos);
    store->slots = slots;
    store->infos = infos;
    store->head = 0;
    store->settings = *settings;
    return UA_STATUSCODE_GOOD;
}

/* Touches only the slots in use. The memory of a large ring may not be
 * committed yet. */
static void
clearStore(UA_LogObjectMemoryStore *store) {
    while(store->count > 0)
        evictOldest(store);
    UA_free(store->slots);
    UA_free(store->infos);
    UA_NodeId_clear(&store->logObjectId);
    memset(store, 0, sizeof(UA_LogObjectMemoryStore));
}

static UA_StatusCode
memory_registerLogObject(UA_Server *server, void *context,
                         const UA_NodeId *logObjectId,
                         const UA_LogObjectSettings *settings) {
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)context;
    if(!ctx || !logObjectId || !settings || settings->maxRecords == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_LOCK(&ctx->lock);
    UA_LogObjectMemoryStore *existing = findStore(ctx, logObjectId);
    if(existing) {
        /* Reopen a closed LogObject with its records */
        UA_StatusCode res = UA_STATUSCODE_BADNODEIDEXISTS;
        if(!existing->open) {
            res = resizeStore(existing, settings);
            if(res == UA_STATUSCODE_GOOD)
                existing->open = true;
        }
        UA_UNLOCK(&ctx->lock);
        return res;
    }

    UA_LogObjectMemoryStore *stores = (UA_LogObjectMemoryStore*)
        UA_realloc(ctx->stores, (ctx->storesSize + 1) * sizeof(UA_LogObjectMemoryStore));
    if(!stores) {
        UA_UNLOCK(&ctx->lock);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    ctx->stores = stores;

    UA_LogObjectMemoryStore *store = &stores[ctx->storesSize];
    memset(store, 0, sizeof(UA_LogObjectMemoryStore));
    store->slots = (UA_LogRecord*)
        UA_Array_new(settings->maxRecords, &UA_TYPES[UA_TYPES_LOGRECORD]);
    store->infos = (UA_LogObjectSlotInfo*)
        UA_calloc(settings->maxRecords, sizeof(UA_LogObjectSlotInfo));
    UA_StatusCode res = (store->slots && store->infos) ?
        UA_NodeId_copy(logObjectId, &store->logObjectId) : UA_STATUSCODE_BADOUTOFMEMORY;
    if(res != UA_STATUSCODE_GOOD) {
        UA_free(store->slots); /* Still empty */
        UA_free(store->infos);
        memset(store, 0, sizeof(UA_LogObjectMemoryStore));
        UA_UNLOCK(&ctx->lock);
        return res;
    }
    store->settings = *settings;
    store->open = true;
    ctx->storesSize++;
    UA_UNLOCK(&ctx->lock);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
memory_updateLogObject(UA_Server *server, void *context,
                       const UA_NodeId *logObjectId,
                       const UA_LogObjectSettings *settings) {
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)context;
    if(!ctx || !logObjectId || !settings || settings->maxRecords == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    UA_LOCK(&ctx->lock);
    UA_LogObjectMemoryStore *store = findOpenStore(ctx, logObjectId);
    UA_StatusCode res = (store) ? resizeStore(store, settings) :
        UA_STATUSCODE_BADNODEIDUNKNOWN;
    UA_UNLOCK(&ctx->lock);
    return res;
}

static void
memory_unregisterLogObject(UA_Server *server, void *context,
                           const UA_NodeId *logObjectId, UA_Boolean deleteRecords) {
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)context;
    if(!ctx || !logObjectId)
        return;
    UA_LOCK(&ctx->lock);
    UA_LogObjectMemoryStore *store = findStore(ctx, logObjectId);
    if(store && !deleteRecords) {
        store->open = false;
    } else if(store) {
        clearStore(store);
        size_t idx = (size_t)(store - ctx->stores);
        size_t remaining = ctx->storesSize - idx - 1;
        if(remaining > 0)
            memmove(store, store + 1, remaining * sizeof(UA_LogObjectMemoryStore));
        ctx->storesSize--;
    }
    UA_UNLOCK(&ctx->lock);
}

static UA_StatusCode
memory_addRecord(UA_Server *server, void *context,
                 const UA_NodeId *logObjectId, const UA_LogRecord *record,
                 UA_DateTime now, UA_Boolean *overflow) {
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)context;
    if(overflow)
        *overflow = false;
    if(!ctx || !logObjectId || !record)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_LOCK(&ctx->lock);
    UA_LogObjectMemoryStore *store = findOpenStore(ctx, logObjectId);
    if(!store) {
        UA_UNLOCK(&ctx->lock);
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    }

    pruneExpired(store, now);

    /* A record that has already expired is not stored */
    if(isExpired(store, record->time, now)) {
        UA_UNLOCK(&ctx->lock);
        return UA_STATUSCODE_GOOD;
    }

    /* Find the position in the order of the Time. Usually the record is the
     * newest and appended. Records with the same Time keep the order in which
     * they were added. */
    size_t pos = store->count;
    while(pos > 0 && slotAt(store, pos - 1)->time > record->time)
        pos--;

    /* The clock was set back: the next record in the ring lies in the future
     * and was not added after the head of the ring. Then the new record takes
     * its place. Otherwise the ring would discard every new record until the
     * clock has passed the stored ones. */
    UA_Boolean full = (store->count == store->settings.maxRecords);
    UA_Boolean replace =
        full && pos < store->count && slotAt(store, pos)->time > now &&
        store->infos[slotIndex(store, pos)].added <= store->infos[store->head].added;

    /* The ring is full: discard the oldest record. That is the new record
     * itself if it is older than all stored records. */
    if(full && !replace && pos == 0) {
        if(overflow)
            *overflow = true;
        UA_UNLOCK(&ctx->lock);
        return UA_STATUSCODE_GOOD;
    }

    /* Copy before anything is discarded */
    UA_LogRecord copy;
    UA_StatusCode res = UA_LogRecord_copy(record, &copy);
    if(res != UA_STATUSCODE_GOOD) {
        UA_UNLOCK(&ctx->lock);
        return res;
    }
    if(full && overflow)
        *overflow = true;

    if(replace) {
        size_t idx = slotIndex(store, pos);
        UA_LogRecord_clear(&store->slots[idx]);
        store->slots[idx] = copy;
        store->infos[idx].added = ++store->lastAdded;
        UA_UNLOCK(&ctx->lock);
        return UA_STATUSCODE_GOOD;
    }

    if(full) {
        evictOldest(store);
        pos--;
    }

    /* Move the newer records by one slot (the ownership moves along) and
     * insert the copy */
    for(size_t i = store->count; i > pos; i--) {
        size_t to = slotIndex(store, i);
        size_t from = slotIndex(store, i - 1);
        store->slots[to] = store->slots[from];
        store->infos[to] = store->infos[from];
    }
    size_t idx = slotIndex(store, pos);
    store->slots[idx] = copy;
    store->infos[idx].added = ++store->lastAdded;
    store->infos[idx].cursor = store->lastAdded;
    store->count++;
    UA_UNLOCK(&ctx->lock);
    return UA_STATUSCODE_GOOD;
}

static UA_Boolean
recordMatches(const UA_LogRecord *r, UA_DateTime startTime,
              UA_DateTime endTime, UA_UInt16 minimumSeverity) {
    return r->time >= startTime && r->time <= endTime &&
        r->severity >= minimumSeverity;
}

/* The position after the record of the cursor. The numbers of the records are
 * consecutive unless a record was inserted with an older Time. Then the ring is
 * searched. A cursor that was never handed out continues at the end. If the
 * record of the cursor was evicted or expired, so were all records before it.
 * Then start with the oldest. */
static size_t
positionAfter(const UA_LogObjectMemoryStore *store, UA_LogObjectCursor cursor) {
    if(cursor > store->lastAdded)
        return store->count;
    if(cursor == 0 || store->count == 0)
        return 0;
    UA_UInt64 first = store->infos[store->head].cursor;
    if(cursor >= first && cursor - first < store->count &&
       store->infos[slotIndex(store, (size_t)(cursor - first))].cursor == cursor)
        return (size_t)(cursor - first) + 1;
    for(size_t i = 0; i < store->count; i++) {
        if(store->infos[slotIndex(store, i)].cursor == cursor)
            return i + 1;
    }
    return 0;
}

static UA_StatusCode
memory_getRecords(UA_Server *server, void *context,
                  const UA_NodeId *logObjectId,
                  UA_DateTime startTime, UA_DateTime endTime,
                  UA_UInt16 minimumSeverity,
                  UA_LogObjectCursor cursor, size_t maxRecords, UA_DateTime now,
                  size_t *recordsSize, UA_LogRecord **records,
                  UA_LogObjectCursor *nextCursor, UA_Boolean *moreAvailable) {
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)context;
    *recordsSize = 0;
    *records = NULL;
    *nextCursor = cursor;
    *moreAvailable = false;
    if(!ctx || !logObjectId || maxRecords == 0)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_LOCK(&ctx->lock);
    UA_LogObjectMemoryStore *store = findOpenStore(ctx, logObjectId);
    if(!store) {
        UA_UNLOCK(&ctx->lock);
        return UA_STATUSCODE_BADNODEIDUNKNOWN;
    }

    pruneExpired(store, now);

    /* Count the records to return. Stop at the first record after endTime,
     * the records are stored in chronological order. */
    size_t start = positionAfter(store, cursor);
    size_t out = 0;
    size_t stop = start;
    UA_Boolean pastEnd = false;
    while(stop < store->count && out < maxRecords) {
        const UA_LogRecord *r = slotAt(store, stop);
        if(r->time > endTime) {
            pastEnd = true;
            break;
        }
        if(recordMatches(r, startTime, endTime, minimumSeverity))
            out++;
        stop++;
    }

    /* Copy the records */
    if(out > 0) {
        UA_LogRecord *result = (UA_LogRecord*)
            UA_Array_new(out, &UA_TYPES[UA_TYPES_LOGRECORD]);
        if(!result) {
            UA_UNLOCK(&ctx->lock);
            return UA_STATUSCODE_BADOUTOFMEMORY;
        }
        size_t k = 0;
        for(size_t i = start; i < stop; i++) {
            const UA_LogRecord *r = slotAt(store, i);
            if(!recordMatches(r, startTime, endTime, minimumSeverity))
                continue;
            UA_StatusCode res = UA_LogRecord_copy(r, &result[k]);
            if(res != UA_STATUSCODE_GOOD) {
                UA_Array_delete(result, out, &UA_TYPES[UA_TYPES_LOGRECORD]);
                UA_UNLOCK(&ctx->lock);
                return res;
            }
            k++;
        }
        *records = result;
        *recordsSize = out;
    }

    /* Are there matching records after the returned ones? */
    if(!pastEnd) {
        for(size_t i = stop; i < store->count; i++) {
            const UA_LogRecord *r = slotAt(store, i);
            if(r->time > endTime)
                break;
            if(recordMatches(r, startTime, endTime, minimumSeverity)) {
                *moreAvailable = true;
                break;
            }
        }
    }

    /* The last examined record */
    if(stop > start)
        *nextCursor = store->infos[slotIndex(store, stop - 1)].cursor;
    UA_UNLOCK(&ctx->lock);
    return UA_STATUSCODE_GOOD;
}

static void
memory_clear(UA_LogObjectBackend *backend) {
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)backend->context;
    if(!ctx)
        return;
    for(size_t i = 0; i < ctx->storesSize; i++)
        clearStore(&ctx->stores[i]);
    UA_free(ctx->stores);
    UA_LOCK_DESTROY(&ctx->lock);
    UA_free(ctx);
    backend->context = NULL;
}

UA_StatusCode
UA_LogObjectBackend_memory(UA_LogObjectBackend *backend) {
    if(!backend)
        return UA_STATUSCODE_BADINVALIDARGUMENT;
    memset(backend, 0, sizeof(UA_LogObjectBackend));
    UA_LogObjectMemoryContext *ctx = (UA_LogObjectMemoryContext*)
        UA_calloc(1, sizeof(UA_LogObjectMemoryContext));
    if(!ctx)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    UA_LOCK_INIT(&ctx->lock);
    backend->context = ctx;
    backend->clear = memory_clear;
    backend->registerLogObject = memory_registerLogObject;
    backend->updateLogObject = memory_updateLogObject;
    backend->unregisterLogObject = memory_unregisterLogObject;
    backend->addRecord = memory_addRecord;
    backend->getRecords = memory_getRecords;
    return UA_STATUSCODE_GOOD;
}

#endif /* UA_ENABLE_DRIVER_LOGOBJECT */
