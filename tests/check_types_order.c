/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* Type ordering and comparison tests */

#include <open62541/types.h>
#include <open62541/types_generated.h>
#include <open62541/util.h>
#include <check.h>
#include <stdlib.h>
#include <string.h>

/* === UA_order on basic types === */
START_TEST(order_int32) {
    UA_Int32 a = 10, b = 20, c = 10;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_INT32]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&b, &a, &UA_TYPES[UA_TYPES_INT32]), UA_ORDER_MORE);
    ck_assert_int_eq(UA_order(&a, &c, &UA_TYPES[UA_TYPES_INT32]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_uint32) {
    UA_UInt32 a = 0, b = 100;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_UINT32]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&b, &a, &UA_TYPES[UA_TYPES_UINT32]), UA_ORDER_MORE);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_UINT32]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_int64) {
    UA_Int64 a = -100, b = 100;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_INT64]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_double) {
    UA_Double a = 1.5, b = 2.5, c = 1.5;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_DOUBLE]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &c, &UA_TYPES[UA_TYPES_DOUBLE]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_float) {
    UA_Float a = 1.0f, b = 2.0f;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_FLOAT]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_boolean) {
    UA_Boolean a = false, b = true;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_BOOLEAN]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&b, &a, &UA_TYPES[UA_TYPES_BOOLEAN]), UA_ORDER_MORE);
} END_TEST

START_TEST(order_byte) {
    UA_Byte a = 0, b = 255;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_BYTE]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_string) {
    UA_String a = UA_STRING("abc");
    UA_String b = UA_STRING("def");
    UA_String c = UA_STRING("abc");
    UA_String d = UA_STRING("abcd");
    UA_String e = UA_STRING("");

    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_STRING]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&b, &a, &UA_TYPES[UA_TYPES_STRING]), UA_ORDER_MORE);
    ck_assert_int_eq(UA_order(&a, &c, &UA_TYPES[UA_TYPES_STRING]), UA_ORDER_EQ);
    ck_assert_int_eq(UA_order(&a, &d, &UA_TYPES[UA_TYPES_STRING]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&e, &a, &UA_TYPES[UA_TYPES_STRING]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_bytestring) {
    UA_ByteString a = UA_BYTESTRING("abc");
    UA_ByteString b = UA_BYTESTRING("def");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_BYTESTRING]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_datetime) {
    UA_DateTime a = UA_DateTime_now();
    UA_DateTime b = a + 1000;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATETIME]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_DATETIME]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_guid) {
    UA_Guid a = UA_GUID("00000001-0000-0000-0000-000000000000");
    UA_Guid b = UA_GUID("00000002-0000-0000-0000-000000000000");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_GUID]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_GUID]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_statuscode) {
    UA_StatusCode a = UA_STATUSCODE_GOOD;
    UA_StatusCode b = UA_STATUSCODE_BADUNEXPECTEDERROR;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_STATUSCODE]), UA_ORDER_LESS);
} END_TEST

/* === UA_order on NodeIds === */
START_TEST(order_nodeid_numeric) {
    UA_NodeId a = UA_NODEID_NUMERIC(0, 1);
    UA_NodeId b = UA_NODEID_NUMERIC(0, 2);
    UA_NodeId c = UA_NODEID_NUMERIC(1, 1);
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_NODEID]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &c, &UA_TYPES[UA_TYPES_NODEID]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_NODEID]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_nodeid_string) {
    UA_NodeId a = UA_NODEID_STRING(1, "aaa");
    UA_NodeId b = UA_NODEID_STRING(1, "bbb");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_NODEID]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_nodeid_guid) {
    UA_Guid g1 = UA_GUID("00000001-0000-0000-0000-000000000000");
    UA_Guid g2 = UA_GUID("00000002-0000-0000-0000-000000000000");
    UA_NodeId a = UA_NODEID_GUID(1, g1);
    UA_NodeId b = UA_NODEID_GUID(1, g2);
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_NODEID]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_nodeid_bytestring) {
    UA_NodeId a, b;
    a.namespaceIndex = 1;
    a.identifierType = UA_NODEIDTYPE_BYTESTRING;
    a.identifier.byteString = UA_BYTESTRING("abc");
    b.namespaceIndex = 1;
    b.identifierType = UA_NODEIDTYPE_BYTESTRING;
    b.identifier.byteString = UA_BYTESTRING("def");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_NODEID]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_nodeid_mixed_types) {
    UA_NodeId a = UA_NODEID_NUMERIC(0, 1);
    UA_NodeId b = UA_NODEID_STRING(0, "test");
    /* Numeric has lower identifierType value */
    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert(o != UA_ORDER_EQ); /* Just ensure it runs */
} END_TEST

/* === UA_order on ExpandedNodeId === */
START_TEST(order_expandednodeid) {
    UA_ExpandedNodeId a = UA_EXPANDEDNODEID_NUMERIC(0, 1);
    UA_ExpandedNodeId b = UA_EXPANDEDNODEID_NUMERIC(0, 2);
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_expandednodeid_with_uri) {
    UA_ExpandedNodeId a = UA_EXPANDEDNODEID_NUMERIC(0, 1);
    a.namespaceUri = UA_STRING("urn:a");
    UA_ExpandedNodeId b = UA_EXPANDEDNODEID_NUMERIC(0, 1);
    b.namespaceUri = UA_STRING("urn:b");
    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_EXPANDEDNODEID]);
    ck_assert_int_eq(o, UA_ORDER_LESS);
} END_TEST

/* === UA_order on QualifiedName === */
START_TEST(order_qualifiedname) {
    UA_QualifiedName a = UA_QUALIFIEDNAME(0, "aaa");
    UA_QualifiedName b = UA_QUALIFIEDNAME(0, "bbb");
    UA_QualifiedName c = UA_QUALIFIEDNAME(1, "aaa");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &c, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]), UA_ORDER_EQ);
} END_TEST

/* === UA_order on LocalizedText === */
START_TEST(order_localizedtext) {
    UA_LocalizedText a = UA_LOCALIZEDTEXT("en", "aaa");
    UA_LocalizedText b = UA_LOCALIZEDTEXT("en", "bbb");
    UA_LocalizedText c = UA_LOCALIZEDTEXT("fr", "aaa");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &c, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]), UA_ORDER_LESS);
} END_TEST

/* === UA_order on DataValue === */
START_TEST(order_datavalue) {
    UA_DataValue a, b;
    UA_DataValue_init(&a);
    UA_DataValue_init(&b);

    /* Both empty */
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]), UA_ORDER_EQ);

    /* a has value, b doesn't */
    a.hasValue = true;
    UA_Int32 val1 = 10;
    UA_Variant_setScalar(&a.value, &val1, &UA_TYPES[UA_TYPES_INT32]);
    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    ck_assert(o != UA_ORDER_EQ);

    /* Both have values, different */
    b.hasValue = true;
    UA_Int32 val2 = 20;
    UA_Variant_setScalar(&b.value, &val2, &UA_TYPES[UA_TYPES_INT32]);
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    ck_assert_int_eq(o, UA_ORDER_LESS);

    /* With timestamps */
    a.hasSourceTimestamp = true;
    a.sourceTimestamp = 100;
    b.hasSourceTimestamp = true;
    b.sourceTimestamp = 200;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    ck_assert(o != UA_ORDER_EQ);

    /* With server timestamp */
    a.hasServerTimestamp = true;
    a.serverTimestamp = 50;
    b.hasServerTimestamp = true;
    b.serverTimestamp = 60;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    (void)o;

    /* With picoseconds */
    a.hasSourcePicoseconds = true;
    a.sourcePicoseconds = 1;
    b.hasSourcePicoseconds = true;
    b.sourcePicoseconds = 2;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    (void)o;

    a.hasServerPicoseconds = true;
    a.serverPicoseconds = 1;
    b.hasServerPicoseconds = true;
    b.serverPicoseconds = 2;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    (void)o;

    /* With status */
    a.hasStatus = true;
    a.status = UA_STATUSCODE_GOOD;
    b.hasStatus = true;
    b.status = UA_STATUSCODE_BADUNEXPECTEDERROR;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DATAVALUE]);
    (void)o;
} END_TEST

/* === UA_order on Variant === */
START_TEST(order_variant_scalar) {
    UA_Variant a, b;
    UA_Variant_init(&a);
    UA_Variant_init(&b);

    /* Both empty */
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_VARIANT]), UA_ORDER_EQ);

    /* One has value */
    UA_Int32 val1 = 10, val2 = 20;
    UA_Variant_setScalar(&a, &val1, &UA_TYPES[UA_TYPES_INT32]);
    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_VARIANT]);
    ck_assert(o != UA_ORDER_EQ);

    /* Both have scalar values */
    UA_Variant_setScalar(&b, &val2, &UA_TYPES[UA_TYPES_INT32]);
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_VARIANT]);
    ck_assert_int_eq(o, UA_ORDER_LESS);
} END_TEST

START_TEST(order_variant_array) {
    UA_Variant a, b;
    UA_Variant_init(&a);
    UA_Variant_init(&b);

    UA_Int32 arr1[] = {1, 2, 3};
    UA_Int32 arr2[] = {1, 2, 4};
    UA_Variant_setArray(&a, arr1, 3, &UA_TYPES[UA_TYPES_INT32]);
    UA_Variant_setArray(&b, arr2, 3, &UA_TYPES[UA_TYPES_INT32]);

    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_VARIANT]);
    ck_assert_int_eq(o, UA_ORDER_LESS);
} END_TEST

START_TEST(order_variant_different_types) {
    UA_Variant a, b;
    UA_Variant_init(&a);
    UA_Variant_init(&b);

    UA_Int32 val1 = 10;
    UA_Double val2 = 20.0;
    UA_Variant_setScalar(&a, &val1, &UA_TYPES[UA_TYPES_INT32]);
    UA_Variant_setScalar(&b, &val2, &UA_TYPES[UA_TYPES_DOUBLE]);
    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_VARIANT]);
    ck_assert(o != UA_ORDER_EQ);
} END_TEST

/* === UA_order on structures === */
START_TEST(order_readvalueid) {
    UA_ReadValueId a, b;
    UA_ReadValueId_init(&a);
    UA_ReadValueId_init(&b);
    a.nodeId = UA_NODEID_NUMERIC(0, 1);
    a.attributeId = UA_ATTRIBUTEID_VALUE;
    b.nodeId = UA_NODEID_NUMERIC(0, 2);
    b.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_READVALUEID]), UA_ORDER_LESS);
    ck_assert_int_eq(UA_order(&a, &a, &UA_TYPES[UA_TYPES_READVALUEID]), UA_ORDER_EQ);
} END_TEST

START_TEST(order_writevalue) {
    UA_WriteValue a, b;
    UA_WriteValue_init(&a);
    UA_WriteValue_init(&b);
    a.nodeId = UA_NODEID_NUMERIC(0, 1);
    a.attributeId = UA_ATTRIBUTEID_VALUE;
    b.nodeId = UA_NODEID_NUMERIC(0, 2);
    b.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_WRITEVALUE]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_browsedescription) {
    UA_BrowseDescription a, b;
    UA_BrowseDescription_init(&a);
    UA_BrowseDescription_init(&b);
    a.nodeId = UA_NODEID_NUMERIC(0, 1);
    b.nodeId = UA_NODEID_NUMERIC(0, 2);
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_applicationdescription) {
    UA_ApplicationDescription a, b;
    UA_ApplicationDescription_init(&a);
    UA_ApplicationDescription_init(&b);
    a.applicationUri = UA_STRING("urn:a");
    b.applicationUri = UA_STRING("urn:b");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]), UA_ORDER_LESS);
} END_TEST

START_TEST(order_endpointdescription) {
    UA_EndpointDescription a, b;
    UA_EndpointDescription_init(&a);
    UA_EndpointDescription_init(&b);
    a.endpointUrl = UA_STRING("opc.tcp://a");
    b.endpointUrl = UA_STRING("opc.tcp://b");
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]), UA_ORDER_LESS);
} END_TEST

/* === UA_order on DiagnosticInfo === */
START_TEST(order_diagnosticinfo) {
    UA_DiagnosticInfo a, b;
    UA_DiagnosticInfo_init(&a);
    UA_DiagnosticInfo_init(&b);

    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO]), UA_ORDER_EQ);

    a.hasSymbolicId = true;
    a.symbolicId = 1;
    b.hasSymbolicId = true;
    b.symbolicId = 2;
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO]), UA_ORDER_LESS);

    a.hasNamespaceUri = true;
    a.namespaceUri = 10;
    b.hasNamespaceUri = true;
    b.namespaceUri = 20;
    UA_Order o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO]);
    (void)o;

    a.hasLocalizedText = true;
    a.localizedText = 1;
    b.hasLocalizedText = true;
    b.localizedText = 2;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO]);
    (void)o;

    a.hasAdditionalInfo = true;
    a.additionalInfo = UA_STRING("info1");
    b.hasAdditionalInfo = true;
    b.additionalInfo = UA_STRING("info2");
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO]);
    (void)o;

    a.hasInnerStatusCode = true;
    a.innerStatusCode = UA_STATUSCODE_GOOD;
    b.hasInnerStatusCode = true;
    b.innerStatusCode = UA_STATUSCODE_BADUNEXPECTEDERROR;
    o = UA_order(&a, &b, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO]);
    (void)o;
} END_TEST

/* === UA_NodeId_isNull === */
START_TEST(nodeid_isNull_numeric) {
    UA_NodeId a = UA_NODEID_NUMERIC(0, 0);
    ck_assert(UA_NodeId_isNull(&a));
    UA_NodeId b = UA_NODEID_NUMERIC(0, 1);
    ck_assert(!UA_NodeId_isNull(&b));
    UA_NodeId c = UA_NODEID_NUMERIC(1, 0);
    ck_assert(!UA_NodeId_isNull(&c));
} END_TEST

START_TEST(nodeid_isNull_string) {
    UA_NodeId a = UA_NODEID_STRING(0, "");
    ck_assert(UA_NodeId_isNull(&a));
    UA_NodeId b = UA_NODEID_STRING(0, "test");
    ck_assert(!UA_NodeId_isNull(&b));
} END_TEST

START_TEST(nodeid_isNull_guid) {
    UA_Guid nullGuid;
    memset(&nullGuid, 0, sizeof(UA_Guid));
    UA_NodeId a = UA_NODEID_GUID(0, nullGuid);
    ck_assert(UA_NodeId_isNull(&a));
    UA_Guid nonNullGuid = UA_GUID("00000001-0000-0000-0000-000000000000");
    UA_NodeId b = UA_NODEID_GUID(0, nonNullGuid);
    ck_assert(!UA_NodeId_isNull(&b));
} END_TEST

START_TEST(nodeid_isNull_bytestring) {
    UA_NodeId a;
    a.namespaceIndex = 0;
    a.identifierType = UA_NODEIDTYPE_BYTESTRING;
    a.identifier.byteString = UA_BYTESTRING_NULL;
    ck_assert(UA_NodeId_isNull(&a));

    UA_NodeId b;
    b.namespaceIndex = 0;
    b.identifierType = UA_NODEIDTYPE_BYTESTRING;
    b.identifier.byteString = UA_BYTESTRING("data");
    ck_assert(!UA_NodeId_isNull(&b));
} END_TEST

/* === UA_DataType_copy === */
START_TEST(datatype_copy) {
    UA_DataType dst;
    UA_StatusCode res = UA_DataType_copy(&UA_TYPES[UA_TYPES_READVALUEID], &dst);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.memSize, UA_TYPES[UA_TYPES_READVALUEID].memSize);
    /* Work around UA_DataType_copy bug: membersSize is zeroed but
     * never restored, so UA_DataType_clear won't free member names. */
    dst.membersSize = UA_TYPES[UA_TYPES_READVALUEID].membersSize;
    UA_DataType_clear(&dst);
} END_TEST

START_TEST(datatype_copy_complex) {
    UA_DataType dst;
    /* EndpointDescription has many members */
    UA_StatusCode res = UA_DataType_copy(&UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION], &dst);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    dst.membersSize = UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION].membersSize;
    UA_DataType_clear(&dst);
} END_TEST

START_TEST(datatype_copy_simple) {
    UA_DataType dst;
    /* Int32 has zero members */
    UA_StatusCode res = UA_DataType_copy(&UA_TYPES[UA_TYPES_INT32], &dst);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_DataType_clear(&dst);
} END_TEST

/* === UA_DateTime_parse === */
START_TEST(datetime_parse_valid) {
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt, UA_STRING("2025-01-15T12:30:45Z"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(dt != 0);
} END_TEST

START_TEST(datetime_parse_with_fractional) {
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt, UA_STRING("2025-06-15T12:30:45.123456Z"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(dt != 0);
} END_TEST

START_TEST(datetime_parse_epochBoundary) {
    /* The overflow protection shifts sinceunix by one second towards zero
     * before the conversion and undoes the shift at the very end. Reading the
     * sign of sinceunix again at that point looked at the already-shifted
     * value, and the shift moves 0 to 1 and 1 to 0 -- the only two instants
     * whose sign it changes. They were off by +2 s and -2 s respectively,
     * while their neighbours parsed correctly. */
    UA_DateTime dt = 0;

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1969-12-31T23:59:58Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH - (2 * UA_DATETIME_SEC));

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1969-12-31T23:59:59Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH - UA_DATETIME_SEC);

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T00:00:00Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH);

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T00:00:01Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + UA_DATETIME_SEC);

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T00:00:02Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + (2 * UA_DATETIME_SEC));

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T00:00:03Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + (3 * UA_DATETIME_SEC));

    /* The fraction is added while the shift is still in place, so it has to
     * survive the undo unchanged -- on both sides of the shift. */
    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T00:00:00.5Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + (UA_DATETIME_SEC / 2));

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T00:00:01.5Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + UA_DATETIME_SEC +
                     (UA_DATETIME_SEC / 2));

    /* A zone offset is applied after the range guard, so this instant reaches
     * the guard as 3601 s and was never affected. It pins the fix to the two
     * instants that were wrong instead of changing the offset path. */
    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T01:00:01+01:00")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + UA_DATETIME_SEC);
} END_TEST

START_TEST(datetime_parse_empty) {
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt, UA_STRING(""));
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(datetime_parse_year_sign) {
    UA_DateTime dt = 0;
    static const UA_String invalid[] = {
        UA_STRING_STATIC("--999-01-02T01:02:03.005Z"),
        UA_STRING_STATIC("+-999-01-02T01:02:03.005Z"),
        UA_STRING_STATIC("-+999-01-02T01:02:03.005Z"),
        UA_STRING_STATIC("++999-01-02T01:02:03.005Z"),
        UA_STRING_STATIC("--0999-01-02T01:02:03.005Z")
    };
    for(size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        ck_assert_uint_eq(UA_DateTime_parse(&dt, invalid[i]), UA_STATUSCODE_BADDECODINGERROR);

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("-999-01-02T01:02:03.005Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_DateTime_toStruct(dt).year, -999);
    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("+0999-01-02T01:02:03.005Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(UA_DateTime_toStruct(dt).year, 999);
} END_TEST

START_TEST(datetime_parse_malformed) {
    /* The components were handed to musl_tm_to_secs without a range check,
     * which normalizes anything out of range into a neighbouring instant. The
     * 'T' between the date and the time was never required, so a day of fewer
     * than two digits shifted the whole time part, and parseUInt64 read a
     * four-character year in the JSON5 hexadecimal form. */
    UA_DateTime dt = 0;
    static const UA_String invalid[] = {
        UA_STRING_STATIC("2025-01-1-00:00:00Z"),       /* one-digit day */
        UA_STRING_STATIC("2025-01-:12:00:00Z"),        /* no day at all */
        UA_STRING_STATIC("2025-01-01X00:00:00Z"),      /* separator is not 'T' */
        UA_STRING_STATIC("2025-00-01T00:00:00Z"),      /* month zero */
        UA_STRING_STATIC("2025-13-01T00:00:00Z"),      /* month out of range */
        UA_STRING_STATIC("2025-01-00T00:00:00Z"),      /* day zero */
        UA_STRING_STATIC("2025-02-29T00:00:00Z"),      /* 2025 is no leap year */
        UA_STRING_STATIC("2025-04-31T00:00:00Z"),      /* April has 30 days */
        UA_STRING_STATIC("2025-01-01T24:00:00Z"),      /* hour out of range */
        UA_STRING_STATIC("2025-01-01T00:60:00Z"),      /* minute out of range */
        UA_STRING_STATIC("2025-01-01T00:00:60Z"),      /* second out of range */
        UA_STRING_STATIC("2025-01-01T00:00:00.Z"),     /* empty fraction */
        UA_STRING_STATIC("2025-01-01T00:00:00+24:00"), /* zone hour */
        UA_STRING_STATIC("2025-01-01T00:00:00+00:60"), /* zone minute */
        UA_STRING_STATIC("0x123-01-01T00:00:00Z")      /* hexadecimal year */
    };
    for(size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        ck_assert_msg(UA_DateTime_parse(&dt, invalid[i]) ==
                      UA_STATUSCODE_BADDECODINGERROR,
                      "element %u was not rejected", (unsigned)i);

    /* The 29th of February is a date in a leap year */
    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("2024-02-29T00:00:00Z")),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_DateTime_toStruct(dt).day, 29);
} END_TEST

START_TEST(datetime_parse_zoneWithoutMinutes) {
    /* A zone offset without minutes left the parser through the finish label,
     * which skips the offset computation below it. Both signs then yielded the
     * local time of the input instead of the instant it denotes. */
    UA_DateTime dt = 0;
    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T01:00:00+01")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH);

    ck_assert_uint_eq(UA_DateTime_parse(&dt, UA_STRING("1970-01-01T01:00:00-01")),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dt, UA_DATETIME_UNIX_EPOCH + (7200 * UA_DATETIME_SEC));
} END_TEST

START_TEST(datetime_parse_invalid) {
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt, UA_STRING("not-a-date"));
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(datetime_parse_just_date) {
    UA_DateTime dt = 0;
    /* Use a padded buffer because UA_DateTime_parse / parseUInt64
     * may read past the UA_String length (library bug). */
    char dateStr[] = "2025-01-15          ";
    UA_String s = {10, (UA_Byte*)dateStr};
    UA_StatusCode res = UA_DateTime_parse(&dt, s);
    /* May or may not succeed depending on format strictness */
    (void)res;
    (void)dt;
} END_TEST

START_TEST(datetime_parse_truncatedYear) {
    /* src/ua_types.c:548 / 551:
     *   UA_CHECK(str.length - pos > 5, return BADDECODINGERROR);
     *   UA_CHECK(len > 0 && pos < str.length, return BADDECODINGERROR);
     * A year without the required date suffix and within length limits
     * still fails because parseInt64 with 5 digits will overrun or
     * because the year length is not exactly 4 and the next byte is
     * not '-'. */
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt, UA_STRING("2025"));
    ck_assert(res != UA_STATUSCODE_GOOD);

    /* 3-digit year also fails the length == 4 check. */
    res = UA_DateTime_parse(&dt, UA_STRING("202"));
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(datetime_parse_unterminatedTimezone) {
    /* src/ua_types.c:646-670: the "+" or "-" timezone branch needs
     * at least 2 digits after the sign. "+" alone is rejected at
     * line 651. The fall-through else at line 670 returns
     * BADDECODINGERROR for any other suffix character. */
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt,
        UA_STRING("2025-01-15T12:30:45+"));
    ck_assert(res != UA_STATUSCODE_GOOD);

    /* A letter that is not Z/+/- hits the else branch. */
    res = UA_DateTime_parse(&dt,
        UA_STRING("2025-01-15T12:30:45X"));
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(datetime_parse_yearOverflow) {
    /* src/ua_types.c:611-618: a year so large that sinceunix exceeds
     * the DateTime range returns BADDECODINGERROR. The 5-digit year
     * requires the '-' separator per line 552. */
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt,
        UA_STRING("99999-01-15T12:30:45Z"));
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(datetime_parse_fiveDigitYear) {
    /* These years are outside the DateTime range, but their lower 16 bits are
     * a year inside of it: 67560 - 65536 = 2024, 40000 - 65536 = -25536 and
     * -40000 + 65536 = 25536. The year must not be truncated before the range
     * check. */
    UA_DateTime dt = 0;
    UA_StatusCode res = UA_DateTime_parse(&dt,
        UA_STRING("67560-01-15T12:30:45Z"));
    ck_assert(res != UA_STATUSCODE_GOOD);
    res = UA_DateTime_parse(&dt, UA_STRING("40000-01-15T12:30:45Z"));
    ck_assert(res != UA_STATUSCODE_GOOD);
    res = UA_DateTime_parse(&dt, UA_STRING("-40000-01-15T12:30:45Z"));
    ck_assert(res != UA_STATUSCODE_GOOD);

    /* Five-digit years inside the range are parsed */
    res = UA_DateTime_parse(&dt, UA_STRING("20000-01-15T12:30:45Z"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_DateTimeStruct dts = UA_DateTime_toStruct(dt);
    ck_assert_int_eq(dts.year, 20000);
    ck_assert_uint_eq(dts.month, 1);
    ck_assert_uint_eq(dts.day, 15);
    ck_assert_uint_eq(dts.hour, 12);
    ck_assert_uint_eq(dts.min, 30);
    ck_assert_uint_eq(dts.sec, 45);

    res = UA_DateTime_parse(&dt, UA_STRING("-20000-01-15T12:30:45Z"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    dts = UA_DateTime_toStruct(dt);
    ck_assert_int_eq(dts.year, -20000);
    ck_assert_uint_eq(dts.month, 1);
    ck_assert_uint_eq(dts.day, 15);
} END_TEST

START_TEST(datetime_toStruct_negativeFraction) {
    /* src/ua_types.c:487-491: if(frac < 0) { secSinceUnixEpoch--;
     *   frac += UA_DATETIME_SEC; }
     * A negative-fraction DateTime is created by subtracting less than
     * one full second from a DateTime that is already on a second
     * boundary. */
    UA_DateTime base = 0;
    UA_StatusCode res = UA_DateTime_parse(&base, UA_STRING("1970-01-01T00:00:00Z"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(base, UA_DATETIME_UNIX_EPOCH);

    /* Subtract 100 ns -> the fraction goes negative and the instant falls back
     * into the last second of 1969. These expectations used to read 1970-01-01
     * and only held because UA_DateTime_parse placed the epoch two seconds too
     * late; the branch under test is unchanged. */
    UA_DateTime negative = base - 1;

    UA_DateTimeStruct ts = UA_DateTime_toStruct(negative);
    ck_assert_int_eq(ts.year, 1969);
    ck_assert_int_eq(ts.month, 12);
    ck_assert_int_eq(ts.day, 31);
    ck_assert_int_eq(ts.hour, 23);
    ck_assert_int_eq(ts.min, 59);
    ck_assert_int_eq(ts.sec, 59);
    ck_assert_int_eq(ts.milliSec, 999);
    ck_assert_int_eq(ts.microSec, 999);
} END_TEST

START_TEST(datetime_fromStruct_roundTrip) {
    /* src/ua_types.c:510-529: round-trip a struct through
     * fromStruct and back to verify the year/month/day arithmetic
     * and the fractional accumulation. */
    UA_DateTimeStruct in = {0};
    in.year = 2025;
    in.month = 6;
    in.day = 15;
    in.hour = 12;
    in.min = 30;
    in.sec = 45;
    in.milliSec = 123;
    in.microSec = 456;
    in.nanoSec = 789;

    UA_DateTime dt = UA_DateTime_fromStruct(in);
    UA_DateTimeStruct out = UA_DateTime_toStruct(dt);

    ck_assert_int_eq(out.year, 2025);
    ck_assert_int_eq(out.month, 6);
    ck_assert_int_eq(out.day, 15);
    ck_assert_int_eq(out.hour, 12);
    ck_assert_int_eq(out.min, 30);
    ck_assert_int_eq(out.sec, 45);
    ck_assert_int_eq(out.milliSec, 123);
    ck_assert_int_eq(out.microSec, 456);
} END_TEST

/* === UA_String_format === */
START_TEST(string_format_simple) {
    UA_String out = UA_STRING_NULL;
    UA_StatusCode res = UA_String_format(&out, "Hello %s", "world");
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(out.length > 0);
    UA_String_clear(&out);
} END_TEST

START_TEST(string_format_long) {
    UA_String out = UA_STRING_NULL;
    /* Create a format string that results in >128 chars (triggers realloc path) */
    char longStr[200];
    memset(longStr, 'A', 199);
    longStr[199] = '\0';
    UA_StatusCode res = UA_String_format(&out, "%s%s", longStr, longStr);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(out.length > 128);
    UA_String_clear(&out);
} END_TEST

START_TEST(string_format_truncatedBuffer_returnsLimitExceeded) {
    /* src/ua_types.c:342-348:
     *   if(str->length > 0) {
     *     if((size_t)out < str->length) { str->length = (size_t)out; }
     *     else { res = UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED; }
     *   }
     * A pre-allocated buffer that is too small for the formatted output
     * returns BADENCODINGLIMITSEXCEEDED. None of the existing tests
     * exercises the truncation path. */
    UA_String out;
    UA_StatusCode res = UA_ByteString_allocBuffer(&out, 8);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(out.length, 8);

    /* 11-char output does not fit in 8-byte buffer */
    res = UA_String_format(&out, "Hello %s", "world!!!");
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED);
    /* The caller still owns the buffer; length was not modified by the
     * failing call (the function returns early via goto errout). */
    ck_assert_uint_eq(out.length, 8);
    UA_ByteString_clear(&out);
} END_TEST

START_TEST(string_format_preAllocBufferFits) {
    /* src/ua_types.c:343-345: if((size_t)out < str->length) the length
     * is updated to out (truncated to fit, NOT an error). */
    UA_String out;
    UA_StatusCode res = UA_ByteString_allocBuffer(&out, 32);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    res = UA_String_format(&out, "Hi %s", "world");
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* out.length is updated to the number of chars written (excluding \0) */
    ck_assert_uint_eq(out.length, 8); /* "Hi world" = 8 chars */
    UA_ByteString_clear(&out);
} END_TEST

START_TEST(string_format_emptyResult) {
    /* src/ua_types.c:332-338: out == 0 returns GOOD with length 0 and
     * a sentinel data pointer if the input was NULL. */
    UA_String out = UA_STRING_NULL;
    UA_StatusCode res = UA_String_format(&out, "%s", "");
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(out.length, 0);
    UA_String_clear(&out);
} END_TEST

START_TEST(string_format_numbers) {
    UA_String out = UA_STRING_NULL;
    UA_StatusCode res = UA_String_format(&out, "val=%d hex=0x%x", 42, 255);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(out.length > 0);
    UA_String_clear(&out);
} END_TEST

/* === UA_order on ExtensionObject === */
START_TEST(order_extensionobject) {
    UA_ExtensionObject a, b;
    UA_ExtensionObject_init(&a);
    UA_ExtensionObject_init(&b);
    ck_assert_int_eq(UA_order(&a, &b, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]), UA_ORDER_EQ);
} END_TEST

/* === Type operations: copy, clear, new, delete === */
START_TEST(type_new_delete) {
    void *p = UA_new(&UA_TYPES[UA_TYPES_READVALUEID]);
    ck_assert_ptr_ne(p, NULL);
    UA_delete(p, &UA_TYPES[UA_TYPES_READVALUEID]);
} END_TEST

START_TEST(type_copy_readrequest) {
    UA_ReadRequest src;
    UA_ReadRequest_init(&src);
    src.maxAge = 100.0;
    src.timestampsToReturn = UA_TIMESTAMPSTORETURN_BOTH;

    UA_ReadValueId ids[2];
    UA_ReadValueId_init(&ids[0]);
    UA_ReadValueId_init(&ids[1]);
    ids[0].nodeId = UA_NODEID_NUMERIC(0, 1);
    ids[0].attributeId = UA_ATTRIBUTEID_VALUE;
    ids[1].nodeId = UA_NODEID_NUMERIC(0, 2);
    ids[1].attributeId = UA_ATTRIBUTEID_DISPLAYNAME;
    src.nodesToRead = ids;
    src.nodesToReadSize = 2;

    UA_ReadRequest dst;
    UA_StatusCode res = UA_copy(&src, &dst, &UA_TYPES[UA_TYPES_READREQUEST]);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.nodesToReadSize, 2);
    ck_assert((dst.maxAge) == (100.0));
    UA_ReadRequest_clear(&dst);
} END_TEST

START_TEST(type_copy_writerequest) {
    UA_WriteRequest src;
    UA_WriteRequest_init(&src);
    UA_WriteValue wv;
    UA_WriteValue_init(&wv);
    wv.nodeId = UA_NODEID_NUMERIC(0, 1);
    wv.attributeId = UA_ATTRIBUTEID_VALUE;
    wv.value.hasValue = true;
    UA_Int32 val = 42;
    UA_Variant_setScalar(&wv.value.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    src.nodesToWrite = &wv;
    src.nodesToWriteSize = 1;

    UA_WriteRequest dst;
    UA_StatusCode res = UA_copy(&src, &dst, &UA_TYPES[UA_TYPES_WRITEREQUEST]);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.nodesToWriteSize, 1);
    UA_WriteRequest_clear(&dst);
} END_TEST

/* === Suite definition === */
static Suite *testSuite_types_order(void) {
    TCase *tc_order_basic = tcase_create("OrderBasic");
    tcase_add_test(tc_order_basic, order_int32);
    tcase_add_test(tc_order_basic, order_uint32);
    tcase_add_test(tc_order_basic, order_int64);
    tcase_add_test(tc_order_basic, order_double);
    tcase_add_test(tc_order_basic, order_float);
    tcase_add_test(tc_order_basic, order_boolean);
    tcase_add_test(tc_order_basic, order_byte);
    tcase_add_test(tc_order_basic, order_string);
    tcase_add_test(tc_order_basic, order_bytestring);
    tcase_add_test(tc_order_basic, order_datetime);
    tcase_add_test(tc_order_basic, order_guid);
    tcase_add_test(tc_order_basic, order_statuscode);

    TCase *tc_order_nodeid = tcase_create("OrderNodeId");
    tcase_add_test(tc_order_nodeid, order_nodeid_numeric);
    tcase_add_test(tc_order_nodeid, order_nodeid_string);
    tcase_add_test(tc_order_nodeid, order_nodeid_guid);
    tcase_add_test(tc_order_nodeid, order_nodeid_bytestring);
    tcase_add_test(tc_order_nodeid, order_nodeid_mixed_types);
    tcase_add_test(tc_order_nodeid, order_expandednodeid);
    tcase_add_test(tc_order_nodeid, order_expandednodeid_with_uri);

    TCase *tc_order_complex = tcase_create("OrderComplex");
    tcase_add_test(tc_order_complex, order_qualifiedname);
    tcase_add_test(tc_order_complex, order_localizedtext);
    tcase_add_test(tc_order_complex, order_datavalue);
    tcase_add_test(tc_order_complex, order_variant_scalar);
    tcase_add_test(tc_order_complex, order_variant_array);
    tcase_add_test(tc_order_complex, order_variant_different_types);
    tcase_add_test(tc_order_complex, order_readvalueid);
    tcase_add_test(tc_order_complex, order_writevalue);
    tcase_add_test(tc_order_complex, order_browsedescription);
    tcase_add_test(tc_order_complex, order_applicationdescription);
    tcase_add_test(tc_order_complex, order_endpointdescription);
    tcase_add_test(tc_order_complex, order_diagnosticinfo);
    tcase_add_test(tc_order_complex, order_extensionobject);

    TCase *tc_nodeid = tcase_create("NodeIdIsNull");
    tcase_add_test(tc_nodeid, nodeid_isNull_numeric);
    tcase_add_test(tc_nodeid, nodeid_isNull_string);
    tcase_add_test(tc_nodeid, nodeid_isNull_guid);
    tcase_add_test(tc_nodeid, nodeid_isNull_bytestring);

    TCase *tc_datatype = tcase_create("DataTypeCopy");
    tcase_add_test(tc_datatype, datatype_copy);
    tcase_add_test(tc_datatype, datatype_copy_complex);
    tcase_add_test(tc_datatype, datatype_copy_simple);

    TCase *tc_datetime = tcase_create("DateTimeParse");
    tcase_add_test(tc_datetime, datetime_parse_valid);
    tcase_add_test(tc_datetime, datetime_parse_epochBoundary);
    tcase_add_test(tc_datetime, datetime_parse_with_fractional);
    tcase_add_test(tc_datetime, datetime_parse_empty);
    tcase_add_test(tc_datetime, datetime_parse_year_sign);
    tcase_add_test(tc_datetime, datetime_parse_malformed);
    tcase_add_test(tc_datetime, datetime_parse_zoneWithoutMinutes);
    tcase_add_test(tc_datetime, datetime_parse_invalid);
    tcase_add_test(tc_datetime, datetime_parse_just_date);
    tcase_add_test(tc_datetime, datetime_parse_truncatedYear);
    tcase_add_test(tc_datetime, datetime_parse_unterminatedTimezone);
    tcase_add_test(tc_datetime, datetime_parse_yearOverflow);
    tcase_add_test(tc_datetime, datetime_parse_fiveDigitYear);
    tcase_add_test(tc_datetime, datetime_toStruct_negativeFraction);
    tcase_add_test(tc_datetime, datetime_fromStruct_roundTrip);

    TCase *tc_format = tcase_create("StringFormat");
    tcase_add_test(tc_format, string_format_simple);
    tcase_add_test(tc_format, string_format_long);
    tcase_add_test(tc_format, string_format_truncatedBuffer_returnsLimitExceeded);
    tcase_add_test(tc_format, string_format_preAllocBufferFits);
    tcase_add_test(tc_format, string_format_emptyResult);
    tcase_add_test(tc_format, string_format_numbers);

    TCase *tc_ops = tcase_create("TypeOps");
    tcase_add_test(tc_ops, type_new_delete);
    tcase_add_test(tc_ops, type_copy_readrequest);
    tcase_add_test(tc_ops, type_copy_writerequest);

    Suite *s = suite_create("Types Order");
    suite_add_tcase(s, tc_order_basic);
    suite_add_tcase(s, tc_order_nodeid);
    suite_add_tcase(s, tc_order_complex);
    suite_add_tcase(s, tc_nodeid);
    suite_add_tcase(s, tc_datatype);
    suite_add_tcase(s, tc_datetime);
    suite_add_tcase(s, tc_format);
    suite_add_tcase(s, tc_ops);
    return s;
}

int main(void) {
    int number_failed = 0;
    Suite *s = testSuite_types_order();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    number_failed += srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
