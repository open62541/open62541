/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "pubsub_publisher_fixture.h"

static UA_NodeId
pushTargetSession(UA_Byte access) {
    ck_assert_uint_eq(UA_Server_writeAccessLevel(server, targetId, access), UA_STATUSCODE_GOOD);
    UA_NodeId session = newSession();
    ck_assert_uint_eq(UA_Server_pushSession(server, &session), UA_STATUSCODE_GOOD);
    return session;
}

START_TEST(ReaderStatusInUserSession) {
    /* A method caller can write values but cannot set their status directly. */
    UA_NodeId session = pushTargetSession(UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE);
    UA_DataValue dv;
    UA_DataValue_init(&dv);
    dv.hasStatus = true;
    dv.status = _i == 0 ? UA_STATUSCODE_BADOUTOFSERVICE : UA_STATUSCODE_BADNOCOMMUNICATION;
    ck_assert_uint_eq(UA_Server_writeDataValue(server, targetId, dv),
                      UA_STATUSCODE_BADWRITENOTSUPPORTED);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);

    /* The reader generates its own quality in the same session. */
    UA_PubSubState state = _i == 0 ? UA_PUBSUBSTATE_DISABLED : UA_PUBSUBSTATE_ERROR;
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader, state,
                                                       UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    assertTarget(false, 0, dv.status);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
} END_TEST

static UA_Byte
readOnlyAccess(UA_Server *s, UA_AccessControl *ac, const UA_NodeId *sessionId,
               void *sessionContext, const UA_NodeId *nodeId, void *nodeContext) {
    return UA_ACCESSLEVELMASK_READ;
}

START_TEST(ReaderFallbackRequiresWriteAccess) {
    UA_Byte access = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_StatusCode expected = UA_STATUSCODE_BADUSERACCESSDENIED;
    if(_i == 0) {
        access = UA_ACCESSLEVELMASK_READ;
    } else if(_i == 1) {
        UA_Server_getConfig(server)->accessControl.getUserAccessLevel = readOnlyAccess;
    } else {
        /* An override carrying a value and status still requires StatusWrite. */
        setMode(2);
        expected = UA_STATUSCODE_BADWRITENOTSUPPORTED;
    }
    UA_NodeId session = pushTargetSession(access);
    lockServer(server);
    UA_StatusCode res = UA_DataSetReader_setPubSubState(getPSM(server), reader,
        UA_PUBSUBSTATE_DISABLED, UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(res, expected);
    assertTarget(true, 123, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popSession(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_closeSession(server, &session), UA_STATUSCODE_GOOD);
} END_TEST

int main(void) {
    Suite *suite = suite_create("PubSub sessions");
    TCase *tc = tcase_create("Sessions");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, ReaderStatusInUserSession, 0, 2);
    tcase_add_loop_test(tc, ReaderFallbackRequiresWriteAccess, 0, 3);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
