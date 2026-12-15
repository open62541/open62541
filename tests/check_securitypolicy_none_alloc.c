/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/log_stdout.h>
#include <open62541/plugin/securitypolicy_default.h>

#ifdef UA_ENABLE_ENCRYPTION
#include "encryption/certificates.h"
#endif

#include <check.h>
#include <stdlib.h>
#include <string.h>

/* Allocation failure while SecurityPolicy#None loads the local certificate. A
 * single allocation of a given size is made to fail. */

static size_t failCallocNelem;
static UA_Boolean failureTriggered;

static void *
testCalloc(size_t nelem, size_t elsize) {
    if(failCallocNelem > 0 && nelem == failCallocNelem && elsize == 1) {
        failCallocNelem = 0;
        failureTriggered = true;
        return NULL;
    }
    return calloc(nelem, elsize);
}

static void
setup(void) {
    failCallocNelem = 0;
    failureTriggered = false;
    UA_callocSingleton = testCalloc;
}

static void
teardown(void) {
    UA_callocSingleton = calloc;
}

/* Fail the certificate copy, including conversion to DER by a backend. */
START_TEST(noneLocalCertificateOutOfMemory) {
#ifdef UA_ENABLE_ENCRYPTION
    UA_ByteString cert = {CERT_DER_LENGTH, CERT_DER_DATA};
#else
    UA_ByteString cert = UA_STRING("DUMMY CERTIFICATE DUMMY CERTIFICATE");
#endif
    UA_SecurityPolicy sp;
    memset(&sp, 0, sizeof(sp));

    failCallocNelem = cert.length;
    UA_StatusCode res = UA_SecurityPolicy_None(&sp, cert, UA_Log_Stdout);
    ck_assert(failureTriggered);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADOUTOFMEMORY);
    ck_assert_uint_eq(sp.localCertificate.length, 0);
    sp.clear(&sp);
}
END_TEST

#ifdef UA_ENABLE_ENCRYPTION
/* With a crypto backend, a certificate that cannot be parsed is tolerated.
 * #None does not use it cryptographically. */
START_TEST(noneLocalCertificateInvalid) {
    UA_ByteString cert = UA_STRING("DUMMY CERTIFICATE DUMMY CERTIFICATE");
    UA_SecurityPolicy sp;
    memset(&sp, 0, sizeof(sp));

    UA_StatusCode res = UA_SecurityPolicy_None(&sp, cert, UA_Log_Stdout);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&sp.localCertificate, &cert));
    sp.clear(&sp);
}
END_TEST
#endif

static Suite *
testSuite(void) {
    Suite *s = suite_create("SecurityPolicy None");
    TCase *tc = tcase_create("Local certificate");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, noneLocalCertificateOutOfMemory);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc, noneLocalCertificateInvalid);
#endif
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    Suite *s = testSuite();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
