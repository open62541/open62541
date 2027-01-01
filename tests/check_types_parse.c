/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/types.h>
#include "test_helpers.h"
#include "open62541/util.h"

#include <stdlib.h>
#include <check.h>

START_TEST(base64) {
    UA_ByteString test1 = UA_BYTESTRING("abc123\nopen62541");
    UA_String test1base64;
    UA_StatusCode res = UA_ByteString_toBase64(&test1, &test1base64);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_ByteString test1out;
    res = UA_ByteString_fromBase64(&test1out, &test1base64);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(test1.length, test1out.length);
    for(size_t i = 0; i < test1.length; i++)
        ck_assert_int_eq(test1.data[i], test1out.data[i]);

    UA_String_clear(&test1base64);
    UA_ByteString_clear(&test1out);
    UA_ByteString_clear(&test1out);

    UA_ByteString test2 = UA_BYTESTRING("");
    UA_String test2base64;
    res = UA_ByteString_toBase64(&test2, &test2base64);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_ByteString test2out;
    res = UA_ByteString_fromBase64(&test2out, &test2base64);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(test2.length, test2out.length);
    for(size_t i = 0; i < test2.length; i++)
        ck_assert_int_eq(test2.data[i], test2out.data[i]);

    UA_ByteString_clear(&test2out);
} END_TEST

/* Example taken from Part 6, 5.2.2.6 */
START_TEST(parseGuid) {
    UA_Guid guid = UA_GUID("72962B91-FA75-4AE6-8D28-B404DC7DAF63");
    ck_assert_int_eq((UA_Byte)guid.data1, 0x91);
    ck_assert_int_eq((UA_Byte)guid.data2, 0x75);
    ck_assert_int_eq((UA_Byte)guid.data3, 0xe6);
    ck_assert_int_eq(guid.data4[0], 0x8d);
    ck_assert_int_eq(guid.data4[1], 0x28);
    ck_assert_int_eq(guid.data4[2], 0xb4);
    ck_assert_int_eq(guid.data4[3], 0x04);
    ck_assert_int_eq(guid.data4[4], 0xdc);
    ck_assert_int_eq(guid.data4[5], 0x7d);
    ck_assert_int_eq(guid.data4[6], 0xaf);
    ck_assert_int_eq(guid.data4[7], 0x63);

    /* Encoding decoding roundtrip */
    UA_String encoded = UA_STRING_NULL;
    UA_Guid_print(&guid, &encoded);
    UA_Guid guid2;
    UA_Guid_parse(&guid2, encoded);
    ck_assert(UA_Guid_equal(&guid, &guid2));
    UA_String_clear(&encoded);
} END_TEST

START_TEST(parseNodeIdNumeric) {
    UA_NodeId id = UA_NODEID("i=13");
    ck_assert_int_eq(id.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.identifier.numeric, 13);
    ck_assert_int_eq(id.namespaceIndex, 0);
} END_TEST

START_TEST(parseNodeIdNumeric2) {
    UA_NodeId id = UA_NODEID("ns=10;i=1");
    ck_assert_int_eq(id.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.identifier.numeric, 1);
    ck_assert_int_eq(id.namespaceIndex, 10);
} END_TEST

START_TEST(parseNodeIdString) {
    UA_NodeId id = UA_NODEID("ns=10;s=Hello:World");
    ck_assert_int_eq(id.identifierType, UA_NODEIDTYPE_STRING);
    ck_assert_int_eq(id.namespaceIndex, 10);
    UA_String strid = UA_STRING("Hello:World");
    ck_assert(UA_String_equal(&id.identifier.string, &strid));
    UA_NodeId_clear(&id);
} END_TEST

START_TEST(parseNodeIdGuid) {
    UA_NodeId id = UA_NODEID("g=09087e75-8e5e-499b-954f-f2a9603db28a");
    ck_assert_int_eq(id.identifierType, UA_NODEIDTYPE_GUID);
    ck_assert_int_eq(id.namespaceIndex, 0);
    ck_assert_int_eq(id.identifier.guid.data1, 151551605);
} END_TEST

START_TEST(parseNodeIdGuidFail) {
    UA_NodeId id = UA_NODEID("g=09087e75=8e5e-499b-954f-f2a9603db28a");
    ck_assert_int_eq(id.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.identifier.numeric, 0);
    ck_assert_int_eq(id.namespaceIndex, 0);
} END_TEST

START_TEST(parseNodeIdByteString) {
    UA_NodeId id = UA_NODEID("ns=1;b=b3BlbjYyNTQxIQ==");
    ck_assert_int_eq(id.identifierType, UA_NODEIDTYPE_BYTESTRING);
    ck_assert_int_eq(id.namespaceIndex, 1);
    UA_ByteString bstrid = UA_BYTESTRING("open62541!");
    ck_assert(UA_ByteString_equal(&id.identifier.byteString, &bstrid));
    UA_NodeId_clear(&id);
} END_TEST

START_TEST(parseExpandedNodeIdInteger) {
    UA_ExpandedNodeId id = UA_EXPANDEDNODEID("ns=1;i=1337");
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.nodeId.identifier.numeric, 1337);
    ck_assert_int_eq(id.nodeId.namespaceIndex, 1);
} END_TEST

START_TEST(parseExpandedNodeIdInteger2) {
    UA_ExpandedNodeId id = UA_EXPANDEDNODEID("svr=5;ns=1;i=1337");
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.nodeId.identifier.numeric, 1337);
    ck_assert_int_eq(id.nodeId.namespaceIndex, 1);
    ck_assert_int_eq(id.serverIndex, 5);
} END_TEST

START_TEST(parseExpandedNodeIdIntegerNSU) {
    UA_ExpandedNodeId id = UA_EXPANDEDNODEID("svr=5;nsu=urn:test:1234;i=1337");
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.nodeId.identifier.numeric, 1337);
    UA_String nsu = UA_STRING("urn:test:1234");
    ck_assert(UA_String_equal(&id.namespaceUri, &nsu));
    ck_assert_int_eq(id.serverIndex, 5);
    UA_ExpandedNodeId_clear(&id);
} END_TEST

START_TEST(parseExpandedNodeIdIntegerFailNSU) {
    UA_ExpandedNodeId id = UA_EXPANDEDNODEID("svr=5;nsu=urn:test:1234;;i=1337");
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.nodeId.identifier.numeric, 0);
} END_TEST

START_TEST(parseExpandedNodeIdIntegerFailNSU2) {
    UA_ExpandedNodeId id = UA_EXPANDEDNODEID("svr=5;nsu=urn:test:1234;ns=1;i=1337");
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_int_eq(id.nodeId.identifier.numeric, 0);
} END_TEST

START_TEST(parseNamespaceIndexRange) {
    UA_NodeId id;
    UA_StatusCode res = UA_NodeId_parse(&id, UA_STRING("ns=65535;i=85"));
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(id.namespaceIndex, 65535);
    res = UA_NodeId_parse(&id, UA_STRING("ns=65536;i=85"));
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    res = UA_NodeId_parse(&id, UA_STRING("ns=65537;i=85"));
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);

    UA_ExpandedNodeId eid;
    res = UA_ExpandedNodeId_parse(&eid, UA_STRING("svr=1;ns=65535;i=85"));
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(eid.nodeId.namespaceIndex, 65535);
    res = UA_ExpandedNodeId_parse(&eid, UA_STRING("svr=1;ns=65536;i=85"));
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);

    UA_QualifiedName qn;
    res = UA_QualifiedName_parse(&qn, UA_STRING("65535:Objects"));
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(qn.namespaceIndex, 65535);
    UA_QualifiedName_clear(&qn);
    res = UA_QualifiedName_parse(&qn, UA_STRING("65536:Objects"));
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);

#ifdef UA_ENABLE_JSON_ENCODING
    /* The JSON decoder uses the same parser */
    UA_ByteString json = UA_STRING("\"ns=65536;i=2253\"");
    res = UA_decodeJson(&json, &id, &UA_TYPES[UA_TYPES_NODEID], NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);
#endif
} END_TEST

START_TEST(parseExpandedNodeIdEscapedNSU) {
    UA_ExpandedNodeId id;
    UA_StatusCode res =
        UA_ExpandedNodeId_parse(&id, UA_STRING("nsu=urn:a%20b%0a;i=1"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_uint_eq(id.nodeId.identifier.numeric, 1);
    UA_String nsu = UA_STRING("urn:a b\n");
    ck_assert(UA_String_equal(&id.namespaceUri, &nsu));
    UA_ExpandedNodeId_clear(&id);
} END_TEST

START_TEST(parseExpandedNodeIdBadEscapeNSU) {
    UA_ExpandedNodeId id;
    UA_StatusCode res =
        UA_ExpandedNodeId_parse(&id, UA_STRING("nsu=urn:a%2;i=1"));
    ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    ck_assert_ptr_eq(id.namespaceUri.data, NULL);
} END_TEST

START_TEST(parseExpandedNodeIdEscapedSVU) {
    UA_String serverUris[2] = {UA_STRING("urn:s0"), UA_STRING("urn:s v")};
    UA_ExpandedNodeId id;
    UA_StatusCode res =
        UA_ExpandedNodeId_parseEx(&id, UA_STRING("svu=urn:s%20v;i=1"),
                                  NULL, 2, serverUris);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(id.serverIndex, 1);
    ck_assert_int_eq(id.nodeId.identifierType, UA_NODEIDTYPE_NUMERIC);
    ck_assert_uint_eq(id.nodeId.identifier.numeric, 1);
    UA_ExpandedNodeId_clear(&id);
} END_TEST

START_TEST(parseRelativePath) {
    UA_RelativePath rp;
    UA_String ex = UA_STRING("");
    UA_String exout = UA_STRING_NULL;
    UA_StatusCode res = UA_RelativePath_parse(&rp, ex);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    res = UA_RelativePath_print(&rp, &exout);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 0);
    ck_assert(UA_String_equal(&ex, &exout));
    UA_String_clear(&exout);

    UA_String ex1 = UA_STRING("/2:Block&.Output");
    UA_String ex1out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex1);
    res |= UA_RelativePath_print(&rp, &ex1out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 1);
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex1, &ex1out));
    UA_String_clear(&ex1out);

    /* Paths with no BrowseName */
    UA_String ex2 = UA_STRING("//");
    UA_String ex2out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex2);
    res |= UA_RelativePath_print(&rp, &ex2out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 2);
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex2, &ex2out));
    UA_String_clear(&ex2out);

    UA_String ex3 = UA_STRING("/.");
    UA_String ex3out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex3);
    res |= UA_RelativePath_print(&rp, &ex3out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 2);
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex3, &ex3out));
    UA_String_clear(&ex3out);

    UA_String ex4 = UA_STRING("<HierachicalReferences>2:Wheel");
    UA_String ex4out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex4);
    res |= UA_RelativePath_print(&rp, &ex4out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 1);
    ck_assert_int_eq(rp.elements[0].targetName.namespaceIndex, 2);
    UA_RelativePath_clear(&rp);
    //ck_assert(UA_String_equal(&ex4, &ex4out)); // <HierachicalReferences> -> /
    UA_String_clear(&ex4out);

    UA_String ex5 = UA_STRING("<HasComponent>1:Boiler/1:HeatSensor");
    UA_String ex5out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex5);
    res |= UA_RelativePath_print(&rp, &ex5out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 2);
    ck_assert_int_eq(rp.elements[0].targetName.namespaceIndex, 1);
    ck_assert_int_eq(rp.elements[1].targetName.namespaceIndex, 1);
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex5, &ex5out));
    UA_String_clear(&ex5out);

    UA_String ex6 = UA_STRING(".1:Boiler/1:HeatSensor/");
    UA_String ex6out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex6);
    res |= UA_RelativePath_print(&rp, &ex6out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 3);
    ck_assert_int_eq(rp.elements[0].targetName.namespaceIndex, 1);
    ck_assert_int_eq(rp.elements[1].targetName.namespaceIndex, 1);
    UA_String tmp = UA_STRING("HeatSensor");
    ck_assert(UA_String_equal(&tmp, &rp.elements[1].targetName.name));
    ck_assert_int_eq(rp.elements[2].targetName.namespaceIndex, 0);
    ck_assert(UA_String_equal(&ex6, &ex6out));
    UA_RelativePath_clear(&rp);
    UA_String_clear(&ex6out);

    UA_String ex7 = UA_STRING("<!HasChild>Truck");
    UA_String ex7out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex7);
    res |= UA_RelativePath_print(&rp, &ex7out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 1);
    ck_assert_int_eq(rp.elements[0].isInverse, true);
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex7, &ex7out));
    UA_String_clear(&ex7out);

    UA_String ex8 = UA_STRING("<HasChild>");
    UA_String ex8out = UA_STRING_NULL;
    res = UA_RelativePath_parse(&rp, ex8);
    res |= UA_RelativePath_print(&rp, &ex8out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 1);
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex8, &ex8out));
    UA_String_clear(&ex8out);

    UA_String ex9 = UA_STRING("/1:Boiler<ns=1;i=345>1:HeatSensor");
    UA_String ex9out = UA_STRING_NULL;
    UA_NodeId testRef = UA_NODEID_NUMERIC(1, 345);
    res = UA_RelativePath_parse(&rp, ex9);
    res |= UA_RelativePath_print(&rp, &ex9out);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 2);
    ck_assert(UA_NodeId_equal(&rp.elements[1].referenceTypeId, &testRef));
    UA_RelativePath_clear(&rp);
    ck_assert(UA_String_equal(&ex9, &ex9out));
    UA_String_clear(&ex9out);
} END_TEST

START_TEST(parseRelativePathMalformed) {
    /* src/util/ua_types_lex.c:981-991 (UA_RelativePath_parse):
     *   res = parse_relativepath(rp, &pos, end, NULL, UA_ESCAPING_AND, 0);
     *   if(pos != end) res = UA_STATUSCODE_BADDECODINGERROR;
     * The existing parseRelativePath test (line 153) covers only valid
     * inputs. The pre-existing test reaches this code path via the
     * empty-string case, but only the GOOD branch. The new test
     * exercises the BADDECODINGERROR branch by feeding inputs that
     * parse_relativepathElement silently stops on (the default branch
     * at line 872 sets *done=true and returns GOOD with pos still
     * pointing to the unconsumed prefix), so pos != end trips. */
    UA_RelativePath rp;
    UA_StatusCode res;

    /* No leading '/' / '.' / '<' -> parse_relativepathElement
     * immediately hits the default branch, done=true, pos=0 < end. */
    UA_String bad1 = UA_STRING("Foo");
    res = UA_RelativePath_parse(&rp, bad1);
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    UA_RelativePath_clear(&rp);

    /* Same: starts with a digit that isn't '/' / '.' / '<'. */
    UA_String bad2 = UA_STRING("1:Foo");
    res = UA_RelativePath_parse(&rp, bad2);
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    UA_RelativePath_clear(&rp);

    /* Lone '<' is consumed (parse_relativepathElement takes the '<'-
     * branch and produces an empty target) but the suffix is left
     * untouched, so pos != end trips. */
    UA_String bad3 = UA_STRING("<HasChild");
    res = UA_RelativePath_parse(&rp, bad3);
    ck_assert_int_eq(res, UA_STATUSCODE_BADDECODINGERROR);
    UA_RelativePath_clear(&rp);
} END_TEST

START_TEST(parseRelativePathWithServer) {
    UA_Server *server = UA_Server_newForUnitTest();

    /* Add a custom non-hierarchical reference type */
    UA_NodeId refTypeId;
    UA_ReferenceTypeAttributes refattr = UA_ReferenceTypeAttributes_default;
    refattr.displayName = UA_LOCALIZEDTEXT(NULL, "MyRef");
    refattr.inverseName = UA_LOCALIZEDTEXT(NULL, "RefMy");
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(1, "MyRef");
    UA_StatusCode res =
        UA_Server_addReferenceTypeNode(server, UA_NODEID_NULL,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_NONHIERARCHICALREFERENCES),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                       browseName, refattr, NULL, &refTypeId);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* Use the browse name in the path string. Expect the NodeId of the reference type */
    UA_RelativePath rp;
    res = UA_RelativePath_parseWithServer(server, &rp,
                                          UA_STRING("/1:Boiler<1:MyRef>1:HeatSensor"));
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 2);
    ck_assert(UA_NodeId_equal(&rp.elements[1].referenceTypeId, &refTypeId));
    UA_RelativePath_clear(&rp);

    UA_Server_delete(server);
} END_TEST

START_TEST(parseRelativePathWithServerStringRefType) {
    UA_Server *server = UA_Server_newForUnitTest();

    /* Reference type with a NodeId that has a heap-allocated identifier */
    UA_NodeId refTypeId = UA_NODEID_STRING(1, "MyRefIdentifierString");
    UA_ReferenceTypeAttributes refattr = UA_ReferenceTypeAttributes_default;
    refattr.displayName = UA_LOCALIZEDTEXT(NULL, "MyRef");
    UA_StatusCode res =
        UA_Server_addReferenceTypeNode(server, refTypeId,
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_NONHIERARCHICALREFERENCES),
                                       UA_NODEID_NUMERIC(0, UA_NS0ID_HASSUBTYPE),
                                       UA_QUALIFIEDNAME(1, "MyRef"), refattr, NULL, NULL);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    /* The parsed path must own a copy of the identifier. Run under
     * valgrind/ASan to detect a use-after-free or double free. */
    UA_RelativePath rp;
    res = UA_RelativePath_parseWithServer(server, &rp, UA_STRING("<1:MyRef>1:Foo"));
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rp.elementsSize, 1);
    ck_assert(UA_NodeId_equal(&rp.elements[0].referenceTypeId, &refTypeId));
    UA_RelativePath_clear(&rp);

    UA_Server_delete(server);
} END_TEST

START_TEST(parseSimpleAttributeOperand) {
    UA_String sao1_str = UA_STRING("");
    UA_SimpleAttributeOperand sao1;
    UA_StatusCode res = UA_SimpleAttributeOperand_parse(&sao1, sao1_str);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_String sao2_str = UA_STRING("#Value");
    UA_SimpleAttributeOperand sao2;
    res = UA_SimpleAttributeOperand_parse(&sao2, sao2_str);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);

    UA_String sao3_str = UA_STRING("[1:2]");
    UA_SimpleAttributeOperand sao3;
    res = UA_SimpleAttributeOperand_parse(&sao3, sao3_str);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    UA_SimpleAttributeOperand_clear(&sao3);

    UA_String sao4_str = UA_STRING("ns=1;s=1%2623/1:%20Boiler/Temperature#BrowseName[0:5]");
    UA_SimpleAttributeOperand sao4;
    UA_String cmp1 = UA_STRING("1&23");
    UA_String cmp2 = UA_STRING(" Boiler");
    res = UA_SimpleAttributeOperand_parse(&sao4, sao4_str);
    ck_assert(UA_String_equal(&sao4.typeDefinitionId.identifier.string, &cmp1));
    ck_assert(UA_String_equal(&sao4.browsePath[0].name, &cmp2));
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    UA_SimpleAttributeOperand_clear(&sao4);

    UA_String sao5_str = UA_STRING("///");
    UA_SimpleAttributeOperand sao5;
    res = UA_SimpleAttributeOperand_parse(&sao5, sao5_str);
    ck_assert(sao5.browsePathSize == 3);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    UA_SimpleAttributeOperand_clear(&sao5);
} END_TEST

START_TEST(attributeOperandByteStringRoundtrip) {
    const char *inputs[] = {
        "b=Zg==/Path", "b=Zm8=/Path", "b=-___/Path",
        "b=njn8886jnnb=njn44444404n/b=40n"
    };
    for(size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        UA_AttributeOperand operand, decoded;
        UA_String input = UA_STRING((char*)(uintptr_t)inputs[i]);
        UA_StatusCode res = UA_AttributeOperand_parse(&operand, input);
        ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
        UA_String encoded = UA_STRING_NULL;
        res = UA_AttributeOperand_print(&operand, &encoded);
        ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
        res = UA_AttributeOperand_parse(&decoded, encoded);
        ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_AttributeOperand_equal(&operand, &decoded));
        UA_AttributeOperand_clear(&operand);
        UA_AttributeOperand_clear(&decoded);
        UA_String_clear(&encoded);
    }
} END_TEST

START_TEST(attributeOperandLongNodeIdRoundtrip) {
    UA_Byte data[1024];
    memset(data, 'x', sizeof(data));
    UA_AttributeOperand operand;
    UA_AttributeOperand_init(&operand);
    operand.nodeId.identifierType = UA_NODEIDTYPE_BYTESTRING;
    operand.nodeId.identifier.byteString = (UA_ByteString){sizeof(data), data};
    operand.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_String encoded = UA_STRING_NULL;
    UA_StatusCode res = UA_AttributeOperand_print(&operand, &encoded);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    UA_AttributeOperand decoded;
    res = UA_AttributeOperand_parse(&decoded, encoded);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_AttributeOperand_equal(&operand, &decoded));
    UA_AttributeOperand_clear(&decoded);
    UA_String_clear(&encoded);
} END_TEST

START_TEST(printSimpleAttributeOperand) {
    UA_QualifiedName browsePath[2];
    browsePath[0] = UA_QUALIFIEDNAME(1, "Boiler");
    browsePath[1] = UA_QUALIFIEDNAME(0, "Temperature");

    UA_SimpleAttributeOperand sao;
    UA_SimpleAttributeOperand_init(&sao);
    sao.typeDefinitionId = UA_NODEID("ns=1;i=123");
    sao.browsePath = browsePath;
    sao.browsePathSize = 2;
    sao.attributeId = UA_ATTRIBUTEID_BROWSENAME;
    sao.indexRange = UA_STRING("0:5");

    UA_String encoding = UA_STRING_NULL;
    UA_SimpleAttributeOperand_print(&sao, &encoding);
    UA_String expected = UA_STRING("ns=1;i=123/1:Boiler/Temperature#BrowseName[0:5]");
    ck_assert(UA_String_equal(&encoding, &expected));
    UA_String_clear(&encoding);

    UA_SimpleAttributeOperand sao2;
    UA_StatusCode res = UA_SimpleAttributeOperand_parse(&sao2, expected);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_SimpleAttributeOperand_equal(&sao, &sao2));
    UA_SimpleAttributeOperand_clear(&sao2);
} END_TEST

START_TEST(parseDateTime) {
    UA_DateTime dt = UA_DATETIME("2025-05-22T16:33:44Z");
    ck_assert_int_eq(dt, 133924052240000000);
    dt = UA_DATETIME("2025-05-22T16:33:44+02:00");
    ck_assert_int_eq(dt, 133923980240000000);
    dt = UA_DATETIME("2025-05-22T16:33:44-02:00");
    ck_assert_int_eq(dt, 133924124240000000);
} END_TEST

START_TEST(parseQualifiedNameWithSemicolon) {
    UA_QualifiedName value;
    UA_QualifiedName_init(&value);
    value.name = UA_STRING_ALLOC("te;st");
    value.namespaceIndex = 123;

    UA_ByteString encoded;
    UA_ByteString_init(&encoded);
    const UA_StatusCode enc = UA_encodeJson(&value, &UA_TYPES[UA_TYPES_QUALIFIEDNAME], &encoded, NULL);
    ck_assert_uint_eq(enc, UA_STATUSCODE_GOOD);
    UA_String expected_enc = UA_STRING("\"123:te;st\"");
    ck_assert(UA_String_equal(&encoded, &expected_enc));

    UA_QualifiedName decoded;
    UA_QualifiedName_init(&decoded);
    const UA_StatusCode dec = UA_decodeJson(&encoded, &decoded, &UA_TYPES[UA_TYPES_QUALIFIEDNAME], NULL);
    ck_assert_uint_eq(dec, UA_STATUSCODE_GOOD);
    UA_String expected_dec = UA_STRING("te;st");
    ck_assert(UA_String_equal(&decoded.name, &expected_dec));
    ck_assert_uint_eq(decoded.namespaceIndex, 123);

    UA_ByteString_clear(&encoded);
    UA_QualifiedName_clear(&value);
    UA_QualifiedName_clear(&decoded);
} END_TEST

START_TEST(parseQualifiedNameWithNamespaceUri) {
    UA_NamespaceMapping nsMapping;
    memset(&nsMapping, 0, sizeof(UA_NamespaceMapping));
    UA_String uris[3];
    uris[0] = UA_STRING("");
    uris[1] = UA_STRING("http://opcfoundation.org/UA/");
    uris[2] = UA_STRING("urn:test");
    nsMapping.namespaceUris = uris;
    nsMapping.namespaceUrisSize = 3;
    UA_UInt16 remote2local[3] = {0, 2, 1};
    nsMapping.remote2local = remote2local;
    nsMapping.remote2localSize = 3;

    UA_QualifiedName qn;
    UA_StatusCode res = UA_QualifiedName_parseEx(&qn, UA_STRING("urn:test;MyName"), &nsMapping);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(qn.namespaceIndex, 2);
    UA_String expected = UA_STRING("MyName");
    ck_assert(UA_String_equal(&qn.name, &expected));
    UA_QualifiedName_clear(&qn);
} END_TEST

START_TEST(parseQualifiedNameWithNamespaceIndexMapping) {
    UA_NamespaceMapping nsMapping;
    memset(&nsMapping, 0, sizeof(UA_NamespaceMapping));
    UA_UInt16 remote2local[3] = {0, 2, 1};
    nsMapping.remote2local = remote2local;
    nsMapping.remote2localSize = 3;

    UA_QualifiedName qn;
    UA_StatusCode res = UA_QualifiedName_parseEx(&qn, UA_STRING("1:MyName"), &nsMapping);
    ck_assert_int_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(qn.namespaceIndex, 2);
    UA_String expected = UA_STRING("MyName");
    ck_assert(UA_String_equal(&qn.name, &expected));
    UA_QualifiedName_clear(&qn);
} END_TEST

/* The standard form with nsu= and a percent-escaped NamespaceUri */
START_TEST(printParseQualifiedNameNsu) {
    UA_NamespaceMapping nsMapping;
    memset(&nsMapping, 0, sizeof(UA_NamespaceMapping));
    UA_String uris[3];
    uris[0] = UA_STRING("http://opcfoundation.org/UA/");
    uris[1] = UA_STRING("http://widgets.com/schemas/hello");
    uris[2] = UA_STRING("tag:acme.com,2023:schemas:data#off;");
    nsMapping.namespaceUris = uris;
    nsMapping.namespaceUrisSize = 3;

    UA_QualifiedName names[2];
    names[0] = UA_QUALIFIEDNAME(1, "Hello;World");
    names[1] = UA_QUALIFIEDNAME(2, "Boiler2");
    const char *expected[2] = {
        "nsu=http://widgets.com/schemas/hello;Hello;World",
        "nsu=tag:acme.com,2023:schemas:data#off%3b;Boiler2"};
    for(size_t i = 0; i < 2; i++) {
        UA_String str = UA_STRING_NULL;
        UA_StatusCode res = UA_QualifiedName_printEx(&names[i], &str, &nsMapping);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        UA_String exp = UA_STRING((char*)(uintptr_t)expected[i]);
        ck_assert(UA_String_equal(&str, &exp));

        UA_QualifiedName out;
        res = UA_QualifiedName_parseEx(&out, str, &nsMapping);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_QualifiedName_equal(&names[i], &out));
        UA_QualifiedName_clear(&out);
        UA_String_clear(&str);
    }

    /* The entire string becomes the name if the NamespaceUri is unknown */
    UA_QualifiedName unknown = UA_QUALIFIEDNAME(0, "nsu=urn:unknown;Name");
    UA_QualifiedName out;
    UA_StatusCode res = UA_QualifiedName_parseEx(&out, unknown.name, &nsMapping);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_QualifiedName_equal(&unknown, &out));
    UA_QualifiedName_clear(&out);
} END_TEST

/* Names in namespace zero must not look like they have a NamespaceIndex prefix */
START_TEST(printParseQualifiedNameNamespaceZeroPrefix) {
    /* Valid names */
    const char *valid[5] = {"3DVector", "12", ":x", "a:b", "a;b"};
    for(size_t i = 0; i < 5; i++) {
        UA_QualifiedName src = UA_QUALIFIEDNAME(0, (char*)(uintptr_t)valid[i]);
        UA_String str = UA_STRING_NULL;
        UA_StatusCode res = UA_QualifiedName_print(&src, &str);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        UA_QualifiedName out;
        res = UA_QualifiedName_parse(&out, str);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_QualifiedName_equal(&src, &out));
        UA_QualifiedName_clear(&out);
        UA_String_clear(&str);
    }

    /* Invalid names */
    UA_QualifiedName src = UA_QUALIFIEDNAME(0, "800:x");
    UA_String str = UA_STRING_NULL;
    UA_StatusCode res = UA_QualifiedName_print(&src, &str);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADENCODINGERROR);
    UA_QualifiedName out;
    res = UA_QualifiedName_parse(&out, UA_STRING("0:800:x"));
    ck_assert_uint_eq(res, UA_STATUSCODE_BADDECODINGERROR);

    /* The explicit prefix for namespace zero is accepted */
    UA_QualifiedName expected = UA_QUALIFIEDNAME(0, "http://opcfoundation.org/UA/");
    res = UA_QualifiedName_parse(&out, UA_STRING("0:http://opcfoundation.org/UA/"));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_QualifiedName_equal(&expected, &out));
    UA_QualifiedName_clear(&out);
} END_TEST

/* Namespace zero is never mapped. Also if there is no remote2local table. */
START_TEST(parseQualifiedNameNamespaceZeroMapping) {
    UA_NamespaceMapping nsMapping;
    memset(&nsMapping, 0, sizeof(UA_NamespaceMapping));

    UA_QualifiedName qn;
    UA_StatusCode res = UA_QualifiedName_parseEx(&qn, UA_STRING("0:MyName"), &nsMapping);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_QualifiedName expected = UA_QUALIFIEDNAME(0, "MyName");
    ck_assert(UA_QualifiedName_equal(&qn, &expected));
    UA_QualifiedName_clear(&qn);
} END_TEST

int main(void) {
    Suite *s  = suite_create("Test Builtin Type Parsing");
    TCase *tc = tcase_create("test cases");
    tcase_add_test(tc, base64);
    tcase_add_test(tc, parseGuid);
    tcase_add_test(tc, parseNodeIdNumeric);
    tcase_add_test(tc, parseNodeIdNumeric2);
    tcase_add_test(tc, parseNodeIdString);
    tcase_add_test(tc, parseNodeIdGuid);
    tcase_add_test(tc, parseNodeIdGuidFail);
    tcase_add_test(tc, parseNodeIdByteString);
    tcase_add_test(tc, parseExpandedNodeIdInteger);
    tcase_add_test(tc, parseExpandedNodeIdInteger2);
    tcase_add_test(tc, parseExpandedNodeIdIntegerNSU);
    tcase_add_test(tc, parseExpandedNodeIdIntegerFailNSU);
    tcase_add_test(tc, parseExpandedNodeIdIntegerFailNSU2);
    tcase_add_test(tc, parseNamespaceIndexRange);
    tcase_add_test(tc, parseExpandedNodeIdEscapedNSU);
    tcase_add_test(tc, parseExpandedNodeIdBadEscapeNSU);
    tcase_add_test(tc, parseExpandedNodeIdEscapedSVU);
    tcase_add_test(tc, parseRelativePath);
    tcase_add_test(tc, parseRelativePathMalformed);
    tcase_add_test(tc, parseRelativePathWithServer);
    tcase_add_test(tc, parseRelativePathWithServerStringRefType);
    tcase_add_test(tc, parseSimpleAttributeOperand);
    tcase_add_test(tc, printSimpleAttributeOperand);
    tcase_add_test(tc, attributeOperandByteStringRoundtrip);
    tcase_add_test(tc, attributeOperandLongNodeIdRoundtrip);
    tcase_add_test(tc, parseDateTime);
    tcase_add_test(tc, parseQualifiedNameWithSemicolon);
    tcase_add_test(tc, parseQualifiedNameWithNamespaceUri);
    tcase_add_test(tc, parseQualifiedNameWithNamespaceIndexMapping);
    tcase_add_test(tc, printParseQualifiedNameNsu);
    tcase_add_test(tc, printParseQualifiedNameNamespaceZeroPrefix);
    tcase_add_test(tc, parseQualifiedNameNamespaceZeroMapping);
    suite_add_tcase(s, tc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all (sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
