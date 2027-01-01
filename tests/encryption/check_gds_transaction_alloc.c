/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/server_config_default.h>

#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "gds_receiver_internal.h"
#include "test_helpers.h"
#include "certificates.h"

#ifdef UA_ENABLE_MALLOC_SINGLETON

/* Allocation failures while a GDS transaction creates its copy of a
 * CertificateGroup. Each allocation of the call is made to fail once. */

static UA_Server *server;
static size_t allocationIndex;
static size_t failingAllocation;
static long liveAllocations;

static void *
testMalloc(size_t size) {
    if(allocationIndex++ == failingAllocation)
        return NULL;
    void *p = malloc(size);
    if(p)
        liveAllocations++;
    return p;
}

static void *
testCalloc(size_t count, size_t size) {
    if(allocationIndex++ == failingAllocation)
        return NULL;
    void *p = calloc(count, size);
    if(p)
        liveAllocations++;
    return p;
}

static void *
testRealloc(void *ptr, size_t size) {
    if(allocationIndex++ == failingAllocation)
        return NULL;
    UA_Boolean isNew = (ptr == NULL);
    void *p = realloc(ptr, size);
    if(p && isNew)
        liveAllocations++;
    return p;
}

static void
testFree(void *ptr) {
    if(ptr)
        liveAllocations--;
    free(ptr);
}

static void
setup(void) {
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          &certificate, 1,
                                                          NULL, 0, NULL, 0);
    ck_assert(server != NULL);

    allocationIndex = 0;
    failingAllocation = (size_t)-1;
    UA_mallocSingleton = testMalloc;
    UA_callocSingleton = testCalloc;
    UA_reallocSingleton = testRealloc;
    UA_freeSingleton = testFree;
}

static void
teardown(void) {
    UA_mallocSingleton = malloc;
    UA_callocSingleton = calloc;
    UA_reallocSingleton = realloc;
    UA_freeSingleton = free;
    UA_Server_delete(server);
}

/* Returns the number of allocations of the call */
static size_t
createTransactionCertGroup(size_t failure) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_GDSCertificateGroupInfo info;
    memset(&info, 0, sizeof(info));
    info.hasTrustList = true;
    info.certGroup = &config->secureChannelPKI;
    info.maxTrustListSize = config->maxTrustListSize;

    const UA_NodeId configurationId = UA_NS0ID(SERVERCONFIGURATION);
    UA_GDSTransaction transaction;
    memset(&transaction, 0, sizeof(transaction));
    UA_StatusCode res =
        UA_GDSTransaction_init(&transaction, UA_NODEID_NULL, &configurationId);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    long before = liveAllocations;
    allocationIndex = 0;
    failingAllocation = failure;
    UA_CertificateGroup *group = UA_GDSTransaction_getCertificateGroup(
        &transaction, server, &info.certGroup->certificateGroupId, &info);
    failingAllocation = (size_t)-1;
    size_t allocations = allocationIndex;

    /* A returned group is initialized. A failed one is not kept in the
     * transaction. */
    if(failure == (size_t)-1)
        ck_assert_ptr_ne(group, NULL);
    if(group) {
        ck_assert_uint_eq(transaction.certGroupSize, 1);
        ck_assert_ptr_ne(group->context, NULL);
        ck_assert(group->clear != NULL);
    } else {
        ck_assert_uint_eq(transaction.certGroupSize, 0);
    }

    UA_GDSTransaction_clear(&transaction);
    ck_assert_int_eq(liveAllocations, before);
    return allocations;
}

START_TEST(transactionCertGroupAllocationFailure) {
    /* Without failure the call returns the group */
    size_t allocations = createTransactionCertGroup((size_t)-1);
    ck_assert_uint_gt(allocations, 0);

    /* Every single allocation of the call fails once */
    for(size_t i = 0; i < allocations; i++)
        createTransactionCertGroup(i);
}
END_TEST

#endif /* UA_ENABLE_MALLOC_SINGLETON */

static Suite *
testSuite(void) {
    Suite *s = suite_create("GDS transaction allocation failures");
#ifdef UA_ENABLE_MALLOC_SINGLETON
    TCase *tc = tcase_create("CertGroup");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, transactionCertGroupAllocationFailure);
    suite_add_tcase(s, tc);
#endif
    return s;
}

int
main(void) {
    Suite *s = testSuite();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
