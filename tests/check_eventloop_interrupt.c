/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/eventloop.h>
#include <open62541/plugin/log_stdout.h>
#include "open62541/types.h"
#include "open62541/types_generated.h"

#include "testing_clock.h"

#include <signal.h>
#include <stdlib.h>
#include <check.h>

#ifdef UA_ARCHITECTURE_WIN32
# define TESTSIG SIGINT
# define UA_TEST_EVENTLOOP_NEW UA_EventLoop_new_WIN32
# define UA_TEST_INTERRUPT_MANAGER_NEW UA_InterruptManager_new_WIN32
#else
# define TESTSIG SIGUSR1
# define UA_TEST_EVENTLOOP_NEW UA_EventLoop_new_POSIX
# define UA_TEST_INTERRUPT_MANAGER_NEW UA_InterruptManager_new_POSIX
#endif

static unsigned counter = 0;

static void
interruptCallback(UA_InterruptManager *im,
                  uintptr_t interruptHandle, void *interruptContext,
                  const UA_KeyValueMap *instanceInfos) {
    counter++;
}

START_TEST(catchInterrupt) {
    UA_EventLoop *el = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    UA_InterruptManager *im = UA_TEST_INTERRUPT_MANAGER_NEW(UA_STRING("im1"));
    el->registerEventSource(el, &im->eventSource);

    im->registerInterrupt(im, TESTSIG, &UA_KEYVALUEMAP_NULL, interruptCallback, NULL);
    el->start(el);

    /* Send signal to self*/
    raise(TESTSIG);
    while(counter < 1)
        ck_assert_uint_eq(el->run(el, 10), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(counter, 1);

    /* Send signal to self*/
    raise(TESTSIG);
    while(counter < 2)
        ck_assert_uint_eq(el->run(el, 10), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(counter, 2);

    /* Stop the EventLoop */
    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    el->free(el);
    el = NULL;
} END_TEST

START_TEST(registerDuplicate) {
    UA_EventLoop *el = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    UA_InterruptManager *im = UA_TEST_INTERRUPT_MANAGER_NEW(UA_STRING("im1"));
    el->registerEventSource(el, &im->eventSource);

    el->start(el);

    UA_StatusCode res =
        im->registerInterrupt(im, TESTSIG, &UA_KEYVALUEMAP_NULL, interruptCallback, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    /* Registering the same signal twice must fail */
    res = im->registerInterrupt(im, TESTSIG, &UA_KEYVALUEMAP_NULL, interruptCallback, NULL);
    ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);

    /* Stop the EventLoop */
    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    el->free(el);
    el = NULL;
} END_TEST

START_TEST(multipleInterruptManagers) {
    counter = 0;

    UA_EventLoop *el1 = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    UA_EventLoop *el2 = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    ck_assert_ptr_ne(el1, NULL);
    ck_assert_ptr_ne(el2, NULL);

    UA_InterruptManager *im1 = UA_TEST_INTERRUPT_MANAGER_NEW(UA_STRING("im1"));
    UA_InterruptManager *im2 = UA_TEST_INTERRUPT_MANAGER_NEW(UA_STRING("im2"));
    ck_assert_ptr_ne(im1, NULL);
    ck_assert_ptr_ne(im2, NULL);

    el1->registerEventSource(el1, &im1->eventSource);
    el2->registerEventSource(el2, &im2->eventSource);

    UA_StatusCode res1 =
        im1->registerInterrupt(im1, TESTSIG, &UA_KEYVALUEMAP_NULL, interruptCallback, NULL);
    UA_StatusCode res2 =
        im2->registerInterrupt(im2, TESTSIG, &UA_KEYVALUEMAP_NULL, interruptCallback, NULL);
    ck_assert_uint_eq(res1, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(res2, UA_STATUSCODE_GOOD);

    el1->start(el1);
    el2->start(el2);

    raise(TESTSIG);

    while(counter < 2) {
        ck_assert_uint_eq(el1->run(el1, 1), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(el2->run(el2, 1), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(counter, 2);

    el2->stop(el2);
    while(el2->state != UA_EVENTLOOPSTATE_STOPPED) {
        UA_DateTime next = el2->run(el2, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    el2->free(el2);

    el1->stop(el1);
    while(el1->state != UA_EVENTLOOPSTATE_STOPPED) {
        UA_DateTime next = el1->run(el1, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    el1->free(el1);
} END_TEST

int main(void) {
    Suite *s  = suite_create("Test EventLoop Interrupts");
    TCase *tc = tcase_create("test cases");
    tcase_add_test(tc, catchInterrupt);
    tcase_add_test(tc, registerDuplicate);
    tcase_add_test(tc, multipleInterruptManagers);
    suite_add_tcase(s, tc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all (sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
