/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/driver/logobject.h>
#include <open62541/types.h>

#include "test_helpers.h"

#include <check.h>
#include <stdlib.h>

#ifdef UA_ENABLE_DRIVER_LOGOBJECT

#define MS(x) ((UA_DateTime)(x) * UA_DATETIME_MSEC)

static UA_LogObjectBackend backend;
static UA_NodeId logId;
static const UA_LogObjectSettings settings = {5, 0.0, 1};

static void setup(void) {
    ck_assert_uint_eq(UA_LogObjectBackend_memory(&backend), UA_STATUSCODE_GOOD);
    ck_assert(backend.context != NULL);
    ck_assert(backend.addRecord != NULL);
    logId = UA_NODEID_NUMERIC(1, 1000);
    UA_StatusCode res = backend.registerLogObject(NULL, backend.context, &logId, &settings);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    backend.clear(&backend);
    ck_assert(backend.context == NULL);
}

static UA_Boolean
add(const UA_NodeId *id, UA_DateTime time, UA_UInt16 severity, const char *msg) {
    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.time = time;
    r.severity = severity;
    r.message = UA_LOCALIZEDTEXT_ALLOC("", msg);
    UA_Boolean overflow = false;
    UA_StatusCode res = backend.addRecord(NULL, backend.context, id, &r, time, &overflow);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_LogRecord_clear(&r); /* The backend keeps its own copy */
    return overflow;
}

/* Add a record with an own Time */
static UA_Boolean
addAt(const UA_NodeId *id, UA_DateTime time, UA_DateTime now, char *msg) {
    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.time = time;
    r.severity = 80;
    r.message = UA_LOCALIZEDTEXT("", msg);
    UA_Boolean overflow = false;
    UA_StatusCode res = backend.addRecord(NULL, backend.context, id, &r, now, &overflow);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    return overflow;
}

static size_t
get(UA_DateTime start, UA_DateTime end, UA_UInt16 minSeverity,
    UA_LogObjectCursor cursor, size_t max, UA_DateTime now,
    UA_LogRecord **out, UA_LogObjectCursor *next, UA_Boolean *more) {
    size_t size = 0;
    UA_StatusCode res =
        backend.getRecords(NULL, backend.context, &logId, start, end, minSeverity,
                           cursor, max, now, &size, out, next, more);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    return size;
}

START_TEST(registerAndUnregister) {
    UA_StatusCode res = backend.registerLogObject(NULL, backend.context, &logId, &settings);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODEIDEXISTS);

    UA_NodeId other = UA_NODEID_NUMERIC(1, 1001);
    UA_LogObjectSettings invalid = {0, 0.0, 1};
    res = backend.registerLogObject(NULL, backend.context, &other, &invalid);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.severity = 1;
    res = backend.addRecord(NULL, backend.context, &other, &r, 0, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODEIDUNKNOWN);

    res = backend.registerLogObject(NULL, backend.context, &other, &settings);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    add(&other, MS(1), 100, "other");
    backend.unregisterLogObject(NULL, backend.context, &other, true);
    res = backend.addRecord(NULL, backend.context, &other, &r, 0, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODEIDUNKNOWN);

    /* The first LogObject is unaffected */
    add(&logId, MS(2), 100, "first");
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(2), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

START_TEST(chronologicalOrderAndCopies) {
    ck_assert(!add(&logId, MS(10), 80, "one"));
    ck_assert(!add(&logId, MS(20), 180, "two"));
    ck_assert(!add(&logId, MS(30), 230, "three"));

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 3);
    ck_assert(!more);
    ck_assert_uint_eq(next, 3);
    ck_assert_int_eq(records[0].time, MS(10));
    ck_assert_int_eq(records[1].time, MS(20));
    ck_assert_int_eq(records[2].time, MS(30));
    ck_assert_uint_eq(records[1].severity, 180);
    UA_String two = UA_STRING("two");
    ck_assert(UA_String_equal(&records[1].message.text, &two));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* A record with an older Time keeps its Time and is sorted in */
    add(&logId, MS(25), 80, "late");
    n = get(0, UA_INT64_MAX, 1, 0, 10, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 4);
    ck_assert_int_eq(records[2].time, MS(25));
    UA_String late = UA_STRING("late");
    ck_assert(UA_String_equal(&records[2].message.text, &late));
    ck_assert_int_eq(records[3].time, MS(30));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

/* Records added out of order keep their Time, are returned in the order of
 * their Time and are found by time range queries */
START_TEST(outOfOrderKeepsTime) {
    add(&logId, MS(10), 80, "ten");
    add(&logId, MS(30), 80, "thirty");
    add(&logId, MS(20), 80, "twenty");
    add(&logId, MS(30), 80, "thirty again"); /* Same Time: order of adding */

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 4);
    ck_assert_int_eq(records[0].time, MS(10));
    ck_assert_int_eq(records[1].time, MS(20));
    ck_assert_int_eq(records[2].time, MS(30));
    ck_assert_int_eq(records[3].time, MS(30));
    UA_String thirtyAgain = UA_STRING("thirty again");
    ck_assert(UA_String_equal(&records[3].message.text, &thirtyAgain));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    n = get(MS(15), MS(25), 1, 0, 10, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    ck_assert_int_eq(records[0].time, MS(20));
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

/* Paging continues after the returned records when a record with an older
 * Time is added in between: no record is returned twice */
START_TEST(pagingAcrossOutOfOrderInsert) {
    add(&logId, MS(10), 80, "a");
    add(&logId, MS(20), 80, "b");
    add(&logId, MS(30), 80, "c");

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 2, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert(more);
    ck_assert_int_eq(records[1].time, MS(20));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Sorted in before the position of the reader. Not returned to it. */
    add(&logId, MS(15), 80, "late");

    n = get(0, UA_INT64_MAX, 1, next, 2, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    ck_assert_int_eq(records[0].time, MS(30));
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

/* In a full ring, a record older than all others is the one discarded */
START_TEST(olderThanOldestInFullRing) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        ck_assert(!add(&logId, MS(i * 10), 80, "record"));
    ck_assert(addAt(&logId, MS(5), MS(50), "too old")); /* Overflow, dropped */
    ck_assert(addAt(&logId, MS(25), MS(50), "in between")); /* Evicts MS(10) */

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 5);
    ck_assert_int_eq(records[0].time, MS(20));
    ck_assert_int_eq(records[1].time, MS(25));
    ck_assert_int_eq(records[4].time, MS(50));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

/* The clock was set back and all stored records lie in the future. The new
 * records take their place, one after the other. A reader continues at the same
 * position without getting a record twice. */
START_TEST(clockSetBack) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        ck_assert(!add(&logId, MS(100000 + i), 80, "future"));
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 2, MS(10), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert(more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    for(UA_UInt32 i = 1; i <= 3; i++)
        ck_assert(add(&logId, MS(i * 10), 80, "now"));
    n = get(0, UA_INT64_MAX, 1, next, 10, MS(30), &records, &next, &more);
    ck_assert_uint_eq(n, 3);
    ck_assert_int_eq(records[0].time, MS(30));
    ck_assert_int_eq(records[1].time, MS(100004));
    ck_assert_int_eq(records[2].time, MS(100005));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Then the oldest records are discarded again */
    for(UA_UInt32 i = 4; i <= 7; i++)
        ck_assert(add(&logId, MS(i * 10), 80, "now"));
    n = get(0, UA_INT64_MAX, 1, 0, 10, MS(70), &records, &next, &more);
    ck_assert_uint_eq(n, 5);
    for(size_t i = 0; i < 5; i++)
        ck_assert_int_eq(records[i].time, MS(30 + (i * 10)));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

/* The clock was set back, but the ring still has records from before that time.
 * These are the oldest ones. */
START_TEST(clockSetBackSlightly) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        ck_assert(!add(&logId, MS(i * 10), 80, "record"));
    ck_assert(add(&logId, MS(35), 80, "after the correction"));
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(35), &records, &next, &more);
    ck_assert_uint_eq(n, 5);
    ck_assert_int_eq(records[0].time, MS(20));
    ck_assert_int_eq(records[2].time, MS(35));
    ck_assert_int_eq(records[4].time, MS(50));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

START_TEST(evictionReportsOverflow) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        ck_assert(!add(&logId, MS(i * 10), 80, "record"));
    ck_assert(add(&logId, MS(60), 80, "sixth"));
    ck_assert(add(&logId, MS(70), 80, "seventh"));

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(70), &records, &next, &more);
    ck_assert_uint_eq(n, 5);
    ck_assert_int_eq(records[0].time, MS(30));
    ck_assert_int_eq(records[4].time, MS(70));
    ck_assert_uint_eq(next, 7);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

/* The ring has room for two records. A third record is no overflow if one of
 * the others has expired. */
START_TEST(expiryIsNoOverflow) {
    UA_NodeId expiring = UA_NODEID_NUMERIC(1, 1002);
    UA_LogObjectSettings s = {2, 1000.0, 1}; /* 1s */
    UA_StatusCode res = backend.registerLogObject(NULL, backend.context, &expiring, &s);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    ck_assert(!add(&expiring, MS(0), 80, "old"));
    ck_assert(!add(&expiring, MS(800), 80, "still valid"));
    /* Appending at t=1600ms drops the record from t=0 (older than 1s)
     * without overflow, the record from t=800ms is kept */
    ck_assert(!add(&expiring, MS(1600), 80, "new"));

    size_t size = 0;
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    res = backend.getRecords(NULL, backend.context, &expiring, 0, UA_INT64_MAX, 1,
                             0, 10, MS(1600), &size, &records, &next, &more);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 2);
    ck_assert_int_eq(records[0].time, MS(800));
    UA_Array_delete(records, size, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* A record that has already expired is not stored. It does not evict
     * another one. */
    ck_assert(!addAt(&expiring, MS(100), MS(1600), "expired"));
    res = backend.getRecords(NULL, backend.context, &expiring, 0, UA_INT64_MAX, 1,
                             0, 10, MS(1600), &size, &records, &next, &more);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 2);
    ck_assert_int_eq(records[0].time, MS(800));
    UA_Array_delete(records, size, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Reading later drops the expired records as well */
    res = backend.getRecords(NULL, backend.context, &expiring, 0, UA_INT64_MAX, 1,
                             0, 10, MS(5000), &size, &records, &next, &more);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 0);
    ck_assert(records == NULL);
    ck_assert(!more);
} END_TEST

START_TEST(cursorContinuityAcrossWraparound) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        add(&logId, MS(i * 10), 80, "record");

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 2, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert(more);
    ck_assert_uint_eq(next, 2);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Three more records evict the records 1..3 (sequence numbers 1..3) */
    for(UA_UInt32 i = 6; i <= 8; i++)
        add(&logId, MS(i * 10), 80, "record");

    /* The record of the cursor 2 was evicted -> start with the oldest */
    n = get(0, UA_INT64_MAX, 1, next, 10, MS(80), &records, &next, &more);
    ck_assert_uint_eq(n, 5);
    ck_assert_int_eq(records[0].time, MS(40));
    ck_assert_int_eq(records[4].time, MS(80));
    ck_assert(!more);
    ck_assert_uint_eq(next, 8);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* At and beyond the end nothing is returned */
    n = get(0, UA_INT64_MAX, 1, 8, 10, MS(80), &records, &next, &more);
    ck_assert_uint_eq(n, 0);
    ck_assert(!more);
    ck_assert_uint_eq(next, 8);
    n = get(0, UA_INT64_MAX, 1, 100, 10, MS(80), &records, &next, &more);
    ck_assert_uint_eq(n, 0);
    ck_assert(!more);
} END_TEST

START_TEST(filters) {
    add(&logId, MS(10), 50, "debug");
    add(&logId, MS(20), 180, "warning");
    add(&logId, MS(20), 230, "error at the same time");
    add(&logId, MS(30), 80, "info");
    add(&logId, MS(40), 500, "fatal");

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;

    /* Severity */
    size_t n = get(0, UA_INT64_MAX, 180, 0, 10, MS(40), &records, &next, &more);
    ck_assert_uint_eq(n, 3);
    ck_assert_uint_eq(records[0].severity, 180);
    ck_assert_uint_eq(records[2].severity, 500);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Time range, inclusive on both ends */
    n = get(MS(20), MS(30), 1, 0, 10, MS(40), &records, &next, &more);
    ck_assert_uint_eq(n, 3);
    ck_assert_int_eq(records[0].time, MS(20));
    ck_assert_int_eq(records[2].time, MS(30));
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* StartTime == EndTime returns the records at exactly that time */
    n = get(MS(20), MS(20), 1, 0, 10, MS(40), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Nothing in range */
    n = get(MS(50), MS(60), 1, 0, 10, MS(40), &records, &next, &more);
    ck_assert_uint_eq(n, 0);
    ck_assert(!more);
} END_TEST

START_TEST(moreAvailableWithFilter) {
    /* Severities alternate: only every second record matches */
    for(UA_UInt32 i = 1; i <= 10; i++)
        add(&logId, MS(i * 10), (i % 2 == 0) ? 200 : 50, "record");
    /* maxRecords is 5, so the records 6..10 remain: severities 200,50,200,50,200 */

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    size_t n = get(0, UA_INT64_MAX, 200, 0, 2, MS(100), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert_int_eq(records[0].time, MS(60));
    ck_assert_int_eq(records[1].time, MS(80));
    ck_assert(more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    n = get(0, UA_INT64_MAX, 200, next, 2, MS(100), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    ck_assert_int_eq(records[0].time, MS(100));
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Only a record with a lower Severity follows */
    add(&logId, MS(110), 50, "record");
    n = get(MS(80), UA_INT64_MAX, 200, 0, 2, MS(110), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert_int_eq(records[1].time, MS(100));
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

START_TEST(optionalFieldsCopied) {
    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.time = MS(10);
    r.severity = 180;
    r.message = UA_LOCALIZEDTEXT_ALLOC("", "full record");
    r.eventType = UA_NodeId_new();
    *r.eventType = UA_NODEID_NUMERIC(0, UA_NS0ID_BASEEVENTTYPE);
    r.sourceNode = UA_NodeId_new();
    *r.sourceNode = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    r.sourceName = UA_String_new();
    *r.sourceName = UA_STRING_ALLOC("Server");
    r.traceContext = UA_TraceContextDataType_new();
    r.traceContext->spanId = 42;
    r.additionalData = (UA_NameValuePair*)
        UA_Array_new(1, &UA_TYPES[UA_TYPES_NAMEVALUEPAIR]);
    r.additionalDataSize = 1;
    r.additionalData[0].name = UA_STRING_ALLOC("LogLevel");
    UA_Int32 level = 400;
    UA_Variant_setScalarCopy(&r.additionalData[0].value, &level, &UA_TYPES[UA_TYPES_INT32]);
    UA_StatusCode res = backend.addRecord(NULL, backend.context, &logId, &r, MS(10), NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_LogRecord_clear(&r);

    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;

    /* The records are complete. The driver applies the RequestMask. */
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(10), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    ck_assert(records[0].eventType != NULL);
    ck_assert_uint_eq(records[0].eventType->identifier.numeric, UA_NS0ID_BASEEVENTTYPE);
    ck_assert(records[0].sourceNode != NULL);
    ck_assert(records[0].sourceName != NULL);
    ck_assert(records[0].traceContext != NULL);
    ck_assert_uint_eq(records[0].traceContext->spanId, 42);
    ck_assert_uint_eq(records[0].additionalDataSize, 1);
    ck_assert(UA_Variant_hasScalarType(&records[0].additionalData[0].value,
                                       &UA_TYPES[UA_TYPES_INT32]));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST


/* Invalid arguments are rejected instead of crashing */
START_TEST(invalidArguments) {
    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.severity = 100;
    UA_LogObjectSettings s = {5, 0.0, 1};
    UA_NodeId other = UA_NODEID_NUMERIC(1, 2000);

    ck_assert_uint_eq(backend.registerLogObject(NULL, NULL, &logId, &s),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, NULL, &s),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(backend.addRecord(NULL, backend.context, &logId, NULL, 0, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(backend.addRecord(NULL, NULL, &logId, &r, 0, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);

    /* maxRecords of zero would return nothing at all */
    size_t size = 1;
    UA_LogRecord *records = (UA_LogRecord*)0x1;
    UA_LogObjectCursor next = 1;
    UA_Boolean more = true;
    ck_assert_uint_eq(backend.getRecords(NULL, backend.context, &logId, 0, UA_INT64_MAX,
                                         1, 0, 0, 0, &size, &records, &next, &more),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(size, 0);
    ck_assert(records == NULL);
    ck_assert(!more);

    /* Unknown LogObject */
    ck_assert_uint_eq(backend.getRecords(NULL, backend.context, &other, 0, UA_INT64_MAX,
                                         1, 0, 10, 0, &size, &records, &next, &more),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);

    /* Unregistering an unknown LogObject is a no-op */
    backend.unregisterLogObject(NULL, backend.context, &other, true);
    backend.unregisterLogObject(NULL, NULL, &other, true);

    /* Clearing twice is safe */
    backend.clear(&backend);
    ck_assert(backend.context == NULL);
    backend.clear(&backend);
} END_TEST


START_TEST(unregisterInTheMiddle) {
    UA_NodeId second = UA_NODEID_NUMERIC(1, 1001);
    UA_NodeId third = UA_NODEID_NUMERIC(1, 1002);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &second, &settings),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &third, &settings),
                      UA_STATUSCODE_GOOD);
    add(&logId, MS(10), 100, "first");
    add(&second, MS(10), 100, "second");
    add(&third, MS(10), 100, "third");

    /* Removing the store in the middle keeps the others intact */
    backend.unregisterLogObject(NULL, backend.context, &second, true);
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(10), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
    size_t size = 0;
    UA_StatusCode res =
        backend.getRecords(NULL, backend.context, &third, 0, UA_INT64_MAX, 1,
                           0, 10, MS(10), &size, &records, &next, &more);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 1);
    UA_Array_delete(records, size, &UA_TYPES[UA_TYPES_LOGRECORD]);
    res = backend.getRecords(NULL, backend.context, &second, 0, UA_INT64_MAX, 1,
                             0, 10, MS(10), &size, &records, &next, &more);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

/* A LogObject unregistered without deleting its records is opened again with
 * its records. Deleting the records starts from scratch. */
START_TEST(closeAndReopen) {
    UA_NodeId other = UA_NODEID_NUMERIC(1, 1001);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, &settings),
                      UA_STATUSCODE_GOOD);
    add(&other, MS(10), 100, "one");
    add(&other, MS(20), 100, "two");

    /* Closed: neither records in nor records out */
    backend.unregisterLogObject(NULL, backend.context, &other, false);
    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.severity = 100;
    ck_assert_uint_eq(backend.addRecord(NULL, backend.context, &other, &r, 0, NULL),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    size_t size = 0;
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    ck_assert_uint_eq(backend.getRecords(NULL, backend.context, &other, 0, UA_INT64_MAX,
                                         1, 0, 10, MS(20), &size, &records,
                                         &next, &more),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert_uint_eq(backend.updateLogObject(NULL, backend.context, &other, &settings),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);

    /* Reopened with the records */
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, &settings),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, &settings),
                      UA_STATUSCODE_BADNODEIDEXISTS);
    ck_assert_uint_eq(backend.getRecords(NULL, backend.context, &other, 0, UA_INT64_MAX,
                                         1, 0, 10, MS(20), &size, &records,
                                         &next, &more),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 2);
    UA_Array_delete(records, size, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* The settings of the new registration apply */
    backend.unregisterLogObject(NULL, backend.context, &other, false);
    UA_LogObjectSettings one = {1, 0.0, 1};
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, &one),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(backend.getRecords(NULL, backend.context, &other, 0, UA_INT64_MAX,
                                         1, 0, 10, MS(20), &size, &records,
                                         &next, &more),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 1);
    ck_assert_int_eq(records[0].time, MS(20));
    UA_Array_delete(records, size, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Deleted: a new registration starts empty */
    backend.unregisterLogObject(NULL, backend.context, &other, true);
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, &settings),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(backend.getRecords(NULL, backend.context, &other, 0, UA_INT64_MAX,
                                         1, 0, 10, MS(20), &size, &records,
                                         &next, &more),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(size, 0);
} END_TEST

/* Changing MaxRecords keeps the newest records and the cursors stay valid */
START_TEST(updateSettings) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        add(&logId, MS(i * 10), 100, "record");
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 2, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert(more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Shrink: the two returned records and the third are evicted. The reader
     * continues with the oldest remaining record. */
    UA_LogObjectSettings smaller = {2, 0.0, 1};
    ck_assert_uint_eq(backend.updateLogObject(NULL, backend.context, &logId, &smaller),
                      UA_STATUSCODE_GOOD);
    n = get(0, UA_INT64_MAX, 1, next, 10, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert_int_eq(records[0].time, MS(40));
    ck_assert_int_eq(records[1].time, MS(50));
    ck_assert(!more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* The position of a reader within the retained records stays valid */
    n = get(0, UA_INT64_MAX, 1, 0, 1, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    ck_assert(more);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Grow: the records are kept and there is room for more */
    UA_LogObjectSettings larger = {10, 0.0, 1};
    ck_assert_uint_eq(backend.updateLogObject(NULL, backend.context, &logId, &larger),
                      UA_STATUSCODE_GOOD);
    n = get(0, UA_INT64_MAX, 1, next, 10, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    ck_assert_int_eq(records[0].time, MS(50));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
    for(UA_UInt32 i = 6; i <= 13; i++)
        ck_assert(!add(&logId, MS(i * 10), 100, "more"));
    ck_assert(add(&logId, MS(140), 100, "overflow"));
    n = get(0, UA_INT64_MAX, 1, 0, 20, MS(140), &records, &next, &more);
    ck_assert_uint_eq(n, 10);
    ck_assert_int_eq(records[0].time, MS(50));
    ck_assert_int_eq(records[9].time, MS(140));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Only the duration changes */
    UA_LogObjectSettings expiring = {10, 20.0, 1};
    ck_assert_uint_eq(backend.updateLogObject(NULL, backend.context, &logId, &expiring),
                      UA_STATUSCODE_GOOD);
    n = get(0, UA_INT64_MAX, 1, 0, 20, MS(140), &records, &next, &more);
    ck_assert_uint_eq(n, 3);
    ck_assert_int_eq(records[0].time, MS(120));
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);

    /* Invalid settings and unknown LogObjects */
    UA_LogObjectSettings invalid = {0, 0.0, 1};
    ck_assert_uint_eq(backend.updateLogObject(NULL, backend.context, &logId, &invalid),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    UA_NodeId unknown = UA_NODEID_NUMERIC(1, 4711);
    ck_assert_uint_eq(backend.updateLogObject(NULL, backend.context, &unknown, &larger),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

#ifdef UA_ENABLE_MALLOC_SINGLETON
static size_t allocationsUntilFailure;

static void *
failingCalloc(size_t count, size_t size) {
    if(allocationsUntilFailure == 0)
        return NULL;
    allocationsUntilFailure--;
    return calloc(count, size);
}

static void *
failingMalloc(size_t size) {
    if(allocationsUntilFailure == 0)
        return NULL;
    allocationsUntilFailure--;
    return malloc(size);
}

/* The allocation with the given index and all following ones fail */
static void
startFailing(size_t index) {
    allocationsUntilFailure = index;
    UA_callocSingleton = failingCalloc;
    UA_mallocSingleton = failingMalloc;
    startCountingAllocations();
}

/* Returns the number of allocations that were not freed since startFailing */
static long
stopFailing(void) {
    long live = stopCountingAllocations();
    UA_callocSingleton = calloc;
    UA_mallocSingleton = malloc;
    return live;
}

/* Let addRecord and getRecords fail at every allocation. The stored records
 * stay in place, nothing leaks and the backend can be used afterwards. */
START_TEST(allocationFailureOfRecords) {
    UA_String sourceName = UA_STRING("a source name");
    UA_NodeId sourceNode = UA_NODEID_STRING(1, "a source node");
    UA_LogRecord r;
    UA_LogRecord_init(&r);
    r.severity = 80;
    r.message = UA_LOCALIZEDTEXT("en-US", "a record with several allocations");
    r.sourceName = &sourceName;
    r.sourceNode = &sourceNode;
    for(UA_UInt32 i = 1; i <= 5; i++) {
        r.time = MS(i * 10);
        ck_assert_uint_eq(backend.addRecord(NULL, backend.context, &logId, &r, r.time, NULL),
                          UA_STATUSCODE_GOOD);
    }

    /* The ring is full. A failed call does not discard the oldest record. */
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    r.time = MS(60);
    size_t failures = 0;
    for(;; failures++) {
        UA_Boolean overflow = false;
        startFailing(failures);
        UA_StatusCode res =
            backend.addRecord(NULL, backend.context, &logId, &r, r.time, &overflow);
        long leaked = stopFailing();
        if(res == UA_STATUSCODE_GOOD) {
            ck_assert(overflow);
            break;
        }
        ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
        ck_assert(!overflow);
        ck_assert_int_eq(leaked, 0);
        size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(60), &records, &next, &more);
        ck_assert_uint_eq(n, 5);
        ck_assert_int_eq(records[0].time, MS(10));
        UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
    }
    ck_assert_uint_ge(failures, 4);

    for(failures = 0;; failures++) {
        size_t size = 0;
        startFailing(failures);
        UA_StatusCode res =
            backend.getRecords(NULL, backend.context, &logId, 0, UA_INT64_MAX, 1, 0, 10,
                               MS(60), &size, &records, &next, &more);
        long leaked = stopFailing();
        if(res == UA_STATUSCODE_GOOD) {
            ck_assert_uint_eq(size, 5);
            UA_Array_delete(records, size, &UA_TYPES[UA_TYPES_LOGRECORD]);
            break;
        }
        ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
        ck_assert_uint_eq(size, 0);
        ck_assert(records == NULL);
        ck_assert_int_eq(leaked, 0);
    }
    ck_assert_uint_ge(failures, 5);
} END_TEST

/* The ring needs two allocations. If one of them fails, the new LogObject is
 * not registered and a registered one keeps its records. */
START_TEST(allocationFailure) {
    UA_LogObjectSettings larger = {10, 0.0, 1};
    UA_NodeId other = UA_NODEID_NUMERIC(1, 4712);
    add(&logId, MS(10), 100, "record");
    for(size_t i = 0; i < 2; i++) {
        UA_callocSingleton = failingCalloc;
        allocationsUntilFailure = i;
        UA_StatusCode registered =
            backend.registerLogObject(NULL, backend.context, &other, &settings);
        allocationsUntilFailure = i;
        UA_StatusCode updated =
            backend.updateLogObject(NULL, backend.context, &logId, &larger);
        UA_callocSingleton = calloc;
        ck_assert_uint_eq(registered, UA_STATUSCODE_BADOUTOFMEMORY);
        ck_assert_uint_eq(updated, UA_STATUSCODE_BADOUTOFMEMORY);
    }
    ck_assert_uint_eq(backend.registerLogObject(NULL, backend.context, &other, &settings),
                      UA_STATUSCODE_GOOD);
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = false;
    size_t n = get(0, UA_INT64_MAX, 1, 0, 10, MS(10), &records, &next, &more);
    ck_assert_uint_eq(n, 1);
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST
#endif

START_TEST(constructorArguments) {
    ck_assert_uint_eq(UA_LogObjectBackend_memory(NULL), UA_STATUSCODE_BADINVALIDARGUMENT);
} END_TEST

/* Records after EndTime do not make further records available */
START_TEST(endTimeBoundsTheLookahead) {
    for(UA_UInt32 i = 1; i <= 5; i++)
        add(&logId, MS(i * 10), 100, "record");
    UA_LogRecord *records = NULL;
    UA_LogObjectCursor next = 0;
    UA_Boolean more = true;
    size_t n = get(0, MS(20), 1, 0, 2, MS(50), &records, &next, &more);
    ck_assert_uint_eq(n, 2);
    ck_assert_int_eq(records[1].time, MS(20));
    ck_assert(!more); /* The record at MS(30) is after EndTime */
    UA_Array_delete(records, n, &UA_TYPES[UA_TYPES_LOGRECORD]);
} END_TEST

int main(void) {
    Suite *s = suite_create("LogObject memory backend");
    TCase *tc = tcase_create("memory");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, registerAndUnregister);
    tcase_add_test(tc, chronologicalOrderAndCopies);
    tcase_add_test(tc, outOfOrderKeepsTime);
    tcase_add_test(tc, pagingAcrossOutOfOrderInsert);
    tcase_add_test(tc, olderThanOldestInFullRing);
    tcase_add_test(tc, clockSetBack);
    tcase_add_test(tc, clockSetBackSlightly);
    tcase_add_test(tc, evictionReportsOverflow);
    tcase_add_test(tc, expiryIsNoOverflow);
    tcase_add_test(tc, cursorContinuityAcrossWraparound);
    tcase_add_test(tc, filters);
    tcase_add_test(tc, moreAvailableWithFilter);
    tcase_add_test(tc, optionalFieldsCopied);
    tcase_add_test(tc, unregisterInTheMiddle);
    tcase_add_test(tc, endTimeBoundsTheLookahead);
    tcase_add_test(tc, invalidArguments);
    tcase_add_test(tc, closeAndReopen);
    tcase_add_test(tc, updateSettings);
#ifdef UA_ENABLE_MALLOC_SINGLETON
    tcase_add_test(tc, allocationFailure);
    tcase_add_test(tc, allocationFailureOfRecords);
#endif
    tcase_add_test(tc, constructorArguments);
    suite_add_tcase(s, tc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

#else /* UA_ENABLE_DRIVER_LOGOBJECT */

int main(void) { return EXIT_SUCCESS; }

#endif
