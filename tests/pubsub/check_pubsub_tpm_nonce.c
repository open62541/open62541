/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "crypto/pkcs11/ua_pubsub_tpm_nonce.h"

#include <check.h>
#include <stdlib.h>
#include <string.h>

START_TEST(tpmNonceStorageUsesWireWidthsWithoutOverwritingGuards) {
    struct {
        UA_Byte before[8];
        UA_PubSubTpmNonceState state;
        UA_Byte after[8];
    } guarded;
    memset(&guarded, 0xa5, sizeof(guarded));

    ck_assert_uint_eq(sizeof(guarded.state.keyNonce),
                      UA_PUBSUB_TPM_KEY_NONCE_LENGTH);
    ck_assert_uint_eq(sizeof(guarded.state.messageNonce),
                      UA_PUBSUB_TPM_MESSAGE_NONCE_LENGTH);

    UA_Byte keyData[] = {0x10, 0x11, 0x12, 0x13};
    UA_Byte messageData[] = {0x20, 0x21, 0x22, 0x23,
                             0x24, 0x25, 0x26, 0x27};
    UA_ByteString key = {sizeof(keyData), keyData};
    UA_ByteString message = {sizeof(messageData), messageData};
    UA_PubSubTpmNonceState_setKeyNonce(&guarded.state, &key);
    ck_assert_uint_eq(UA_PubSubTpmNonceState_setMessageNonce(
                          &guarded.state, &message),
                      UA_STATUSCODE_GOOD);

    UA_Byte expectedGuard[8];
    memset(expectedGuard, 0xa5, sizeof(expectedGuard));
    ck_assert(memcmp(guarded.before, expectedGuard, sizeof(expectedGuard)) == 0);
    ck_assert(memcmp(guarded.after, expectedGuard, sizeof(expectedGuard)) == 0);

    UA_Byte counterBlock[16];
    UA_PubSubTpmNonceState_buildCounterBlock(&guarded.state, counterBlock);
    ck_assert(memcmp(counterBlock, keyData, sizeof(keyData)) == 0);
    ck_assert(memcmp(counterBlock + sizeof(keyData), messageData,
                     sizeof(messageData)) == 0);
    UA_Byte zeroCounter[4] = {0};
    ck_assert(memcmp(counterBlock + 12, zeroCounter, sizeof(zeroCounter)) == 0);

    UA_ByteString shortMessage = {sizeof(messageData) - 1, messageData};
    ck_assert_uint_eq(UA_PubSubTpmNonceState_setMessageNonce(
                          &guarded.state, &shortMessage),
                      UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert(memcmp(guarded.after, expectedGuard, sizeof(expectedGuard)) == 0);
} END_TEST

int
main(void) {
    Suite *suite = suite_create("PubSub TPM nonce storage");
    TCase *testCase = tcase_create("nonce widths");
    tcase_add_test(testCase,
                   tpmNonceStorageUsesWireWidthsWithoutOverwritingGuards);
    suite_add_tcase(suite, testCase);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
