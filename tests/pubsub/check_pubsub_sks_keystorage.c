/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2022 Linutronix GmbH (Author: Muddasir Shakil)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/plugin/securitypolicy.h>
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>
#include <stdlib.h>

#include "pubsub_test_helpers.h"
#include "ua_pubsub_keystorage.h"
#include "ua_pubsub_internal.h"
#include "ua_server_internal.h"

#include <check.h>
#include "test_helpers.h"
#include "testing_clock.h"

#define UA_PUBSUB_KEYMATERIAL_NONCELENGTH 32
#define UA_AES128CTR_SIGNING_KEY_LENGTH          32
#define UA_AES128CTR_KEY_LENGTH                  32
#define UA_AES128CTR_KEYNONCE_LENGTH             4
#define UA_SymmetricKey_Length UA_AES128CTR_SIGNING_KEY_LENGTH + UA_AES128CTR_KEY_LENGTH + UA_AES128CTR_KEYNONCE_LENGTH

#define MSG_LENGTH_ENCRYPTED 85
#define MSG_LENGTH_DECRYPTED 39
#define MSG_HEADER "f111ba08016400014df4030100000008b02d012e01000000"
#define MSG_HEADER_NO_SEC "f101ba08016400014df4"
#define MSG_PAYLOAD_ENC "da434ce02ee19922c6e916c8154123baa25f67288e3378d613f3203909"
#define MSG_PAYLOAD_DEC "e1101054c2949f3a" \
                        "d701b4205f69841e" \
                        "5f6901000d7657c2" \
                        "949F3ad701"
#define MSG_SIG "6e08a9ff14b83ea2247792eeffc757c85ac99c0ffa79e4fbe5629783dc77b403"
#define MSG_SIG_INVALID "5e08a9ff14b83ea2247792eeffc757c85ac99c0ffa79e4fbe5629783dc77b403"

UA_Byte signingKeyPub[UA_AES128CTR_SIGNING_KEY_LENGTH] = {0};
UA_Byte encryptingKeyPub[UA_AES128CTR_KEY_LENGTH] = {0};
UA_Byte keyNoncePub[UA_AES128CTR_KEYNONCE_LENGTH] = {0};
UA_Server *server = NULL;
UA_ByteString currentKey;
UA_ByteString *futureKey = NULL;
UA_UInt32 futureKeySize;
UA_String SecurityGroupId;
UA_NodeId connection, writerGroup, readerGroup, publishedDataSet, dataSetWriter;


static UA_StatusCode
generateKeyData(UA_PubSubSecurityPolicy *policy, UA_ByteString *key) {
    if(!key || !policy)
        return UA_STATUSCODE_BADINVALIDARGUMENT;

    UA_StatusCode retVal;

    /* Can't not found in specification for pubsub key generation, so use the idea of
     * securechannel, see specification part6 p51 for more details*/

    UA_Byte secretBytes[UA_PUBSUB_KEYMATERIAL_NONCELENGTH];
    UA_ByteString secret;
    secret.length = UA_PUBSUB_KEYMATERIAL_NONCELENGTH;
    secret.data = secretBytes;

    UA_Byte seedBytes[UA_PUBSUB_KEYMATERIAL_NONCELENGTH];
    UA_ByteString seed;
    seed.data = seedBytes;
    seed.length = UA_PUBSUB_KEYMATERIAL_NONCELENGTH;

    retVal = policy->generateNonce(policy, NULL, &secret);
    retVal |= policy->generateNonce(policy, NULL, &seed);
    if(retVal != UA_STATUSCODE_GOOD)
        return retVal;

    retVal = policy->generateKey(policy, NULL, &secret, &seed, key);
    return retVal;
}

static void
addTestWriterGroup(UA_String securitygroupId){
    UA_StatusCode retval = UA_STATUSCODE_GOOD;
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = UA_STRING("WriterGroup");
    writerGroupConfig.publishingInterval = 100;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;

    writerGroupConfig.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    writerGroupConfig.securityGroupId = securitygroupId;
    writerGroupConfig.securityPolicy = &config->pubSubConfig.securityPolicies[0];

    retval = UA_Server_addWriterGroup(server, connection, &writerGroupConfig,
                                      &writerGroup);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_Server_enableWriterGroup(server, writerGroup);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}

static void
addTestReaderGroup(UA_String securitygroupId){
    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* To check status after running both publisher and subscriber */
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;

    /* Reader Group */
    UA_ReaderGroupConfig readerGroupConfig;
    memset (&readerGroupConfig, 0, sizeof (UA_ReaderGroupConfig));
    readerGroupConfig.name = UA_STRING ("ReaderGroup");

    /* Reader Group Encryption settings */
    readerGroupConfig.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    readerGroupConfig.securityGroupId = securitygroupId;
    readerGroupConfig.securityPolicy = &config->pubSubConfig.securityPolicies[0];

    retVal = UA_Server_addReaderGroup(server, connection, &readerGroupConfig,
                                      &readerGroup);
    ck_assert_uint_eq(retVal, UA_STATUSCODE_GOOD);
    retVal = UA_Server_enableReaderGroup(server, readerGroup);
    ck_assert_uint_eq(retVal, UA_STATUSCODE_GOOD);
}

static UA_PubSubKeyStorage*
createKeyStoragewithkeys(UA_UInt32 currentTokenId, UA_UInt32 keysize,
                         UA_Duration msKeyLifeTime, UA_Duration msTimeToNextKey,
                         UA_String testSecurityGroupId) {
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_Duration callbackTime;
    addTestWriterGroup(SecurityGroupId);
    addTestReaderGroup(SecurityGroupId);

    lockServer(server);
    UA_PubSubKeyStorage *tKeyStorage =
        UA_PubSubKeyStorage_find(psm, SecurityGroupId);

    size_t keyLength = server->config.pubSubConfig.securityPolicies->keyMaterialLength;
    UA_ByteString_allocBuffer(&currentKey, keyLength);
    generateKeyData(server->config.pubSubConfig.securityPolicies, &currentKey);

    futureKey = (UA_ByteString *)UA_calloc(keysize, sizeof(UA_ByteString));
    if(!futureKey)
        return NULL;

    for(size_t i = 0; i < keysize; i++) {
        UA_ByteString_allocBuffer(&futureKey[i], keyLength);
        generateKeyData(server->config.pubSubConfig.securityPolicies, &futureKey[i]);
    }

    UA_PubSubKeyListItem *item = UA_PubSubKeyStorage_push(tKeyStorage, &currentKey, currentTokenId);
    ck_assert_ptr_ne(item, NULL);

    UA_PubSubKeyStorage_setCurrentKey(tKeyStorage, currentTokenId);

    retval = UA_PubSubKeyStorage_addSecurityKeys(tKeyStorage, keysize, futureKey, currentTokenId);
    if(retval != UA_STATUSCODE_GOOD)
        return NULL;

    tKeyStorage->keyLifeTime = msKeyLifeTime;

    retval = UA_PubSubKeyStorage_activateKeyToChannelContext(psm, UA_NODEID_NULL,
                                                             tKeyStorage->securityGroupID);
    if(retval != UA_STATUSCODE_GOOD)
        return NULL;

    callbackTime = msKeyLifeTime;
    if(msTimeToNextKey > 0)
        callbackTime = msTimeToNextKey;

    /*move to setSecurityKeysAction*/
    retval = UA_PubSubKeyStorage_addKeyRolloverCallback(
        psm, tKeyStorage, (UA_Callback)UA_PubSubKeyStorage_keyRolloverCallback, callbackTime,
        &tKeyStorage->callBackId);
    unlockServer(server);

    return tKeyStorage;
}

static UA_Byte *
hexstr_to_char(const char *hexstr) {
    size_t len = strlen(hexstr);
    if(len % 2 != 0)
        return NULL;
    size_t final_len = len / 2;
    UA_Byte *chrs = (UA_Byte *)malloc((final_len + 1) * sizeof(*chrs));
    for(size_t i = 0, j = 0; j < final_len; i += 2, j++)
        chrs[j] =
            (UA_Byte)((hexstr[i] % 32 + 9) % 25 * 16 + (hexstr[i + 1] % 32 + 9) % 25);
    chrs[final_len] = '\0';
    return chrs;
}

static void
setup(void) {
    server = UA_Server_newForUnitTest();
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    SecurityGroupId = UA_STRING("TestSecurityGroup");

    UA_ServerConfig *config = &server->config;
    config->pubSubConfig.securityPolicies = (UA_PubSubSecurityPolicy*)
        UA_calloc(2, sizeof(UA_PubSubSecurityPolicy));
    config->pubSubConfig.securityPoliciesSize = 2;
    UA_PubSubSecurityPolicy_Aes256Ctr(&config->pubSubConfig.securityPolicies[0],
                                      config->logging);
    UA_PubSubSecurityPolicy_Aes128Ctr(&config->pubSubConfig.securityPolicies[1],
                                      config->logging);

    UA_Server_run_startup(server);
    //add 2 connections
    UA_PubSubConnectionConfig connectionConfig;
    memset(&connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
    connectionConfig.name = UA_STRING("UADP Connection");
    UA_NetworkAddressUrlDataType networkAddressUrl = UA_PUBSUB_TEST_NETWORKADDRESSURL(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840);
    UA_Variant_setScalar(&connectionConfig.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    connectionConfig.transportProfileUri = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    retVal |= UA_Server_addPubSubConnection(server, &connectionConfig, &connection);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
    UA_ByteString_clear(&currentKey);
    if(futureKey) {
        UA_Array_delete(futureKey, futureKeySize, &UA_TYPES[UA_TYPES_STRING]);
        futureKey = NULL;
        futureKeySize = 0;
    }
}

START_TEST(TestPubSubKeyStorage_initialize) {
    UA_PubSubManager *psm = getPSM(server);
    UA_StatusCode retval = UA_STATUSCODE_BAD;
    UA_UInt32 maxPastkeyCount = 0;
    UA_UInt32 maxFuturekeyCount = 0;
    UA_PubSubKeyStorage *tKeyStorage = (UA_PubSubKeyStorage *)
        UA_calloc(1, sizeof(UA_PubSubKeyStorage));
    ck_assert_ptr_ne(tKeyStorage, NULL);

    lockServer(server);

    retval =
        UA_PubSubKeyStorage_init(psm, tKeyStorage,
                                 &SecurityGroupId, server->config.pubSubConfig.securityPolicies,
                                 maxPastkeyCount, maxFuturekeyCount);

    ck_assert_int_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(server->config.pubSubConfig.securityPolicies, tKeyStorage->policy);
    UA_PubSubKeyListItem *item;
    UA_UInt32 startingKeyId = 1;
    TAILQ_FOREACH(item, &tKeyStorage->keyList, keyListEntry){
        ck_assert_msg(item->keyID == startingKeyId, "Expected KeyIDs to be incremented by 1 starting from currentKeyId");
        startingKeyId++;
    }
    ck_assert_msg(UA_String_equal(&tKeyStorage->securityGroupID, &SecurityGroupId), "Expected SecurityGroupId to be equal to keystorage->securityGroupID");
    /*check if the keystorage is in the Server Keystorage list*/
    ck_assert_ptr_eq(psm->pubSubKeyList.lh_first, tKeyStorage);

    unlockServer(server);
} END_TEST

START_TEST(TestPubSubKeyStorageSetKeys){
    UA_UInt32 currentTokenId = 1;
    futureKeySize = 2;
    UA_Duration msTimeToNextKey = 2000;
    UA_String testSecurityGroupId = UA_STRING("TestSecurityGroup");
    UA_PubSubKeyStorage *tKeyStorage = createKeyStoragewithkeys(currentTokenId, futureKeySize, msTimeToNextKey, 0, testSecurityGroupId);
    lockServer(server);
    UA_PubSubKeyListItem *keyListIterator;
    ck_assert_ptr_ne(tKeyStorage, NULL);
    ck_assert_msg(UA_ByteString_equal(&currentKey, &tKeyStorage->keyList.tqh_first->key), "Expected CurrentKey to be equal to the first key in the KeyList");
    ck_assert_msg(UA_ByteString_equal(&currentKey, &tKeyStorage->currentItem->key), "Expected CurrentItem to be equal to the CurrentKey");
    keyListIterator = tKeyStorage->keyList.tqh_first->keyListEntry.tqe_next;
    for (size_t i = 0; i < futureKeySize; i++) {
        ck_assert_msg(UA_ByteString_equal(&futureKey[i], &keyListIterator->key), "Expected FutureKey to be equal to the second key in the KeyList");
        keyListIterator = keyListIterator->keyListEntry.tqe_next;
    }
    keyListIterator = TAILQ_LAST(&tKeyStorage->keyList, keyListItems);
    ck_assert_msg(UA_ByteString_equal(&futureKey[futureKeySize - 1], &keyListIterator->key), "Expected lastItem to be equal to the last FutureKey");
    ck_assert_msg(futureKeySize + 1 == tKeyStorage->keyListSize,"Expected KeyListSize to be equal to FutureKeySize + 1");
    ck_assert_msg(tKeyStorage->keyLifeTime == msTimeToNextKey, "Expected keyLifetime to be equal to the Keystorage->keyLifeTime");
    unlockServer(server);
} END_TEST

START_TEST(TestPubSubKeyStorageRejectsInvalidKeyMaterialLengths) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubSecurityPolicy *policy =
        server->config.pubSubConfig.securityPolicies;
    ck_assert_ptr_ne(policy, NULL);
    ck_assert_uint_gt(policy->keyMaterialLength, 1);

    UA_PubSubKeyStorage *ks =
        (UA_PubSubKeyStorage*)UA_calloc(1, sizeof(UA_PubSubKeyStorage));
    ck_assert_ptr_ne(ks, NULL);

    lockServer(server);
    UA_StatusCode retval =
        UA_PubSubKeyStorage_init(psm, ks, &SecurityGroupId, policy, 0, 1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString shortKey = UA_BYTESTRING_NULL;
    retval = UA_ByteString_allocBuffer(&shortKey, policy->keyMaterialLength - 1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_PubSubKeyStorage_addSecurityKeys(ks, 1, &shortKey, 1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_uint_eq(ks->keyListSize, 0);

    UA_ByteString emptyKey = UA_BYTESTRING_NULL;
    retval = UA_PubSubKeyStorage_addSecurityKeys(ks, 1, &emptyKey, 1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_uint_eq(ks->keyListSize, 0);

    UA_ByteString validKey = UA_BYTESTRING_NULL;
    retval = UA_ByteString_allocBuffer(&validKey, policy->keyMaterialLength);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = generateKeyData(policy, &validKey);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_PubSubKeyStorage_addSecurityKeys(ks, 1, &validKey, 1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(ks->keyListSize, 1);
    unlockServer(server);

    UA_ByteString_clear(&shortKey);
    UA_ByteString_clear(&validKey);
} END_TEST

START_TEST(TestInstallKeyBatchIsAtomicOnInvalidFutureKey) {
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubSecurityPolicy *policy =
        server->config.pubSubConfig.securityPolicies;
    size_t keyLength = policy->keyMaterialLength;

    lockServer(server);
    UA_PubSubKeyStorage *ks = NULL;
    UA_StatusCode retval = UA_PubSubKeyStorage_acquire(
        psm, &SecurityGroupId, policy, 0, 1, &ks);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(ks, NULL);

    UA_ByteString original = UA_BYTESTRING_NULL;
    retval = UA_ByteString_allocBuffer(&original, keyLength);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    memset(original.data, 0x11, original.length);
    retval = UA_PubSubKeyStorage_installKeyBatch(ks, 7, &original, 0, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString replacement = UA_BYTESTRING_NULL;
    retval = UA_ByteString_allocBuffer(&replacement, keyLength);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    memset(replacement.data, 0x22, replacement.length);
    UA_ByteString invalidFuture = UA_BYTESTRING_NULL;
    retval = UA_ByteString_allocBuffer(&invalidFuture, keyLength - 1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = UA_PubSubKeyStorage_installKeyBatch(
        ks, 8, &replacement, 1, &invalidFuture);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_uint_eq(ks->keyListSize, 1);
    ck_assert_ptr_ne(ks->currentItem, NULL);
    ck_assert_uint_eq(ks->currentItem->keyID, 7);
    ck_assert(UA_ByteString_equal(&ks->currentItem->key, &original));

    UA_PubSubKeyStorage_detachKeyStorage(psm, ks);
    unlockServer(server);
    UA_ByteString_clear(&original);
    UA_ByteString_clear(&replacement);
    UA_ByteString_clear(&invalidFuture);
} END_TEST

static void
setValidGetSecurityKeysOutput(UA_CallResponse *response,
                              UA_CallMethodResult *result,
                              UA_Variant output[5],
                              UA_ByteString keys[1]) {
    UA_CallResponse_init(response);
    UA_CallMethodResult_init(result);
    memset(output, 0, 5 * sizeof(UA_Variant));
    response->results = result;
    response->resultsSize = 1;
    result->outputArguments = output;
    result->outputArgumentsSize = 5;

    UA_String policyUri = UA_STRING("policy");
    UA_UInt32 tokenId = 1;
    UA_Duration timeToNextKey = 1000.0;
    UA_Duration keyLifetime = 2000.0;
    keys[0] = UA_BYTESTRING("key");
    UA_Variant_setScalar(&output[0], &policyUri,
                         &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&output[1], &tokenId,
                         &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setArray(&output[2], keys, 1,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&output[3], &timeToNextKey,
                         &UA_TYPES[UA_TYPES_DURATION]);
    UA_Variant_setScalar(&output[4], &keyLifetime,
                         &UA_TYPES[UA_TYPES_DURATION]);
}

/* The asynchronous callback used to check only data != NULL. A scalar Int32
 * in the Keys slot therefore survived validation and was reinterpreted as a
 * ByteString array. */
START_TEST(TestGetSecurityKeysResponseRejectsWrongVariantTypes) {
    UA_CallResponse response;
    UA_CallMethodResult result;
    UA_Variant output[5];
    UA_ByteString keys[1];
    setValidGetSecurityKeysOutput(&response, &result, output, keys);
    ck_assert_uint_eq(
        UA_PubSubKeyStorage_validateGetSecurityKeysResponse(&response),
        UA_STATUSCODE_GOOD);

    UA_Int32 invalidKeys = 42;
    UA_Variant_setScalar(&output[2], &invalidKeys,
                         &UA_TYPES[UA_TYPES_INT32]);
    ck_assert_uint_eq(
        UA_PubSubKeyStorage_validateGetSecurityKeysResponse(&response),
        UA_STATUSCODE_BADTYPEMISMATCH);
} END_TEST

START_TEST(TestGetSecurityKeysResponseRejectsWrongVariantShapes) {
    UA_CallResponse response;
    UA_CallMethodResult result;
    UA_Variant output[5];
    UA_ByteString keys[1];
    setValidGetSecurityKeysOutput(&response, &result, output, keys);

    UA_Variant_setScalar(&output[2], keys,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(
        UA_PubSubKeyStorage_validateGetSecurityKeysResponse(&response),
        UA_STATUSCODE_BADTYPEMISMATCH);

    UA_Variant_setArray(&output[2], keys, 0,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(
        UA_PubSubKeyStorage_validateGetSecurityKeysResponse(&response),
        UA_STATUSCODE_BADTYPEMISMATCH);

    result.outputArgumentsSize = 4;
    ck_assert_uint_eq(
        UA_PubSubKeyStorage_validateGetSecurityKeysResponse(&response),
        UA_STATUSCODE_BADDECODINGERROR);
} END_TEST

START_TEST(TestPubSubKeyStorage_MovetoNextKeyCallback){
    UA_UInt32 currentTokenId = 1;
    futureKeySize = 2;
    UA_Duration msTimeToNextKey = 2000;
    UA_String testSecurityGroupId = UA_STRING("TestSecurityGroup");

    UA_PubSubKeyStorage *tKeyStorage = createKeyStoragewithkeys(currentTokenId, futureKeySize, msTimeToNextKey, 0, testSecurityGroupId);
    lockServer(server);
    ck_assert_ptr_ne(tKeyStorage, NULL);
    UA_PubSubKeyListItem *nextCurrentKey = TAILQ_NEXT(tKeyStorage->currentItem, keyListEntry);
    UA_fakeSleep(2000);
    unlockServer(server);

    UA_Server_run_iterate(server,false);
    ck_assert_ptr_eq(nextCurrentKey, tKeyStorage->currentItem);
    ck_assert_msg(UA_ByteString_equal(&nextCurrentKey->key, &tKeyStorage->currentItem->key), "Expected Current key to be the First Future key after first TimeToNextKey expires");
    /* securityTokenId must be updated after KeyLifeTime elapses */
    ck_assert_uint_eq(nextCurrentKey->keyID, tKeyStorage->currentItem->keyID);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    ck_assert_uint_eq(wg->securityTokenId, nextCurrentKey->keyID);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroup);
    ck_assert_uint_eq(rg->securityTokenId, nextCurrentKey->keyID);
} END_TEST

static UA_Boolean groupsRemoved;

static void
removeGroupsDuringActivation(UA_Server *s, UA_NodeId id, UA_PubSubState *target) {
    if(groupsRemoved)
        return;
    groupsRemoved = true;
    ck_assert_uint_eq(UA_Server_removeWriterGroup(s, writerGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(s, readerGroup), UA_STATUSCODE_GOOD);
}

/* The rollover sets the state of the groups again. Removing them in the
 * callback releases the last references to the KeyStorage in use. */
START_TEST(TestRemoveGroupsDuringRollover) {
    futureKeySize = 2;
    UA_PubSubKeyStorage *ks =
        createKeyStoragewithkeys(1, futureKeySize, 2000, 0, UA_STRING("TestSecurityGroup"));
    ck_assert_ptr_nonnull(ks);
    groupsRemoved = false;
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->pubSubConfig.beforeStateChangeCallback = removeGroupsDuringActivation;
    UA_fakeSleep(2000);
    UA_Server_run_iterate(server, false);
    config->pubSubConfig.beforeStateChangeCallback = NULL;
    ck_assert(groupsRemoved);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_ptr_null(UA_WriterGroup_find(psm, writerGroup));
    ck_assert_ptr_null(UA_ReaderGroup_find(psm, readerGroup));
    lockServer(server);
    ck_assert_ptr_null(UA_PubSubKeyStorage_find(psm, SecurityGroupId));
    unlockServer(server);
    UA_Server_run_iterate(server, false);
} END_TEST

START_TEST(TestPubSubKeystorage_ImportedKey){

    UA_StatusCode retval = UA_STATUSCODE_BAD;

    UA_Byte nonceData[8]= {1,2,3,4,5,6,7,8};
    UA_ByteString testMsgNonce = {8, nonceData};
    UA_ByteString buffer, expect_buf, signature;
    const char * msg_unenc = MSG_HEADER MSG_PAYLOAD_DEC;

    UA_UInt32 currentTokenId = 1;
    futureKeySize = 2;
    UA_Duration msTimeToNextKey = 2000;
    UA_String testSecurityGroupId = UA_STRING("TestSecurityGroup");

    buffer.length = MSG_LENGTH_DECRYPTED;
    buffer.data = hexstr_to_char(msg_unenc);
    UA_ByteString_copy(&buffer, &expect_buf);

    createKeyStoragewithkeys(currentTokenId, futureKeySize, msTimeToNextKey,0, testSecurityGroupId);
    lockServer(server);

    /*encrypt and sign with Writer channelContext*/

    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_PubSubSecurityPolicy *sp = wg->config.securityPolicy;
    retval = sp->setMessageNonce(sp, wg->securityPolicyContext, &testMsgNonce);
    retval = sp->encrypt(sp, wg->securityPolicyContext, &buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected retval to be GOOD");
    size_t sigSize = sp->getSignatureSize(sp, wg->securityPolicyContext);
    UA_ByteString_allocBuffer(&signature, sigSize);
    retval = sp->sign(sp, wg->securityPolicyContext, &buffer, &signature);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected retval to be GOOD: Error Code %s", UA_StatusCode_name(retval));

    /*decrypt and verify with the imported key in the ReaderGroup*/
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroup);
    sp = rg->config.securityPolicy;
    retval = sp->setMessageNonce(sp, rg->securityPolicyContext, &testMsgNonce);
    retval = sp->verify(sp, rg->securityPolicyContext, &buffer,&signature);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected retval to be GOOD: Error Code %s", UA_StatusCode_name(retval));
    retval = sp->decrypt(sp, rg->securityPolicyContext, &buffer);
    ck_assert(memcmp(buffer.data, expect_buf.data, buffer.length) == 0);
    UA_ByteString_clear(&expect_buf);
    UA_ByteString_clear(&signature);
    UA_ByteString_clear(&buffer);

    unlockServer(server);
} END_TEST

START_TEST(TestPubSubKeyStorage_InitWithWriterGroup) {
    addTestWriterGroup(SecurityGroupId);
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    ck_assert_ptr_ne(wg->keyStorage, NULL);
    ck_assert_ptr_eq(ks, wg->keyStorage);
    unlockServer(server);
} END_TEST

START_TEST(TestPubSubKeyStorage_InitWithReaderGroup){
    UA_PubSubManager *psm = getPSM(server);
    addTestReaderGroup(SecurityGroupId);
    lockServer(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroup);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    ck_assert_ptr_ne(rg->keyStorage, NULL);
    ck_assert_ptr_eq(ks, rg->keyStorage);
    unlockServer(server);
} END_TEST

START_TEST(TestAddingNewGroupToExistingKeyStorage){
    addTestWriterGroup(SecurityGroupId);
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    ck_assert_msg(ks->referenceCount == 1, "Expected the reference Count to be exactly 1 after adding one Group");
    unlockServer(server);
    addTestReaderGroup(SecurityGroupId);
    lockServer(server);
    ck_assert_msg(ks->referenceCount == 2, "Expected the reference Count to be exactly 2 after adding second Group same SecurityGroupId");
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroup);
    ck_assert_ptr_eq(ks, rg->keyStorage);
    ck_assert_ptr_eq(ks, wg->keyStorage);
    ck_assert_ptr_eq(rg->keyStorage, wg->keyStorage);
    unlockServer(server);
} END_TEST

START_TEST(TestUnchangedGroupUpdateKeepsSharedKeyStorage) {
    addTestWriterGroup(SecurityGroupId);
    addTestReaderGroup(SecurityGroupId);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup), UA_STATUSCODE_GOOD);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    UA_UInt32 references = ks->referenceCount;
    for(size_t i = 0; i < 2; i++) {
        UA_WriterGroupConfig writer;
        UA_ReaderGroupConfig reader;
        ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, writerGroup, &writer), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_getReaderGroupConfig(server, readerGroup, &reader), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, writerGroup, &writer), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, readerGroup, &reader), UA_STATUSCODE_GOOD);
        UA_WriterGroupConfig_clear(&writer);
        UA_ReaderGroupConfig_clear(&reader);
        ck_assert_ptr_eq(UA_WriterGroup_find(psm, writerGroup)->keyStorage, ks);
        ck_assert_ptr_eq(UA_ReaderGroup_find(psm, readerGroup)->keyStorage, ks);
        ck_assert_uint_eq(ks->referenceCount, references);
    }
} END_TEST

START_TEST(TestGroupUpdatesMoveSharedKeyStorage) {
    addTestWriterGroup(SecurityGroupId);
    addTestReaderGroup(SecurityGroupId);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup), UA_STATUSCODE_GOOD);

    UA_String next = UA_STRING("Replacement");
    UA_WriterGroupConfig writer;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    UA_String_clear(&writer.securityGroupId);
    ck_assert_uint_eq(UA_String_copy(&next, &writer.securityGroupId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&writer);

    /* The reader still holds the old storage until it moves too. */
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubKeyStorage *old = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    UA_PubSubKeyStorage *replacement = UA_PubSubKeyStorage_find(psm, next);
    ck_assert_ptr_nonnull(old);
    ck_assert_ptr_nonnull(replacement);
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, writerGroup)->keyStorage, replacement);
    ck_assert_ptr_eq(UA_ReaderGroup_find(psm, readerGroup)->keyStorage, old);
    ck_assert_uint_eq(old->referenceCount, 1);
    ck_assert_uint_eq(replacement->referenceCount, 1);
    unlockServer(server);

    UA_ReaderGroupConfig reader;
    ck_assert_uint_eq(UA_Server_getReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);
    UA_String_clear(&reader.securityGroupId);
    ck_assert_uint_eq(UA_String_copy(&next, &reader.securityGroupId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);
    UA_ReaderGroupConfig_clear(&reader);

    lockServer(server);
    ck_assert_ptr_null(UA_PubSubKeyStorage_find(psm, SecurityGroupId));
    ck_assert_ptr_eq(UA_ReaderGroup_find(psm, readerGroup)->keyStorage, replacement);
    ck_assert_uint_eq(replacement->referenceCount, 2);
    unlockServer(server);
} END_TEST

static void
installKey(UA_String securityGroupId, UA_UInt32 keyId) {
    UA_PubSubSecurityPolicy *policy = server->config.pubSubConfig.securityPolicies;
    UA_ByteString key;
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&key, policy->keyMaterialLength),
                      UA_STATUSCODE_GOOD);
    generateKeyData(policy, &key);
    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, securityGroupId);
    ck_assert_uint_eq(UA_PubSubKeyStorage_installKeyBatch(ks, keyId, &key, 0, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_PubSubKeyStorage_activateKeyToChannelContext(
                          psm, UA_NODEID_NULL, securityGroupId), UA_STATUSCODE_GOOD);
    unlockServer(server);
    UA_ByteString_clear(&key);
}

static void
checkGroupKeys(UA_PubSubState state, UA_UInt32 tokenId) {
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroup);
    ck_assert_uint_eq(wg->head.state, state);
    ck_assert_uint_eq(rg->head.state, state);
    ck_assert_uint_eq(wg->securityTokenId, tokenId);
    ck_assert_uint_eq(rg->securityTokenId, tokenId);
    ck_assert((wg->securityPolicyContext != NULL) == (tokenId != 0));
    ck_assert((rg->securityPolicyContext != NULL) == (tokenId != 0));
}

/* The keys of the previous SecurityGroup must not be used after the move,
 * even if the SecurityPolicy is the same. */
START_TEST(TestMovedGroupsWaitForNewKeys) {
    addTestWriterGroup(SecurityGroupId);
    addTestReaderGroup(SecurityGroupId);
    ck_assert_uint_eq(UA_Server_enablePubSubConnection(server, connection), UA_STATUSCODE_GOOD);
    checkGroupKeys(UA_PUBSUBSTATE_PREOPERATIONAL, 0);
    installKey(SecurityGroupId, 7);
    checkGroupKeys(UA_PUBSUBSTATE_OPERATIONAL, 7);

    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup), UA_STATUSCODE_GOOD);
    UA_String next = UA_STRING("Replacement");
    UA_WriterGroupConfig writer;
    UA_ReaderGroupConfig reader;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);

    /* An unrelated update keeps the keys */
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);
    checkGroupKeys(UA_PUBSUBSTATE_DISABLED, 7);

    UA_String_clear(&writer.securityGroupId);
    UA_String_clear(&reader.securityGroupId);
    ck_assert_uint_eq(UA_String_copy(&next, &writer.securityGroupId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_String_copy(&next, &reader.securityGroupId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&writer);
    UA_ReaderGroupConfig_clear(&reader);

    ck_assert_uint_eq(UA_Server_enableWriterGroup(server, writerGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableReaderGroup(server, readerGroup), UA_STATUSCODE_GOOD);
    checkGroupKeys(UA_PUBSUBSTATE_PREOPERATIONAL, 0);
    installKey(next, 3);
    checkGroupKeys(UA_PUBSUBSTATE_OPERATIONAL, 3);
} END_TEST

START_TEST(TestGroupUpdatesReleaseSharedKeyStorage) {
    addTestWriterGroup(SecurityGroupId);
    addTestReaderGroup(SecurityGroupId);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup), UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    ck_assert_ptr_nonnull(ks);
    unlockServer(server);

    /* A mode change that still uses SKS retains exactly one reference. */
    UA_WriterGroupConfig writer;
    ck_assert_uint_eq(UA_Server_getWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    writer.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    lockServer(server);
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, writerGroup)->keyStorage, ks);
    ck_assert_uint_eq(ks->referenceCount, 2);
    unlockServer(server);

    /* Switch the writer to external keys and disable security on the reader. */
    UA_String_clear(&writer.securityGroupId);
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, writerGroup, &writer),
                      UA_STATUSCODE_GOOD);
    UA_WriterGroupConfig_clear(&writer);
    lockServer(server);
    ck_assert_ptr_null(UA_WriterGroup_find(psm, writerGroup)->keyStorage);
    ck_assert_ptr_eq(UA_ReaderGroup_find(psm, readerGroup)->keyStorage, ks);
    ck_assert_uint_eq(ks->referenceCount, 1);
    unlockServer(server);

    UA_ReaderGroupConfig reader;
    ck_assert_uint_eq(UA_Server_getReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);
    reader.securityMode = UA_MESSAGESECURITYMODE_NONE;
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, readerGroup, &reader),
                      UA_STATUSCODE_GOOD);
    UA_ReaderGroupConfig_clear(&reader);
    lockServer(server);
    ck_assert_ptr_null(UA_ReaderGroup_find(psm, readerGroup)->keyStorage);
    ck_assert_ptr_null(UA_PubSubKeyStorage_find(psm, SecurityGroupId));
    unlockServer(server);
} END_TEST

START_TEST(TestWriterGroupUpdatePreservesOldKeyStorageOnAttachFailure) {
    UA_String oldId = UA_STRING("OldWriterSecurityGroup");
    UA_String conflictingId = UA_STRING("ConflictingWriterSecurityGroup");
    addTestWriterGroup(oldId);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup),
                      UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup);
    UA_PubSubKeyStorage *oldKs = wg->keyStorage;
    UA_PubSubKeyStorage *conflictingKs = NULL;
    UA_StatusCode retval = UA_PubSubKeyStorage_acquire(
        psm, &conflictingId, &server->config.pubSubConfig.securityPolicies[0],
        0, 0, &conflictingKs);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    unlockServer(server);

    UA_WriterGroupConfig update;
    retval = UA_Server_getWriterGroupConfig(server, writerGroup, &update);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_String_clear(&update.securityGroupId);
    ck_assert_uint_eq(UA_String_copy(&conflictingId, &update.securityGroupId),
                      UA_STATUSCODE_GOOD);
    update.securityPolicy = &server->config.pubSubConfig.securityPolicies[1];
    retval = UA_Server_updateWriterGroupConfig(server, writerGroup, &update);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    UA_WriterGroupConfig_clear(&update);

    lockServer(server);
    wg = UA_WriterGroup_find(psm, writerGroup);
    ck_assert_ptr_eq(wg->keyStorage, oldKs);
    ck_assert(UA_String_equal(&wg->config.securityGroupId, &oldId));
    ck_assert_ptr_eq(wg->config.securityPolicy,
                     &server->config.pubSubConfig.securityPolicies[0]);
    ck_assert_ptr_eq(UA_PubSubKeyStorage_find(psm, oldId), oldKs);
    ck_assert_uint_eq(conflictingKs->referenceCount, 1);
    UA_PubSubKeyStorage_detachKeyStorage(psm, conflictingKs);
    unlockServer(server);
} END_TEST

START_TEST(TestReaderGroupUpdatePreservesOldKeyStorageOnAttachFailure) {
    UA_String oldId = UA_STRING("OldReaderSecurityGroup");
    UA_String conflictingId = UA_STRING("ConflictingReaderSecurityGroup");
    addTestReaderGroup(oldId);
    ck_assert_uint_eq(UA_Server_disableReaderGroup(server, readerGroup),
                      UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubManager *psm = getPSM(server);
    UA_ReaderGroup *rg = UA_ReaderGroup_find(psm, readerGroup);
    UA_PubSubKeyStorage *oldKs = rg->keyStorage;
    UA_PubSubKeyStorage *conflictingKs = NULL;
    UA_StatusCode retval = UA_PubSubKeyStorage_acquire(
        psm, &conflictingId, &server->config.pubSubConfig.securityPolicies[0],
        0, 0, &conflictingKs);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    unlockServer(server);

    /* An internally inconsistent array forces a deterministic deep-copy
     * failure without relying on allocation-failure instrumentation. */
    UA_ReaderGroupConfig malformed;
    retval = UA_Server_getReaderGroupConfig(server, readerGroup, &malformed);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(malformed.securityKeyServices, NULL);
    malformed.securityKeyServicesSize = 1;
    retval = UA_Server_updateReaderGroupConfig(
        server, readerGroup, &malformed);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINTERNALERROR);
    malformed.securityKeyServicesSize = 0;
    UA_ReaderGroupConfig_clear(&malformed);

    lockServer(server);
    rg = UA_ReaderGroup_find(psm, readerGroup);
    ck_assert_ptr_eq(rg->keyStorage, oldKs);
    ck_assert(UA_String_equal(&rg->config.securityGroupId, &oldId));
    unlockServer(server);

    UA_ReaderGroupConfig update;
    retval = UA_Server_getReaderGroupConfig(server, readerGroup, &update);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_String_clear(&update.securityGroupId);
    ck_assert_uint_eq(UA_String_copy(&conflictingId, &update.securityGroupId),
                      UA_STATUSCODE_GOOD);
    update.securityPolicy = &server->config.pubSubConfig.securityPolicies[1];
    retval = UA_Server_updateReaderGroupConfig(server, readerGroup, &update);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    UA_ReaderGroupConfig_clear(&update);

    lockServer(server);
    rg = UA_ReaderGroup_find(psm, readerGroup);
    ck_assert_ptr_eq(rg->keyStorage, oldKs);
    ck_assert(UA_String_equal(&rg->config.securityGroupId, &oldId));
    ck_assert_ptr_eq(rg->config.securityPolicy,
                     &server->config.pubSubConfig.securityPolicies[0]);
    ck_assert_ptr_eq(UA_PubSubKeyStorage_find(psm, oldId), oldKs);
    ck_assert_uint_eq(conflictingKs->referenceCount, 1);
    UA_PubSubKeyStorage_detachKeyStorage(psm, conflictingKs);
    unlockServer(server);
} END_TEST

START_TEST(TestRemoveAPubSubGroupWithKeyStorage){
    UA_PubSubManager *psm = getPSM(server);
    addTestWriterGroup(SecurityGroupId);
    addTestReaderGroup(SecurityGroupId);
    lockServer(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    UA_UInt32 refCountBefore = ks->referenceCount;
    unlockServer(server);
    UA_Server_removeWriterGroup(server, writerGroup);
    --refCountBefore;
    ck_assert_msg(ks->referenceCount == refCountBefore, "Expected keyStroage referenceCount to be One less then before after removing a Group");
    UA_Server_removeReaderGroup(server, readerGroup);
    lockServer(server);
    ks = NULL;
    ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    ck_assert_ptr_eq(ks, NULL);
    unlockServer(server);
} END_TEST

/* Regression test for the inverted callback guard in UA_PubSubKeyStorage_delete.
 * A key storage with an armed key-rollover timer must deregister that timer on
 * deletion. The previous guard `if(!ks->callBackId)` removed the timer only when
 * callBackId was 0 (no timer) and skipped removal when a timer was armed, leaving
 * a dangling EventLoop callback pointing at freed memory -> use-after-free. */
START_TEST(TestRemoveKeyStorageWithArmedRolloverTimer){
    UA_UInt32 currentTokenId = 1;
    futureKeySize = 2;
    UA_Duration msTimeToNextKey = 2000;
    UA_String testSecurityGroupId = UA_STRING("TestSecurityGroup");

    /* createKeyStoragewithkeys arms the rollover callback (sets callBackId). */
    UA_PubSubKeyStorage *tKeyStorage =
        createKeyStoragewithkeys(currentTokenId, futureKeySize, msTimeToNextKey, 0, testSecurityGroupId);
    ck_assert_ptr_ne(tKeyStorage, NULL);
    ck_assert_msg(tKeyStorage->callBackId != 0,
                 "Expected the rollover timer to be armed");

    /* Remove both groups so the key storage's reference count drops to 0 and
     * UA_PubSubKeyStorage_delete is invoked while the timer is still armed. */
    UA_Server_removeWriterGroup(server, writerGroup);
    UA_Server_removeReaderGroup(server, readerGroup);

    /* The key storage must have been deleted. */
    UA_PubSubManager *psm = getPSM(server);
    lockServer(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(psm, SecurityGroupId);
    ck_assert_ptr_eq(ks, NULL);
    unlockServer(server);

    /* Advance the fake clock past the rollover time and run the event loop. With
     * the bug present, the EventLoop would fire the dangling callback here and
     * dereference freed memory. We assert the server survives the iteration. */
    UA_fakeSleep(msTimeToNextKey + 1);
    UA_Server_run_iterate(server, false);
} END_TEST

START_TEST(TestRemoveKeyStorageWithArmedRefetchTimer) {
    UA_UInt32 currentTokenId = 1;
    futureKeySize = 0;
    UA_Duration keyLifeTime = 2000;
    UA_PubSubKeyStorage *ks = createKeyStoragewithkeys(
        currentTokenId, futureKeySize, keyLifeTime, 0, SecurityGroupId);
    ck_assert_ptr_ne(ks, NULL);

    lockServer(server);
    ks->sksConfig.endpointUrl =
        UA_STRING_ALLOC("opc.tcp://localhost:4840");
    ck_assert_ptr_ne(ks->sksConfig.endpointUrl.data, NULL);
    unlockServer(server);

    /* With no future key, rollover schedules a one-shot SKS refetch timer. */
    UA_PubSubKeyStorage_keyRolloverCallback(getPSM(server), ks);
    ck_assert_uint_ne(ks->refetchCallbackId, 0);

    UA_Server_removeWriterGroup(server, writerGroup);
    UA_Server_removeReaderGroup(server, readerGroup);
    lockServer(server);
    ck_assert_ptr_eq(UA_PubSubKeyStorage_find(getPSM(server), SecurityGroupId),
                     NULL);
    unlockServer(server);

    /* The deleted storage must not remain as the refetch callback context. */
    UA_fakeSleep(keyLifeTime / 2 + 1);
    UA_Server_run_iterate(server, false);
} END_TEST

START_TEST(TestSetSksClientOwnsEndpointAndAcceptsExistingKeys) {
    addTestWriterGroup(SecurityGroupId);
    ck_assert_uint_eq(UA_Server_disableWriterGroup(server, writerGroup),
                      UA_STATUSCODE_GOOD);

    lockServer(server);
    UA_PubSubKeyStorage *ks = UA_PubSubKeyStorage_find(
        getPSM(server), SecurityGroupId);
    ck_assert_ptr_ne(ks, NULL);
    size_t keyLength = ks->policy->keyMaterialLength;
    UA_ByteString key = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&key, keyLength),
                      UA_STATUSCODE_GOOD);
    memset(key.data, 0x5a, key.length);
    ck_assert_uint_eq(UA_PubSubKeyStorage_installKeyBatch(
        ks, 1, &key, 0, NULL), UA_STATUSCODE_GOOD);
    unlockServer(server);

    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_ptr_ne(client, NULL);
    char endpoint[] = "opc.tcp://localhost:4840";
    UA_StatusCode retval = UA_Server_setSksClient(
        server, SecurityGroupId, UA_Client_getConfig(client), endpoint,
        NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    memset(endpoint, 'x', strlen(endpoint));

    lockServer(server);
    UA_String expected = UA_STRING("opc.tcp://localhost:4840");
    ck_assert(UA_String_equal(&ks->sksConfig.endpointUrl, &expected));
    ck_assert_ptr_ne(ks->sksConfig.endpointUrl.data, endpoint);
    unlockServer(server);

    UA_ByteString_clear(&key);
    UA_Client_delete(client);
} END_TEST

int
main(void) {
    int number_failed = 0;
    TCase *tc_pubsub_keystorage = tcase_create("PubSub KeyStorage");
    tcase_add_checked_fixture(tc_pubsub_keystorage, setup, teardown);
    tcase_add_test(tc_pubsub_keystorage, TestPubSubKeyStorage_initialize);
    tcase_add_test(tc_pubsub_keystorage, TestPubSubKeyStorageSetKeys);
    tcase_add_test(tc_pubsub_keystorage,
                   TestPubSubKeyStorageRejectsInvalidKeyMaterialLengths);
    tcase_add_test(tc_pubsub_keystorage,
                   TestInstallKeyBatchIsAtomicOnInvalidFutureKey);
    tcase_add_test(tc_pubsub_keystorage,
                   TestGetSecurityKeysResponseRejectsWrongVariantTypes);
    tcase_add_test(tc_pubsub_keystorage,
                   TestGetSecurityKeysResponseRejectsWrongVariantShapes);
    tcase_add_test(tc_pubsub_keystorage, TestPubSubKeyStorage_MovetoNextKeyCallback);
    tcase_add_test(tc_pubsub_keystorage, TestPubSubKeystorage_ImportedKey);
    tcase_add_test(tc_pubsub_keystorage, TestPubSubKeyStorage_InitWithWriterGroup);
    tcase_add_test(tc_pubsub_keystorage, TestPubSubKeyStorage_InitWithReaderGroup);
    tcase_add_test(tc_pubsub_keystorage, TestAddingNewGroupToExistingKeyStorage);
    tcase_add_test(tc_pubsub_keystorage, TestGroupUpdatesMoveSharedKeyStorage);
    tcase_add_test(tc_pubsub_keystorage, TestMovedGroupsWaitForNewKeys);
    tcase_add_test(tc_pubsub_keystorage, TestUnchangedGroupUpdateKeepsSharedKeyStorage);
    tcase_add_test(tc_pubsub_keystorage, TestGroupUpdatesReleaseSharedKeyStorage);
    tcase_add_test(tc_pubsub_keystorage,
                   TestWriterGroupUpdatePreservesOldKeyStorageOnAttachFailure);
    tcase_add_test(tc_pubsub_keystorage,
                   TestReaderGroupUpdatePreservesOldKeyStorageOnAttachFailure);
    tcase_add_test(tc_pubsub_keystorage, TestRemoveAPubSubGroupWithKeyStorage);
    tcase_add_test(tc_pubsub_keystorage, TestRemoveGroupsDuringRollover);
    tcase_add_test(tc_pubsub_keystorage, TestRemoveKeyStorageWithArmedRolloverTimer);
    tcase_add_test(tc_pubsub_keystorage, TestRemoveKeyStorageWithArmedRefetchTimer);
    tcase_add_test(tc_pubsub_keystorage,
                   TestSetSksClientOwnsEndpointAndAcceptsExistingKeys);

    Suite *s =
        suite_create("PubSub Keystorage and handling keys for Publisher and Subscriber");
    suite_add_tcase(s, tc_pubsub_keystorage);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
