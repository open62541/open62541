/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/types.h>
#include <open62541/util.h>

#include "thread_wrapper.h"

#include <check.h>
#include <stdlib.h>
#include <string.h>

/* Servers and clients draw random numbers on different threads. Every thread
 * has its own generator. */

#define THREADS 4
#define DRAWS 20000

static UA_UInt32 drawn[THREADS][DRAWS];

#ifdef UA_TEST_WRAP_DATETIME_NOW
UA_DateTime __wrap_UA_DateTime_now(void);
UA_DateTime __wrap_UA_DateTime_now(void) {
    return UA_DATETIME_UNIX_EPOCH;
}
#endif

THREAD_CALLBACK_PARAM(drawUnseeded, val) {
    UA_UInt32 *out = *(UA_UInt32 **)val;
    for(size_t i = 0; i < DRAWS; i++)
        out[i] = UA_UInt32_random();
    return 0;
}

#if UA_HAVE_THREAD_LOCAL
THREAD_CALLBACK_PARAM(drawSeeded, val) {
    UA_UInt32 *out = *(UA_UInt32 **)val;
    UA_random_seed_deterministic(42);
    for(size_t i = 0; i < DRAWS; i++)
        out[i] = UA_UInt32_random();
    return 0;
}

/* Draws on other threads do not advance the generator of a seeded thread */
START_TEST(seededThreadKeepsItsSequence) {
    static UA_UInt32 expected[DRAWS];
    UA_random_seed_deterministic(42);
    for(size_t i = 0; i < DRAWS; i++)
        expected[i] = UA_UInt32_random();

    THREAD_HANDLE threads[THREADS];
    UA_UInt32 *outputs[THREADS];
    for(size_t t = 0; t < THREADS; t++) {
        outputs[t] = drawn[t];
        if(t == 0) {
            THREAD_CREATE_PARAM(threads[t], drawSeeded, outputs[t]);
        } else {
            THREAD_CREATE_PARAM(threads[t], drawUnseeded, outputs[t]);
        }
    }
    for(size_t t = 0; t < THREADS; t++)
        THREAD_JOIN(threads[t]);

    ck_assert(memcmp(drawn[0], expected, sizeof(expected)) == 0);
} END_TEST

#endif

/* Each successive thread samples its lazy stream, then reseeds with
 * the same seed. The clock stays fixed on platforms with linker wrapping. */
#define SAMPLE_DRAWS 8
typedef UA_UInt32 StreamSample[SAMPLE_DRAWS];

THREAD_CALLBACK_PARAM(drawThenReseed, val) {
    StreamSample *out = *(StreamSample **)val;
    for(size_t i = 0; i < SAMPLE_DRAWS; i++)
        out[0][i] = UA_UInt32_random();
    UA_random_seed(0);
    for(size_t i = 0; i < SAMPLE_DRAWS; i++)
        out[1][i] = UA_UInt32_random();
    return 0;
}

START_TEST(successiveInitializationsGetDifferentStreams) {
    StreamSample sequences[THREADS * 2];
    for(size_t t = 0; t < THREADS; t++) {
        THREAD_HANDLE thread;
        StreamSample *out = &sequences[2 * t];
        THREAD_CREATE_PARAM(thread, drawThenReseed, out);
        THREAD_JOIN(thread);
    }
    for(size_t a = 0; a < THREADS * 2; a++) {
        for(size_t b = a + 1; b < THREADS * 2; b++)
            ck_assert(memcmp(sequences[a], sequences[b], sizeof(sequences[a])) != 0);
    }
} END_TEST

/* A thread that draws without seeding seeds itself, with a sequence of its
 * own */
START_TEST(unseededThreadsGetDifferentSequences) {
    THREAD_HANDLE threads[THREADS];
    UA_UInt32 *outputs[THREADS];
    for(size_t t = 0; t < THREADS; t++) {
        outputs[t] = drawn[t];
        THREAD_CREATE_PARAM(threads[t], drawUnseeded, outputs[t]);
    }
    for(size_t t = 0; t < THREADS; t++)
        THREAD_JOIN(threads[t]);

    for(size_t a = 0; a < THREADS; a++) {
        for(size_t b = a + 1; b < THREADS; b++)
            ck_assert(memcmp(drawn[a], drawn[b], sizeof(drawn[a])) != 0);
    }
} END_TEST

static Suite *
testSuite_random(void) {
    TCase *tc = tcase_create("Random numbers per thread");
#if UA_HAVE_THREAD_LOCAL
    tcase_add_test(tc, seededThreadKeepsItsSequence);
#endif
    tcase_add_test(tc, unseededThreadsGetDifferentSequences);
    tcase_add_test(tc, successiveInitializationsGetDifferentStreams);
    Suite *s = suite_create("Multithreading: random numbers");
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    Suite *s = testSuite_random();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
