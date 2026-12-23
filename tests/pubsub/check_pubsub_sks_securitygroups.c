/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>

#include "test_helpers.h"
#include "ua_pubsub_keystorage.h"
#include "ua_pubsub_internal.h"
#include "ua_server_internal.h"

#include <check.h>
#include <stdlib.h>
#include <testing_clock.h>

#include "../encryption/certificates.h"
#include "thread_wrapper.h"

UA_Server *server = NULL;
UA_Boolean running;

static void
securityGroup_setup(void) {
    server = UA_Server_newForUnitTest();
    UA_ServerConfig *config = UA_Server_getConfig(server);
    /* Instantiate the PubSub SecurityPolicy */
    config->pubSubConfig.securityPolicies =
        (UA_PubSubSecurityPolicy *)UA_calloc(2, sizeof(UA_PubSubSecurityPolicy));
    config->pubSubConfig.securityPoliciesSize = 2;
    UA_PubSubSecurityPolicy_Aes128Ctr(&config->pubSubConfig.securityPolicies[0],
                                      config->logging);
    UA_PubSubSecurityPolicy_Aes256Ctr(&config->pubSubConfig.securityPolicies[1],
                                      config->logging);

    UA_Server_run_startup(server);
}

static void
securityGroup_teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(AddSecurityGroupWithNullConfig) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), NULL,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST

START_TEST(AddSecurityGroupWithInvalidKeyLifeTime) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 0;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), &config,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST

START_TEST(AddSecurityGroupWithInvalidSecurityGroupName) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING_NULL;
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), &config,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST

START_TEST(AddSecurityGroupWithInvalidPolicy) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri = UA_STRING_NULL;
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), &config,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);

    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#InvalidPolicy");
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), &config,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
}
END_TEST

START_TEST(AddSecurityGroupWithInvalidSecurityGroupFolderNodeId) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;
    retval =
        UA_Server_addSecurityGroup(server, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                                   &config, &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADPARENTNODEIDINVALID);
    lockServer(server);
    ck_assert_ptr_null(UA_PubSubKeyStorage_find(
        getPSM(server), config.securityGroupName));
    ck_assert(TAILQ_EMPTY(&getPSM(server)->securityGroups));
    unlockServer(server);
    UA_fakeSleep(config.keyLifeTime + 1);
    UA_Server_run_iterate(server, false);
}
END_TEST

START_TEST(FailedSecurityGroupCreationPreservesSharedKeyStorage) {
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(config));
    config.keyLifeTime = 2000;
    config.securityPolicyUri = UA_STRING(
        "http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("SharedSecurityGroup");
    config.maxFutureKeyCount = 3;
    config.maxPastKeyCount = 2;

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubKeyStorage *ks = NULL;
    UA_StatusCode retval = UA_PubSubKeyStorage_acquire(
        psm, &config.securityGroupName,
        &server->config.pubSubConfig.securityPolicies[1], 0, 0, &ks);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(ks->referenceCount, 1);
    unlockServer(server);

    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), &config, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADPARENTNODEIDINVALID);

    lockServer(server);
    ck_assert_ptr_eq(UA_PubSubKeyStorage_find(
        psm, config.securityGroupName), ks);
    ck_assert_uint_eq(ks->referenceCount, 1);
    ck_assert_uint_eq(ks->keyListSize, 0);
    ck_assert_uint_eq(ks->callBackId, 0);
    ck_assert_uint_eq(ks->maxKeyListSize, 1);
    UA_PubSubKeyStorage_detachKeyStorage(psm, ks);
    unlockServer(server);
} END_TEST

START_TEST(AddSecurityGroupWithvalidConfig) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_NodeId securityGroupParent =
        UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS);
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;

    retval = UA_Server_addSecurityGroup(server, securityGroupParent, &config,
                                        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_SecurityGroup *sg = UA_SecurityGroup_find(psm, securityGroupNodeId);
    ck_assert_ptr_ne(sg, NULL);
    ck_assert(UA_NodeId_equal(&sg->securityGroupNodeId, &securityGroupNodeId) == UA_TRUE);
    ck_assert(UA_String_equal(&sg->config.securityGroupName, &config.securityGroupName));
    unlockServer(server);

#ifdef UA_ENABLE_PUBSUB_INFORMATIONMODEL
    /* Verify the parent through the actual HasComponent reference. */
    UA_QualifiedName name = {0, config.securityGroupName};
    UA_BrowsePathResult path =
        UA_Server_browseSimplifiedBrowsePath(server, securityGroupParent, 1, &name);
    ck_assert_uint_eq(path.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(path.targetsSize, 1);
    ck_assert(UA_NodeId_equal(&path.targets[0].targetId.nodeId, &securityGroupNodeId));
    UA_BrowsePathResult_clear(&path);

    /*check properties*/
    UA_Variant value;
    UA_Variant_init(&value);
    retval = UA_Server_readObjectProperty(server, securityGroupNodeId,
                                          UA_QUALIFIEDNAME(0, "SecurityGroupId"), &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(value.type == &UA_TYPES[UA_TYPES_STRING]);
    ck_assert(UA_String_equal(&config.securityGroupName, (UA_String *)value.data) ==
              UA_TRUE);

    UA_Variant_clear(&value);
    retval = UA_Server_readObjectProperty(
        server, securityGroupNodeId, UA_QUALIFIEDNAME(0, "SecurityPolicyUri"), &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&config.securityPolicyUri, (UA_String *)value.data) ==
              UA_TRUE);

    UA_Variant_clear(&value);
    retval = UA_Server_readObjectProperty(server, securityGroupNodeId,
                                          UA_QUALIFIEDNAME(0, "KeyLifetime"), &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(config.keyLifeTime == *(UA_Duration *)value.data);

    UA_Variant_clear(&value);
    retval = UA_Server_readObjectProperty(
        server, securityGroupNodeId, UA_QUALIFIEDNAME(0, "MaxFutureKeyCount"), &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(config.maxFutureKeyCount == *(UA_UInt32 *)value.data);

    UA_Variant_clear(&value);
    retval = UA_Server_readObjectProperty(server, securityGroupNodeId,
                                          UA_QUALIFIEDNAME(0, "MaxPastKeyCount"), &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(config.maxPastKeyCount == *(UA_UInt32 *)value.data);
    UA_Variant_clear(&value);
#endif /*UA_ENABLE_PUBSUB_INFORMATIONMODEL */
}
END_TEST

START_TEST(SecurityGroupConfigCopyOwnsStrings) {
    UA_SecurityGroupConfig source;
    memset(&source, 0, sizeof(source));
    source.securityGroupName = UA_STRING_ALLOC("owned-group");
    source.securityPolicyUri = UA_STRING_ALLOC("urn:owned-policy");
    ck_assert_ptr_nonnull(source.securityGroupName.data);
    ck_assert_ptr_nonnull(source.securityPolicyUri.data);

    UA_SecurityGroupConfig copy;
    memset(&copy, 0, sizeof(copy));
    ck_assert_uint_eq(UA_SecurityGroupConfig_copy(&source, &copy),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(copy.securityGroupName.data, source.securityGroupName.data);
    ck_assert_ptr_ne(copy.securityPolicyUri.data, source.securityPolicyUri.data);
    UA_String_clear(&source.securityGroupName);
    UA_String_clear(&source.securityPolicyUri);

    UA_String expectedName = UA_STRING("owned-group");
    UA_String expectedPolicy = UA_STRING("urn:owned-policy");
    ck_assert(UA_String_equal(&copy.securityGroupName, &expectedName));
    ck_assert(UA_String_equal(&copy.securityPolicyUri, &expectedPolicy));
    UA_String_clear(&copy.securityGroupName);
    UA_String_clear(&copy.securityPolicyUri);
} END_TEST

START_TEST(AddTwoSecurityGroupsWithSameSecurityGroupName) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), &config,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS), &config,
        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNODEIDEXISTS);
}
END_TEST

START_TEST(RemoveSecurityGroup) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_NodeId securityGroupParent =
        UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS);
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 10;
    config.maxPastKeyCount = 5;

    retval = UA_Server_addSecurityGroup(server, securityGroupParent, &config,
                                        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_SecurityGroup *sg = UA_SecurityGroup_find(psm, securityGroupNodeId);
    ck_assert_ptr_ne(sg, NULL);
    unlockServer(server);

    UA_Server_removeSecurityGroup(server, securityGroupNodeId);

    lockServer(server);
    sg = UA_SecurityGroup_find(psm, securityGroupNodeId);
    ck_assert_ptr_eq(sg, NULL);
    unlockServer(server);
} END_TEST

START_TEST(AddSecurityGroupWithKeyManagement){
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_NodeId securityGroupParent =
        UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS);
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 2000;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 1;
    config.maxPastKeyCount = 1;

    retval = UA_Server_addSecurityGroup(server, securityGroupParent, &config,
                                        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_SecurityGroup *sg = UA_SecurityGroup_find(psm, securityGroupNodeId);
    ck_assert_ptr_ne(sg, NULL);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, sg->config.securityGroupName);
    ck_assert_ptr_ne(ks, NULL);
    ck_assert_uint_eq(ks->keyListSize, 1 + config.maxFutureKeyCount);
    UA_UNLOCK(&server->serviceMutex);

    retval = UA_Server_enableAllPubSubComponents(server);
    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);

    UA_LOCK(&server->serviceMutex);
    UA_UInt32 expectKeyId = 1;
    UA_PubSubKeyListItem *iterator = TAILQ_FIRST(&ks->keyList);
    for (size_t i = 0; i < ks->keyListSize; i++) {
        ck_assert_ptr_ne(iterator, NULL);
        ck_assert_uint_eq(iterator->keyID, expectKeyId);
        ck_assert(UA_ByteString_equal(&iterator->key, &UA_BYTESTRING_NULL) != UA_TRUE);
        iterator = TAILQ_NEXT(iterator, keyListEntry);
        expectKeyId++;
    }
    unlockServer(server);
} END_TEST

START_TEST(SecurityGroupPeriodicInsertNewKeys) {
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_NodeId securityGroupNodeId;
    UA_NodeId securityGroupParent =
        UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS);
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(UA_SecurityGroupConfig));
    config.keyLifeTime = 500;
    config.securityPolicyUri =
        UA_STRING("http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("TestSecurityGroup");
    config.maxFutureKeyCount = 1;
    config.maxPastKeyCount = 1;

    retval = UA_Server_addSecurityGroup(server, securityGroupParent, &config,
                                        &securityGroupNodeId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_SecurityGroup *sg = UA_SecurityGroup_find(psm, securityGroupNodeId);
    ck_assert_ptr_ne(sg, NULL);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, sg->config.securityGroupName);
    ck_assert_ptr_ne(ks, NULL);

    UA_PubSubKeyListItem *preLastItem = TAILQ_LAST(&ks->keyList, keyListItems);
    unlockServer(server);
    for (size_t i = 0; i < ks->keyListSize; i++) {
        UA_fakeSleep(500);
        ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
        UA_Server_run_iterate(server, false);
        UA_PubSubKeyListItem *newlastItem = TAILQ_LAST(&ks->keyList, keyListItems);
        ck_assert_uint_eq(ks->keyListSize, config.maxPastKeyCount + 1 + config.maxFutureKeyCount);
        ck_assert_ptr_eq(preLastItem->keyListEntry.tqe_next, newlastItem);
        ck_assert_uint_eq(preLastItem->keyID + 1,  newlastItem->keyID);
        preLastItem = newlastItem;
    }
} END_TEST

START_TEST(SecurityGroupInformationModelKeyMethods) {
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(config));
    config.keyLifeTime = 2000;
    config.securityPolicyUri = UA_STRING(
        "http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("MethodSecurityGroup");
    config.maxFutureKeyCount = 1;
    config.maxPastKeyCount = 1;
    UA_NodeId securityGroupNodeId;
    ck_assert_uint_eq(UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS),
        &config, &securityGroupNodeId), UA_STATUSCODE_GOOD);

    UA_Variant input;
    UA_Variant_init(&input);
    UA_Variant_setScalar(&input, &config.securityGroupName,
                         &UA_TYPES[UA_TYPES_STRING]);
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE);
    request.methodId = UA_NODEID_NUMERIC(
        0, UA_NS0ID_PUBLISHSUBSCRIBE_GETSECURITYGROUP);
    request.inputArgumentsSize = 1;
    request.inputArguments = &input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(result.outputArgumentsSize, 1);
    ck_assert(UA_NodeId_equal((UA_NodeId*)result.outputArguments[0].data,
                              &securityGroupNodeId));
    UA_CallMethodResult_clear(&result);

    lockServer(server);
    UA_SecurityGroup *sg = UA_SecurityGroup_find(getPSM(server),
                                                  securityGroupNodeId);
    ck_assert_ptr_nonnull(sg);
    UA_UInt32 tokenBefore = sg->keyStorage->currentItem->keyID;
    ck_assert(sg->baseTime > 0);
    unlockServer(server);

    UA_CallMethodRequest_init(&request);
    request.objectId = securityGroupNodeId;
    request.methodId = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SECURITYGROUPTYPE_FORCEKEYROTATION);
    result = UA_Server_call(server, &request);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_CallMethodResult_clear(&result);
    lockServer(server);
    ck_assert_ptr_nonnull(sg->keyStorage->currentItem);
    ck_assert_uint_ne(sg->keyStorage->currentItem->keyID, tokenBefore);
    ck_assert(sg->baseTime > 0);
    UA_UInt32 lastToken = TAILQ_LAST(&sg->keyStorage->keyList, keyListItems)->keyID;
    size_t keyCount = sg->keyStorage->keyListSize;
    unlockServer(server);
    request.methodId = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SECURITYGROUPTYPE_INVALIDATEKEYS);

    /* Failed generation must leave the active batch intact. */
    UA_PubSubSecurityPolicy savedPolicy = *sg->keyStorage->policy;
    UA_UInt32 currentToken = sg->keyStorage->currentItem->keyID;
    sg->keyStorage->policy->generateKey = NULL;
    result = UA_Server_call(server, &request);
    sg->keyStorage->policy->generateKey = savedPolicy.generateKey;
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    UA_CallMethodResult_clear(&result);
    ck_assert_uint_eq(sg->keyStorage->currentItem->keyID, currentToken);
    ck_assert_uint_eq(sg->keyStorage->keyListSize, keyCount);
    ck_assert_uint_eq(TAILQ_LAST(&sg->keyStorage->keyList, keyListItems)->keyID,
                      lastToken);

    result = UA_Server_call(server, &request);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_CallMethodResult_clear(&result);
    lockServer(server);
    ck_assert_ptr_nonnull(sg->keyStorage->currentItem);
    ck_assert_uint_eq(sg->keyStorage->currentItem->keyID, lastToken + 1);
    ck_assert_uint_eq(sg->keyStorage->keyListSize, keyCount);
    ck_assert_ptr_null(UA_PubSubKeyStorage_getKeyByKeyId(sg->keyStorage, lastToken));
    ck_assert_uint_eq(UA_SecurityGroup_rotateKeys(getPSM(server), sg), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(sg->keyStorage->currentItem->keyID, lastToken + 2);
    unlockServer(server);
} END_TEST

START_TEST(ForceKeyRotationWorksWithSingleRecycledItem) {
    UA_SecurityGroupConfig config;
    memset(&config, 0, sizeof(config));
    config.keyLifeTime = 2000;
    config.securityPolicyUri = UA_STRING(
        "http://opcfoundation.org/UA/SecurityPolicy#PubSub-Aes256-CTR");
    config.securityGroupName = UA_STRING("SingleKeySecurityGroup");
    UA_NodeId securityGroupNodeId;
    ck_assert_uint_eq(UA_Server_addSecurityGroup(
        server, UA_NODEID_NUMERIC(0, UA_NS0ID_PUBLISHSUBSCRIBE_SECURITYGROUPS),
        &config, &securityGroupNodeId), UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_SecurityGroup *sg = UA_SecurityGroup_find(getPSM(server),
                                                  securityGroupNodeId);
    ck_assert_ptr_ne(sg, NULL);
    ck_assert_uint_eq(sg->keyStorage->keyListSize, 1);
    UA_PubSubKeyListItem *recycledItem = sg->keyStorage->currentItem;
    UA_UInt32 oldKeyId = recycledItem->keyID;
    unlockServer(server);

    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = securityGroupNodeId;
    request.methodId = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SECURITYGROUPTYPE_FORCEKEYROTATION);
    UA_CallMethodResult result = UA_Server_call(server, &request);
    ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
    UA_CallMethodResult_clear(&result);

    lockServer(server);
    ck_assert_ptr_eq(sg->keyStorage->currentItem, recycledItem);
    ck_assert_uint_ne(sg->keyStorage->currentItem->keyID, oldKeyId);
    unlockServer(server);
} END_TEST

int
main(void) {
    int number_failed = 0;
    TCase *tc_pubsub_sks_securityGroup = tcase_create("PubSub SKS SecurityGroup");
    tcase_add_checked_fixture(tc_pubsub_sks_securityGroup, securityGroup_setup,
                              securityGroup_teardown);
    tcase_add_test(tc_pubsub_sks_securityGroup, AddSecurityGroupWithvalidConfig);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   SecurityGroupConfigCopyOwnsStrings);
    tcase_add_test(tc_pubsub_sks_securityGroup, AddSecurityGroupWithNullConfig);
    tcase_add_test(tc_pubsub_sks_securityGroup, AddSecurityGroupWithInvalidKeyLifeTime);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   AddSecurityGroupWithInvalidSecurityGroupName);
    tcase_add_test(tc_pubsub_sks_securityGroup, AddSecurityGroupWithInvalidPolicy);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   AddSecurityGroupWithInvalidSecurityGroupFolderNodeId);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   FailedSecurityGroupCreationPreservesSharedKeyStorage);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   AddTwoSecurityGroupsWithSameSecurityGroupName);
    tcase_add_test(tc_pubsub_sks_securityGroup, RemoveSecurityGroup);
    tcase_add_test(tc_pubsub_sks_securityGroup, AddSecurityGroupWithKeyManagement);
    tcase_add_test(tc_pubsub_sks_securityGroup, SecurityGroupPeriodicInsertNewKeys);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   SecurityGroupInformationModelKeyMethods);
    tcase_add_test(tc_pubsub_sks_securityGroup,
                   ForceKeyRotationWorksWithSingleRecycledItem);
    Suite *s = suite_create("PubSub SKS SecurityGroups");
    suite_add_tcase(s, tc_pubsub_sks_securityGroup);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
