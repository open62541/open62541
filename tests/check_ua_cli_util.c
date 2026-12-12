/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "ua_cli_util.h"

#include <check.h>
#include <stdlib.h>
#include <string.h>

START_TEST(nodeClassNamesAcceptOnlySingleValidClasses) {
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_OBJECT), "Object       ");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_VARIABLE), "Variable     ");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_METHOD), "Method       ");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_OBJECTTYPE), "ObjectType   ");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_VARIABLETYPE), "VariableType ");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_REFERENCETYPE), "ReferenceType");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_DATATYPE), "DataType     ");
    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_VIEW), "View         ");

    ck_assert_str_eq(uaCliNodeClassName(UA_NODECLASS_UNSPECIFIED),
                     "Unspecified  ");
    ck_assert_str_eq(uaCliNodeClassName(
                         (UA_NodeClass)(UA_NODECLASS_OBJECT |
                                        UA_NODECLASS_VARIABLE)),
                     "Unspecified  ");
    ck_assert_str_eq(uaCliNodeClassName((UA_NodeClass)0x40000000),
                     "Unspecified  ");
} END_TEST

int
main(void) {
    Suite *suite = suite_create("ua-cli utilities");
    TCase *testCase = tcase_create("NodeClass names");
    tcase_add_test(testCase, nodeClassNamesAcceptOnlySingleValidClasses);
    suite_add_tcase(suite, testCase);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
