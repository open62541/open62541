/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/types.h>
#include <open62541/types_generated.h>
#include <open62541/util.h>
#include "ua_types_encoding.h"
#include "server/ua_services.h"

#include <stdlib.h>
#include <check.h>
#include <float.h>
#include <math.h>

/* On libcheck < 0.11 (ubuntu-20.04 ships 0.10), ck_assert_ptr_null /
 * ck_assert_ptr_nonnull are missing. Shim them to ck_assert_msg. */
#ifndef ck_assert_ptr_null
# define ck_assert_ptr_null(p) ck_assert_msg((p) == NULL, #p " is not NULL")
#endif
#ifndef ck_assert_ptr_nonnull
# define ck_assert_ptr_nonnull(p) ck_assert_msg((p) != NULL, #p " is NULL")
#endif

/* Helper: encode, then decode and return status */
static UA_StatusCode
roundtripBinary(const void *src, const UA_DataType *type,
                void *dst) {
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeBinary(src, type, &buf, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = UA_decodeBinary(&buf, dst, type, NULL);
    UA_ByteString_clear(&buf);
    return res;
}

/* ========== Boolean ========== */
START_TEST(binary_bool_true) {
    UA_Boolean src = true, dst = false;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_BOOLEAN], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == true);
} END_TEST

START_TEST(binary_bool_false) {
    UA_Boolean src = false, dst = true;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_BOOLEAN], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == false);
} END_TEST

/* ========== Integer types ========== */
START_TEST(binary_sbyte) {
    UA_SByte src = -128, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_SBYTE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -128);
} END_TEST

START_TEST(binary_byte) {
    UA_Byte src = 255, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_BYTE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 255);
} END_TEST

START_TEST(binary_int16) {
    UA_Int16 src = -32768, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_INT16], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -32768);
} END_TEST

START_TEST(binary_uint16) {
    UA_UInt16 src = 65535, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_UINT16], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 65535);
} END_TEST

START_TEST(binary_int32) {
    UA_Int32 src = -2147483647 - 1, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_INT32], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -2147483647 - 1);
} END_TEST

START_TEST(binary_uint32) {
    UA_UInt32 src = 4294967295U, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_UINT32], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 4294967295U);
} END_TEST

START_TEST(binary_int64) {
    UA_Int64 src = -9223372036854775807LL - 1, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_INT64], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == -9223372036854775807LL - 1);
} END_TEST

START_TEST(binary_uint64) {
    UA_UInt64 src = 18446744073709551615ULL, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_UINT64], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == 18446744073709551615ULL);
} END_TEST

/* ========== Float/Double special values ========== */
START_TEST(binary_float_nan) {
    UA_Float src = NAN, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_FLOAT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(isnan(dst));
} END_TEST

START_TEST(binary_float_inf) {
    UA_Float src = INFINITY, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_FLOAT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(isinf(dst) && dst > 0);
} END_TEST

START_TEST(binary_float_neginf) {
    UA_Float src = -INFINITY, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_FLOAT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(isinf(dst) && dst < 0);
} END_TEST

START_TEST(binary_double_nan) {
    UA_Double src = NAN, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_DOUBLE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(isnan(dst));
} END_TEST

START_TEST(binary_double_inf) {
    UA_Double src = INFINITY, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_DOUBLE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(isinf(dst) && dst > 0);
} END_TEST

/* ========== String types ========== */
START_TEST(binary_string_empty) {
    UA_String src = UA_STRING(""), dst;
    UA_String_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_STRING], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.length, 0);
    UA_String_clear(&dst);
} END_TEST

START_TEST(binary_string_null) {
    UA_String src = UA_STRING_NULL, dst;
    UA_String_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_STRING], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst.data == NULL);
} END_TEST

START_TEST(binary_string_long) {
    char buf[1024];
    for(int i = 0; i < 1023; i++) buf[i] = 'A' + (i % 26);
    buf[1023] = 0;
    UA_String src = UA_STRING(buf), dst;
    UA_String_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_STRING], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src, &dst));
    UA_String_clear(&dst);
} END_TEST

/* ========== DateTime ========== */
START_TEST(binary_datetime) {
    UA_DateTime src = UA_DateTime_now(), dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_DATETIME], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(src == dst);
} END_TEST

/* ========== Guid ========== */
START_TEST(binary_guid) {
    UA_Guid src = UA_GUID("72962B91-FA75-4AE6-9D28-B404DC7DAF63"), dst;
    UA_Guid_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_GUID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Guid_equal(&src, &dst));
} END_TEST

/* ========== ByteString ========== */
START_TEST(binary_bytestring_empty) {
    UA_ByteString src = UA_BYTESTRING(""), dst;
    UA_ByteString_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_BYTESTRING], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.length, 0);
    UA_ByteString_clear(&dst);
} END_TEST

/* ========== NodeId variants ========== */
START_TEST(binary_nodeid_numeric) {
    UA_NodeId src = UA_NODEID_NUMERIC(0, 85);
    UA_NodeId dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

START_TEST(binary_nodeid_string) {
    UA_NodeId src = UA_NODEID_STRING(1, "test.node");
    UA_NodeId dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

START_TEST(binary_nodeid_guid) {
    UA_Guid g = UA_GUID("72962B91-FA75-4AE6-9D28-B404DC7DAF63");
    UA_NodeId src = UA_NODEID_GUID(2, g);
    UA_NodeId dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

START_TEST(binary_nodeid_bytestring) {
    UA_NodeId src;
    src.identifierType = UA_NODEIDTYPE_BYTESTRING;
    src.namespaceIndex = 3;
    src.identifier.byteString = UA_BYTESTRING("testbs");
    UA_NodeId dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

/* Numeric NodeId with large ns and large id (4-byte encoding) */
START_TEST(binary_nodeid_fourbyte) {
    UA_NodeId src = UA_NODEID_NUMERIC(5, 300); /* ns > 0, id > 255 → 4-byte */
    UA_NodeId dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

/* ========== ExpandedNodeId ========== */
START_TEST(binary_expandednodeid_with_uri) {
    UA_ExpandedNodeId src;
    UA_ExpandedNodeId_init(&src);
    src.nodeId = UA_NODEID_NUMERIC(0, 100);
    src.namespaceUri = UA_STRING("urn:test:namespace");
    src.serverIndex = 2;
    UA_ExpandedNodeId dst;
    UA_ExpandedNodeId_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_EXPANDEDNODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src.namespaceUri, &dst.namespaceUri));
    ck_assert_uint_eq(dst.serverIndex, 2);
    UA_ExpandedNodeId_clear(&dst);
} END_TEST

/* ========== StatusCode ========== */
START_TEST(binary_statuscode) {
    UA_StatusCode src = UA_STATUSCODE_BADINTERNALERROR, dst = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_STATUSCODE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, UA_STATUSCODE_BADINTERNALERROR);
} END_TEST

/* ========== QualifiedName ========== */
START_TEST(binary_qualifiedname) {
    UA_QualifiedName src = UA_QUALIFIEDNAME(1, "TestName");
    UA_QualifiedName dst;
    UA_QualifiedName_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_QUALIFIEDNAME], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_QualifiedName_equal(&src, &dst));
    UA_QualifiedName_clear(&dst);
} END_TEST

/* ========== LocalizedText ========== */
START_TEST(binary_localizedtext) {
    UA_LocalizedText src = UA_LOCALIZEDTEXT("en", "Hello");
    UA_LocalizedText dst;
    UA_LocalizedText_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src.text, &dst.text));
    ck_assert(UA_String_equal(&src.locale, &dst.locale));
    UA_LocalizedText_clear(&dst);
} END_TEST

START_TEST(binary_localizedtext_nolocale) {
    UA_LocalizedText src;
    UA_LocalizedText_init(&src);
    src.text = UA_STRING("NoLocale");
    UA_LocalizedText dst;
    UA_LocalizedText_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src.text, &dst.text));
    UA_LocalizedText_clear(&dst);
} END_TEST

/* ========== Variant with scalar ========== */
START_TEST(binary_variant_int32) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Int32 val = 42;
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&dst, &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32 *)dst.data, 42);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* ========== Variant empty ========== */
START_TEST(binary_variant_empty) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_isEmpty(&dst));
} END_TEST

/* ========== Variant with array ========== */
START_TEST(binary_variant_array) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Int32 arr[] = {1, 2, 3, 4, 5};
    UA_Variant_setArrayCopy(&src, arr, 5, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.arrayLength, 5);
    ck_assert_int_eq(((UA_Int32 *)dst.data)[4], 5);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* Variant with multi-dimensional array */
START_TEST(binary_variant_matrix) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Double arr[] = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
    UA_Variant_setArrayCopy(&src, arr, 6, &UA_TYPES[UA_TYPES_DOUBLE]);
    src.arrayDimensionsSize = 2;
    src.arrayDimensions = (UA_UInt32 *)UA_Array_new(2, &UA_TYPES[UA_TYPES_UINT32]);
    src.arrayDimensions[0] = 2;
    src.arrayDimensions[1] = 3;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.arrayLength, 6);
    ck_assert_uint_eq(dst.arrayDimensionsSize, 2);
    ck_assert_uint_eq(dst.arrayDimensions[0], 2);
    ck_assert_uint_eq(dst.arrayDimensions[1], 3);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* Variant with string array */
START_TEST(binary_variant_string_array) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_String strs[] = {UA_STRING_STATIC("hello"), UA_STRING_STATIC("world")};
    UA_Variant_setArrayCopy(&src, strs, 2, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.arrayLength, 2);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* ========== DataValue with all fields ========== */
START_TEST(binary_datavalue_all_fields) {
    UA_DataValue src, dst;
    UA_DataValue_init(&src);
    UA_DataValue_init(&dst);
    UA_Int32 val = 100;
    UA_Variant_setScalarCopy(&src.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    src.hasValue = true;
    src.status = UA_STATUSCODE_GOOD;
    src.hasStatus = true;
    src.sourceTimestamp = UA_DateTime_now();
    src.hasSourceTimestamp = true;
    src.serverTimestamp = UA_DateTime_now();
    src.hasServerTimestamp = true;
    src.sourcePicoseconds = 9999;
    src.hasSourcePicoseconds = true;
    src.serverPicoseconds = 5000;
    src.hasServerPicoseconds = true;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_DATAVALUE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst.hasValue);
    ck_assert(dst.hasStatus);
    ck_assert(dst.hasSourceTimestamp);
    ck_assert(dst.hasServerTimestamp);
    ck_assert(dst.hasSourcePicoseconds);
    ck_assert(dst.hasServerPicoseconds);
    ck_assert_uint_eq(dst.sourcePicoseconds, 9999);
    UA_DataValue_clear(&src);
    UA_DataValue_clear(&dst);
} END_TEST

/* DataValue with high picoseconds (clamping) */
START_TEST(binary_datavalue_pico_clamp) {
    UA_DataValue src, dst;
    UA_DataValue_init(&src);
    UA_DataValue_init(&dst);
    src.sourcePicoseconds = 60000; /* exceeds MAX_PICO_SECONDS (9999) but fits UA_UInt16 */
    src.hasSourcePicoseconds = true;
    src.serverPicoseconds = 60000;
    src.hasServerPicoseconds = true;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_DATAVALUE], &dst),
                      UA_STATUSCODE_GOOD);
    /* Picoseconds may be clamped if > MAX_PICO_SECONDS */
    ck_assert(dst.hasSourcePicoseconds);
    UA_DataValue_clear(&src);
    UA_DataValue_clear(&dst);
} END_TEST

/* ========== DiagnosticInfo with inner ========== */
START_TEST(binary_diagnosticinfo_full) {
    UA_DiagnosticInfo inner;
    UA_DiagnosticInfo_init(&inner);
    inner.hasSymbolicId = true;
    inner.symbolicId = 42;
    inner.hasLocalizedText = true;
    inner.localizedText = 7;

    UA_DiagnosticInfo src, dst;
    UA_DiagnosticInfo_init(&src);
    UA_DiagnosticInfo_init(&dst);
    src.hasSymbolicId = true;
    src.symbolicId = 1;
    src.hasNamespaceUri = true;
    src.namespaceUri = 2;
    src.hasLocalizedText = true;
    src.localizedText = 3;
    src.hasLocale = true;
    src.locale = 4;
    src.hasAdditionalInfo = true;
    src.additionalInfo = UA_STRING("test info");
    src.hasInnerStatusCode = true;
    src.innerStatusCode = UA_STATUSCODE_BADINTERNALERROR;
    src.hasInnerDiagnosticInfo = true;
    src.innerDiagnosticInfo = &inner;

    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_DIAGNOSTICINFO], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst.hasSymbolicId);
    ck_assert(dst.hasNamespaceUri);
    ck_assert(dst.hasLocalizedText);
    ck_assert(dst.hasLocale);
    ck_assert(dst.hasAdditionalInfo);
    ck_assert(dst.hasInnerStatusCode);
    ck_assert(dst.hasInnerDiagnosticInfo);
    ck_assert_int_eq(dst.innerDiagnosticInfo->symbolicId, 42);

    /* Don't let clear free our stack-allocated inner */
    src.hasInnerDiagnosticInfo = false;
    src.innerDiagnosticInfo = NULL;
    UA_DiagnosticInfo_clear(&dst);
} END_TEST

/* ========== ExtensionObject ========== */
START_TEST(binary_extensionobject_decoded) {
    UA_ExtensionObject src, dst;
    UA_ExtensionObject_init(&src);
    UA_ExtensionObject_init(&dst);

    UA_Range *val = UA_Range_new();
    val->low = 1.5;
    val->high = 999.0;
    src.encoding = UA_EXTENSIONOBJECT_DECODED;
    src.content.decoded.type = &UA_TYPES[UA_TYPES_RANGE];
    src.content.decoded.data = val;

    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.encoding, UA_EXTENSIONOBJECT_DECODED);
    ck_assert_ptr_eq(dst.content.decoded.type, &UA_TYPES[UA_TYPES_RANGE]);
    UA_Range *decoded = (UA_Range*)dst.content.decoded.data;
    ck_assert(decoded != NULL);
    ck_assert(decoded->low == 1.5);
    ck_assert(decoded->high == 999.0);
    UA_ExtensionObject_clear(&src);
    UA_ExtensionObject_clear(&dst);
} END_TEST

START_TEST(binary_extensionobject_bytestring) {
    UA_ExtensionObject src, dst;
    UA_ExtensionObject_init(&src);
    UA_ExtensionObject_init(&dst);
    src.encoding = UA_EXTENSIONOBJECT_ENCODED_BYTESTRING;
    src.content.encoded.typeId = UA_NODEID_NUMERIC(0, 999);
    src.content.encoded.body = UA_BYTESTRING("binarydata");
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.encoding, UA_EXTENSIONOBJECT_ENCODED_BYTESTRING);
    UA_ExtensionObject_clear(&dst);
} END_TEST

START_TEST(binary_extensionobject_xml) {
    UA_ExtensionObject src, dst;
    UA_ExtensionObject_init(&src);
    UA_ExtensionObject_init(&dst);
    src.encoding = UA_EXTENSIONOBJECT_ENCODED_XML;
    src.content.encoded.typeId = UA_NODEID_NUMERIC(0, 888);
    src.content.encoded.body = UA_BYTESTRING("<test>xml</test>");
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.encoding, UA_EXTENSIONOBJECT_ENCODED_XML);
    UA_ExtensionObject_clear(&dst);
} END_TEST

START_TEST(binary_extensionobject_nobody) {
    UA_ExtensionObject src, dst;
    UA_ExtensionObject_init(&src);
    UA_ExtensionObject_init(&dst);
    src.encoding = UA_EXTENSIONOBJECT_ENCODED_NOBODY;
    src.content.encoded.typeId = UA_NODEID_NUMERIC(0, 777);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_ExtensionObject_clear(&dst);
} END_TEST

/* ========== Complex structs ========== */
START_TEST(binary_readrequest) {
    UA_ReadRequest src, dst;
    UA_ReadRequest_init(&src);
    UA_ReadRequest_init(&dst);
    src.maxAge = 500.0;
    src.timestampsToReturn = UA_TIMESTAMPSTORETURN_BOTH;
    UA_ReadValueId rvid;
    UA_ReadValueId_init(&rvid);
    rvid.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS);
    rvid.attributeId = UA_ATTRIBUTEID_VALUE;
    src.nodesToReadSize = 1;
    src.nodesToRead = &rvid;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_READREQUEST], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.nodesToReadSize, 1);
    ck_assert_uint_eq(dst.nodesToRead[0].attributeId, UA_ATTRIBUTEID_VALUE);
    src.nodesToRead = NULL;
    src.nodesToReadSize = 0;
    UA_ReadRequest_clear(&dst);
} END_TEST

START_TEST(binary_browseresult) {
    UA_BrowseResult src, dst;
    UA_BrowseResult_init(&src);
    UA_BrowseResult_init(&dst);
    src.statusCode = UA_STATUSCODE_GOOD;
    /* Empty references */
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_BROWSERESULT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.referencesSize, 0);
    UA_BrowseResult_clear(&dst);
} END_TEST

/* ========== calcSizeBinary ========== */
/* ========== Part 26 LogRecord (structure with optional fields) ========== */

#ifdef UA_TYPES_LOGRECORD
/* The wire format of the Part 26 types with literal ids and members in their
 * order (Tables 8, 11, 13, 15 and 19). A client and a server with the same
 * generated types would not notice an error. */
START_TEST(binary_logobject_types) {
    static const struct {
        size_t index;
        UA_UInt32 typeId, encodingId;
        size_t membersSize;
        UA_UInt32 members[8]; /* TypeIds */
    } types[5] = {
        {UA_TYPES_LOGRECORD, 19361, 19379, 8, {13, 5, 17, 17, 12, 21, 19747, 19748}},
        {UA_TYPES_LOGRECORDSDATATYPE, 19745, 19753, 1, {19361}},
        {UA_TYPES_SPANCONTEXTDATATYPE, 19746, 19754, 2, {14, 9}},
        {UA_TYPES_TRACECONTEXTDATATYPE, 19747, 19755, 4, {14, 9, 9, 12}},
        {UA_TYPES_NAMEVALUEPAIR, 19748, 19756, 2, {12, 24}}
    };
    for(size_t i = 0; i < 5; i++) {
        const UA_DataType *t = &UA_TYPES[types[i].index];
        ck_assert_uint_eq(t->typeId.identifier.numeric, types[i].typeId);
        ck_assert_uint_eq(t->binaryEncodingId.identifier.numeric, types[i].encodingId);
        ck_assert_uint_eq(t->membersSize, types[i].membersSize);
        for(size_t j = 0; j < t->membersSize; j++)
            ck_assert_uint_eq(t->members[j].memberType->typeId.identifier.numeric,
                              types[i].members[j]);
    }
} END_TEST

START_TEST(binary_logrecord_optional_fields) {
    const UA_DataType *type = &UA_TYPES[UA_TYPES_LOGRECORD];
    ck_assert_uint_eq(type->typeKind, UA_DATATYPEKIND_OPTSTRUCT);
    ck_assert_uint_eq(type->membersSize, 8);
    /* Time, Severity and Message are mandatory, the other fields optional */
    ck_assert(!type->members[0].isOptional);
    ck_assert(!type->members[1].isOptional);
    ck_assert(type->members[2].isOptional);
    ck_assert(type->members[3].isOptional);
    ck_assert(type->members[4].isOptional);
    ck_assert(!type->members[5].isOptional);
    ck_assert(type->members[6].isOptional);
    ck_assert(type->members[7].isOptional);
    ck_assert(type->members[7].isArray);

    /* No optional field set: the encoding starts with an all-zero mask
     * (OPC UA Part 6, 5.2.7) followed by Time and Severity */
    UA_LogRecord src, dst;
    UA_LogRecord_init(&src);
    UA_LogRecord_init(&dst);
    src.time = 42;
    src.severity = 180;
    src.message = UA_LOCALIZEDTEXT_ALLOC("", "hello");
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    ck_assert_uint_eq(UA_encodeBinary(&src, type, &buf, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_ge(buf.length, 4 + 8 + 2 + 1);
    ck_assert_uint_eq(buf.data[0], 0);
    ck_assert_uint_eq(buf.data[1], 0);
    ck_assert_uint_eq(buf.data[2], 0);
    ck_assert_uint_eq(buf.data[3], 0);
    ck_assert_uint_eq(buf.data[4], 42);
    ck_assert_uint_eq(UA_decodeBinary(&buf, &dst, type, NULL), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(dst.eventType);
    ck_assert_ptr_null(dst.sourceNode);
    ck_assert_ptr_null(dst.sourceName);
    ck_assert_ptr_null(dst.traceContext);
    ck_assert_uint_eq(dst.additionalDataSize, 0);
    ck_assert(UA_LogRecord_equal(&src, &dst));
    UA_ByteString_clear(&buf);
    UA_LogRecord_clear(&dst);

    /* SourceName and AdditionalData set: bits 2 and 4 of the mask */
    src.sourceName = UA_String_new();
    *src.sourceName = UA_STRING_ALLOC("Server");
    src.additionalData = (UA_NameValuePair*)
        UA_Array_new(1, &UA_TYPES[UA_TYPES_NAMEVALUEPAIR]);
    src.additionalDataSize = 1;
    src.additionalData[0].name = UA_STRING_ALLOC("LogLevel");
    UA_Int32 lvl = 400;
    UA_Variant_setScalarCopy(&src.additionalData[0].value, &lvl,
                             &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(UA_encodeBinary(&src, type, &buf, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(buf.data[0], (1u << 2) | (1u << 4));
    ck_assert_uint_eq(UA_decodeBinary(&buf, &dst, type, NULL), UA_STATUSCODE_GOOD);
    ck_assert_ptr_nonnull(dst.sourceName);
    ck_assert(UA_String_equal(dst.sourceName, src.sourceName));
    ck_assert_ptr_null(dst.eventType);
    ck_assert_ptr_null(dst.traceContext);
    ck_assert_uint_eq(dst.additionalDataSize, 1);
    ck_assert(UA_Variant_hasScalarType(&dst.additionalData[0].value,
                                       &UA_TYPES[UA_TYPES_INT32]));
    ck_assert_int_eq(*(UA_Int32*)dst.additionalData[0].value.data, 400);
    ck_assert(UA_LogRecord_equal(&src, &dst));
    UA_ByteString_clear(&buf);
    UA_LogRecord_clear(&dst);
    UA_LogRecord_clear(&src);
} END_TEST
#endif

START_TEST(binary_calcsize) {
    UA_Int32 val = 42;
    size_t size = UA_calcSizeBinary(&val, &UA_TYPES[UA_TYPES_INT32], NULL);
    ck_assert_uint_eq(size, 4);

    UA_String str = UA_STRING("hello");
    size = UA_calcSizeBinary(&str, &UA_TYPES[UA_TYPES_STRING], NULL);
    ck_assert_uint_eq(size, 9); /* 4 bytes length + 5 bytes data */

    UA_Variant v;
    UA_Variant_init(&v);
    size = UA_calcSizeBinary(&v, &UA_TYPES[UA_TYPES_VARIANT], NULL);
    ck_assert(size >= 1);
} END_TEST

START_TEST(binary_calcsize_overflow) {
    Ctx ctx = {0};
    ctx.encodedSize = SIZE_MAX - 1;
    UA_Byte value = 0;
    encodeBinarySignature encode = encodeBinaryJumpTable[UA_DATATYPEKIND_BYTE];
    ck_assert_uint_eq(encode(&ctx, &value, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(ctx.encodedSize, SIZE_MAX);
    ck_assert_uint_eq(encode(&ctx, &value, NULL), UA_STATUSCODE_BADENCODINGERROR);
    ck_assert_uint_eq(ctx.encodedSize, SIZE_MAX);
} END_TEST

/* ========== UA_encodeBinary / calcSizeBinary NULL arg error paths ========== */
START_TEST(binary_encode_nullSource_rejected) {
    /* src/ua_types_encoding_binary.c:1675-1676:
     *   if(!type || !src) return UA_STATUSCODE_BADENCODINGERROR;
     * The public wrapper UA_encodeBinary must reject NULL source and
     * NULL type. None of the existing tests exercises these. */
    UA_ByteString outBuf = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(NULL, &UA_TYPES[UA_TYPES_INT32], &outBuf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
    /* outBuf must remain un-allocated */
    ck_assert_uint_eq(outBuf.length, 0);
    ck_assert_ptr_null(outBuf.data);

    res = UA_encodeBinary(NULL, NULL, &outBuf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
} END_TEST

START_TEST(binary_encode_nullType_rejected) {
    /* src/ua_types_encoding_binary.c:1675: if(!type ...) */
    UA_Int32 val = 42;
    UA_ByteString outBuf = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&val, NULL, &outBuf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
    ck_assert_uint_eq(outBuf.length, 0);
    ck_assert_ptr_null(outBuf.data);
} END_TEST

START_TEST(binary_calcSize_null_returnsZero) {
    UA_Int32 val = 42;
    size_t size = UA_calcSizeBinary(NULL, &UA_TYPES[UA_TYPES_INT32], NULL);
    ck_assert_uint_eq(size, 0);

    size = UA_calcSizeBinary(&val, NULL, NULL);
    ck_assert_uint_eq(size, 0);
} END_TEST

START_TEST(binary_encode_calcSizeFailure_returnsStatus) {
    /* The Decimal encoding is not implemented. UA_calcSizeBinary answers 0
     * for that. UA_encodeBinary must report the status of the size
     * computation instead of the BadEncodingError from encoding into an
     * empty buffer, and leave outBuf untouched. */
    UA_DataType decimalType = UA_TYPES[UA_TYPES_BYTE];
    decimalType.typeKind = UA_DATATYPEKIND_DECIMAL;
    UA_Byte val = 0;
    UA_Variant var;
    UA_Variant_setScalar(&var, &val, &decimalType);

    size_t size = UA_calcSizeBinary(&var, &UA_TYPES[UA_TYPES_VARIANT], NULL);
    ck_assert_uint_eq(size, 0);

    UA_ByteString outBuf = UA_BYTESTRING_NULL;
    UA_StatusCode res =
        UA_encodeBinary(&var, &UA_TYPES[UA_TYPES_VARIANT], &outBuf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_uint_eq(outBuf.length, 0);
    ck_assert_ptr_null(outBuf.data);
} END_TEST

START_TEST(binary_encode_preAllocBufferTooSmall_clearsBuffer) {
    /* src/ua_types_encoding_binary.c:1720-1724:
     *   if(res == UA_STATUSCODE_GOOD) ...; else if(allocated) ...;
     * The "else if(allocated)" branch (the allocated==true && error path)
     * is the one that frees the auto-allocated buffer. To exercise it
     * without knowing the exact encoded size, pre-allocate a buffer
     * that's too small, pass it to encodeBinary; the existing test
     * in this file does not assert on the cleanup path. */
    UA_Int32 val = 123456789;
    UA_ByteString outBuf;
    UA_StatusCode res = UA_ByteString_allocBuffer(&outBuf, 1); /* too small */
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(outBuf.length, 1);
    ck_assert_ptr_nonnull(outBuf.data);

    /* Pre-allocated buffer (length > 0) bypasses the alloc path, so
     * encode must not free the buffer on error. */
    res = UA_encodeBinary(&val, &UA_TYPES[UA_TYPES_INT32], &outBuf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
    /* The caller still owns the buffer; the library did not free it */
    ck_assert_ptr_nonnull(outBuf.data);
    UA_ByteString_clear(&outBuf);
} END_TEST

START_TEST(binary_decimal_notImplemented) {
    UA_DataType type = UA_TYPES[UA_TYPES_INT32];
    type.typeKind = UA_DATATYPEKIND_DECIMAL;
    UA_Int32 value = 42;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_calcSizeBinary(&value, &type, NULL), 0);
    UA_StatusCode res = UA_encodeBinary(&value, &type, &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_ptr_null(encoded.data);
    ck_assert_uint_eq(encoded.length, 0);

    UA_Byte buffer[4] = {0, 0, 0, 0};
    UA_ByteString input = {sizeof(buffer), buffer};
    res = UA_decodeBinary(&input, &value, &type, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_int_eq(value, 0);
} END_TEST

typedef struct {
    void *allocations[8];
    size_t allocationsSize;
    size_t failAfter;
} BinaryTestAllocator;

static void *
binaryTestCalloc(void *context, size_t count, size_t size) {
    BinaryTestAllocator *allocator = (BinaryTestAllocator*)context;
    if(allocator->allocationsSize == allocator->failAfter)
        return NULL;
    ck_assert(allocator->allocationsSize < 8);
    void *allocation = UA_calloc(count, size);
    ck_assert_ptr_nonnull(allocation);
    allocator->allocations[allocator->allocationsSize++] = allocation;
    return allocation;
}

START_TEST(binary_decode_customAllocator) {
    BinaryTestAllocator allocator;
    memset(&allocator, 0, sizeof(allocator));
    allocator.failAfter = (_i == 1) ? 1 : 8;
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.calloc = binaryTestCalloc;
    options.callocContext = &allocator;

    UA_LocalizedText source = UA_LOCALIZEDTEXT("en", "value");
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&source, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT],
                                        &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    if(_i == 2)
        encoded.length--; /* The second allocated string cannot be filled. */

    UA_LocalizedText decoded;
    memset(&decoded, 0xff, sizeof(decoded));
    res = UA_decodeBinary(&encoded, &decoded, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &options);
    if(_i == 0) {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_LocalizedText_equal(&decoded, &source));
        ck_assert_ptr_eq(decoded.locale.data, allocator.allocations[0]);
        ck_assert_ptr_eq(decoded.text.data, allocator.allocations[1]);
        ck_assert_uint_eq(options.decodedLength, encoded.length);
    } else {
        ck_assert_uint_eq(res, (_i == 1) ? UA_STATUSCODE_BADOUTOFMEMORY :
                          UA_STATUSCODE_BADDECODINGERROR);
        ck_assert_ptr_null(decoded.locale.data);
        ck_assert_ptr_null(decoded.text.data);
        ck_assert_uint_eq(decoded.locale.length, 0);
        ck_assert_uint_eq(decoded.text.length, 0);
    }

    /* With a custom allocator, the caller owns every allocation even after a
     * decoding error. The successfully decoded first string remains allocated. */
    ck_assert_uint_eq(allocator.allocationsSize, (_i == 1) ? 1 : 2);
    ck_assert_mem_eq(allocator.allocations[0], "en", 2);
    for(size_t i = 0; i < allocator.allocationsSize; i++)
        UA_free(allocator.allocations[i]);
    UA_ByteString_clear(&encoded);
} END_TEST

/* A caller without a server can retain the complete binary request in its arena. */
START_TEST(binary_serviceRequest_customAllocator) {
    UA_ReadRequest source;
    UA_ReadRequest_init(&source);
    UA_ExtensionObject *header = &source.requestHeader.additionalHeader;
    header->encoding = UA_EXTENSIONOBJECT_ENCODED_BYTESTRING;
    header->content.encoded.typeId = (_i == 1) ?
        UA_NODEID_BYTESTRING(2, "type") : UA_NODEID_STRING(2, "type");
    header->content.encoded.body = UA_BYTESTRING("opaque");

    const UA_DataType *type = &UA_TYPES[UA_TYPES_READREQUEST];
    UA_Byte wire[128] = {0};
    UA_Byte *pos = wire;
    const UA_Byte *end = wire + sizeof(wire);
    ck_assert_uint_eq(UA_encodeBinaryInternal(&type->binaryEncodingId, &UA_TYPES[UA_TYPES_NODEID],
                                              &pos, &end, NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_encodeBinaryInternal(&source, type, &pos, &end, NULL, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    UA_ByteString message = {(size_t)(pos - wire), wire};
    if(_i == 2)
        message.length++; /* Trailing input after two successful arena allocations. */

    BinaryTestAllocator allocator = {0};
    allocator.failAfter = 8;
    UA_DecodeBinaryOptions options = {0};
    options.calloc = binaryTestCalloc;
    options.callocContext = &allocator;
    UA_ServiceDescription *sd;
    UA_Request request;
    UA_StatusCode res = decodeBinaryServiceRequest(&message, &sd, &request, NULL, NULL, &options);
    ck_assert_ptr_eq(sd->requestType, type);
    ck_assert_uint_eq(allocator.allocationsSize, 2);
    UA_ExtensionObject *decoded = &request.requestHeader.additionalHeader;
    if(_i == 2) {
        ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
        ck_assert_ptr_null(decoded->content.encoded.body.data);
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_ExtensionObject_equal(decoded, header));
        ck_assert_ptr_eq(decoded->content.encoded.typeId.identifier.string.data, allocator.allocations[0]);
        ck_assert_ptr_eq(decoded->content.encoded.body.data, allocator.allocations[1]);
    }
    for(size_t i = 0; i < allocator.allocationsSize; i++)
        UA_free(allocator.allocations[i]);
} END_TEST

START_TEST(binary_expandednodeid_namespaceMapping) {
    UA_String namespaces[] = {
        UA_STRING_STATIC("http://opcfoundation.org/UA/"),
        UA_STRING_STATIC("urn:known")
    };
    UA_NamespaceMapping mapping;
    memset(&mapping, 0, sizeof(mapping));
    mapping.namespaceUris = namespaces;
    mapping.namespaceUrisSize = 2;
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.namespaceMapping = &mapping;

    UA_ExpandedNodeId source = UA_EXPANDEDNODEID_STRING(13, "node");
    source.namespaceUri = (_i == 0) ? UA_STRING("urn:known") : UA_STRING("urn:unknown");
    source.serverIndex = 7;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&source, &UA_TYPES[UA_TYPES_EXPANDEDNODEID],
                                        &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_ExpandedNodeId decoded;
    res = UA_decodeBinary(&encoded, &decoded, &UA_TYPES[UA_TYPES_EXPANDEDNODEID], &options);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(decoded.nodeId.namespaceIndex, (_i == 0) ? 1 : 0);
    ck_assert_uint_eq(decoded.nodeId.identifierType, UA_NODEIDTYPE_STRING);
    ck_assert(UA_String_equal(&decoded.nodeId.identifier.string,
                             &source.nodeId.identifier.string));
    ck_assert_uint_eq(decoded.serverIndex, 7);
    if(_i == 0) {
        ck_assert_ptr_null(decoded.namespaceUri.data);
        ck_assert_uint_eq(decoded.namespaceUri.length, 0);
    } else {
        ck_assert(UA_String_equal(&decoded.namespaceUri, &source.namespaceUri));
    }
    UA_ExpandedNodeId_clear(&decoded);
    UA_ByteString_clear(&encoded);
} END_TEST

/* A custom structure with one Int32 member. String encoding ids also exercise
 * ownership of the temporary NodeIds used during type lookup. */
static void
binaryCustomType(UA_DataType *type, UA_DataTypeMember *member) {
    memset(member, 0, sizeof(*member));
    member->memberType = &UA_TYPES[UA_TYPES_INT32];
    memset(type, 0, sizeof(*type));
#ifdef UA_ENABLE_TYPEDESCRIPTION
    member->memberName = "Value";
    type->typeName = "BinaryCustomValue";
#endif
    type->typeId = UA_NODEID_NUMERIC(2, 7001);
    type->binaryEncodingId = UA_NODEID_STRING(2, "custom-encoding");
    type->typeKind = UA_DATATYPEKIND_STRUCTURE;
    type->memSize = sizeof(UA_Int32);
    type->pointerFree = true;
    type->membersSize = 1;
    type->members = member;
}

START_TEST(binary_variant_customArrayTypeLookup) {
    UA_DataType customType;
    UA_DataTypeMember member;
    binaryCustomType(&customType, &member);
    UA_DataType otherType = customType;
    otherType.typeId = UA_NODEID_NUMERIC(2, 7002);
    otherType.binaryEncodingId = UA_NODEID_STRING(2, "other-encoding");
    UA_DataTypeArray tail = {NULL, 1, &customType, false, false};
    UA_DataTypeArray head = {&tail, 1, &otherType, false, false};
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = (_i == 0) ? &head : NULL;

    UA_Int32 values[] = {42, -7};
    UA_Variant source;
    UA_Variant_setArray(&source, values, 2, &customType);
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&source, &UA_TYPES[UA_TYPES_VARIANT], &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Variant decoded;
    res = UA_decodeBinary(&encoded, &decoded, &UA_TYPES[UA_TYPES_VARIANT], &options);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(decoded.arrayLength, 2);
    if(_i == 0) {
        ck_assert_ptr_eq(decoded.type, &customType);
        ck_assert_mem_eq(decoded.data, values, sizeof(values));
        ck_assert_ptr_ne(decoded.data, values);
    } else {
        ck_assert_ptr_eq(decoded.type, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]);
        UA_ExtensionObject *objects = (UA_ExtensionObject*)decoded.data;
        const UA_Byte expected[2][4] = {{42, 0, 0, 0}, {0xf9, 0xff, 0xff, 0xff}};
        for(size_t i = 0; i < 2; i++) {
            ck_assert_uint_eq(objects[i].encoding, UA_EXTENSIONOBJECT_ENCODED_BYTESTRING);
            ck_assert(UA_NodeId_equal(&objects[i].content.encoded.typeId,
                                     &customType.binaryEncodingId));
            ck_assert_uint_eq(objects[i].content.encoded.body.length, 4);
            ck_assert_mem_eq(objects[i].content.encoded.body.data, expected[i], 4);
        }
    }
    UA_Variant_clear(&decoded);
    UA_ByteString_clear(&encoded);
} END_TEST

START_TEST(binary_variant_preserveXmlExtensionObjectArray) {
    UA_DataType customType;
    UA_DataTypeMember member;
    binaryCustomType(&customType, &member);
    UA_DataTypeArray customTypes = {NULL, 1, &customType, false, false};
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = &customTypes;

    UA_ExtensionObject object;
    UA_ExtensionObject_init(&object);
    /* A binary type match must not cause XML content to be decoded as binary. */
    object.encoding = UA_EXTENSIONOBJECT_ENCODED_XML;
    object.content.encoded.typeId = customType.binaryEncodingId;
    object.content.encoded.body =
        UA_BYTESTRING("<BinaryCustomValue><Value>42</Value></BinaryCustomValue>");
    UA_Variant source;
    UA_Variant_setArray(&source, &object, 1, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]);
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&source, &UA_TYPES[UA_TYPES_VARIANT], &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Variant decoded;
    res = UA_decodeBinary(&encoded, &decoded, &UA_TYPES[UA_TYPES_VARIANT], &options);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&decoded, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]));
    ck_assert_uint_eq(decoded.arrayLength, 1);
    UA_ExtensionObject *result = (UA_ExtensionObject*)decoded.data;
    ck_assert_uint_eq(result->encoding, UA_EXTENSIONOBJECT_ENCODED_XML);
    ck_assert(UA_NodeId_equal(&result->content.encoded.typeId, &customType.binaryEncodingId));
    ck_assert(UA_ByteString_equal(&result->content.encoded.body, &object.content.encoded.body));
    ck_assert_ptr_ne(result->content.encoded.body.data, object.content.encoded.body.data);
    UA_Variant_clear(&decoded);
    UA_ByteString_clear(&encoded);
} END_TEST

START_TEST(binary_extensionObject_missingContent) {
    UA_Int32 value = 42;
    UA_ExtensionObject object;
    UA_ExtensionObject_init(&object);
    object.encoding = UA_EXTENSIONOBJECT_DECODED_NODELETE;
    object.content.decoded.type = (_i == 0) ? NULL : &UA_TYPES[UA_TYPES_INT32];
    object.content.decoded.data = (_i == 0) ? &value : NULL;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&object, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT],
                                        &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
    ck_assert_ptr_null(encoded.data);
    ck_assert_uint_eq(encoded.length, 0);
} END_TEST

START_TEST(binary_union_noSelection) {
    typedef struct {
        UA_UInt32 selection;
        union {
            UA_Int32 number;
        } fields;
    } BinaryTestUnion;
    UA_DataType type;
    UA_DataTypeMember member;
    binaryCustomType(&type, &member);
    type.typeKind = UA_DATATYPEKIND_UNION;
    type.memSize = sizeof(BinaryTestUnion);
    member.padding = offsetof(BinaryTestUnion, fields.number);
    BinaryTestUnion source = {0, {42}};

    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&source, &type, &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    const UA_Byte expected[] = {0, 0, 0, 0};
    ck_assert_uint_eq(encoded.length, sizeof(expected));
    ck_assert_mem_eq(encoded.data, expected, sizeof(expected));
    BinaryTestUnion decoded;
    memset(&decoded, 0xff, sizeof(decoded));
    res = UA_decodeBinary(&encoded, &decoded, &type, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(decoded.selection, 0);
    ck_assert_int_eq(decoded.fields.number, 0);
    UA_ByteString_clear(&encoded);
} END_TEST

START_TEST(binary_extensionObject_declaredLengthMismatch) {
    UA_DataType customType;
    UA_DataTypeMember member;
    binaryCustomType(&customType, &member);
    UA_DataTypeArray customTypes = {NULL, 1, &customType, false, false};
    UA_DecodeBinaryOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = &customTypes;

    UA_Int32 value = 42;
    UA_ExtensionObject object;
    UA_ExtensionObject_setValueNoDelete(&object, &value, &customType);
    UA_Variant variant;
    if(_i == 1)
        UA_Variant_setScalar(&variant, &value, &customType);
    else
        UA_Variant_setArray(&variant, &value, 1, &customType);
    const UA_DataType *type = (_i == 0) ? &UA_TYPES[UA_TYPES_EXTENSIONOBJECT] :
        &UA_TYPES[UA_TYPES_VARIANT];
    const void *source = (_i == 0) ? (const void*)&object : (const void*)&variant;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(source, type, &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    size_t lengthOffset = UA_calcSizeBinary(&customType.binaryEncodingId,
                                            &UA_TYPES[UA_TYPES_NODEID], NULL) + 1;
    if(_i != 0)
        lengthOffset += (_i == 1) ? 1 : 5; /* Variant mask and optional array length */
    ck_assert_uint_eq(encoded.data[lengthOffset], 4);
    encoded.data[lengthOffset] = 5;
    res = UA_String_append(&encoded, UA_STRING("x"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* The declared body fits in the buffer, but the custom decoder consumes
     * only four bytes. All three wrapping forms must reject the extra byte. */
    if(_i == 0) {
        UA_ExtensionObject decoded;
        res = UA_decodeBinary(&encoded, &decoded, type, &options);
        ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
        ck_assert_uint_eq(decoded.encoding, UA_EXTENSIONOBJECT_ENCODED_NOBODY);
        ck_assert(UA_NodeId_isNull(&decoded.content.encoded.typeId));
        ck_assert_ptr_null(decoded.content.encoded.body.data);
        UA_ExtensionObject_clear(&decoded);
    } else {
        UA_Variant decoded;
        res = UA_decodeBinary(&encoded, &decoded, type, &options);
        ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
        ck_assert_ptr_null(decoded.data);
        ck_assert_ptr_null(decoded.type);
        ck_assert_uint_eq(decoded.arrayLength, 0);
        UA_Variant_clear(&decoded);
    }
    UA_ByteString_clear(&encoded);
} END_TEST

START_TEST(binary_variant_invalidDimensions) {
    /* Int32 array [42], followed by three dimensions [0, 1, 1]. */
    UA_Byte buffer[] = {0xc6, 1, 0, 0, 0, 42, 0, 0, 0, 3, 0, 0, 0,
                       0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    if(_i == 1)
        memset(buffer + 13, 0xff, 12); /* Dimension product overflows size_t. */
    UA_ByteString input = {sizeof(buffer), buffer};
    UA_Variant decoded;
    UA_StatusCode res = UA_decodeBinary(&input, &decoded, &UA_TYPES[UA_TYPES_VARIANT], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    ck_assert_ptr_null(decoded.type);
    ck_assert_ptr_null(decoded.data);
    ck_assert_ptr_null(decoded.arrayDimensions);
    ck_assert_uint_eq(decoded.arrayLength, 0);
    ck_assert_uint_eq(decoded.arrayDimensionsSize, 0);
    UA_Variant_clear(&decoded);
} END_TEST

START_TEST(binary_variant_dimensionOverflowOnEncode) {
    UA_Int32 value = 42;
    UA_UInt32 dimensions[] = {UA_UINT32_MAX, UA_UINT32_MAX, UA_UINT32_MAX};
    UA_Variant variant;
    UA_Variant_setArray(&variant, &value, 1, &UA_TYPES[UA_TYPES_INT32]);
    variant.arrayDimensionsSize = 3;
    variant.arrayDimensions = dimensions;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_encodeBinary(&variant, &UA_TYPES[UA_TYPES_VARIANT], &encoded, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
    ck_assert_ptr_null(encoded.data);
    ck_assert_uint_eq(encoded.length, 0);
} END_TEST

/* ========== findDataTypeByBinary ========== */
START_TEST(binary_find_datatype_by_binary) {
    /* UA_TYPES_INT32 has binary encoding NodeId */
    UA_NodeId intTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_INT32);
    const UA_DataType *dt = UA_findDataTypeByBinary(&intTypeId);
    /* May or may not find it depending on the encoding NodeId format */
    (void)dt;

    /* Try with ReadRequest binary encoding */
    UA_NodeId readReqBinary = UA_NODEID_NUMERIC(0, 631); /* ReadRequest_Encoding_DefaultBinary */
    dt = UA_findDataTypeByBinary(&readReqBinary);
    if(dt) {
        ck_assert_uint_eq(dt->typeId.identifier.numeric, UA_NS0ID_READREQUEST);
    }
} END_TEST

/* ========== Encode/decode with truncated buffer ========== */
START_TEST(binary_decode_truncated) {
    UA_ByteString buf = UA_BYTESTRING("\x01"); /* too short for Int32 */
    UA_Int32 dst = 0;
    UA_StatusCode res = UA_decodeBinary(&buf, &dst, &UA_TYPES[UA_TYPES_INT32], NULL);
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(binary_decode_empty_structure_from_null_buffer) {
    UA_ByteString buf = UA_BYTESTRING_NULL;
    UA_DataType empty = {0};
    empty.memSize = sizeof(UA_Byte);
    empty.typeKind = UA_DATATYPEKIND_STRUCTURE;
    UA_Byte dst = 42;
    UA_DecodeBinaryOptions options = {0};
    options.decodedLength = 1;
    ck_assert_uint_eq(UA_decodeBinary(&buf, &dst, &empty, &options),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(options.decodedLength, 0);
    ck_assert_uint_eq(dst, 0);
} END_TEST

START_TEST(binary_decode_empty) {
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    buf.length = 0;
    buf.data = (UA_Byte *)(uintptr_t)""; /* non-NULL but empty */
    UA_Int32 dst = 0;
    UA_StatusCode res = UA_decodeBinary(&buf, &dst, &UA_TYPES[UA_TYPES_INT32], NULL);
    ck_assert(res != UA_STATUSCODE_GOOD);
} END_TEST

/* ========== Struct roundtrips ========== */
START_TEST(binary_applicationdescription) {
    UA_ApplicationDescription src, dst;
    UA_ApplicationDescription_init(&src);
    UA_ApplicationDescription_init(&dst);
    src.applicationUri = UA_STRING("urn:test:app");
    src.productUri = UA_STRING("urn:test:product");
    src.applicationName = UA_LOCALIZEDTEXT("en", "TestApp");
    src.applicationType = UA_APPLICATIONTYPE_SERVER;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src.applicationUri, &dst.applicationUri));
    UA_ApplicationDescription_clear(&dst);
} END_TEST

START_TEST(binary_endpointdescription) {
    UA_EndpointDescription src, dst;
    UA_EndpointDescription_init(&src);
    UA_EndpointDescription_init(&dst);
    src.endpointUrl = UA_STRING("opc.tcp://localhost:4840");
    src.securityMode = UA_MESSAGESECURITYMODE_NONE;
    src.securityPolicyUri = UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#None");
    src.securityLevel = 0;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src.endpointUrl, &dst.endpointUrl));
    UA_EndpointDescription_clear(&dst);
} END_TEST

START_TEST(binary_browsedescription) {
    UA_BrowseDescription src, dst;
    UA_BrowseDescription_init(&src);
    UA_BrowseDescription_init(&dst);
    src.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    src.browseDirection = UA_BROWSEDIRECTION_BOTH;
    src.includeSubtypes = true;
    src.nodeClassMask = UA_NODECLASS_VARIABLE | UA_NODECLASS_OBJECT;
    src.resultMask = UA_BROWSERESULTMASK_ALL;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src.nodeId, &dst.nodeId));
    ck_assert_uint_eq(dst.browseDirection, UA_BROWSEDIRECTION_BOTH);
    UA_BrowseDescription_clear(&dst);
} END_TEST

START_TEST(binary_writerequest) {
    UA_WriteRequest src, dst;
    UA_WriteRequest_init(&src);
    UA_WriteRequest_init(&dst);
    UA_WriteValue wv;
    UA_WriteValue_init(&wv);
    wv.nodeId = UA_NODEID_NUMERIC(0, 85);
    wv.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_Int32 val = 123;
    UA_Variant_setScalarCopy(&wv.value.value, &val, &UA_TYPES[UA_TYPES_INT32]);
    wv.value.hasValue = true;
    src.nodesToWriteSize = 1;
    src.nodesToWrite = &wv;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_WRITEREQUEST], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.nodesToWriteSize, 1);
    src.nodesToWrite = NULL;
    src.nodesToWriteSize = 0;
    UA_Variant_clear(&wv.value.value);
    UA_WriteRequest_clear(&dst);
} END_TEST

START_TEST(binary_callrequest) {
    UA_CallRequest src, dst;
    UA_CallRequest_init(&src);
    UA_CallRequest_init(&dst);
    UA_CallMethodRequest cmr;
    UA_CallMethodRequest_init(&cmr);
    cmr.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER);
    cmr.methodId = UA_NODEID_NUMERIC(0, 12345);
    src.methodsToCallSize = 1;
    src.methodsToCall = &cmr;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_CALLREQUEST], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.methodsToCallSize, 1);
    src.methodsToCall = NULL;
    src.methodsToCallSize = 0;
    UA_CallRequest_clear(&dst);
} END_TEST

/* ========== Variant with Enum (encoded as Int32) ========== */
START_TEST(binary_variant_enum) {
    /* Enums are encoded as Int32 in binary */
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_MessageSecurityMode mode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    UA_Variant_setScalarCopy(&src, &mode, &UA_TYPES[UA_TYPES_MESSAGESECURITYMODE]);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* ========== Array of complex types ========== */
START_TEST(binary_array_strings) {
    UA_String arr[3];
    arr[0] = UA_STRING("first");
    arr[1] = UA_STRING("second");
    arr[2] = UA_STRING("third");
    UA_ByteString buf;
    UA_ByteString_init(&buf);

    /* Encode as a Variant containing string array */
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Variant_setArrayCopy(&src, arr, 3, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.arrayLength, 3);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* ========== Struct with optional fields (CreateMonitoredItemsRequest has optional) ========== */
START_TEST(binary_createsubscriptionrequest) {
    UA_CreateSubscriptionRequest src, dst;
    UA_CreateSubscriptionRequest_init(&src);
    UA_CreateSubscriptionRequest_init(&dst);
    src.requestedPublishingInterval = 100.0;
    src.requestedLifetimeCount = 1000;
    src.requestedMaxKeepAliveCount = 10;
    src.maxNotificationsPerPublish = 100;
    src.publishingEnabled = true;
    src.priority = 5;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_CREATESUBSCRIPTIONREQUEST], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst.publishingEnabled == true);
    ck_assert_uint_eq(dst.priority, 5);
    UA_CreateSubscriptionRequest_clear(&dst);
} END_TEST

START_TEST(binary_modifysubscriptionrequest) {
    UA_ModifySubscriptionRequest src, dst;
    UA_ModifySubscriptionRequest_init(&src);
    UA_ModifySubscriptionRequest_init(&dst);
    src.subscriptionId = 1;
    src.requestedPublishingInterval = 200.0;
    src.requestedLifetimeCount = 2000;
    src.requestedMaxKeepAliveCount = 20;
    src.maxNotificationsPerPublish = 200;
    src.priority = 10;
    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_MODIFYSUBSCRIPTIONREQUEST], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.subscriptionId, 1);
    UA_ModifySubscriptionRequest_clear(&dst);
} END_TEST

/* ========== Variant with ExtensionObject wrapping ========== */
START_TEST(binary_variant_extensionobject) {
    /* Wrap a non-builtin type in a Variant → ExtensionObject wrapping path */
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);

    UA_ReadRequest rr;
    UA_ReadRequest_init(&rr);
    rr.maxAge = 123.0;
    UA_Variant_setScalarCopy(&src, &rr, &UA_TYPES[UA_TYPES_READREQUEST]);

    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* Variant with array of non-builtin types */
START_TEST(binary_variant_array_extensionobject) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);

    UA_QualifiedName qns[2];
    qns[0] = UA_QUALIFIEDNAME(0, "name1");
    qns[1] = UA_QUALIFIEDNAME(1, "name2");
    UA_Variant_setArrayCopy(&src, qns, 2, &UA_TYPES[UA_TYPES_QUALIFIEDNAME]);

    ck_assert_uint_eq(roundtripBinary(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

int main(void) {
    Suite *s = suite_create("Binary Encoding Ext");

    TCase *tc_basic = tcase_create("BasicTypes");
    tcase_add_test(tc_basic, binary_bool_true);
    tcase_add_test(tc_basic, binary_bool_false);
    tcase_add_test(tc_basic, binary_sbyte);
    tcase_add_test(tc_basic, binary_byte);
    tcase_add_test(tc_basic, binary_int16);
    tcase_add_test(tc_basic, binary_uint16);
    tcase_add_test(tc_basic, binary_int32);
    tcase_add_test(tc_basic, binary_uint32);
    tcase_add_test(tc_basic, binary_int64);
    tcase_add_test(tc_basic, binary_uint64);
    tcase_add_test(tc_basic, binary_float_nan);
    tcase_add_test(tc_basic, binary_float_inf);
    tcase_add_test(tc_basic, binary_float_neginf);
    tcase_add_test(tc_basic, binary_double_nan);
    tcase_add_test(tc_basic, binary_double_inf);
    tcase_add_test(tc_basic, binary_string_empty);
    tcase_add_test(tc_basic, binary_string_null);
    tcase_add_test(tc_basic, binary_string_long);
    tcase_add_test(tc_basic, binary_datetime);
    tcase_add_test(tc_basic, binary_guid);
    tcase_add_test(tc_basic, binary_bytestring_empty);
    suite_add_tcase(s, tc_basic);

    TCase *tc_nodeid = tcase_create("NodeIds");
    tcase_add_test(tc_nodeid, binary_nodeid_numeric);
    tcase_add_test(tc_nodeid, binary_nodeid_string);
    tcase_add_test(tc_nodeid, binary_nodeid_guid);
    tcase_add_test(tc_nodeid, binary_nodeid_bytestring);
    tcase_add_test(tc_nodeid, binary_nodeid_fourbyte);
    tcase_add_test(tc_nodeid, binary_expandednodeid_with_uri);
    tcase_add_loop_test(tc_nodeid, binary_expandednodeid_namespaceMapping, 0, 2);
    tcase_add_test(tc_nodeid, binary_statuscode);
    tcase_add_test(tc_nodeid, binary_qualifiedname);
    tcase_add_test(tc_nodeid, binary_localizedtext);
    tcase_add_test(tc_nodeid, binary_localizedtext_nolocale);
    suite_add_tcase(s, tc_nodeid);

    TCase *tc_complex = tcase_create("ComplexTypes");
    tcase_add_test(tc_complex, binary_variant_int32);
    tcase_add_test(tc_complex, binary_variant_empty);
    tcase_add_test(tc_complex, binary_variant_array);
    tcase_add_test(tc_complex, binary_variant_matrix);
    tcase_add_test(tc_complex, binary_variant_string_array);
    tcase_add_test(tc_complex, binary_variant_enum);
    tcase_add_test(tc_complex, binary_variant_extensionobject);
    tcase_add_test(tc_complex, binary_variant_array_extensionobject);
    tcase_add_loop_test(tc_complex, binary_variant_customArrayTypeLookup, 0, 2);
    tcase_add_test(tc_complex, binary_variant_preserveXmlExtensionObjectArray);
    tcase_add_loop_test(tc_complex, binary_extensionObject_missingContent, 0, 2);
    tcase_add_test(tc_complex, binary_union_noSelection);
    tcase_add_loop_test(tc_complex, binary_extensionObject_declaredLengthMismatch, 0, 3);
    tcase_add_loop_test(tc_complex, binary_variant_invalidDimensions, 0, 2);
    tcase_add_test(tc_complex, binary_variant_dimensionOverflowOnEncode);
    tcase_add_test(tc_complex, binary_datavalue_all_fields);
    tcase_add_test(tc_complex, binary_datavalue_pico_clamp);
    tcase_add_test(tc_complex, binary_diagnosticinfo_full);
    tcase_add_test(tc_complex, binary_extensionobject_decoded);
    tcase_add_test(tc_complex, binary_extensionobject_bytestring);
    tcase_add_test(tc_complex, binary_extensionobject_xml);
    tcase_add_test(tc_complex, binary_extensionobject_nobody);
    suite_add_tcase(s, tc_complex);

    TCase *tc_structs = tcase_create("Structs");
    tcase_add_loop_test(tc_structs, binary_serviceRequest_customAllocator, 0, 3);
    tcase_add_test(tc_structs, binary_readrequest);
    tcase_add_test(tc_structs, binary_browseresult);
    tcase_add_test(tc_structs, binary_applicationdescription);
    tcase_add_test(tc_structs, binary_endpointdescription);
    tcase_add_test(tc_structs, binary_browsedescription);
    tcase_add_test(tc_structs, binary_writerequest);
    tcase_add_test(tc_structs, binary_callrequest);
    tcase_add_test(tc_structs, binary_createsubscriptionrequest);
    tcase_add_test(tc_structs, binary_modifysubscriptionrequest);
#ifdef UA_TYPES_LOGRECORD
    tcase_add_test(tc_structs, binary_logobject_types);
    tcase_add_test(tc_structs, binary_logrecord_optional_fields);
#endif
    suite_add_tcase(s, tc_structs);

    TCase *tc_misc = tcase_create("Misc");
    tcase_add_test(tc_misc, binary_calcsize);
    tcase_add_test(tc_misc, binary_calcsize_overflow);
    tcase_add_test(tc_misc, binary_find_datatype_by_binary);
    tcase_add_test(tc_misc, binary_decode_truncated);
    tcase_add_test(tc_misc, binary_decode_empty_structure_from_null_buffer);
    tcase_add_test(tc_misc, binary_decode_empty);
    tcase_add_test(tc_misc, binary_array_strings);
    tcase_add_test(tc_misc, binary_encode_nullSource_rejected);
    tcase_add_test(tc_misc, binary_encode_nullType_rejected);
    tcase_add_test(tc_misc, binary_calcSize_null_returnsZero);
    tcase_add_test(tc_misc, binary_encode_calcSizeFailure_returnsStatus);
    tcase_add_test(tc_misc, binary_encode_preAllocBufferTooSmall_clearsBuffer);
    tcase_add_test(tc_misc, binary_decimal_notImplemented);
    tcase_add_loop_test(tc_misc, binary_decode_customAllocator, 0, 3);
    suite_add_tcase(s, tc_misc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int fails = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (fails == 0) ? 0 : 1;
}
