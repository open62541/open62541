/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (c) 2017 - 2018 Fraunhofer IOSB (Author: Andreas Ebner)
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/server_config_default.h>
#include <open62541/server_pubsub.h>
#include <open62541/plugin/securitypolicy_default.h>

#include "test_helpers.h"
#include "pubsub_test_helpers.h"
#include "ua_server_internal.h"
#include "ua_pubsub_internal.h"
#include "ua_pubsub_keystorage.h"

#include <check.h>
#include <stdlib.h>

#define UA_AES128CTR_SIGNING_KEY_LENGTH 32
#define UA_AES128CTR_KEY_LENGTH 16
#define UA_AES128CTR_KEYNONCE_LENGTH 4

UA_Byte signingKey[UA_AES128CTR_SIGNING_KEY_LENGTH] = {0};
UA_Byte encryptingKey[UA_AES128CTR_KEY_LENGTH] = {0};
UA_Byte keyNonce[UA_AES128CTR_KEYNONCE_LENGTH] = {0};
static size_t generatedNonces;

static UA_StatusCode
generateRepeatedNonce(UA_PubSubSecurityPolicy *policy, void *policyContext,
                      UA_ByteString *out) {
    (void)policy;
    (void)policyContext;
    memset(out->data, 0, out->length);
    generatedNonces++;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
discardNetworkMessage(UA_ConnectionManager *cm, uintptr_t connectionId,
                      const UA_KeyValueMap *params, UA_ByteString *buf) {
    (void)params;
    cm->freeNetworkBuffer(cm, connectionId, buf);
    return UA_STATUSCODE_GOOD;
}

UA_Server *server = NULL;
UA_NodeId connection1, connection2, writerGroup1, writerGroup2, writerGroup3,
        publishedDataSet1, publishedDataSet2, dataSetWriter1, dataSetWriter2, dataSetWriter3;

static size_t generatedNonceLength;

static UA_StatusCode
stubNewContext(UA_PubSubSecurityPolicy *policy, const UA_ByteString *signingKey,
               const UA_ByteString *encryptingKey, const UA_ByteString *keyNonce,
               void **context) {
    (void)signingKey;
    (void)encryptingKey;
    (void)keyNonce;
    *context = policy;
    return UA_STATUSCODE_GOOD;
}

static void
stubDeleteContext(UA_PubSubSecurityPolicy *policy, void *context) {
    (void)policy;
    (void)context;
}

static UA_StatusCode
stubVerify(const UA_PubSubSecurityPolicy *policy, void *context,
           const UA_ByteString *message, const UA_ByteString *signature) {
    (void)policy;
    (void)context;
    (void)message;
    (void)signature;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
stubSign(const UA_PubSubSecurityPolicy *policy, void *context,
         const UA_ByteString *message, UA_ByteString *signature) {
    return stubVerify(policy, context, message, signature);
}

static size_t
stubGetSize(const UA_PubSubSecurityPolicy *policy, const void *context) {
    (void)policy;
    (void)context;
    return 0;
}

static UA_StatusCode
stubCrypt(const UA_PubSubSecurityPolicy *policy, void *context,
          UA_ByteString *data) {
    (void)policy;
    (void)context;
    (void)data;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
stubSetKeys(UA_PubSubSecurityPolicy *policy, void *context,
            const UA_ByteString *signingKey, const UA_ByteString *encryptingKey,
            const UA_ByteString *keyNonce) {
    (void)policy;
    (void)context;
    (void)signingKey;
    (void)encryptingKey;
    (void)keyNonce;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
stubGenerateKey(UA_PubSubSecurityPolicy *policy, void *context,
                const UA_ByteString *secret, const UA_ByteString *seed,
                UA_ByteString *out) {
    (void)policy;
    (void)context;
    (void)secret;
    (void)seed;
    memset(out->data, 0, out->length);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
stubGenerateNonce(UA_PubSubSecurityPolicy *policy, void *context,
                  UA_ByteString *out) {
    (void)policy;
    (void)context;
    generatedNonceLength = out->length;
    memset(out->data, 0x5a, out->length);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
stubSetMessageNonce(UA_PubSubSecurityPolicy *policy, void *context,
                    const UA_ByteString *nonce) {
    (void)context;
    return nonce->length == policy->messageNonceLength ?
        UA_STATUSCODE_GOOD : UA_STATUSCODE_BADSECURITYCHECKSFAILED;
}

static void
stubClear(UA_PubSubSecurityPolicy *policy) {
    (void)policy;
}

static UA_PubSubSecurityPolicy
makeStubPolicy(size_t messageNonceLength) {
    UA_PubSubSecurityPolicy policy;
    memset(&policy, 0, sizeof(policy));
    policy.policyUri = UA_STRING("urn:open62541:test:variable-nonce");
    policy.newGroupContext = stubNewContext;
    policy.deleteGroupContext = stubDeleteContext;
    policy.verify = stubVerify;
    policy.sign = stubSign;
    policy.getSignatureSize = stubGetSize;
    policy.getSignatureKeyLength = stubGetSize;
    policy.getEncryptionKeyLength = stubGetSize;
    policy.encrypt = stubCrypt;
    policy.decrypt = stubCrypt;
    policy.setSecurityKeys = stubSetKeys;
    policy.generateKey = stubGenerateKey;
    policy.generateNonce = stubGenerateNonce;
    policy.keyMaterialLength = 4;
    policy.messageNonceLength = messageNonceLength;
    policy.setMessageNonce = stubSetMessageNonce;
    policy.clear = stubClear;
    return policy;
}

START_TEST(SecurityTokenIdMustMatchActiveKey) {
    UA_PubSubSecurityPolicy policy = makeStubPolicy(8);
    UA_ReaderGroup rg;
    memset(&rg, 0, sizeof(rg));
    rg.config.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    rg.config.securityPolicy = &policy;
    rg.securityPolicyContext = &policy;
    rg.securityTokenId = 1;

    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.securityEnabled = true;
    nm.securityHeader.networkMessageSigned = true;
    nm.securityHeader.securityTokenId = 2;

    UA_Byte storage;
    UA_ByteString buffer = {0, &storage};
    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.pos = &storage;
    ctx.end = &storage;

    ck_assert_uint_eq(verifyAndDecryptNetworkMessage(NULL, buffer, &ctx, &nm, &rg),
                      UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_ptr_eq(rg.securityPolicyContext, &policy);
    ck_assert_uint_eq(rg.securityTokenId, 1);
} END_TEST

#ifdef UA_ENABLE_PUBSUB_SKS
static UA_StatusCode
keyedNewContext(UA_PubSubSecurityPolicy *policy,
                const UA_ByteString *signingKey,
                const UA_ByteString *encryptingKey,
                const UA_ByteString *keyNonce, void **context) {
    (void)policy;
    (void)encryptingKey;
    (void)keyNonce;
    if(!signingKey || signingKey->length != 1)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    UA_Byte *key = (UA_Byte*)UA_malloc(1);
    if(!key)
        return UA_STATUSCODE_BADOUTOFMEMORY;
    *key = signingKey->data[0];
    *context = key;
    return UA_STATUSCODE_GOOD;
}

static void
keyedDeleteContext(UA_PubSubSecurityPolicy *policy, void *context) {
    (void)policy;
    UA_free(context);
}

static UA_StatusCode
keyedVerify(const UA_PubSubSecurityPolicy *policy, void *context,
            const UA_ByteString *message, const UA_ByteString *signature) {
    (void)policy;
    (void)message;
    if(!context || signature->length != 1 ||
       *(UA_Byte*)context != signature->data[0])
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
keyedSetKeys(UA_PubSubSecurityPolicy *policy, void *context,
             const UA_ByteString *signingKey,
             const UA_ByteString *encryptingKey,
             const UA_ByteString *keyNonce) {
    (void)policy;
    (void)encryptingKey;
    (void)keyNonce;
    if(!context || !signingKey || signingKey->length != 1)
        return UA_STATUSCODE_BADSECURITYCHECKSFAILED;
    *(UA_Byte*)context = signingKey->data[0];
    return UA_STATUSCODE_GOOD;
}

static size_t
stubGetOne(const UA_PubSubSecurityPolicy *policy, const void *context) {
    (void)policy;
    (void)context;
    return 1;
}

START_TEST(SecurityTokenRolloverIsCommittedAfterVerification) {
    UA_PubSubSecurityPolicy policy = makeStubPolicy(0);
    policy.newGroupContext = keyedNewContext;
    policy.deleteGroupContext = keyedDeleteContext;
    policy.verify = keyedVerify;
    policy.setSecurityKeys = keyedSetKeys;
    policy.getSignatureSize = stubGetOne;
    policy.getSignatureKeyLength = stubGetOne;
    policy.keyMaterialLength = 1;

    UA_PubSubKeyStorage ks;
    memset(&ks, 0, sizeof(ks));
    TAILQ_INIT(&ks.keyList);
    ks.policy = &policy;
    UA_Byte key2Data = 2;
    UA_Byte key3Data = 3;
    UA_ByteString key2 = {1, &key2Data};
    UA_ByteString key3 = {1, &key3Data};
    ck_assert_ptr_nonnull(UA_PubSubKeyStorage_push(&ks, &key2, 2));
    ck_assert_ptr_nonnull(UA_PubSubKeyStorage_push(&ks, &key3, 3));

    UA_ReaderGroup rg;
    memset(&rg, 0, sizeof(rg));
    rg.config.securityMode = UA_MESSAGESECURITYMODE_SIGN;
    rg.config.securityPolicy = &policy;
    rg.keyStorage = &ks;
    rg.securityTokenId = 1;
    UA_Byte key1Data = 1;
    UA_ByteString key1 = {1, &key1Data};
    ck_assert_uint_eq(keyedNewContext(&policy, &key1, NULL, NULL,
                                     &rg.securityPolicyContext),
                      UA_STATUSCODE_GOOD);

    UA_NetworkMessage nm;
    memset(&nm, 0, sizeof(nm));
    nm.securityEnabled = true;
    nm.securityHeader.networkMessageSigned = true;
    nm.securityHeader.securityTokenId = 2;
    nm.securityHeader.messageNonceSize = 8;
    nm.securityHeader.messageNonce[4] = 1;

    UA_Byte validSignature = 2;
    UA_ByteString validBuffer = {1, &validSignature};
    Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.pos = &validSignature;
    ctx.end = &validSignature + 1;
    ck_assert_uint_eq(verifyAndDecryptNetworkMessage(NULL, validBuffer, &ctx,
                                                     &nm, &rg),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rg.securityTokenId, 2);
    ck_assert_uint_eq(*(UA_Byte*)rg.securityPolicyContext, 2);

    /* A forged packet for another stored token must not replace the active
     * context when its signature does not verify with that token's key. */
    nm.securityHeader.securityTokenId = 3;
    UA_Byte invalidSignature = 0;
    UA_ByteString invalidBuffer = {1, &invalidSignature};
    memset(&ctx, 0, sizeof(ctx));
    ctx.pos = &invalidSignature;
    ctx.end = &invalidSignature + 1;
    ck_assert_uint_eq(verifyAndDecryptNetworkMessage(NULL, invalidBuffer, &ctx,
                                                     &nm, &rg),
                      UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_uint_eq(rg.securityTokenId, 2);
    ck_assert_uint_eq(*(UA_Byte*)rg.securityPolicyContext, 2);

    /* Accept the next stored key, then replay the previously accepted token.
     * A valid old signature must not restore that token's active context. */
    validSignature = 3;
    ctx.pos = &validSignature;
    ctx.end = &validSignature + 1;
    ck_assert_uint_eq(verifyAndDecryptNetworkMessage(NULL, validBuffer, &ctx,
                                                     &nm, &rg),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rg.securityTokenId, 3);

    validSignature = 2;
    nm.securityHeader.securityTokenId = 2;
    ctx.pos = &validSignature;
    ctx.end = &validSignature + 1;
    ck_assert_uint_eq(verifyAndDecryptNetworkMessage(NULL, validBuffer, &ctx,
                                                     &nm, &rg),
                      UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_uint_eq(rg.securityTokenId, 3);
    ck_assert_uint_eq(*(UA_Byte*)rg.securityPolicyContext, 3);

    policy.deleteGroupContext(&policy, rg.securityPolicyContext);
    UA_PubSubKeyStorage_clearKeyList(&ks);
} END_TEST
#endif

static void setup(void) {
    generatedNonces = 0;
    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Discard outgoing packets so the test does not depend on the host's
     * multicast routing configuration. */
    UA_EventLoop *el = config->eventLoop;
    UA_String udp = UA_STRING("udp");
    UA_Boolean udpFound = false;
    for(UA_EventSource *es = el->eventSources; es; es = es->next) {
        if(es->eventSourceType != UA_EVENTSOURCETYPE_CONNECTIONMANAGER)
            continue;
        UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
        if(!UA_String_equal(&udp, &cm->protocol))
            continue;
        cm->sendWithConnection = discardNetworkMessage;
        udpFound = true;
        break;
    }
    ck_assert(udpFound);

    config->pubSubConfig.securityPolicies = (UA_PubSubSecurityPolicy*)
        UA_malloc(sizeof(UA_PubSubSecurityPolicy));
    config->pubSubConfig.securityPoliciesSize = 1;
    UA_PubSubSecurityPolicy_Aes128Ctr(config->pubSubConfig.securityPolicies,
                                      config->logging);

    UA_StatusCode retVal = UA_Server_run_startup(server);
    //add 2 connections
    UA_PubSubConnectionConfig connectionConfig;
    memset(&connectionConfig, 0, sizeof(UA_PubSubConnectionConfig));
    connectionConfig.name = UA_STRING("UADP Connection");
    UA_NetworkAddressUrlDataType networkAddressUrl = UA_PUBSUB_TEST_NETWORKADDRESSURL(UA_PUBSUB_TEST_UDP_MULTICAST_URL_4840);
    UA_Variant_setScalar(&connectionConfig.address, &networkAddressUrl,
                         &UA_TYPES[UA_TYPES_NETWORKADDRESSURLDATATYPE]);
    connectionConfig.transportProfileUri = UA_STRING("http://opcfoundation.org/UA-Profile/Transport/pubsub-udp-uadp");
    retVal |= UA_Server_addPubSubConnection(server, &connectionConfig, &connection1);
    retVal |= UA_Server_addPubSubConnection(server, &connectionConfig, &connection2);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
}

static void teardown(void) {
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(SinglePublishDataSetField) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_StatusCode retVal = UA_STATUSCODE_GOOD;
    UA_WriterGroupConfig writerGroupConfig;
    memset(&writerGroupConfig, 0, sizeof(writerGroupConfig));
    writerGroupConfig.name = UA_STRING("WriterGroup 1");
    writerGroupConfig.publishingInterval = 10;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    retVal |= UA_Server_addWriterGroup(server, connection1, &writerGroupConfig, &writerGroup1);
    retVal |= UA_Server_enableWriterGroup(server, writerGroup1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    writerGroupConfig.name = UA_STRING("WriterGroup 2");
    writerGroupConfig.publishingInterval = 50;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    retVal |= UA_Server_addWriterGroup(server, connection2, &writerGroupConfig, &writerGroup2);
    retVal |= UA_Server_enableWriterGroup(server, writerGroup2);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    retVal |= UA_Server_enableAllPubSubComponents(server);

    writerGroupConfig.name = UA_STRING("WriterGroup 3");
    writerGroupConfig.publishingInterval = 100;
    writerGroupConfig.encodingMimeType = UA_PUBSUB_ENCODING_UADP;

    writerGroupConfig.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    writerGroupConfig.securityPolicy = &config->pubSubConfig.securityPolicies[0];

    retVal |= UA_Server_addWriterGroup(server, connection2, &writerGroupConfig, &writerGroup3);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_PublishedDataSetConfig pdsConfig;
    memset(&pdsConfig, 0, sizeof(UA_PublishedDataSetConfig));
    pdsConfig.publishedDataSetType = UA_PUBSUB_DATASET_PUBLISHEDITEMS;
    pdsConfig.name = UA_STRING("PublishedDataSet 1");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet1).addResult;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
    pdsConfig.name = UA_STRING("PublishedDataSet 2");
    retVal |= UA_Server_addPublishedDataSet(server, &pdsConfig, &publishedDataSet2).addResult;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig dataSetFieldConfig;
    memset(&dataSetFieldConfig, 0, sizeof(UA_DataSetFieldConfig));
    dataSetFieldConfig.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    dataSetFieldConfig.field.variable.fieldNameAlias = UA_STRING("Server localtime");
    dataSetFieldConfig.field.variable.promotedField = UA_FALSE;
    dataSetFieldConfig.field.variable.publishParameters.publishedVariable = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME);
    dataSetFieldConfig.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    retVal |= UA_Server_addDataSetField(server, publishedDataSet1, &dataSetFieldConfig, NULL).result;
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_DataSetWriterConfig dataSetWriterConfig;
    memset(&dataSetWriterConfig, 0, sizeof(dataSetWriterConfig));
    dataSetWriterConfig.name = UA_STRING("DataSetWriter 1");
    retVal |= UA_Server_addDataSetWriter(server, writerGroup3, publishedDataSet1,
                                         &dataSetWriterConfig, &dataSetWriter1);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_ByteString sk = {UA_AES128CTR_SIGNING_KEY_LENGTH, signingKey};
    UA_ByteString ek = {UA_AES128CTR_KEY_LENGTH, encryptingKey};
    UA_ByteString kn = {UA_AES128CTR_KEYNONCE_LENGTH, keyNonce};

    UA_Server_setWriterGroupEncryptionKeys(server, writerGroup3, 1, sk, ek, kn);

    retVal |= UA_Server_enableAllPubSubComponents(server);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);

    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, writerGroup3);
    ck_assert(wg != NULL);
    config->pubSubConfig.securityPolicies[0].generateNonce = generateRepeatedNonce;
    UA_UInt32 initialSequence = wg->nonceSequenceNumber;
    UA_WriterGroup_publishCallback(psm, wg);
    UA_WriterGroup_publishCallback(psm, wg);
    ck_assert_uint_eq(wg->nonceSequenceNumber, initialSequence + 2);
    ck_assert_uint_eq(generatedNonces, 2);
    ck_assert_int_eq(retVal, UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(SecurityPolicyContractIsValidatedAtGroupCreationAndUpdate) {
    UA_PubSubSecurityPolicy policy = makeStubPolicy(0);
    ck_assert_uint_eq(policy.keyMaterialLength, 4);
    ck_assert_uint_eq(policy.messageNonceLength, 0);

    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("invalid-policy-writer");
    wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    wgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    wgc.securityPolicy = &policy;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, NULL),
                      UA_STATUSCODE_BADSECURITYPOLICYREJECTED);

    UA_ReaderGroupConfig rgc;
    memset(&rgc, 0, sizeof(rgc));
    rgc.name = UA_STRING("invalid-policy-reader");
    rgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    rgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    rgc.securityPolicy = &policy;
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, connection1, &rgc, NULL),
                      UA_STATUSCODE_BADSECURITYPOLICYREJECTED);

    /* Publishers and subscribers with externally supplied keys do not need
     * key derivation (for example, the PKCS#11 policies). */
    policy = makeStubPolicy(8);
    policy.generateKey = NULL;
    UA_NodeId wgId, rgId;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &wgId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, connection1, &rgc, &rgId),
                      UA_STATUSCODE_GOOD);

    /* Rejected updates must leave both disabled groups usable with the
     * policy originally accepted at creation. */
    UA_PubSubSecurityPolicy invalid = makeStubPolicy(0);
    wgc.securityPolicy = &invalid;
    rgc.securityPolicy = &invalid;
    ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, wgId, &wgc),
                      UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, rgId, &rgc),
                      UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    UA_PubSubManager *psm = getPSM(server);
    ck_assert_ptr_eq(UA_WriterGroup_find(psm, wgId)->config.securityPolicy, &policy);
    ck_assert_ptr_eq(UA_ReaderGroup_find(psm, rgId)->config.securityPolicy, &policy);

    ck_assert_uint_eq(UA_Server_removeWriterGroup(server, wgId), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, rgId), UA_STATUSCODE_GOOD);
} END_TEST

/* The application owns the SecurityPolicy. It can clear the policy as soon as
 * the group is removed, also within a callback. */
static UA_PubSubSecurityPolicy *ownedPolicy;
static UA_NodeId ownedGroup;

static UA_StatusCode
removeGroupOnRead(UA_Server *s, const UA_NodeId *sessionId, void *sessionContext,
                  const UA_NodeId *nodeId, void *nodeContext, UA_Boolean includeTimestamp,
                  const UA_NumericRange *range, UA_DataValue *value) {
    /* Adding the variable already reads the value */
    if(!UA_NodeId_isNull(&ownedGroup)) {
        ck_assert_uint_eq(UA_Server_removeWriterGroup(s, ownedGroup), UA_STATUSCODE_GOOD);
        memset(ownedPolicy, 0, sizeof(*ownedPolicy));
    }
    UA_Int32 v = 1;
    value->hasValue = true;
    return UA_Variant_setScalarCopy(&value->value, &v, &UA_TYPES[UA_TYPES_INT32]);
}

START_TEST(SecurityPolicyIsUnusedAfterRemoval) {
    UA_PubSubSecurityPolicy policy = makeStubPolicy(8);
    ownedPolicy = &policy;
    ownedGroup = UA_NODEID_NULL;
    UA_ByteString empty = UA_BYTESTRING_NULL;

    UA_ReaderGroupConfig rgc;
    memset(&rgc, 0, sizeof(rgc));
    rgc.name = UA_STRING("owned-policy-reader");
    rgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    rgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    rgc.securityPolicy = &policy;
    UA_NodeId rgId;
    ck_assert_uint_eq(UA_Server_addReaderGroup(server, connection1, &rgc, &rgId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setReaderGroupEncryptionKeys(server, rgId, 1,
                                                             empty, empty, empty),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_removeReaderGroup(server, rgId), UA_STATUSCODE_GOOD);
    memset(&policy, 0, sizeof(policy));
    policy = makeStubPolicy(8);

    UA_DataSource source = {removeGroupOnRead, NULL};
    UA_VariableAttributes attr = UA_VariableAttributes_default;
    UA_NodeId varId = UA_NODEID_STRING(1, "owned-policy-variable");
    ck_assert_uint_eq(UA_Server_addDataSourceVariableNode(server, varId,
                          UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(HASCOMPONENT),
                          UA_QUALIFIEDNAME(1, "owned-policy-variable"),
                          UA_NS0ID(BASEDATAVARIABLETYPE), attr, source, NULL, NULL),
                      UA_STATUSCODE_GOOD);

    UA_PublishedDataSetConfig pdc;
    memset(&pdc, 0, sizeof(pdc));
    pdc.name = UA_STRING("owned-policy-data");
    UA_NodeId pdsId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pdc, &pdsId).addResult,
                      UA_STATUSCODE_GOOD);
    /* Adding the field reads the value */
    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    field.field.variable.fieldNameAlias = UA_STRING("value");
    field.field.variable.publishParameters.publishedVariable =
        UA_NS0ID(SERVER_SERVERSTATUS_STATE);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_NodeId fieldId;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &field, &fieldId).result,
                      UA_STATUSCODE_GOOD);
    lockServer(server);
    UA_PublishedDataSet *pds = UA_PublishedDataSet_find(getPSM(server), pdsId);
    ck_assert_ptr_ne(pds, NULL);
    UA_PublishedVariableDataType *pv =
        &TAILQ_FIRST(&pds->fields)->config.field.variable.publishParameters;
    pv->publishedVariable = varId; /* Static string, not freed */
    unlockServer(server);

    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("owned-policy-writer");
    wgc.publishingInterval = 10000;
    wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    wgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    wgc.securityPolicy = &policy;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &ownedGroup),
                      UA_STATUSCODE_GOOD);
    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("owned-policy-dsw");
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, ownedGroup, pdsId, &dswc, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setWriterGroupEncryptionKeys(server, ownedGroup, 1,
                                                             empty, empty, empty),
                      UA_STATUSCODE_GOOD);
    if(_i == 0) {
        UA_PubSubOffsetTable ot;
        ck_assert_uint_eq(UA_Server_computeWriterGroupOffsetTable(server, ownedGroup, &ot),
                          UA_STATUSCODE_BADNOTFOUND);
    } else {
        ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server), UA_STATUSCODE_GOOD);
        UA_Server_triggerWriterGroupPublish(server, ownedGroup);
    }
    UA_PubSubState state;
    ck_assert_uint_eq(UA_Server_getWriterGroupState(server, ownedGroup, &state),
                      UA_STATUSCODE_BADNOTFOUND);

    lockServer(server);
    UA_NodeId_init(&pv->publishedVariable);
    unlockServer(server);
    ck_assert_uint_eq(UA_Server_removePublishedDataSet(server, pdsId), UA_STATUSCODE_GOOD);
} END_TEST

static size_t liveContexts;

/* Remember the policy that created the context */
static UA_StatusCode
ownedNewContext(UA_PubSubSecurityPolicy *policy, const UA_ByteString *signingKey,
                const UA_ByteString *encryptingKey, const UA_ByteString *keyNonce,
                void **context) {
    UA_PubSubSecurityPolicy **owner = (UA_PubSubSecurityPolicy**)UA_malloc(sizeof(*owner));
    ck_assert_ptr_ne(owner, NULL);
    *owner = policy;
    *context = owner;
    liveContexts++;
    return UA_STATUSCODE_GOOD;
}

static void
ownedDeleteContext(UA_PubSubSecurityPolicy *policy, void *context) {
    ck_assert_ptr_eq(*(UA_PubSubSecurityPolicy**)context, policy);
    UA_free(context);
    liveContexts--;
}

static UA_StatusCode
ownedSetKeys(UA_PubSubSecurityPolicy *policy, void *context,
             const UA_ByteString *signingKey, const UA_ByteString *encryptingKey,
             const UA_ByteString *keyNonce) {
    ck_assert_ptr_eq(*(UA_PubSubSecurityPolicy**)context, policy);
    return UA_STATUSCODE_GOOD;
}

/* The keys and their context end with the policy that created them */
START_TEST(ChangeSecurityPolicyOfGroup) {
    UA_Boolean writer = _i < 2;
    UA_Boolean replace = _i % 2 == 0; /* Or remove the policy */
    UA_PubSubSecurityPolicy policies[2];
    for(size_t i = 0; i < 2; i++) {
        policies[i] = makeStubPolicy(8);
        policies[i].newGroupContext = ownedNewContext;
        policies[i].deleteGroupContext = ownedDeleteContext;
        policies[i].setSecurityKeys = ownedSetKeys;
    }
    UA_MessageSecurityMode mode = replace ?
        UA_MESSAGESECURITYMODE_SIGNANDENCRYPT : UA_MESSAGESECURITYMODE_NONE;
    UA_PubSubSecurityPolicy *next = replace ? &policies[1] : NULL;
    UA_ByteString empty = UA_BYTESTRING_NULL;
    liveContexts = 0;

    UA_NodeId id;
    if(writer) {
        UA_WriterGroupConfig wgc;
        memset(&wgc, 0, sizeof(wgc));
        wgc.name = UA_STRING("changed-policy");
        wgc.publishingInterval = 10000;
        wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
        wgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
        wgc.securityPolicy = &policies[0];
        ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &id),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setWriterGroupEncryptionKeys(server, id, 1,
                              empty, empty, empty), UA_STATUSCODE_GOOD);
        wgc.securityMode = mode;
        wgc.securityPolicy = next;
        ck_assert_uint_eq(liveContexts, 1);
        ck_assert_uint_eq(UA_Server_updateWriterGroupConfig(server, id, &wgc),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(liveContexts, 0);
        lockServer(server);
        UA_WriterGroup *wg = UA_WriterGroup_find(getPSM(server), id);
        ck_assert_ptr_eq(wg->securityPolicyContext, NULL);
        ck_assert_uint_eq(wg->securityTokenId, 0);
        unlockServer(server);
        if(replace)
            ck_assert_uint_eq(UA_Server_setWriterGroupEncryptionKeys(server, id, 1,
                                  empty, empty, empty), UA_STATUSCODE_GOOD);
    } else {
        UA_ReaderGroupConfig rgc;
        memset(&rgc, 0, sizeof(rgc));
        rgc.name = UA_STRING("changed-policy");
        rgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
        rgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
        rgc.securityPolicy = &policies[0];
        ck_assert_uint_eq(UA_Server_addReaderGroup(server, connection1, &rgc, &id),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setReaderGroupEncryptionKeys(server, id, 1,
                              empty, empty, empty), UA_STATUSCODE_GOOD);
        lockServer(server);
        UA_ReaderGroup *rg = UA_ReaderGroup_find(getPSM(server), id);
        rg->replayHistory[0].inUse = true;
        unlockServer(server);
        rgc.securityMode = mode;
        rgc.securityPolicy = next;
        ck_assert_uint_eq(liveContexts, 1);
        ck_assert_uint_eq(UA_Server_updateReaderGroupConfig(server, id, &rgc),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(liveContexts, 0);
        lockServer(server);
        ck_assert_ptr_eq(rg->securityPolicyContext, NULL);
        ck_assert_uint_eq(rg->securityTokenId, 0);
        ck_assert(!rg->replayHistory[0].inUse);
        unlockServer(server);
        if(replace)
            ck_assert_uint_eq(UA_Server_setReaderGroupEncryptionKeys(server, id, 1,
                                  empty, empty, empty), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(liveContexts, replace ? 1 : 0);
    ck_assert_uint_eq(writer ? UA_Server_removeWriterGroup(server, id) :
                      UA_Server_removeReaderGroup(server, id), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(liveContexts, 0);
} END_TEST

START_TEST(CustomMessageNonceLengthIsUsed) {
    UA_PubSubSecurityPolicy policy = makeStubPolicy(12);
    ck_assert_uint_eq(policy.messageNonceLength, 12);

    UA_WriterGroupConfig wgc;
    memset(&wgc, 0, sizeof(wgc));
    wgc.name = UA_STRING("variable-nonce-writer");
    wgc.publishingInterval = 100;
    wgc.encodingMimeType = UA_PUBSUB_ENCODING_UADP;
    wgc.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    wgc.securityPolicy = &policy;
    UA_NodeId wgId;
    ck_assert_uint_eq(UA_Server_addWriterGroup(server, connection1, &wgc, &wgId),
                      UA_STATUSCODE_GOOD);

    UA_PublishedDataSetConfig pdc;
    memset(&pdc, 0, sizeof(pdc));
    pdc.name = UA_STRING("variable-nonce-data");
    UA_NodeId pdsId;
    ck_assert_uint_eq(UA_Server_addPublishedDataSet(server, &pdc, &pdsId).addResult,
                      UA_STATUSCODE_GOOD);

    UA_DataSetFieldConfig field;
    memset(&field, 0, sizeof(field));
    field.dataSetFieldType = UA_PUBSUB_DATASETFIELD_VARIABLE;
    field.field.variable.fieldNameAlias = UA_STRING("state");
    field.field.variable.publishParameters.publishedVariable =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    field.field.variable.publishParameters.attributeId = UA_ATTRIBUTEID_VALUE;
    ck_assert_uint_eq(UA_Server_addDataSetField(server, pdsId, &field, NULL).result,
                      UA_STATUSCODE_GOOD);

    UA_DataSetWriterConfig dswc;
    memset(&dswc, 0, sizeof(dswc));
    dswc.name = UA_STRING("variable-nonce-dsw");
    ck_assert_uint_eq(UA_Server_addDataSetWriter(server, wgId, pdsId, &dswc, NULL),
                      UA_STATUSCODE_GOOD);

    UA_ByteString empty = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_Server_setWriterGroupEncryptionKeys(server, wgId, 1,
                                                             empty, empty, empty),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_enableAllPubSubComponents(server),
                      UA_STATUSCODE_GOOD);
    generatedNonceLength = 0;
    UA_PubSubManager *psm = getPSM(server);
    UA_WriterGroup *wg = UA_WriterGroup_find(psm, wgId);
    UA_WriterGroup_publishCallback(psm, wg);
    ck_assert_uint_eq(generatedNonceLength, 8);
    ck_assert_uint_eq(wg->config.securityPolicy->messageNonceLength, 12);

    UA_Server_removeWriterGroup(server, wgId);
    UA_Server_removePublishedDataSet(server, pdsId);
} END_TEST

int main(void) {
    TCase *tc_pubsub_publish = tcase_create("PubSub publish DataSetFields");
    tcase_add_checked_fixture(tc_pubsub_publish, setup, teardown);
    tcase_add_test(tc_pubsub_publish, SinglePublishDataSetField);
    tcase_add_test(tc_pubsub_publish, SecurityPolicyContractIsValidatedAtGroupCreationAndUpdate);
    tcase_add_loop_test(tc_pubsub_publish, SecurityPolicyIsUnusedAfterRemoval, 0, 2);
    tcase_add_loop_test(tc_pubsub_publish, ChangeSecurityPolicyOfGroup, 0, 4);
    tcase_add_test(tc_pubsub_publish, CustomMessageNonceLengthIsUsed);
    tcase_add_test(tc_pubsub_publish, SecurityTokenIdMustMatchActiveKey);
#ifdef UA_ENABLE_PUBSUB_SKS
    tcase_add_test(tc_pubsub_publish,
                   SecurityTokenRolloverIsCommittedAfterVerification);
#endif

    Suite *s = suite_create("PubSub WriterGroups/Writer/Fields handling and publishing");
    suite_add_tcase(s, tc_pubsub_publish);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
