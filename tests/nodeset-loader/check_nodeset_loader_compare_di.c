/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server.h>
#include "nodeset_loader_test.h"
#include <open62541/types.h>
#include <stdlib.h>

#include "check.h"
#include "tests/namespace_nodesetloader_di_generated.h"
#include "testing_clock.h"
#include "test_helpers.h"

#ifndef UA_TYPES_NODESETLOADER_DI_IS_CONST
#error "DI types must be const to check compatibility with the runtime loader"
#endif

UA_Server *server = NULL;

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_Server_run_startup(server);
}
static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(Server_compareDiNodeset) {
    UA_StatusCode retVal = loadNodesetFile(server,
        OPEN62541_NODESET_DIR "DI/Opc.Ua.Di.NodeSet2.xml", NULL);
    ck_assert(UA_StatusCode_isGood(retVal));

    /* The generated array is const with the DI namespace index pinned at
     * generation time (NAMESPACE_MAP in CMakeLists.txt). The nodeset loader
     * must have registered DI at exactly that index for the NodeIds to be
     * comparable without patching the array. */
    UA_UInt16 nsIndex = UA_Server_addNamespace(server, "http://opcfoundation.org/UA/DI/");
    ck_assert_uint_eq(nsIndex, UA_TYPES_NODESETLOADER_DI[0].typeId.namespaceIndex);

    for(int i = 0; i < UA_TYPES_NODESETLOADER_DI_COUNT; ++i) {
        const UA_DataType *compiledType = &UA_TYPES_NODESETLOADER_DI[i];
        const UA_DataType *loadedType = UA_Server_findDataType(server, &compiledType->typeId);

        ck_assert(loadedType != NULL);
        ck_assert(UA_NodeId_equal(&compiledType->binaryEncodingId,
                                  &loadedType->binaryEncodingId));
        ck_assert(UA_NodeId_equal(&compiledType->xmlEncodingId,
                                  &loadedType->xmlEncodingId));
        ck_assert_uint_eq(compiledType->typeKind, loadedType->typeKind);
        ck_assert_uint_eq(compiledType->membersSize, loadedType->membersSize);
        ck_assert_uint_eq(compiledType->memSize, loadedType->memSize);
        ck_assert(compiledType->overlayable == loadedType->overlayable);
        ck_assert(compiledType->pointerFree == loadedType->pointerFree);
        ck_assert(!strcmp(compiledType->typeName, loadedType->typeName));

        for(int j = 0; j < compiledType->membersSize; ++j) {
            const UA_DataTypeMember *compMember = &compiledType->members[j];
            const UA_DataTypeMember *loadMember = &loadedType->members[j];

            ck_assert(compMember->isArray == loadMember->isArray);
            if(compiledType->typeKind != UA_DATATYPEKIND_ENUM)
                ck_assert(UA_NodeId_equal(&compMember->memberType->typeId,
                                          &loadMember->memberType->typeId));
            ck_assert(compMember->padding == loadMember->padding);
            ck_assert(compMember->isOptional == loadMember->isOptional);
        }
    }
}
END_TEST

START_TEST(Server_loadWithConstTypes) {
    UA_StatusCode retVal = namespace_nodesetloader_di_generated(server, false);
    ck_assert_uint_eq(retVal, UA_STATUSCODE_GOOD);

    /* The loader must reuse the registered const definitions and still be
     * able to add owned, mutable definitions alongside them. */
    retVal = loadNodesetFile(server,
        OPEN62541_NODESET_DIR "DI/Opc.Ua.Di.NodeSet2.xml", NULL);
    ck_assert_uint_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = loadNodesetFile(server,
        OPEN62541_TESTNODESET_DIR "datatype_edge_cases.xml", NULL);
    ck_assert_uint_eq(retVal, UA_STATUSCODE_GOOD);

    for(size_t i = 0; i < UA_TYPES_NODESETLOADER_DI_COUNT; i++) {
        const UA_DataType *type = &UA_TYPES_NODESETLOADER_DI[i];
        ck_assert_ptr_eq(UA_Server_findDataType(server, &type->typeId), type);
    }

    UA_UInt16 nsIndex = 0;
    retVal = UA_Server_getNamespaceByName(server,
        UA_STRING("http://open62541.org/test/datatype-edge-cases/"), &nsIndex);
    ck_assert_uint_eq(retVal, UA_STATUSCODE_GOOD);
    UA_NodeId recursiveId = UA_NODEID_NUMERIC((UA_UInt16)nsIndex, 9001);
    const UA_DataType *recursive = UA_Server_findDataType(server, &recursiveId);
    ck_assert_ptr_nonnull(recursive);
    ck_assert_uint_eq(recursive->membersSize, 1);
    ck_assert(recursive->members[0].isArray);
    ck_assert_ptr_eq(recursive->members[0].memberType, recursive);
}
END_TEST

static Suite* testSuite_Client(void) {
    Suite *s = suite_create("Server Nodeset Loader");
    TCase *tc_server = tcase_create("Compare DI Nodeset");
    tcase_add_checked_fixture(tc_server, setup, teardown);
    tcase_add_test(tc_server, Server_compareDiNodeset);
    tcase_add_test(tc_server, Server_loadWithConstTypes);
    suite_add_tcase(s, tc_server);
    return s;
}

int main(void) {
    Suite *s = testSuite_Client();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
