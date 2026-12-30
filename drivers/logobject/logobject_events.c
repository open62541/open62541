/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 */

#include "logobject_internal.h"

#ifdef UA_ENABLE_DRIVER_LOGOBJECT

#ifdef UA_ENABLE_SUBSCRIPTIONS_EVENTS

#include <string.h>

/* LogOverflowEventType Events (Part 26, 6.4). A ring buffer at MaxRecords
 * evicts a record for every new one. So a LogObject emits at most one Event per
 * overflow-event-interval. The overflows within the interval are reported
 * together with the next Event. The emission of an Event logs itself. The
 * records that the ServerLog discards for these messages are not counted, an
 * Event does not trigger the next one. */

/* Emit the Event with the LogObject as SourceNode. The server lock is taken by
 * the public API. */
static void
emitOverflowEvent(LogObjectDriver *lod, LogObjectEntry *entry, uintptr_t discarded) {
    /* Without an explicit Time every MonitoredItem would see another one */
    UA_String sourceName = UA_STRING("LogObject/Overflow");
    UA_DateTime time = logObjectNow(lod);
    UA_KeyValuePair field[3];
    field[0].key = UA_QUALIFIEDNAME(0, "/SourceName");
    UA_Variant_setScalar(&field[0].value, &sourceName, &UA_TYPES[UA_TYPES_STRING]);
    field[1].key = UA_QUALIFIEDNAME(0, "/Time");
    UA_Variant_setScalar(&field[1].value, &time, &UA_TYPES[UA_TYPES_DATETIME]);
    field[2].key = UA_QUALIFIEDNAME(0, "/ReceiveTime");
    UA_Variant_setScalar(&field[2].value, &time, &UA_TYPES[UA_TYPES_DATETIME]);
    UA_KeyValueMap fields = {3, field};

    /* The LogOverflowEventType has no field for the number of discarded
     * records. It is reported in the Message. */
    char buf[96];
    UA_String text = {sizeof(buf), (UA_Byte*)buf};
    if(UA_String_format(&text, "LogObject discarded %lu records (MaxRecords reached)",
                        (unsigned long)discarded) != UA_STATUSCODE_GOOD)
        text = UA_STRING("LogObject discarded records (MaxRecords reached)");

    UA_EventDescription ed;
    memset(&ed, 0, sizeof(UA_EventDescription));
    ed.sourceNode = entry->nodeId;
    ed.eventType = UA_NS0ID(LOGOVERFLOWEVENTTYPE);
    ed.severity = 500;
    ed.message.text = text;
    ed.eventFields = &fields;
    /* A failure is not logged: the message would be captured into the
     * ServerLog and could trigger the next overflow */
    UA_atomic_store(&lod->overflowEmitting, (uintptr_t)1);
    (void)UA_Server_createEventEx(lod->driver.server, &ed, NULL);
    UA_atomic_store(&lod->overflowEmitting, (uintptr_t)0);
}

static void overflowTimerCallback(void *application, void *context);

/* Find a LogObject whose overflows are due. Returns NULL and the time of the
 * next coalesced Event if there is none. */
static LogObjectEntry *
nextOverflow(LogObjectDriver *lod, UA_DateTime now, UA_DateTime interval,
             UA_DateTime *nextDue) {
    *nextDue = UA_INT64_MAX;
    LogObjectEntry *entry;
    LIST_FOREACH(entry, &lod->logObjects, pointers) {
        /* Reset the flag before the counter is read. A record that is discarded
         * after the read then arms the callback again. */
        UA_atomic_store(&entry->overflowPending, (uintptr_t)0);
        if(UA_atomic_load(&entry->discarded) == 0)
            continue;
        if(!entry->overflowReported || now - entry->lastOverflowEvent >= interval)
            return entry;
        UA_atomic_store(&entry->overflowPending, (uintptr_t)1);
        UA_DateTime due = entry->lastOverflowEvent + interval;
        if(due < *nextDue)
            *nextDue = due;
    }
    return NULL;
}

/* Wake up when the next coalesced Event is due. A timer that is armed for a
 * later time is replaced. */
static UA_StatusCode
armOverflowTimer(LogObjectDriver *lod, UA_EventLoop *el, UA_DateTime now,
                 UA_DateTime due) {
    if(UA_atomic_load(&lod->overflowTimerArmed)) {
        if(lod->overflowTimerDue <= due)
            return UA_STATUSCODE_GOOD;
        el->removeTimer(el, lod->overflowTimerId);
        UA_atomic_store(&lod->overflowTimerArmed, (uintptr_t)0);
    }
    UA_Double delay = (UA_Double)(due - now) / UA_DATETIME_MSEC;
    UA_StatusCode res = el->addTimer(el, overflowTimerCallback, lod, NULL, delay, NULL,
                                     UA_TIMERPOLICY_ONCE, &lod->overflowTimerId);
    if(res == UA_STATUSCODE_GOOD) {
        lod->overflowTimerDue = due;
        UA_atomic_store(&lod->overflowTimerArmed, (uintptr_t)1);
    }
    return res;
}

/* Emit the due Events. Runs in the EventLoop with the driver lock. */
static void
processOverflowEvents(LogObjectDriver *lod) {
    if(lod->driver.state != UA_LIFECYCLESTATE_STARTED)
        return;
    UA_EventLoop *el = UA_Server_getConfig(lod->driver.server)->eventLoop;
    UA_DateTime now = el->dateTime_nowMonotonic(el);
    UA_DateTime interval = (UA_DateTime)(lod->overflowEventInterval * UA_DATETIME_MSEC);

    /* The emission can run application code that deletes LogObjects or stops the
     * driver. So the search starts from the beginning after every Event. */
    useLogObjectEntries(lod);
    UA_DateTime nextDue = UA_INT64_MAX;
    LogObjectEntry *entry;
    while(lod->driver.state == UA_LIFECYCLESTATE_STARTED &&
          (entry = nextOverflow(lod, now, interval, &nextDue))) {
        uintptr_t discarded = 0;
        UA_atomic_xchg(&entry->discarded, (uintptr_t)0, &discarded);
        entry->overflowReported = true;
        entry->lastOverflowEvent = now;
        emitOverflowEvent(lod, entry, discarded);
    }
    releaseLogObjectEntries(lod);
    if(lod->driver.state != UA_LIFECYCLESTATE_STARTED || nextDue == UA_INT64_MAX)
        return;

    /* Without the timer the next discarded record arms the callback again */
    if(armOverflowTimer(lod, el, now, nextDue) != UA_STATUSCODE_GOOD) {
        LIST_FOREACH(entry, &lod->logObjects, pointers)
            UA_atomic_store(&entry->overflowPending, (uintptr_t)0);
    }
}

static void
overflowDelayedCallback(void *application, void *context) {
    LogObjectOverflowCallback *oc = (LogObjectOverflowCallback*)application;
    UA_EventLoop *el = oc->eventLoop;
    el->lock(el);
    LogObjectDriver *lod = oc->lod;
    if(lod) {
        UA_atomic_store(&lod->overflowCallbackQueued, (uintptr_t)0);
        processOverflowEvents(lod);
    } else {
        UA_free(oc); /* The driver stopped in the meantime */
    }
    el->unlock(el);
}

/* The one-shot timer is removed by the EventLoop after it fired */
static void
overflowTimerCallback(void *application, void *context) {
    LogObjectDriver *lod = (LogObjectDriver*)application;
    UA_EventLoop *el = UA_Server_getConfig(lod->driver.server)->eventLoop;
    el->lock(el);
    UA_atomic_store(&lod->overflowTimerArmed, (uintptr_t)0);
    processOverflowEvents(lod);
    el->unlock(el);
}

UA_StatusCode
initOverflowEvents(LogObjectDriver *lod) {
    LogObjectOverflowCallback *oc = (LogObjectOverflowCallback*)
        UA_calloc(1, sizeof(LogObjectOverflowCallback));
    if(!oc)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    oc->callback.callback = overflowDelayedCallback;
    oc->callback.application = oc;
    oc->eventLoop = UA_Server_getConfig(lod->driver.server)->eventLoop;
    oc->lod = lod;
    lod->overflowCallback = oc;
    return UA_STATUSCODE_GOOD;
}

/* Counts the discarded record. The first record discarded since the last
 * Event of the LogObject arms the delayed callback. The following ones are
 * reported with it or, within the interval, by the timer. */
void
scheduleOverflowEvent(LogObjectDriver *lod, LogObjectEntry *entry) {
    if(entry->isServerLog && UA_atomic_load(&lod->overflowEmitting))
        return;
    logObjectAtomicAdd(&entry->discarded, 1);
    uintptr_t pending = 0;
    UA_atomic_cmpxchg(&entry->overflowPending, &pending, (uintptr_t)1);
    if(pending != 0)
        return;
    uintptr_t queued = 0;
    UA_atomic_cmpxchg(&lod->overflowCallbackQueued, &queued, (uintptr_t)1);
    if(queued != 0)
        return; /* Already armed */
    UA_EventLoop *el = lod->overflowCallback->eventLoop;
    el->addDelayedCallback(el, &lod->overflowCallback->callback);
}

/* A queued callback is only detached from the driver and frees itself. The
 * EventLoop runs the remaining delayed callbacks before it is freed. */
void
cancelOverflowEvents(LogObjectDriver *lod) {
    UA_EventLoop *el = UA_Server_getConfig(lod->driver.server)->eventLoop;
    uintptr_t queued = 1;
    UA_atomic_cmpxchg(&lod->overflowCallbackQueued, &queued, (uintptr_t)0);
    if(queued == 1)
        lod->overflowCallback->lod = NULL;
    else
        UA_free(lod->overflowCallback);
    lod->overflowCallback = NULL;
    uintptr_t armed = 1;
    UA_atomic_cmpxchg(&lod->overflowTimerArmed, &armed, (uintptr_t)0);
    if(armed == 1)
        el->removeTimer(el, lod->overflowTimerId);
}

#else /* UA_ENABLE_SUBSCRIPTIONS_EVENTS */

UA_StatusCode
initOverflowEvents(LogObjectDriver *lod) {
    return UA_STATUSCODE_GOOD;
}

void
scheduleOverflowEvent(LogObjectDriver *lod, LogObjectEntry *entry) {}

void
cancelOverflowEvents(LogObjectDriver *lod) {}

#endif /* UA_ENABLE_SUBSCRIPTIONS_EVENTS */

#endif /* UA_ENABLE_DRIVER_LOGOBJECT */
