/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "nodeset_loader_test.h"

#include <check.h>

static UA_Server *server;
static UA_UInt16 namespaceIndex;

static void
setup(void) {
    server = UA_Server_new();
    ck_assert_ptr_nonnull(server);
    UA_StatusCode res = UA_ServerConfig_setDefault(UA_Server_getConfig(server));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    res = loadNodesetFile(server, OPEN62541_TESTNODESET_DIR "datatype_edge_cases.xml", NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    size_t index = 0;
    res = UA_Server_getNamespaceByName(
        server, UA_STRING("http://open62541.org/test/datatype-edge-cases/"), &index);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_le(index, UA_UINT16_MAX);
    namespaceIndex = (UA_UInt16)index;
}

static void
teardown(void) {
    UA_Server_delete(server);
}

static const UA_DataType *
findType(UA_UInt32 numericId) {
    UA_NodeId id = UA_NODEID_NUMERIC(namespaceIndex, numericId);
    return UA_Server_findDataType(server, &id);
}

START_TEST(resolveEncodingDirections) {
    const UA_DataType *forward = findType(8001);
    ck_assert_ptr_nonnull(forward);
    UA_NodeId forwardBinary = UA_NODEID_NUMERIC(namespaceIndex, 8002);
    ck_assert(UA_NodeId_equal(&forward->binaryEncodingId, &forwardBinary));

    const UA_DataType *inverse = findType(8101);
    ck_assert_ptr_nonnull(inverse);
    UA_NodeId inverseBinary = UA_NODEID_NUMERIC(namespaceIndex, 8102);
    ck_assert(UA_NodeId_equal(&inverse->binaryEncodingId, &inverseBinary));
    UA_NodeId inverseXml = UA_NODEID_NUMERIC(namespaceIndex, 8103);
    ck_assert(UA_NodeId_equal(&inverse->xmlEncodingId, &inverseXml));
}
END_TEST

START_TEST(importEmptyStructures) {
    const UA_DataType *emptyBase = findType(6001);
    ck_assert_ptr_nonnull(emptyBase);
    ck_assert_uint_eq(emptyBase->typeKind, UA_DATATYPEKIND_STRUCTURE);
    ck_assert_uint_eq(emptyBase->membersSize, 0);

    const UA_DataType *emptyDerived = findType(6002);
    ck_assert_ptr_nonnull(emptyDerived);
    ck_assert_uint_eq(emptyDerived->typeKind, UA_DATATYPEKIND_STRUCTURE);
    ck_assert_uint_eq(emptyDerived->membersSize, 0);

    const UA_DataType *nonEmpty = findType(6003);
    ck_assert_ptr_nonnull(nonEmpty);
    ck_assert_uint_eq(nonEmpty->typeKind, UA_DATATYPEKIND_STRUCTURE);
    ck_assert_uint_eq(nonEmpty->membersSize, 1);
    ck_assert_ptr_eq(nonEmpty->members[0].memberType, &UA_TYPES[UA_TYPES_UINT32]);
}
END_TEST

START_TEST(importFlattenedInheritance) {
    struct GrandchildRecord {
        UA_UInt32 identifier;
        UA_Double measurement;
        UA_String label;
    };
    const UA_DataType *base = findType(6011);
    const UA_DataType *child = findType(6012);
    const UA_DataType *grandchild = findType(6013);
    ck_assert_ptr_nonnull(base);
    ck_assert_ptr_nonnull(child);
    ck_assert_ptr_nonnull(grandchild);
    ck_assert_uint_eq(base->membersSize, 1);
    ck_assert_uint_eq(child->membersSize, 2);
    ck_assert_uint_eq(grandchild->membersSize, 3);
    ck_assert_uint_eq(grandchild->memSize, sizeof(struct GrandchildRecord));
    ck_assert_ptr_eq(grandchild->members[0].memberType, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_ptr_eq(grandchild->members[1].memberType, &UA_TYPES[UA_TYPES_DOUBLE]);
    ck_assert_ptr_eq(grandchild->members[2].memberType, &UA_TYPES[UA_TYPES_STRING]);

    /* The standard description includes the complete flattened field list. */
    UA_ExtensionObject description;
    UA_StatusCode res = UA_DataType_toDescription(grandchild, &description);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_StructureDescription *sd =
        (UA_StructureDescription*)description.content.decoded.data;
    sd->structureDefinition.baseDataType = child->typeId;
    UA_DataType reconstructed;
    res = UA_DataType_fromDescription(&reconstructed, &description,
                                      UA_Server_getDataTypes(server));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(reconstructed.membersSize, 3);
    ck_assert_uint_eq(reconstructed.memSize, grandchild->memSize);
    UA_DataType_clear(&reconstructed);
    UA_ExtensionObject_clear(&description);
} END_TEST

#ifdef UA_ENABLE_TYPEDESCRIPTION
/* The first Description of a Field is kept, also for inherited fields. The
 * DataTypeDefinition attribute returns it. */
START_TEST(importFieldDescriptions) {
    const UA_DataType *grandchild = findType(6013);
    ck_assert_ptr_nonnull(grandchild);
    ck_assert_uint_eq(grandchild->membersSize, 3);
    ck_assert_str_eq(grandchild->members[0].description, "The record identifier");
    ck_assert_str_eq(grandchild->members[1].description, "The measured value");
    ck_assert_ptr_null(grandchild->members[2].description);

    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(namespaceIndex, 6013);
    rvi.attributeId = UA_ATTRIBUTEID_DATATYPEDEFINITION;
    UA_DataValue dv = UA_Server_read(server, &rvi, UA_TIMESTAMPSTORETURN_NEITHER);
    ck_assert_uint_eq(dv.status, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&dv.value, &UA_TYPES[UA_TYPES_STRUCTUREDEFINITION]));
    const UA_StructureDefinition *sd = (const UA_StructureDefinition*)dv.value.data;
    ck_assert_uint_eq(sd->fieldsSize, 3);
    UA_String identifier = UA_STRING("The record identifier");
    UA_String measurement = UA_STRING("The measured value");
    ck_assert(UA_String_equal(&sd->fields[0].description.text, &identifier));
    ck_assert(UA_String_equal(&sd->fields[1].description.text, &measurement));
    ck_assert_uint_eq(sd->fields[2].description.text.length, 0);
    UA_DataValue_clear(&dv);
} END_TEST
#endif

START_TEST(resolveOpaqueSubtypeAncestors) {
    const UA_DataType *picture = findType(3001);
    ck_assert_ptr_nonnull(picture);
    ck_assert_uint_eq(picture->typeKind, UA_DATATYPEKIND_BYTESTRING);

    const UA_DataType *abstractByteString = findType(3002);
    ck_assert_ptr_nonnull(abstractByteString);
    ck_assert_uint_eq(abstractByteString->typeKind, UA_DATATYPEKIND_BYTESTRING);

    const UA_DataType *concreteByteString = findType(3003);
    ck_assert_ptr_nonnull(concreteByteString);
    ck_assert_uint_eq(concreteByteString->typeKind, UA_DATATYPEKIND_BYTESTRING);

    const UA_DataType *customVariant = findType(3004);
    ck_assert_ptr_nonnull(customVariant);
    ck_assert_uint_eq(customVariant->typeKind, UA_DATATYPEKIND_VARIANT);
}
END_TEST

START_TEST(importPolymorphicAndRecursiveFields) {
    /* AllowSubTypes: a Variant for BaseDataType, an ExtensionObject for the
     * UserIdentityToken structure (Part 6 v1.05, F.13) */
    const UA_DataType *polymorphic = findType(7001);
    ck_assert_ptr_nonnull(polymorphic);
    ck_assert_uint_eq(polymorphic->membersSize, 3);
    ck_assert_ptr_eq(polymorphic->members[0].memberType, &UA_TYPES[UA_TYPES_VARIANT]);
    ck_assert_ptr_eq(polymorphic->members[1].memberType, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_ptr_eq(polymorphic->members[2].memberType,
                     &UA_TYPES[UA_TYPES_EXTENSIONOBJECT]);

    const UA_DataType *recursive = findType(9001);
    ck_assert_ptr_nonnull(recursive);
    ck_assert_uint_eq(recursive->membersSize, 1);
    ck_assert(recursive->members[0].isArray);
    ck_assert_ptr_eq(recursive->members[0].memberType, recursive);
}
END_TEST

START_TEST(rejectMatrixFields) {
    /* The DataType node exists, but no UA_DataType is registered for it */
    UA_NodeClass nodeClass;
    UA_StatusCode res =
        UA_Server_readNodeClass(server, UA_NODEID_NUMERIC(namespaceIndex, 7101), &nodeClass);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(findType(7101));
}
END_TEST

static void
assertUnionValue(UA_UInt32 nodeId, UA_UInt32 expectedSelection,
                 const void *expectedValue, const UA_DataType *expectedType) {
    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode res =
        UA_Server_readValue(server, UA_NODEID_NUMERIC(namespaceIndex, nodeId), &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    const UA_DataType *unionType = findType(9101);
    ck_assert_ptr_nonnull(unionType);
    ck_assert_ptr_eq(value.type, unionType);
    ck_assert(UA_Variant_isScalar(&value));

    UA_UInt32 selection = *(const UA_UInt32 *)value.data;
    ck_assert_uint_eq(selection, expectedSelection);
    ck_assert_uint_le(selection, unionType->membersSize);
    const UA_DataTypeMember *member = &unionType->members[selection - 1];
    ck_assert_ptr_eq(member->memberType, expectedType);
    ck_assert(UA_order((const UA_Byte *)value.data + member->padding, expectedValue,
                       expectedType) == UA_ORDER_EQ);
    UA_Variant_clear(&value);
}

START_TEST(readImportedUnionValues) {
    const UA_UInt32 x = 70000;
    assertUnionValue(9201, 1, &x, &UA_TYPES[UA_TYPES_UINT32]);

    const UA_Int32 y = -1000;
    assertUnionValue(9202, 2, &y, &UA_TYPES[UA_TYPES_INT32]);
}
END_TEST

static Suite *
testSuite(void) {
    Suite *suite = suite_create("NodeSet loader DataTypes");
    TCase *testCase = tcase_create("DataType edge cases");
    tcase_add_unchecked_fixture(testCase, setup, teardown);
    tcase_add_test(testCase, resolveEncodingDirections);
    tcase_add_test(testCase, importEmptyStructures);
    tcase_add_test(testCase, importFlattenedInheritance);
#ifdef UA_ENABLE_TYPEDESCRIPTION
    tcase_add_test(testCase, importFieldDescriptions);
#endif
    tcase_add_test(testCase, resolveOpaqueSubtypeAncestors);
    tcase_add_test(testCase, importPolymorphicAndRecursiveFields);
    tcase_add_test(testCase, rejectMatrixFields);
    tcase_add_test(testCase, readImportedUnionValues);
    suite_add_tcase(suite, testCase);
    return suite;
}

int
main(void) {
    Suite *suite = testSuite();
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
