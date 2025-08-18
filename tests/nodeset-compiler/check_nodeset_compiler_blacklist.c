/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server.h>
#include <open62541/types.h>

#include "check.h"
#include "test_helpers.h"
#include "tests/namespace_tests_di_generated.h"
#include "tests/namespace_tests_ia_generated.h"
#include "tests/namespace_tests_machinery_blacklist_generated.h"
#include <stdlib.h>

UA_Server *server = NULL;

static void setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(server, NULL);
}

static void teardown(void) {
    UA_Server_delete(server);
}

/* machinery_blacklist.txt removes the Machines folder (i=1001) */
START_TEST(Server_blacklistedNodeRemoved) {
    ck_assert_uint_eq(namespace_tests_di_generated(server, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(namespace_tests_ia_generated(server, true), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(namespace_tests_machinery_blacklist_generated(server, true), UA_STATUSCODE_GOOD);

    size_t nsIndex = 0;
    UA_StatusCode retval = UA_Server_getNamespaceByName(server,
        UA_STRING("http://opcfoundation.org/UA/Machinery/"), &nsIndex);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeClass nodeClass;
    retval = UA_Server_readNodeClass(server,
        UA_NODEID_NUMERIC((UA_UInt16)nsIndex, 1001), &nodeClass);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNODEIDUNKNOWN);

    /* The namespace metadata object of Machinery is not blacklisted */
    retval = UA_Server_readNodeClass(server,
        UA_NODEID_NUMERIC((UA_UInt16)nsIndex, 5001), &nodeClass);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

static Suite* testSuite_Client(void) {
    Suite *s = suite_create("Server Nodeset Compiler");
    TCase *tc_server = tcase_create("Server DI and Machinery nodeset with blacklist");
    tcase_add_unchecked_fixture(tc_server, setup, teardown);
    tcase_add_test(tc_server, Server_blacklistedNodeRemoved);
    suite_add_tcase(s, tc_server);
    return s;
}

int main(void) {
    Suite *s = testSuite_Client();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
