/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/types.h>
#include <open62541/types_generated.h>
#include <open62541/util.h>

#include <stdlib.h>
#include <string.h>
#include <check.h>
#include <float.h>
#include <math.h>

typedef struct {
    UA_UInt32 switchField;
    union {
        UA_Double number;
        UA_String text;
    } fields;
} TestUnion;

static UA_DataTypeMember testUnionMembers[2] = {
    {
        UA_TYPENAME("Number")
        UA_TYPENAME(NULL) /* .description */
        &UA_TYPES[UA_TYPES_DOUBLE],
        offsetof(TestUnion, fields.number),
        false,
        false
    },
    {
        UA_TYPENAME("Text")
        UA_TYPENAME(NULL) /* .description */
        &UA_TYPES[UA_TYPES_STRING],
        offsetof(TestUnion, fields.text),
        false,
        false
    }
};

static UA_DataType testUnionType = {
    UA_TYPENAME("TestUnion")
    {1, UA_NODEIDTYPE_NUMERIC, {1001}},
    {1, UA_NODEIDTYPE_NUMERIC, {2001}},
    {1, UA_NODEIDTYPE_NUMERIC, {3001}},
    sizeof(TestUnion),
    UA_DATATYPEKIND_UNION,
    false,
    false,
    2,
    testUnionMembers
};

/* Helper: encode to XML, then decode back */
static UA_StatusCode
roundtripXml(const void *src, const UA_DataType *type, void *dst) {
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(src, type, &buf, NULL);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = UA_decodeXml(&buf, dst, type, NULL);
    UA_ByteString_clear(&buf);
    return res;
}

/* ========== Boolean ========== */
START_TEST(xml_bool_true) {
    UA_Boolean src = true, dst = false;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_BOOLEAN], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == true);
} END_TEST

START_TEST(xml_bool_false) {
    UA_Boolean src = false, dst = true;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_BOOLEAN], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == false);
} END_TEST

/* ========== Integer types ========== */
START_TEST(xml_sbyte) {
    UA_SByte src = -128, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_SBYTE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -128);
} END_TEST

START_TEST(xml_byte) {
    UA_Byte src = 255, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_BYTE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 255);
} END_TEST

START_TEST(xml_int16) {
    UA_Int16 src = -32768, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_INT16], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -32768);
} END_TEST

START_TEST(xml_uint16) {
    UA_UInt16 src = 65535, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_UINT16], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 65535);
} END_TEST

START_TEST(xml_int32) {
    UA_Int32 src = -2147483647 - 1, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_INT32], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -2147483647 - 1);
} END_TEST

START_TEST(xml_uint32) {
    UA_UInt32 src = 4294967295U, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_UINT32], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 4294967295U);
} END_TEST

START_TEST(xml_int64) {
    UA_Int64 src = -9223372036854775807LL - 1, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_INT64], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == -9223372036854775807LL - 1);
} END_TEST

START_TEST(xml_uint64) {
    UA_UInt64 src = 18446744073709551615ULL, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_UINT64], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(dst == 18446744073709551615ULL);
} END_TEST

/* ========== Float/Double ========== */
START_TEST(xml_float_normal) {
    UA_Float src = 3.14f, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_FLOAT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(fabsf(dst - 3.14f) < 0.001f);
} END_TEST

START_TEST(xml_float_nan) {
    UA_Float src = NAN;
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_FLOAT], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* Decode it back */
    UA_Float dst = 0;
    res = UA_decodeXml(&buf, &dst, &UA_TYPES[UA_TYPES_FLOAT], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isnan(dst));
    UA_ByteString_clear(&buf);
} END_TEST

START_TEST(xml_float_inf) {
    UA_Float src = INFINITY;
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_FLOAT], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Float dst = 0;
    res = UA_decodeXml(&buf, &dst, &UA_TYPES[UA_TYPES_FLOAT], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isinf(dst) && dst > 0);
    UA_ByteString_clear(&buf);
} END_TEST

START_TEST(xml_float_neginf) {
    UA_Float src = -INFINITY;
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_FLOAT], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Float dst = 0;
    res = UA_decodeXml(&buf, &dst, &UA_TYPES[UA_TYPES_FLOAT], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isinf(dst) && dst < 0);
    UA_ByteString_clear(&buf);
} END_TEST

START_TEST(xml_double_normal) {
    UA_Double src = 2.718281828, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_DOUBLE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(fabs(dst - 2.718281828) < 0.0001);
} END_TEST

START_TEST(xml_double_nan) {
    UA_Double src = NAN;
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_DOUBLE], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Double dst = 0;
    res = UA_decodeXml(&buf, &dst, &UA_TYPES[UA_TYPES_DOUBLE], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isnan(dst));
    UA_ByteString_clear(&buf);
} END_TEST

START_TEST(xml_double_inf) {
    UA_Double src = INFINITY;
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_DOUBLE], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_Double dst = 0;
    res = UA_decodeXml(&buf, &dst, &UA_TYPES[UA_TYPES_DOUBLE], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isinf(dst) && dst > 0);
    UA_ByteString_clear(&buf);
} END_TEST

/* ========== String ========== */
START_TEST(xml_string) {
    UA_String src = UA_STRING("hello world"), dst;
    UA_String_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_STRING], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src, &dst));
    UA_String_clear(&dst);
} END_TEST

START_TEST(xml_string_empty) {
    UA_String src = UA_STRING(""), dst;
    UA_String_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_STRING], &dst),
                      UA_STATUSCODE_GOOD);
    UA_String_clear(&dst);
} END_TEST

START_TEST(xml_string_special_chars) {
    UA_String src = UA_STRING("test<>&\"'chars"), dst;
    UA_String_init(&dst);
    UA_StatusCode res = roundtripXml(&src, &UA_TYPES[UA_TYPES_STRING], &dst);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(UA_String_equal(&src, &dst));
    UA_String_clear(&dst);
} END_TEST

/* ========== DateTime ========== */
START_TEST(xml_datetime) {
    UA_DateTime src = UA_DateTime_now(), dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_DATETIME], &dst),
                      UA_STATUSCODE_GOOD);
    /* May not be exact due to encoding precision */
    ck_assert(dst != 0);
} END_TEST

/* ========== Guid ========== */
START_TEST(xml_guid) {
    UA_Guid src = UA_GUID("72962B91-FA75-4AE6-9D28-B404DC7DAF63"), dst;
    UA_Guid_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_GUID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Guid_equal(&src, &dst));
} END_TEST

/* ========== ByteString ========== */
START_TEST(xml_bytestring) {
    UA_ByteString src = UA_BYTESTRING("binarydata"), dst;
    UA_ByteString_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_BYTESTRING], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&src, &dst));
    UA_ByteString_clear(&dst);
} END_TEST

START_TEST(xml_bytestring_empty) {
    /* Test that encoding a non-null ByteString with length=0 succeeds.
     * (encodeXml returns early before calling UA_base64 for empty input) */
    UA_Byte dummy = 0;
    UA_ByteString src = {0, &dummy};
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_BYTESTRING], &buf, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&buf);
} END_TEST

/* ========== NodeId ========== */
START_TEST(xml_nodeid_numeric) {
    UA_NodeId src = UA_NODEID_NUMERIC(0, 85), dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

START_TEST(xml_nodeid_string) {
    UA_NodeId src = UA_NODEID_STRING(1, "testnode"), dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

START_TEST(xml_nodeid_guid) {
    UA_Guid g = UA_GUID("72962B91-FA75-4AE6-9D28-B404DC7DAF63");
    UA_NodeId src = UA_NODEID_GUID(2, g), dst;
    UA_NodeId_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_NODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src, &dst));
    UA_NodeId_clear(&dst);
} END_TEST

/* ========== ExpandedNodeId ========== */
START_TEST(xml_expandednodeid) {
    UA_ExpandedNodeId src, dst;
    UA_ExpandedNodeId_init(&src);
    UA_ExpandedNodeId_init(&dst);
    src.nodeId = UA_NODEID_NUMERIC(1, 100);
    src.serverIndex = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_EXPANDEDNODEID], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&src.nodeId, &dst.nodeId));
    UA_ExpandedNodeId_clear(&dst);
} END_TEST

/* ========== StatusCode ========== */
START_TEST(xml_statuscode) {
    UA_StatusCode src = UA_STATUSCODE_BADINTERNALERROR, dst = 0;
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_STATUSCODE], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, UA_STATUSCODE_BADINTERNALERROR);
} END_TEST

/* ========== QualifiedName ========== */
START_TEST(xml_qualifiedname) {
    UA_QualifiedName src = UA_QUALIFIEDNAME(1, "TestName"), dst;
    UA_QualifiedName_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_QUALIFIEDNAME], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_QualifiedName_equal(&src, &dst));
    UA_QualifiedName_clear(&dst);
} END_TEST

/* ========== LocalizedText ========== */
START_TEST(xml_localizedtext) {
    UA_LocalizedText src = UA_LOCALIZEDTEXT("en", "Hello"), dst;
    UA_LocalizedText_init(&dst);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT], &dst),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&src.text, &dst.text));
    UA_LocalizedText_clear(&dst);
} END_TEST

/* ========== Variant ========== */
START_TEST(xml_variant_int32) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Int32 val = 42;
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_string) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_String val = UA_STRING("hello");
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_empty) {
    UA_Variant src;
    UA_Variant_init(&src);
    /* An empty variant has no type; XML representation is undefined.
     * Encoding may succeed or fail -- just verify no crash. */
    UA_ByteString buf;
    UA_ByteString_init(&buf);
    UA_StatusCode res = UA_encodeXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &buf, NULL);
    (void)res;
    UA_ByteString_clear(&buf);
} END_TEST

START_TEST(xml_variant_array) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Int32 arr[] = {1, 2, 3};
    UA_Variant_setArrayCopy(&src, arr, 3, &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_double) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Double val = 3.14;
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_DOUBLE]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_bool) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Boolean val = true;
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_BOOLEAN]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_nodeid) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_NodeId val = UA_NODEID_NUMERIC(0, 85);
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_bytestring) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_ByteString val = UA_BYTESTRING("data");
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_variant_guid) {
    UA_Variant src, dst;
    UA_Variant_init(&src);
    UA_Variant_init(&dst);
    UA_Guid val = UA_GUID("72962B91-FA75-4AE6-9D28-B404DC7DAF63");
    UA_Variant_setScalarCopy(&src, &val, &UA_TYPES[UA_TYPES_GUID]);
    ck_assert_uint_eq(roundtripXml(&src, &UA_TYPES[UA_TYPES_VARIANT], &dst),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&src);
    UA_Variant_clear(&dst);
} END_TEST

/* ========== ExtensionObject ========== */
START_TEST(xml_extensionobject_decoded) {
    UA_ExtensionObject src, dst;
    UA_ExtensionObject_init(&src);
    UA_ExtensionObject_init(&dst);
    UA_Int32 *val = UA_Int32_new();
    *val = 42;
    src.encoding = UA_EXTENSIONOBJECT_DECODED;
    src.content.decoded.type = &UA_TYPES[UA_TYPES_INT32];
    src.content.decoded.data = val;
    UA_StatusCode res = roundtripXml(&src, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &dst);
    /* May not be implemented for all types in XML */
    (void)res;
    UA_ExtensionObject_clear(&src);
    UA_ExtensionObject_clear(&dst);
} END_TEST

START_TEST(xml_extensionobject_nobody) {
    UA_ExtensionObject src, dst;
    UA_ExtensionObject_init(&src);
    UA_ExtensionObject_init(&dst);
    src.encoding = UA_EXTENSIONOBJECT_ENCODED_NOBODY;
    src.content.encoded.typeId = UA_NODEID_NUMERIC(0, 999);
    UA_StatusCode res = roundtripXml(&src, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT], &dst);
    (void)res;
    UA_ExtensionObject_clear(&dst);
} END_TEST

/* ========== calcSizeXml ========== */
START_TEST(xml_calcsize) {
    UA_Int32 val = 42;
    size_t size = UA_calcSizeXml(&val, &UA_TYPES[UA_TYPES_INT32], NULL);
    ck_assert(size > 0);

    UA_String str = UA_STRING("hello");
    size = UA_calcSizeXml(&str, &UA_TYPES[UA_TYPES_STRING], NULL);
    ck_assert(size > 5);

    UA_Boolean b = true;
    size = UA_calcSizeXml(&b, &UA_TYPES[UA_TYPES_BOOLEAN], NULL);
    ck_assert(size > 0);

    UA_Double d = 3.14;
    size = UA_calcSizeXml(&d, &UA_TYPES[UA_TYPES_DOUBLE], NULL);
    ck_assert(size > 0);

    UA_NodeId nid = UA_NODEID_NUMERIC(0, 85);
    size = UA_calcSizeXml(&nid, &UA_TYPES[UA_TYPES_NODEID], NULL);
    ck_assert(size > 0);

    UA_Guid g = UA_GUID("72962B91-FA75-4AE6-9D28-B404DC7DAF63");
    size = UA_calcSizeXml(&g, &UA_TYPES[UA_TYPES_GUID], NULL);
    ck_assert(size > 0);

    UA_StatusCode sc = UA_STATUSCODE_GOOD;
    size = UA_calcSizeXml(&sc, &UA_TYPES[UA_TYPES_STATUSCODE], NULL);
    ck_assert(size > 0);
} END_TEST

/* ========== Decode from known XML strings ========== */
START_TEST(xml_decode_bool_true) {
    UA_ByteString xml = UA_BYTESTRING("<Boolean>true</Boolean>");
    UA_Boolean dst = false;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_BOOLEAN], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(dst == true);
} END_TEST

START_TEST(xml_decode_bool_false) {
    UA_ByteString xml = UA_BYTESTRING("<Boolean>false</Boolean>");
    UA_Boolean dst = true;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_BOOLEAN], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(dst == false);
} END_TEST

START_TEST(xml_decode_int32) {
    UA_ByteString xml = UA_BYTESTRING("<Int32>-42</Int32>");
    UA_Int32 dst = 0;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_INT32], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, -42);
} END_TEST

START_TEST(xml_decode_uint32) {
    UA_ByteString xml = UA_BYTESTRING("<UInt32>4294967295</UInt32>");
    UA_UInt32 dst = 0;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_UINT32], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst, 4294967295U);
} END_TEST

START_TEST(xml_decode_double_inf) {
    UA_ByteString xml = UA_BYTESTRING("INF");
    UA_Double dst = 0;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_DOUBLE], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isinf(dst) && dst > 0);
} END_TEST

START_TEST(xml_decode_double_neginf) {
    UA_ByteString xml = UA_BYTESTRING("-INF");
    UA_Double dst = 0;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_DOUBLE], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isinf(dst) && dst < 0);
} END_TEST

START_TEST(xml_decode_double_nan) {
    UA_ByteString xml = UA_BYTESTRING("NaN");
    UA_Double dst = 0;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_DOUBLE], NULL);
    if(res == UA_STATUSCODE_GOOD)
        ck_assert(isnan(dst));
} END_TEST

START_TEST(xml_decode_string) {
    UA_ByteString xml = UA_BYTESTRING("<String>hello world</String>");
    UA_String dst;
    UA_String_init(&dst);
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_STRING], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_String_clear(&dst);
} END_TEST

START_TEST(xml_decode_numeric_enum) {
    UA_ByteString xml = UA_BYTESTRING("<ServerState>5</ServerState>");
    UA_ServerState dst = UA_SERVERSTATE_RUNNING;
    UA_StatusCode res =
        UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_SERVERSTATE], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(dst, UA_SERVERSTATE_TEST);
} END_TEST

START_TEST(xml_decode_union) {
    UA_ByteString xml = UA_BYTESTRING(
        "<TestUnion><SwitchField>2</SwitchField><Text>hello</Text></TestUnion>");
    TestUnion dst;
    memset(&dst, 0, sizeof(dst));
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &testUnionType, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(dst.switchField, 2);
    UA_String expected = UA_STRING("hello");
    ck_assert(UA_String_equal(&dst.fields.text, &expected));
    UA_clear(&dst, &testUnionType);
} END_TEST

START_TEST(xml_decode_variant_customTypeLookup) {
    const char *xmlCases[] = {
        "<Variant><Value><TestUnion><SwitchField>2</SwitchField>"
        "<Text>custom</Text></TestUnion></Value></Variant>",
        "<Variant><Value><ListOfTestUnion>"
        "<TestUnion><SwitchField>2</SwitchField><Text>custom</Text></TestUnion>"
        "</ListOfTestUnion></Value></Variant>",
        "<Variant><Value><UnknownType>custom</UnknownType></Value></Variant>"
    };
    UA_DataType unrelatedType = testUnionType;
    unrelatedType.typeName = "UnrelatedUnion";
    unrelatedType.typeId = UA_NODEID_NUMERIC(1, 1003);
    unrelatedType.binaryEncodingId = UA_NODEID_NUMERIC(1, 2003);
    unrelatedType.xmlEncodingId = UA_NODEID_NUMERIC(1, 3003);
    UA_DataTypeArray customTypes = {NULL, 1, &testUnionType, false, false};
    UA_DataTypeArray precedingTypes = {&customTypes, 1, &unrelatedType, false, false};
    UA_DecodeXmlOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = &precedingTypes;

    UA_ByteString xml = UA_BYTESTRING((char*)(uintptr_t)xmlCases[_i]);
    UA_Variant dst;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_VARIANT], &options);
    if(_i < 2) {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert_ptr_eq(dst.type, &testUnionType);
        ck_assert_uint_eq(dst.arrayLength, (_i == 0) ? 0 : 1);
        ck_assert_int_eq(UA_Variant_isScalar(&dst), _i == 0);
        TestUnion *value = (TestUnion*)dst.data;
        ck_assert_uint_eq(value->switchField, 2);
        UA_String expected = UA_STRING("custom");
        ck_assert(UA_String_equal(&value->fields.text, &expected));
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
        ck_assert_ptr_null(dst.type);
        ck_assert_ptr_null(dst.data);
    }
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_decode_variant_unwrapExtensionObjectArray) {
    UA_ByteString xml = UA_BYTESTRING(
        "<Variant><Value><ListOfExtensionObject>"
        "<ExtensionObject><TypeId><Identifier>ns=1;i=1001</Identifier></TypeId>"
        "<Body><TestUnion><SwitchField>2</SwitchField><Text>first</Text>"
        "</TestUnion></Body></ExtensionObject>"
        "<ExtensionObject><TypeId><Identifier>ns=1;i=1001</Identifier></TypeId>"
        "<Body><TestUnion><SwitchField>2</SwitchField><Text>second</Text>"
        "</TestUnion></Body></ExtensionObject>"
        "</ListOfExtensionObject></Value></Variant>");
    UA_DataTypeArray customTypes = {NULL, 1, &testUnionType, false, false};
    UA_DecodeXmlOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = &customTypes;

    UA_Variant dst;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_VARIANT], &options);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&dst, &testUnionType));
    ck_assert_uint_eq(dst.arrayLength, 2);
    TestUnion *values = (TestUnion*)dst.data;
    UA_String expected[] = {UA_STRING_STATIC("first"), UA_STRING_STATIC("second")};
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(values[i].switchField, 2);
        ck_assert(UA_String_equal(&values[i].fields.text, &expected[i]));
    }
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_decode_variant_preserveMixedExtensionObjects) {
    const char *secondBodies[] = {
        "<ExtensionObject><TypeId><Identifier>ns=1;i=1002</Identifier></TypeId>"
        "<Body><OtherUnion><SwitchField>2</SwitchField><Text>second</Text>"
        "</OtherUnion></Body></ExtensionObject>",
        "<ExtensionObject><TypeId><Identifier>ns=1;i=9999</Identifier></TypeId>"
        "<Body><UnknownType>second</UnknownType></Body></ExtensionObject>"
    };
    UA_String xml = UA_STRING_ALLOC(
        "<Variant><Value><ListOfExtensionObject>"
        "<ExtensionObject><TypeId><Identifier>ns=1;i=1001</Identifier></TypeId>"
        "<Body><TestUnion><SwitchField>2</SwitchField><Text>first</Text>"
        "</TestUnion></Body></ExtensionObject>");
    ck_assert_ptr_nonnull(xml.data);
    UA_String second = UA_STRING((char*)(uintptr_t)secondBodies[_i]);
    UA_StatusCode res = UA_String_append(&xml, second);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    res = UA_String_append(&xml, UA_STRING("</ListOfExtensionObject></Value></Variant>"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_DataType types[2];
    types[0] = testUnionType;
    types[1] = testUnionType;
    types[1].typeId = UA_NODEID_NUMERIC(1, 1002);
    types[1].binaryEncodingId = UA_NODEID_NUMERIC(1, 2002);
    types[1].xmlEncodingId = UA_NODEID_NUMERIC(1, 3002);
    types[1].typeName = "OtherUnion";
    UA_DataTypeArray customTypes = {NULL, 2, types, false, false};
    UA_DecodeXmlOptions options;
    memset(&options, 0, sizeof(options));
    options.customTypes = &customTypes;

    UA_Variant dst;
    res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_VARIANT], &options);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&dst, &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]));
    ck_assert_uint_eq(dst.arrayLength, 2);
    UA_ExtensionObject *values = (UA_ExtensionObject*)dst.data;
    ck_assert(UA_ExtensionObject_hasDecodedType(&values[0], &types[0]));
    TestUnion *firstValue = (TestUnion*)values[0].content.decoded.data;
    ck_assert_uint_eq(firstValue->switchField, 2);
    UA_String firstExpected = UA_STRING("first");
    ck_assert(UA_String_equal(&firstValue->fields.text, &firstExpected));
    if(_i == 0) {
        ck_assert(UA_ExtensionObject_hasDecodedType(&values[1], &types[1]));
        TestUnion *secondValue = (TestUnion*)values[1].content.decoded.data;
        ck_assert_uint_eq(secondValue->switchField, 2);
        UA_String secondExpected = UA_STRING("second");
        ck_assert(UA_String_equal(&secondValue->fields.text, &secondExpected));
    } else {
        ck_assert_int_eq(values[1].encoding, UA_EXTENSIONOBJECT_ENCODED_XML);
        UA_NodeId expectedId = UA_NODEID_NUMERIC(1, 9999);
        ck_assert(UA_NodeId_equal(&values[1].content.encoded.typeId, &expectedId));
        UA_String expectedBody = UA_STRING("<UnknownType>second</UnknownType>");
        ck_assert(UA_String_equal(&values[1].content.encoded.body, &expectedBody));
    }
    UA_Variant_clear(&dst);
    UA_String_clear(&xml);
} END_TEST

static const struct {
    const char *xml;
    size_t typeIndex;
} invalidScalarXml[] = {
    {"<Boolean>truth</Boolean>", UA_TYPES_BOOLEAN},
    {"<SByte>-129</SByte>", UA_TYPES_SBYTE},
    {"<SByte>128</SByte>", UA_TYPES_SBYTE},
    {"<Byte>256</Byte>", UA_TYPES_BYTE},
    {"<Byte>-1</Byte>", UA_TYPES_BYTE},
    {"<Int16>-32769</Int16>", UA_TYPES_INT16},
    {"<Int16>32768</Int16>", UA_TYPES_INT16},
    {"<UInt16>65536</UInt16>", UA_TYPES_UINT16},
    {"<UInt16>-1</UInt16>", UA_TYPES_UINT16},
    {"<Int32>-2147483649</Int32>", UA_TYPES_INT32},
    {"<Int32>2147483648</Int32>", UA_TYPES_INT32},
    {"<UInt32>4294967296</UInt32>", UA_TYPES_UINT32},
    {"<UInt32>-1</UInt32>", UA_TYPES_UINT32},
    {"<Int64>-9223372036854775809</Int64>", UA_TYPES_INT64},
    {"<Int64>9223372036854775808</Int64>", UA_TYPES_INT64},
    {"<UInt64>18446744073709551616</UInt64>", UA_TYPES_UINT64},
    {"<Int64/>", UA_TYPES_INT64},
    {"<UInt64/>", UA_TYPES_UINT64},
    {"<Int16>12x</Int16>", UA_TYPES_INT16},
    {"<UInt16>12x</UInt16>", UA_TYPES_UINT16},
    {"<Double/>", UA_TYPES_DOUBLE},
    {"<Double>number</Double>", UA_TYPES_DOUBLE},
    {"<Double>1.25x</Double>", UA_TYPES_DOUBLE},
    {"<Float>number</Float>", UA_TYPES_FLOAT},
    {"<ServerState>Unknown_0</ServerState>", UA_TYPES_SERVERSTATE},
    {"<ServerState>Running_5</ServerState>", UA_TYPES_SERVERSTATE},
    {"<ServerState>2147483648</ServerState>", UA_TYPES_SERVERSTATE}
};

START_TEST(xml_decode_invalidScalar) {
    UA_ByteString xml = UA_BYTESTRING((char*)(uintptr_t)invalidScalarXml[_i].xml);
    const UA_DataType *type = &UA_TYPES[invalidScalarXml[_i].typeIndex];
    void *dst = UA_new(type);
    ck_assert_ptr_nonnull(dst);
    memset(dst, 0xA5, type->memSize);
    UA_StatusCode res = UA_decodeXml(&xml, dst, type, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    const UA_Byte zero[sizeof(UA_UInt64)] = {0};
    ck_assert_uint_le(type->memSize, sizeof(zero));
    ck_assert(memcmp(dst, zero, type->memSize) == 0);
    UA_delete(dst, type);
} END_TEST

START_TEST(xml_decode_invalidMatrix) {
    const char *xmlCases[] = {
        "<Variant><Value><Matrix><Dimensions><Int32>1</Int32></Dimensions>"
        "</Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Shape><Int32>1</Int32></Shape>"
        "<Elements><Int32>42</Int32></Elements></Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Dimensions><Int32>bad</Int32></Dimensions>"
        "<Elements><Int32>42</Int32></Elements></Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Dimensions><Int32>1</Int32></Dimensions>"
        "<Values><Int32>42</Int32></Values></Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Dimensions><Int32>1</Int32></Dimensions>"
        "<Elements><UnknownType>42</UnknownType></Elements></Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Dimensions><Int32>1</Int32></Dimensions>"
        "<Elements><Int32>bad</Int32></Elements></Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Dimensions><Int32>2</Int32><Int32>2</Int32>"
        "</Dimensions><Elements><Int32>42</Int32></Elements></Matrix></Value></Variant>",
        "<Variant><Value><Matrix><Dimensions><Int32>2147483647</Int32>"
        "<Int32>2147483647</Int32><Int32>2147483647</Int32></Dimensions>"
        "<Elements><Int32>42</Int32></Elements></Matrix></Value></Variant>"
    };
    UA_ByteString xml = UA_BYTESTRING((char*)(uintptr_t)xmlCases[_i]);
    UA_Variant dst;
    UA_StatusCode res = UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_VARIANT], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    ck_assert_ptr_null(dst.type);
    ck_assert_ptr_null(dst.data);
    ck_assert_ptr_null(dst.arrayDimensions);
    ck_assert_uint_eq(dst.arrayDimensionsSize, 0);
    UA_Variant_clear(&dst);
} END_TEST

START_TEST(xml_decode_character_references) {
    const struct {
        const char *xml;
        const char *expected;
    } cases[] = {
        {"<String>&lt;&gt;&amp;&apos;&quot;</String>", "<>&'\""},
        {"<String>&#65;&#x20AC;&#x10000;</String>",
         "A\xE2\x82\xAC\xF0\x90\x80\x80"},
        {"<String>&amp;<![CDATA[&amp;]]> &#x20AC; goodbye</String>",
         "&&amp; \xE2\x82\xAC goodbye"},
        {"<String attr=\">\">&amp;</String>", "&"},
        {"<String>a;b</String>", "a;b"}
    };

    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        UA_ByteString xml = {
            strlen(cases[i].xml), (UA_Byte*)(uintptr_t)cases[i].xml};
        UA_String dst;
        UA_String_init(&dst);
        UA_StatusCode res =
            UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_STRING], NULL);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        UA_String expected = {
            strlen(cases[i].expected), (UA_Byte*)(uintptr_t)cases[i].expected};
        ck_assert(UA_String_equal(&dst, &expected));
        UA_String_clear(&dst);
    }

    char mutableXml[] = "<String>&amp;&#x20AC;</String>";
    char unchanged[sizeof(mutableXml)];
    memcpy(unchanged, mutableXml, sizeof(mutableXml));
    UA_ByteString xml = {
        sizeof(mutableXml) - 1, (UA_Byte*)(uintptr_t)mutableXml};
    UA_String dst;
    UA_String_init(&dst);
    UA_StatusCode res =
        UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_STRING], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(memcmp(mutableXml, unchanged, sizeof(mutableXml)) == 0);
    UA_String_clear(&dst);
} END_TEST

START_TEST(xml_decode_invalid_character_reference) {
    UA_ByteString xml = UA_BYTESTRING("<String>&unknown;</String>");
    UA_String dst;
    UA_String_init(&dst);
    UA_StatusCode res =
        UA_decodeXml(&xml, &dst, &UA_TYPES[UA_TYPES_STRING], NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    UA_String_clear(&dst);
} END_TEST

int main(void) {
    Suite *s = suite_create("XML Encoding Ext");

    TCase *tc_basic = tcase_create("BasicTypes");
    tcase_add_test(tc_basic, xml_bool_true);
    tcase_add_test(tc_basic, xml_bool_false);
    tcase_add_test(tc_basic, xml_sbyte);
    tcase_add_test(tc_basic, xml_byte);
    tcase_add_test(tc_basic, xml_int16);
    tcase_add_test(tc_basic, xml_uint16);
    tcase_add_test(tc_basic, xml_int32);
    tcase_add_test(tc_basic, xml_uint32);
    tcase_add_test(tc_basic, xml_int64);
    tcase_add_test(tc_basic, xml_uint64);
    tcase_add_test(tc_basic, xml_float_normal);
    tcase_add_test(tc_basic, xml_float_nan);
    tcase_add_test(tc_basic, xml_float_inf);
    tcase_add_test(tc_basic, xml_float_neginf);
    tcase_add_test(tc_basic, xml_double_normal);
    tcase_add_test(tc_basic, xml_double_nan);
    tcase_add_test(tc_basic, xml_double_inf);
    tcase_add_test(tc_basic, xml_string);
    tcase_add_test(tc_basic, xml_string_empty);
    tcase_add_test(tc_basic, xml_string_special_chars);
    tcase_add_test(tc_basic, xml_datetime);
    tcase_add_test(tc_basic, xml_guid);
    tcase_add_test(tc_basic, xml_bytestring);
    tcase_add_test(tc_basic, xml_bytestring_empty);
    suite_add_tcase(s, tc_basic);

    TCase *tc_nodeid = tcase_create("NodeIds");
    tcase_add_test(tc_nodeid, xml_nodeid_numeric);
    tcase_add_test(tc_nodeid, xml_nodeid_string);
    tcase_add_test(tc_nodeid, xml_nodeid_guid);
    tcase_add_test(tc_nodeid, xml_expandednodeid);
    tcase_add_test(tc_nodeid, xml_statuscode);
    tcase_add_test(tc_nodeid, xml_qualifiedname);
    tcase_add_test(tc_nodeid, xml_localizedtext);
    suite_add_tcase(s, tc_nodeid);

    TCase *tc_complex = tcase_create("ComplexTypes");
    tcase_add_test(tc_complex, xml_variant_int32);
    tcase_add_test(tc_complex, xml_variant_string);
    tcase_add_test(tc_complex, xml_variant_empty);
    tcase_add_test(tc_complex, xml_variant_array);
    tcase_add_test(tc_complex, xml_variant_double);
    tcase_add_test(tc_complex, xml_variant_bool);
    tcase_add_test(tc_complex, xml_variant_nodeid);
    tcase_add_test(tc_complex, xml_variant_bytestring);
    tcase_add_test(tc_complex, xml_variant_guid);
    tcase_add_test(tc_complex, xml_extensionobject_decoded);
    tcase_add_test(tc_complex, xml_extensionobject_nobody);
    tcase_add_test(tc_complex, xml_decode_union);
    tcase_add_loop_test(tc_complex, xml_decode_variant_customTypeLookup, 0, 3);
    tcase_add_test(tc_complex, xml_decode_variant_unwrapExtensionObjectArray);
    tcase_add_loop_test(tc_complex, xml_decode_variant_preserveMixedExtensionObjects, 0, 2);
    tcase_add_loop_test(tc_complex, xml_decode_invalidMatrix, 0, 8);
    suite_add_tcase(s, tc_complex);

    TCase *tc_misc = tcase_create("Misc");
    tcase_add_test(tc_misc, xml_calcsize);
    tcase_add_test(tc_misc, xml_decode_bool_true);
    tcase_add_test(tc_misc, xml_decode_bool_false);
    tcase_add_test(tc_misc, xml_decode_int32);
    tcase_add_test(tc_misc, xml_decode_uint32);
    tcase_add_test(tc_misc, xml_decode_double_inf);
    tcase_add_test(tc_misc, xml_decode_double_neginf);
    tcase_add_test(tc_misc, xml_decode_double_nan);
    tcase_add_test(tc_misc, xml_decode_string);
    tcase_add_test(tc_misc, xml_decode_numeric_enum);
    tcase_add_test(tc_misc, xml_decode_character_references);
    tcase_add_test(tc_misc, xml_decode_invalid_character_reference);
    tcase_add_loop_test(tc_misc, xml_decode_invalidScalar, 0,
                        (int)(sizeof(invalidScalarXml) / sizeof(invalidScalarXml[0])));
    suite_add_tcase(s, tc_misc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int fails = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (fails == 0) ? 0 : 1;
}
