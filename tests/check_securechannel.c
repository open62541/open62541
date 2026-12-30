/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <open62541/transport_generated.h>
#include <open62541/types_generated.h>
#include <open62541/server_config_default.h>

#include "ua_securechannel.h"
#include "server/ua_server_internal.h"
#include "util/ua_util_internal.h"
#include "ua_services.h"

#include "testing_networklayers.h"
#include "testing_policy.h"

#include <stdlib.h>
#include <check.h>

#define UA_BYTESTRING_STATIC(s) {sizeof(s)-1, (UA_Byte*)(s)}

// Some default testing sizes. Can be overwritten in testing functions.
#define DEFAULT_SYM_ENCRYPTION_BLOCK_SIZE 2
#define DEFAULT_SYM_SIGNING_KEY_LENGTH 3
#define DEFAULT_SYM_ENCRYPTION_KEY_LENGTH 5
#define DEFAULT_ASYM_REMOTE_SIGNATURE_SIZE 7
#define DEFAULT_ASYM_LOCAL_SIGNATURE_SIZE 11
#define DEFAULT_SYM_SIGNATURE_SIZE 13
#define DEFAULT_ASYM_REMOTE_PLAINTEXT_BLOCKSIZE 256
#define DEFAULT_ASYM_REMOTE_BLOCKSIZE 256

static UA_SecureChannel testChannel;
static UA_ByteString dummyCertificate =
    UA_BYTESTRING_STATIC("DUMMY CERTIFICATE DUMMY CERTIFICATE DUMMY CERTIFICATE");
static UA_SecurityPolicy dummyPolicy;
static UA_ConnectionManager *testCM;

static funcs_called fCalled;
static key_sizes keySizes;

static void
setup_secureChannel(void) {
    TestingPolicy(&dummyPolicy, dummyCertificate, &fCalled, &keySizes);
    UA_SecureChannel_init(&testChannel);
    testChannel.config = UA_ConnectionConfig_default;
    UA_SecureChannel_setSecurityPolicy(&testChannel, &dummyPolicy, &dummyCertificate);

    testCM = TestConnectionManager_new("tcp", NULL);
    testChannel.connectionManager = testCM;
    testChannel.state = UA_SECURECHANNELSTATE_OPEN;
}

static void
teardown_secureChannel(void) {
    UA_SecureChannel_clear(&testChannel);
    dummyPolicy.clear(&dummyPolicy);
    UA_ConnectionManager *cm = testCM;
    testCM = NULL;
    cm->eventSource.free(&cm->eventSource);
}

static void
setup_funcs_called(void) {
    memset(&fCalled, 0, sizeof(struct funcs_called));
}

static void
teardown_funcs_called(void) {
    memset(&fCalled, 0, sizeof(struct funcs_called));
}

static void
setup_key_sizes(void) {
    memset(&keySizes, 0, sizeof(struct key_sizes));

    keySizes.sym_sig_keyLen = DEFAULT_SYM_SIGNING_KEY_LENGTH;
    keySizes.sym_enc_blockSize = DEFAULT_SYM_ENCRYPTION_BLOCK_SIZE;
    keySizes.sym_enc_keyLen = DEFAULT_SYM_ENCRYPTION_KEY_LENGTH;
    keySizes.sym_sig_size = DEFAULT_SYM_SIGNATURE_SIZE;

    keySizes.asym_lcl_sig_size = DEFAULT_ASYM_LOCAL_SIGNATURE_SIZE;
    keySizes.asym_rmt_sig_size = DEFAULT_ASYM_REMOTE_SIGNATURE_SIZE;

    keySizes.asym_rmt_ptext_blocksize = DEFAULT_ASYM_REMOTE_PLAINTEXT_BLOCKSIZE;
    keySizes.asym_rmt_blocksize = DEFAULT_ASYM_REMOTE_BLOCKSIZE;
    keySizes.asym_rmt_enc_key_size = 2048;
    keySizes.asym_lcl_enc_key_size = 1024;
}

static void
teardown_key_sizes(void) {
    memset(&keySizes, 0, sizeof(struct key_sizes));
}

/* OPC UA Part 6, 6.8.1: for ECC policies without AuthenticatedEncryption in
 * the SecurityMode Sign, the encrypting key and IV are not part of L (the
 * length of the derived key material, also part of the HKDF salt). The
 * generateKey call of the SecurityPolicy gets L as the output length. */
static size_t derivedLength;
static UA_StatusCode
(*testingGenerateKey)(const UA_SecurityPolicy *policy,
                      void *channelContext, UA_KeyDerivationDirection direction,
                      const UA_ByteString *localNonce, const UA_ByteString *remoteNonce,
                      UA_ByteString *ikmInOut, UA_ByteString *out);

static UA_StatusCode
recordGenerateKey(const UA_SecurityPolicy *policy,
                  void *channelContext, UA_KeyDerivationDirection direction,
                  const UA_ByteString *localNonce, const UA_ByteString *remoteNonce,
                  UA_ByteString *ikmInOut, UA_ByteString *out) {
    derivedLength = out->length;
    return testingGenerateKey(policy, channelContext, direction, localNonce, remoteNonce, ikmInOut, out);
}

static const struct {
    UA_SecurityPolicyType policyType;
    UA_MessageSecurityMode securityMode;
    size_t derivedLength;
} keyLengthCases[] = {
    /* Only the signing key */
    {UA_SECURITYPOLICYTYPE_ECC, UA_MESSAGESECURITYMODE_SIGN,
     DEFAULT_SYM_SIGNING_KEY_LENGTH},
    /* Signing key, encrypting key and IV (the block size) */
    {UA_SECURITYPOLICYTYPE_ECC, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
     DEFAULT_SYM_SIGNING_KEY_LENGTH + DEFAULT_SYM_ENCRYPTION_KEY_LENGTH +
     DEFAULT_SYM_ENCRYPTION_BLOCK_SIZE},
    {UA_SECURITYPOLICYTYPE_ECC_AEAD, UA_MESSAGESECURITYMODE_SIGN,
     DEFAULT_SYM_SIGNING_KEY_LENGTH + DEFAULT_SYM_ENCRYPTION_KEY_LENGTH +
     DEFAULT_SYM_ENCRYPTION_BLOCK_SIZE},
    {UA_SECURITYPOLICYTYPE_RSA, UA_MESSAGESECURITYMODE_SIGN,
     DEFAULT_SYM_SIGNING_KEY_LENGTH + DEFAULT_SYM_ENCRYPTION_KEY_LENGTH +
     DEFAULT_SYM_ENCRYPTION_BLOCK_SIZE}
};

START_TEST(SecureChannel_derivedKeyLength) {
    dummyPolicy.policyType = keyLengthCases[_i].policyType;
    testChannel.securityMode = keyLengthCases[_i].securityMode;
    testingGenerateKey = dummyPolicy.generateKey;
    dummyPolicy.generateKey = recordGenerateKey;

    derivedLength = 0;
    ck_assert_uint_eq(UA_SecureChannel_generateLocalKeys(&testChannel),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(derivedLength, keyLengthCases[_i].derivedLength);

    derivedLength = 0;
    ck_assert_uint_eq(generateRemoteKeys(&testChannel), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(derivedLength, keyLengthCases[_i].derivedLength);

    dummyPolicy.generateKey = testingGenerateKey;
} END_TEST

/* Exercise the public callback contract independently of the crypto backend.
 * A callback may overwrite its temporary accumulator even when it fails. */
static UA_Boolean ikmLocalPass, ikmFail;
static UA_Byte ikmPrevious;
static size_t ikmCalls;

static void
assertIKMBytes(const UA_ByteString *ikm, UA_Byte expected) {
    ck_assert_uint_eq(ikm->length, 32);
    for(size_t i = 0; i < ikm->length; i++)
        ck_assert_uint_eq(ikm->data[i], expected);
}

static UA_StatusCode
recordIKM(const UA_SecurityPolicy *policy,
          void *channelContext, UA_KeyDerivationDirection direction,
          const UA_ByteString *localNonce, const UA_ByteString *remoteNonce,
          UA_ByteString *ikmInOut, UA_ByteString *out) {
    ikmCalls++;
    ck_assert_int_eq(direction, ikmLocalPass ? UA_KEYDERIVATION_LOCAL :
                                               UA_KEYDERIVATION_REMOTE);
    ck_assert_uint_eq(localNonce->length, testChannel.localNonce.length);
    ck_assert_ptr_eq(localNonce->data, testChannel.localNonce.data);
    ck_assert_uint_eq(remoteNonce->length, testChannel.remoteNonce.length);
    ck_assert_ptr_eq(remoteNonce->data, testChannel.remoteNonce.data);
    if(testChannel.enhancedSecurity) {
        ck_assert_ptr_nonnull(ikmInOut);
        ck_assert_ptr_ne(ikmInOut->data, testChannel.currentIKM.data);
        ck_assert_ptr_ne(ikmInOut->data, testChannel.nextIKM.data);
        assertIKMBytes(ikmInOut, ikmPrevious);
        memset(ikmInOut->data, ikmPrevious ^ 0x5a, ikmInOut->length);
    } else {
        ck_assert_ptr_null(ikmInOut);
    }
    memset(out->data, 0, out->length);
    return ikmFail ? UA_STATUSCODE_BADINTERNALERROR : UA_STATUSCODE_GOOD;
}

static void
setupIKMCallback(UA_Boolean enhanced, UA_Boolean hasPrevious) {
    dummyPolicy.generateKey = recordIKM;
    dummyPolicy.secureChannelEnhancements = enhanced;
    dummyPolicy.secretLength = enhanced ? 32 : 0;
    testChannel.enhancedSecurity = enhanced;
    testChannel.localNonce = UA_BYTESTRING_ALLOC("local nonce");
    testChannel.remoteNonce = UA_BYTESTRING_ALLOC("remote nonce");
    ikmPrevious = hasPrevious ? 0x35 : 0;
    ikmCalls = 0;
    ikmFail = false;
    if(hasPrevious) {
        ck_assert_uint_eq(UA_ByteString_allocBuffer(&testChannel.currentIKM, 32),
                          UA_STATUSCODE_GOOD);
        memset(testChannel.currentIKM.data, ikmPrevious, 32);
    }
}

START_TEST(SecureChannel_IKM_explicitCallback) {
    /* No chaining, the first OPN, and a subsequent OPN. */
    setupIKMCallback(_i != 0, _i == 2);
    ikmLocalPass = true;
    ck_assert_uint_eq(UA_SecureChannel_generateLocalKeys(&testChannel),
                      UA_STATUSCODE_GOOD);
    if(_i != 0)
        assertIKMBytes(&testChannel.nextIKM, ikmPrevious ^ 0x5a);

    ikmLocalPass = false;
    ck_assert_uint_eq(generateRemoteKeys(&testChannel), UA_STATUSCODE_GOOD);
    if(_i == 2)
        assertIKMBytes(&testChannel.currentIKM, ikmPrevious);
    else
        ck_assert_uint_eq(testChannel.currentIKM.length, 0);
    if(_i != 0) {
        assertIKMBytes(&testChannel.nextIKM, ikmPrevious ^ 0x5a);
        /* A skipped token still advances exactly one generation. */
        ikmPrevious ^= 0x5a;
        ikmLocalPass = true;
        ck_assert_uint_eq(UA_SecureChannel_advanceIKM(&testChannel),
                          UA_STATUSCODE_GOOD);
        assertIKMBytes(&testChannel.currentIKM, ikmPrevious);
        assertIKMBytes(&testChannel.nextIKM, ikmPrevious ^ 0x5a);
    } else {
        ck_assert_uint_eq(testChannel.nextIKM.length, 0);
    }
    ck_assert_uint_eq(ikmCalls, _i != 0 ? 3 : 2);
} END_TEST

START_TEST(SecureChannel_IKM_failedDerivationDoesNotPublish) {
    setupIKMCallback(true, true);
    ikmLocalPass = (_i == 0);
    if(!ikmLocalPass) {
        ck_assert_uint_eq(UA_ByteString_allocBuffer(&testChannel.nextIKM, 32),
                          UA_STATUSCODE_GOOD);
        memset(testChannel.nextIKM.data, 0xa7, 32);
    }
    ikmFail = true;
    UA_StatusCode res = ikmLocalPass ?
        UA_SecureChannel_generateLocalKeys(&testChannel) : generateRemoteKeys(&testChannel);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADINTERNALERROR);
    assertIKMBytes(&testChannel.currentIKM, ikmPrevious);
    if(ikmLocalPass)
        ck_assert_uint_eq(testChannel.nextIKM.length, 0);
    else
        assertIKMBytes(&testChannel.nextIKM, 0xa7);
    ck_assert_uint_eq(ikmCalls, 1);
} END_TEST

#ifdef UA_ENABLE_KEYLOG
static UA_KeyLogEntry keyLogEntries[4];
static size_t keyLogCalls;

static void
recordKeyLog(void *context, const UA_KeyLogEntry *entry) {
    ck_assert_ptr_eq(context, &keyLogCalls);
    ck_assert_uint_lt(keyLogCalls, 4);

    /* The key material is laid out as signing key | encrypting key | IV and
     * filled with increasing numbers */
    ck_assert_uint_eq(entry->encryptingKey.length, DEFAULT_SYM_ENCRYPTION_KEY_LENGTH);
    for(size_t i = 0; i < entry->encryptingKey.length; i++)
        ck_assert_uint_eq(entry->encryptingKey.data[i],
                          DEFAULT_SYM_SIGNING_KEY_LENGTH + i);
    ck_assert_uint_eq(entry->iv.length, DEFAULT_SYM_ENCRYPTION_BLOCK_SIZE);
    for(size_t i = 0; i < entry->iv.length; i++)
        ck_assert_uint_eq(entry->iv.data[i], DEFAULT_SYM_SIGNING_KEY_LENGTH +
                          DEFAULT_SYM_ENCRYPTION_KEY_LENGTH + i);
    ck_assert_uint_eq(entry->signatureSize, DEFAULT_SYM_SIGNATURE_SIZE);
    ck_assert(UA_String_equal(&entry->securityPolicyUri, &dummyPolicy.policyUri));

    keyLogEntries[keyLogCalls++] = *entry;
}

static UA_StatusCode
generateIncreasingKey(const UA_SecurityPolicy *policy,
                      void *channelContext, UA_KeyDerivationDirection direction,
                      const UA_ByteString *localNonce, const UA_ByteString *remoteNonce,
                      UA_ByteString *ikmInOut, UA_ByteString *out) {
    for(size_t i = 0; i < out->length; i++)
        out->data[i] = (UA_Byte)i;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
failGenerateKey(const UA_SecurityPolicy *policy,
                void *channelContext, UA_KeyDerivationDirection direction,
                const UA_ByteString *localNonce, const UA_ByteString *remoteNonce,
                UA_ByteString *ikmInOut, UA_ByteString *out) {
    return UA_STATUSCODE_BADINTERNALERROR;
}

static const UA_KeyLog testKeyLog = {&keyLogCalls, recordKeyLog, NULL};

static void
setupKeyLog(UA_Boolean isClient, UA_MessageSecurityMode mode) {
    keyLogCalls = 0;
    dummyPolicy.generateKey = generateIncreasingKey;
    testChannel.keyLog = &testKeyLog;
    testChannel.isClient = isClient;
    testChannel.securityMode = mode;
    testChannel.securityToken.channelId = 7;
    testChannel.securityToken.tokenId = 42;
}

/* The local/remote keys are mapped to the client/server direction */
START_TEST(SecureChannel_keyLog_direction) {
    UA_Boolean isClient = (_i != 0);
    setupKeyLog(isClient, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert_uint_eq(UA_SecureChannel_generateLocalKeys(&testChannel),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(keyLogCalls, 1);
    ck_assert_uint_eq(generateRemoteKeys(&testChannel), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(keyLogCalls, 2);
    ck_assert(keyLogEntries[0].fromClient == isClient);
    ck_assert(keyLogEntries[1].fromClient == !isClient);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(keyLogEntries[i].channelId, 7);
        ck_assert_uint_eq(keyLogEntries[i].tokenId, 42);
    }
} END_TEST

/* Without encryption there is nothing to decrypt */
START_TEST(SecureChannel_keyLog_onlySignAndEncrypt) {
    setupKeyLog(false, UA_MESSAGESECURITYMODE_SIGN);
    ck_assert_uint_eq(UA_SecureChannel_generateLocalKeys(&testChannel),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(generateRemoteKeys(&testChannel), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(keyLogCalls, 0);
} END_TEST

/* Keys that are never used must not be logged */
START_TEST(SecureChannel_keyLog_notInstalled) {
    setupKeyLog(false, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    dummyPolicy.secretLength = 32;
    testChannel.enhancedSecurity = true;
    ck_assert_uint_eq(UA_SecureChannel_advanceIKM(&testChannel), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(keyLogCalls, 0);

    dummyPolicy.generateKey = failGenerateKey;
    ck_assert_uint_ne(UA_SecureChannel_generateLocalKeys(&testChannel),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(generateRemoteKeys(&testChannel), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(keyLogCalls, 0);
} END_TEST
#endif /* UA_ENABLE_KEYLOG */

START_TEST(SecureChannel_initAndDelete) {
    TestingPolicy(&dummyPolicy, dummyCertificate, &fCalled, &keySizes);
    UA_StatusCode retval;

    UA_SecureChannel channel;
    UA_SecureChannel_init(&channel);
    channel.config = UA_ConnectionConfig_default;
    retval = UA_SecureChannel_setSecurityPolicy(&channel, &dummyPolicy, &dummyCertificate);

    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected StatusCode to be good");
    ck_assert_msg(channel.state == UA_SECURECHANNELSTATE_CLOSED,
                  "Expected state to be closed");
    ck_assert_uint_eq(channel.transport, UA_SECURECHANNEL_TRANSPORT_UACP);
    ck_assert_uint_eq(channel.encoding, UA_SECURECHANNEL_ENCODING_BINARY);
    ck_assert_msg(fCalled.newContext, "Expected newContext to have been called");
    ck_assert_msg(fCalled.makeCertificateThumbprint,
                  "Expected makeCertificateThumbprint to have been called");
    ck_assert_msg(channel.securityPolicy == &dummyPolicy, "SecurityPolicy not set correctly");

    UA_SecureChannel_clear(&channel);
    ck_assert_msg(fCalled.deleteContext, "Expected deleteContext to have been called");

    dummyPolicy.clear(&dummyPolicy);
}END_TEST

START_TEST(SecureChannel_open_invalidSecurityMode) {
    static const UA_Int32 modes[] = {0, -1, UA_INT32_MIN, 4, UA_INT32_MAX};
    UA_Server *server = UA_Server_new();
    ck_assert_ptr_ne(server, NULL);

    /* Check both None and non-None policies so policy matching cannot mask
     * a missing range check. */
    dummyPolicy.policyType = (_i % 2 == 0) ?
        UA_SECURITYPOLICYTYPE_NONE : UA_SECURITYPOLICYTYPE_RSA;
    testChannel.state = UA_SECURECHANNELSTATE_ACK_SENT;
    testChannel.securityMode = UA_MESSAGESECURITYMODE_NONE;

    UA_OpenSecureChannelRequest request;
    UA_OpenSecureChannelRequest_init(&request);
    request.requestType = UA_SECURITYTOKENREQUESTTYPE_ISSUE;
    request.securityMode = (UA_MessageSecurityMode)modes[_i / 2];
    ck_assert_uint_eq(UA_SecureChannel_setSecurityMode(&testChannel, request.securityMode),
                      UA_STATUSCODE_BADSECURITYMODEREJECTED);
    ck_assert_int_eq(testChannel.securityMode, UA_MESSAGESECURITYMODE_NONE);
    UA_OpenSecureChannelResponse response;
    UA_OpenSecureChannelResponse_init(&response);

    lockServer(server);
    Service_OpenSecureChannel(server, &testChannel, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult,
                      UA_STATUSCODE_BADSECURITYMODEREJECTED);
    ck_assert_int_eq(testChannel.state, UA_SECURECHANNELSTATE_ACK_SENT);
    ck_assert_int_eq(testChannel.securityMode, UA_MESSAGESECURITYMODE_NONE);
    ck_assert(!fCalled.generateNonce);

    UA_OpenSecureChannelResponse_clear(&response);
    UA_OpenSecureChannelRequest_clear(&request);
    UA_Server_delete(server);
} END_TEST

START_TEST(SecureChannel_open_validSecurityMode) {
    UA_Server *server = UA_Server_new();
    ck_assert_ptr_ne(server, NULL);
    dummyPolicy.policyType = (_i == UA_MESSAGESECURITYMODE_NONE) ?
        UA_SECURITYPOLICYTYPE_NONE : UA_SECURITYPOLICYTYPE_RSA;
    testChannel.state = UA_SECURECHANNELSTATE_ACK_SENT;

    UA_OpenSecureChannelRequest request;
    UA_OpenSecureChannelRequest_init(&request);
    request.requestType = UA_SECURITYTOKENREQUESTTYPE_ISSUE;
    request.securityMode = (UA_MessageSecurityMode)_i;
    /* A secured channel needs a nonce of the policy's nonceLength */
    if(request.securityMode != UA_MESSAGESECURITYMODE_NONE) {
        size_t nonceLength = testChannel.securityPolicy->nonceLength;
        ck_assert_uint_eq(UA_ByteString_allocBuffer(&request.clientNonce,
                                                    nonceLength),
                          UA_STATUSCODE_GOOD);
        memset(request.clientNonce.data, 0x42, nonceLength);
    }
    UA_OpenSecureChannelResponse response;
    UA_OpenSecureChannelResponse_init(&response);

    lockServer(server);
    Service_OpenSecureChannel(server, &testChannel, &request, &response);
    unlockServer(server);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(testChannel.state, UA_SECURECHANNELSTATE_OPEN);
    ck_assert_int_eq(testChannel.securityMode, request.securityMode);

    UA_OpenSecureChannelResponse_clear(&response);
    UA_OpenSecureChannelRequest_clear(&request);
    UA_Server_delete(server);
} END_TEST

static void
createDummyResponse(UA_OpenSecureChannelResponse *response) {
    UA_OpenSecureChannelResponse_init(response);
    memset(response, 0, sizeof(UA_OpenSecureChannelResponse));
}

START_TEST(SecureChannel_sendAsymmetricOPNMessage_invalidParameters) {
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, NULL,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_msg(retval != UA_STATUSCODE_GOOD, "Expected failure");

    retval = UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse, NULL);
    ck_assert_msg(retval != UA_STATUSCODE_GOOD, "Expected failure");

}END_TEST

START_TEST(SecureChannel_sendAsymmetricOPNMessage_SecurityModeNone) {
    // Configure our channel correctly for OPN messages and setup dummy message
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);
    testChannel.securityMode = UA_MESSAGESECURITYMODE_NONE;
    testChannel.securityPolicy->policyType = UA_SECURITYPOLICYTYPE_NONE;

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected function to succeed");
    ck_assert_msg(!fCalled.asym_enc, "Message encryption was called but should not have been");
    ck_assert_msg(!fCalled.asym_sign, "Message signing was called but should not have been");
}
END_TEST

START_TEST(SecureChannel_sendAsymmetricOPNMessage_SecurityModeSign) {
    // Configure our channel correctly for OPN messages and setup dummy message
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);
    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGN;

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected function to succeed");
    ck_assert_msg(fCalled.asym_enc, "Expected message to have been encrypted but it was not");
    ck_assert_msg(fCalled.asym_sign, "Expected message to have been signed but it was not");
}END_TEST

START_TEST(SecureChannel_sendAsymmetricOPNMessage_SecurityModeSignAndEncrypt) {
    // Configure our channel correctly for OPN messages and setup dummy message
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);

    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected function to succeed");
    ck_assert_msg(fCalled.asym_enc, "Expected message to have been encrypted but it was not");
    ck_assert_msg(fCalled.asym_sign, "Expected message to have been signed but it was not");
}END_TEST

static size_t
asymmetricHeaderLengthWithoutCertificate(void) {
    return UA_SECURECHANNEL_CHANNELHEADER_LENGTH +
        calculateAsymAlgSecurityHeaderLength(&testChannel) -
        dummyPolicy.localCertificate.length;
}

static void
resizeLocalCertificate(size_t certificateLength) {
    UA_ByteString_clear(&dummyPolicy.localCertificate);
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&dummyPolicy.localCertificate,
                                               certificateLength),
                      UA_STATUSCODE_GOOD);
    memset(dummyPolicy.localCertificate.data, 'A', certificateLength);
}

START_TEST(SecureChannel_sendAsymmetricOPNMessage_oversizedSecurityHeader) {
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);
    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    testChannel.config.sendBufferSize = 8192;
    keySizes.asym_rmt_ptext_blocksize = 214;

    resizeLocalCertificate(8200);

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED);
}END_TEST

START_TEST(SecureChannel_sendAsymmetricOPNMessage_requiresEncryptedBlock) {
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);
    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    testChannel.config.sendBufferSize = 8192;
    keySizes.asym_rmt_ptext_blocksize = 214;

    const size_t fixedHeaderLength = asymmetricHeaderLengthWithoutCertificate();
    const size_t encryptedBlockSize = keySizes.asym_rmt_blocksize;
    resizeLocalCertificate(testChannel.config.sendBufferSize - fixedHeaderLength -
                           encryptedBlockSize + 1);

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADENCODINGLIMITSEXCEEDED);
}END_TEST

START_TEST(SecureChannel_sendAsymmetricOPNMessage_acceptsOneEncryptedBlock) {
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);
    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    testChannel.config.sendBufferSize = 8192;
    keySizes.asym_rmt_ptext_blocksize = 214;

    const size_t fixedHeaderLength = asymmetricHeaderLengthWithoutCertificate();
    const size_t encryptedBlockSize = keySizes.asym_rmt_blocksize;
    resizeLocalCertificate(testChannel.config.sendBufferSize - fixedHeaderLength -
                           encryptedBlockSize);

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, 42, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}END_TEST

START_TEST(SecureChannel_sendAsymmetricOPNMessage_sentDataIsValid) {
    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);

    /* Enable encryption for the SecureChannel */
    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;

    UA_UInt32 requestId = UA_UInt32_random();

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, requestId, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected function to succeed");

    const UA_ByteString *sent = TestConnectionManager_getLastSent(testCM);
    size_t offset = 0;
    UA_TcpMessageHeader header;
    retval = UA_decodeBinaryInternal(sent, &offset, &header, &UA_TRANSPORT[UA_TRANSPORT_TCPMESSAGEHEADER], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 secureChannelId;
    UA_UInt32_decodeBinary(sent, &offset, &secureChannelId);

    UA_AsymmetricAlgorithmSecurityHeader asymSecurityHeader;
    retval = UA_decodeBinaryInternal(sent, &offset, &asymSecurityHeader, &UA_TRANSPORT[UA_TRANSPORT_ASYMMETRICALGORITHMSECURITYHEADER], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert_msg(UA_ByteString_equal(&testChannel.securityPolicy->policyUri,
                                      &asymSecurityHeader.securityPolicyUri),
                  "Expected securityPolicyUri to be equal to the one used by the secureChannel");

    ck_assert_msg(UA_ByteString_equal(&dummyCertificate, &asymSecurityHeader.senderCertificate),
                  "Expected the certificate to be equal to the one used  by the secureChannel");

    UA_ByteString thumbPrint = {20, testChannel.remoteCertificateThumbprint};
    ck_assert_msg(UA_ByteString_equal(&thumbPrint,
                                      &asymSecurityHeader.receiverCertificateThumbprint),
                  "Expected receiverCertificateThumbprint to be equal to the one set "
                  "in the secureChannel");

    /* Dummy encryption */
    for(size_t i = offset; i < header.messageSize; ++i) {
        sent->data[i] = (UA_Byte)((sent->data[i] - 1) % (UA_BYTE_MAX + 1));
    }

    UA_SequenceHeader sequenceHeader;
    retval = UA_decodeBinaryInternal(sent, &offset, &sequenceHeader, &UA_TRANSPORT[UA_TRANSPORT_SEQUENCEHEADER], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_msg(sequenceHeader.requestId == requestId, "Expected requestId to be %u but was %u",
                  requestId,
                  sequenceHeader.requestId);

    UA_NodeId requestTypeId;
    UA_NodeId_decodeBinary(sent, &offset, &requestTypeId);
    ck_assert_msg(UA_NodeId_equal(&UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE].binaryEncodingId, &requestTypeId), "Expected nodeIds to be equal");

    UA_OpenSecureChannelResponse sentResponse;
    retval = UA_decodeBinaryInternal(sent, &offset, &sentResponse, &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert_msg(memcmp(&sentResponse, &dummyResponse, sizeof(UA_OpenSecureChannelResponse)) == 0,
                  "Expected the sent response to be equal to the one supplied to the send function");

    UA_Byte paddingByte = sent->data[offset];
    size_t paddingSize = (size_t)paddingByte;

    for(size_t i = 0; i <= paddingSize; ++i) {
        ck_assert_msg(sent->data[offset + i] == paddingByte,
                      "Expected padding byte %i to be %i but got value %i",
                      (int)i, paddingByte, sent->data[offset + i]);
    }

    ck_assert_msg(sent->data[offset + paddingSize + 1] == '*', "Expected first byte of signature");

    UA_AsymmetricAlgorithmSecurityHeader_clear(&asymSecurityHeader);
    UA_SequenceHeader_clear(&sequenceHeader);
    UA_OpenSecureChannelResponse_clear(&sentResponse);
} END_TEST

START_TEST(Securechannel_sendAsymmetricOPNMessage_extraPaddingPresentWhenKeyLargerThan2048Bits) {
    keySizes.asym_rmt_enc_key_size = 4096;
    keySizes.asym_rmt_blocksize = 4096;
    keySizes.asym_rmt_ptext_blocksize = 4096;

    UA_OpenSecureChannelResponse dummyResponse;
    createDummyResponse(&dummyResponse);

    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    UA_UInt32 requestId = UA_UInt32_random();

    UA_StatusCode retval =
        UA_SecureChannel_sendOPN(&testChannel, requestId, &dummyResponse,
                                 &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE]);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected function to succeed");

    const UA_ByteString *sent = TestConnectionManager_getLastSent(testCM);
    size_t offset = 0;
    UA_TcpMessageHeader header;
    retval = UA_decodeBinaryInternal(sent, &offset, &header, &UA_TRANSPORT[UA_TRANSPORT_TCPMESSAGEHEADER], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 secureChannelId;
    UA_UInt32_decodeBinary(sent, &offset, &secureChannelId);

    UA_AsymmetricAlgorithmSecurityHeader asymSecurityHeader;
    retval = UA_decodeBinaryInternal(sent, &offset, &asymSecurityHeader, &UA_TRANSPORT[UA_TRANSPORT_ASYMMETRICALGORITHMSECURITYHEADER], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_msg(UA_ByteString_equal(&dummyCertificate, &asymSecurityHeader.senderCertificate),
                  "Expected the certificate to be equal to the one used  by the secureChannel");
    ck_assert_msg(UA_ByteString_equal(&testChannel.securityPolicy->policyUri,
                                      &asymSecurityHeader.securityPolicyUri),
                  "Expected securityPolicyUri to be equal to the one used by the secureChannel");
    UA_ByteString thumbPrint = {20, testChannel.remoteCertificateThumbprint};
    ck_assert_msg(UA_ByteString_equal(&thumbPrint,
                                      &asymSecurityHeader.receiverCertificateThumbprint),
                  "Expected receiverCertificateThumbprint to be equal to the one set "
                  "in the secureChannel");

    for(size_t i = offset; i < header.messageSize; ++i) {
        sent->data[i] = (UA_Byte)((sent->data[i] - 1) % (UA_BYTE_MAX + 1));
    }

    UA_SequenceHeader sequenceHeader;
    retval = UA_decodeBinaryInternal(sent, &offset, &sequenceHeader, &UA_TRANSPORT[UA_TRANSPORT_SEQUENCEHEADER], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_msg(sequenceHeader.requestId == requestId, "Expected requestId to be %u but was %u",
                  requestId, sequenceHeader.requestId);

    UA_NodeId requestTypeId;
    UA_NodeId_decodeBinary(sent, &offset, &requestTypeId);
    ck_assert_msg(UA_NodeId_equal(&UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE].binaryEncodingId, &requestTypeId), "Expected nodeIds to be equal");

    UA_OpenSecureChannelResponse sentResponse;
    retval = UA_decodeBinaryInternal(sent, &offset, &sentResponse, &UA_TYPES[UA_TYPES_OPENSECURECHANNELRESPONSE], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    ck_assert_msg(memcmp(&sentResponse, &dummyResponse, sizeof(UA_OpenSecureChannelResponse)) == 0,
                  "Expected the sent response to be equal to the one supplied to the send function");

    UA_Byte paddingByte = sent->data[sent->length - keySizes.asym_lcl_sig_size - 1];
    size_t paddingSize = (size_t)paddingByte;
    UA_Boolean extraPadding =
        (testChannel.securityPolicy->asymEncryptionAlgorithm.getRemoteKeyLength(
            testChannel.securityPolicy, testChannel.channelContext) > 2048);
    UA_Byte extraPaddingByte = 0;
    if(extraPadding) {
        extraPaddingByte = paddingByte;
        paddingByte = sent->data[sent->length - keySizes.asym_lcl_sig_size - 2];
        paddingSize = ((size_t)extraPaddingByte << 8u) + paddingByte;
        paddingSize += 1;
    }

    for(size_t i = 0; i < paddingSize; ++i) {
        ck_assert_msg(sent->data[offset + i] == paddingByte,
                      "Expected padding byte %i to be %i but got value %i",
                      (int)i, paddingByte, sent->data[offset + i]);
    }

    if(extraPadding) {
        ck_assert_msg(sent->data[offset + paddingSize] == extraPaddingByte,
                      "Expected extra padding byte to be %i but got %i",
                      extraPaddingByte, sent->data[offset + paddingSize]);
    }
    ck_assert_msg(sent->data[offset + paddingSize + 1] == '*',
                  "Expected first byte 42 of signature but got %i",
                  sent->data[offset + paddingSize + 1]);

    UA_AsymmetricAlgorithmSecurityHeader_clear(&asymSecurityHeader);
    UA_SequenceHeader_clear(&sequenceHeader);
    UA_OpenSecureChannelResponse_clear(&sentResponse);
}END_TEST

START_TEST(SecureChannel_sendSymmetricMessage) {
    // initialize dummy message
    UA_ReadRequest dummyMessage;
    UA_ReadRequest_init(&dummyMessage);
    UA_DataType dummyType = UA_TYPES[UA_TYPES_READREQUEST];

    UA_StatusCode retval = UA_SecureChannel_sendMSG(&testChannel, 42,
                                                    &dummyMessage, &dummyType);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    // TODO: expand test
}
END_TEST

START_TEST(SecureChannel_sendSymmetricMessage_modeNone) {
    // initialize dummy message
    UA_ReadRequest dummyMessage;
    UA_ReadRequest_init(&dummyMessage);
    UA_DataType dummyType = UA_TYPES[UA_TYPES_READREQUEST];

    testChannel.securityMode = UA_MESSAGESECURITYMODE_NONE;

    UA_StatusCode retval = UA_SecureChannel_sendMSG(&testChannel, 42,
                                                    &dummyMessage, &dummyType);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_msg(!fCalled.sym_sign, "Expected message to not have been signed");
    ck_assert_msg(!fCalled.sym_enc, "Expected message to not have been encrypted");
} END_TEST

START_TEST(SecureChannel_sendSymmetricMessage_modeSign) {
    // initialize dummy message
    UA_ReadRequest dummyMessage;
    UA_ReadRequest_init(&dummyMessage);
    UA_DataType dummyType = UA_TYPES[UA_TYPES_READREQUEST];

    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGN;

    UA_StatusCode retval = UA_SecureChannel_sendMSG(&testChannel, 42,
                                                    &dummyMessage, &dummyType);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_msg(fCalled.sym_sign, "Expected message to have been signed");
    ck_assert_msg(!fCalled.sym_enc, "Expected message to not have been encrypted");
} END_TEST

START_TEST(SecureChannel_sendSymmetricMessage_modeSignAndEncrypt)
{
    // initialize dummy message
    UA_ReadRequest dummyMessage;
    UA_ReadRequest_init(&dummyMessage);
    UA_DataType dummyType = UA_TYPES[UA_TYPES_READREQUEST];

    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;

    UA_StatusCode retval = UA_SecureChannel_sendMSG(&testChannel, 42,
                                                    &dummyMessage, &dummyType);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_msg(fCalled.sym_sign, "Expected message to have been signed");
    ck_assert_msg(fCalled.sym_enc, "Expected message to have been encrypted");
} END_TEST

static UA_StatusCode
stripTestAeadTag(const UA_SecurityPolicy *policy, void *context, UA_ByteString *data) {
    (void)policy;
    (void)context;
    ck_assert_uint_ge(data->length, 16);
    data->length -= 16;
    return UA_STATUSCODE_GOOD;
}

/* Mandatory for AEAD policies. The core calls it unconditionally. */
static UA_StatusCode
setTestAeadParameters(const UA_SecurityPolicy *policy, void *context,
                      UA_UInt32 tokenId, UA_UInt32 previousSequenceNumber,
                      const UA_ByteString *additionalAuthData) {
    (void)policy;
    (void)context;
    (void)tokenId;
    (void)previousSequenceNumber;
    (void)additionalAuthData;
    return UA_STATUSCODE_GOOD;
}

START_TEST(SecureChannel_receiveSymmetricMessage_minimumPayload) {
    size_t payloadSize = (size_t)(_i % 3);
    UA_Boolean encrypted = (_i % 6 >= 3);
    UA_Boolean aead = (_i >= 6);
    testChannel.securityMode = encrypted ? UA_MESSAGESECURITYMODE_SIGNANDENCRYPT :
        UA_MESSAGESECURITYMODE_SIGN;
    keySizes.sym_sig_size = aead ? 16 : 32;
    keySizes.sym_enc_keyLen = 32;
    keySizes.sym_enc_blockSize = 16;
    if(aead) {
        dummyPolicy.policyType = UA_SECURITYPOLICYTYPE_ECC_AEAD;
        dummyPolicy.symEncryptionAlgorithm.decrypt = stripTestAeadTag;
        dummyPolicy.setMessageSecurityParameters = setTestAeadParameters;
    }

    UA_Byte raw[64] = {0};
    size_t padding = encrypted && !aead ? 16 - ((8 + payloadSize + 32) % 16) : 0;
    UA_ByteString chunk = {16 + 8 + payloadSize + padding + keySizes.sym_sig_size, raw};
    if(padding)
        memset(raw + 16 + 8 + payloadSize, (int)(padding - 1), padding);

    UA_StatusCode res = decryptAndVerifyChunk(&testChannel, &dummyPolicy.symSignatureAlgorithm,
                                              &dummyPolicy.symEncryptionAlgorithm,
                                              UA_MESSAGETYPE_MSG, &chunk, 16);
    ck_assert_uint_eq(res, payloadSize ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    if(payloadSize)
        ck_assert_uint_eq(chunk.length, 16 + 8 + payloadSize);
} END_TEST

START_TEST(SecureChannel_sendSymmetricMessage_invalidParameters) {
    // initialize dummy message
    UA_ReadRequest dummyMessage;
    UA_ReadRequest_init(&dummyMessage);
    UA_DataType dummyType = UA_TYPES[UA_TYPES_READREQUEST];

    UA_StatusCode retval = UA_SecureChannel_sendMSG(NULL, 42,
                                                    &dummyMessage, &dummyType);
    ck_assert_msg(retval != UA_STATUSCODE_GOOD, "Expected failure");

    retval = UA_SecureChannel_sendMSG(&testChannel, 42, NULL, &dummyType);
    ck_assert_msg(retval != UA_STATUSCODE_GOOD, "Expected failure");

    retval = UA_SecureChannel_sendMSG(&testChannel, 42, &dummyMessage, NULL);
    ck_assert_msg(retval != UA_STATUSCODE_GOOD, "Expected failure");
} END_TEST

static UA_StatusCode
UA_SecureChannel_processBuffer(UA_SecureChannel *channel, int *chunks_processed,
                               const UA_ByteString buffer) {
    UA_StatusCode res = UA_SecureChannel_loadBuffer(channel, buffer);
    while(UA_LIKELY(res == UA_STATUSCODE_GOOD)) {
        UA_MessageType messageType;
        UA_UInt32 requestId = 0;
        UA_ByteString payload = UA_BYTESTRING_NULL;
        UA_Boolean copied = false;
        res = UA_SecureChannel_getCompleteMessage(channel, &messageType, &requestId,
                                                  &payload, &copied, UA_DateTime_nowMonotonic());
        if(res != UA_STATUSCODE_GOOD || payload.length == 0)
            break;
        ck_assert_uint_ne(payload.length, 0);
        ck_assert_ptr_ne(payload.data, NULL);
        ++*chunks_processed;
        if(copied)
            UA_ByteString_clear(&payload);
    }
    res |= UA_SecureChannel_persistBuffer(channel);
    return res;
}

/* Validate token IDs through the complete MSG receive path. */
START_TEST(SecureChannel_validateMessageToken) {
    testChannel.securityMode = UA_MESSAGESECURITYMODE_NONE;
    testChannel.securityPolicy->policyType = UA_SECURITYPOLICYTYPE_NONE;
    testChannel.securityToken.channelId = 1;
    testChannel.securityToken.tokenId = 42;
    testChannel.securityToken.createdAt = UA_DateTime_nowMonotonic();
    testChannel.securityToken.revisedLifetime = 60000;
    testChannel.renewState = (_i < 2) ? UA_SECURECHANNELRENEWSTATE_NORMAL :
        UA_SECURECHANNELRENEWSTATE_SENT;
    UA_Byte raw[25] = {'M','S','G','F',25,0,0,0,1,0,0,0,99,0,0,0,
                       1,0,0,0,1,0,0,0,0x55};
    if((_i % 2) == 1) raw[12] = 42; /* Valid-token control. */
    UA_ByteString wire = {sizeof(raw), raw};
    ck_assert_uint_eq(UA_SecureChannel_loadBuffer(&testChannel, wire), UA_STATUSCODE_GOOD);
    UA_MessageType mt; UA_UInt32 rid;
    UA_ByteString payload = UA_BYTESTRING_NULL; UA_Boolean copied = false;
    UA_StatusCode result = UA_SecureChannel_getCompleteMessage(&testChannel,
        &mt, &rid, &payload, &copied, UA_DateTime_nowMonotonic());
    if(copied) UA_ByteString_clear(&payload);
    ck_assert_uint_eq(result, ((_i % 2) == 1) ? UA_STATUSCODE_GOOD :
                      UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN);
} END_TEST

/* A final MSG chunk whose body is a single byte. The sequence header (8 bytes)
 * plus one byte of message is the smallest payload a chunk can carry, so it
 * must be accepted. Without that byte the chunk must still be rejected.
 * _i == 0: one byte of message, _i == 1: no message. Issue #8843. */
START_TEST(SecureChannel_finalChunkOneByteBody) {
    testChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    testChannel.securityPolicy->policyType = UA_SECURITYPOLICYTYPE_RSA;
    testChannel.securityToken.channelId = 1;
    testChannel.securityToken.tokenId = 42;
    testChannel.securityToken.createdAt = UA_DateTime_nowMonotonic();
    testChannel.securityToken.revisedLifetime = 60000;
    testChannel.renewState = UA_SECURECHANNELRENEWSTATE_NORMAL;

    /* MSGF header (12) + TokenId (4) + sequence header (8) + body
     * + padding size byte (0) + signature */
    const size_t body = (_i == 0) ? 1 : 0;
    const size_t len = 12 + 4 + 8 + body + 1 + keySizes.sym_sig_size;
    UA_Byte raw[64];
    ck_assert_uint_le(len, sizeof(raw));
    memset(raw, 0, sizeof(raw));
    memcpy(raw, "MSGF", 4);
    raw[4] = (UA_Byte)len;
    raw[8] = 1;   /* SecureChannelId */
    raw[12] = 42; /* TokenId */
    raw[16] = 1;  /* SequenceNumber */
    raw[20] = 1;  /* RequestId */
    if(body)
        raw[24] = 0x55;

    UA_ByteString wire = {len, raw};
    ck_assert_uint_eq(UA_SecureChannel_loadBuffer(&testChannel, wire), UA_STATUSCODE_GOOD);
    UA_MessageType mt;
    UA_UInt32 rid;
    UA_ByteString payload = UA_BYTESTRING_NULL;
    UA_Boolean copied = false;
    UA_StatusCode result =
        UA_SecureChannel_getCompleteMessage(&testChannel, &mt, &rid, &payload,
                                            &copied, UA_DateTime_nowMonotonic());
    if(_i == 0) {
        ck_assert_uint_eq(result, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(payload.length, 1);
        ck_assert_uint_eq(payload.data[0], 0x55);
    } else {
        ck_assert_uint_eq(result, UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    }
    if(copied)
        UA_ByteString_clear(&payload);
} END_TEST

/* Model both ends after the renewal response, before the first message with
 * the new token. The client has already changed its sending keys; the server
 * keeps using its old token until it receives the new one or the old expires. */
static void
setupRenewedTokens(UA_Boolean clientSide) {
    testChannel.securityToken.channelId = 1;
    testChannel.securityToken.tokenId = 42;
    testChannel.securityToken.createdAt = 0;
    testChannel.securityToken.revisedLifetime = 1000;
    testChannel.altSecurityToken = testChannel.securityToken;
    testChannel.altSecurityToken.tokenId = 43;
    testChannel.altSecurityToken.createdAt = 750 * UA_DATETIME_MSEC;
    if(clientSide) {
        UA_ChannelSecurityToken old = testChannel.securityToken;
        testChannel.securityToken = testChannel.altSecurityToken;
        testChannel.altSecurityToken = old;
    }
    testChannel.renewState = clientSide ? UA_SECURECHANNELRENEWSTATE_NEWTOKEN_CLIENT :
        UA_SECURECHANNELRENEWSTATE_NEWTOKEN_SERVER;
    memset(&fCalled, 0, sizeof(fCalled));
}

START_TEST(SecureChannel_renewalTokenTransition) {
    setupRenewedTokens(_i != 0);
    UA_SecureChannelRenewState before = testChannel.renewState;
    UA_DateTime now = 800 * UA_DATETIME_MSEC;

    /* Unknown tokens must not change tokens, state or keys. */
    ck_assert_uint_eq(checkSymHeader(&testChannel, 99, now),
                      UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN);
    ck_assert_int_eq(testChannel.renewState, before);
    ck_assert(!fCalled.generateKey);

    /* The old token remains valid before rollover. */
    ck_assert_uint_eq(checkSymHeader(&testChannel, 42, now), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(testChannel.renewState, before);
    ck_assert(!fCalled.generateKey);

    /* First new-token message rotates receive keys (and server send keys). */
    ck_assert_uint_eq(checkSymHeader(&testChannel, 43, now), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(testChannel.renewState, UA_SECURECHANNELRENEWSTATE_NORMAL);
    ck_assert_uint_eq(testChannel.securityToken.tokenId, 43);
    ck_assert_uint_eq(testChannel.altSecurityToken.tokenId, 0);
    ck_assert(fCalled.setRemoteSymSigningKey);
    ck_assert(fCalled.setRemoteSymEncryptingKey);
    ck_assert_int_eq(fCalled.setLocalSymSigningKey, _i == 0);

    /* Further messages do not regenerate keys. The retired token is rejected. */
    memset(&fCalled, 0, sizeof(fCalled));
    ck_assert_uint_eq(checkSymHeader(&testChannel, 43, now), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(checkSymHeader(&testChannel, 42, now),
                      UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN);
    ck_assert_uint_eq(checkSymHeader(&testChannel, 99, now),
                      UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN);
    ck_assert(!fCalled.generateKey);
} END_TEST

#ifdef UA_ENABLE_KEYLOG
/* The keys must be logged with the new token and not with the previous one */
START_TEST(SecureChannel_keyLog_renewal) {
    UA_Boolean isClient = (_i != 0);
    setupKeyLog(isClient, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    setupRenewedTokens(isClient);
    UA_DateTime now = 800 * UA_DATETIME_MSEC;
    ck_assert_uint_eq(checkSymHeader(&testChannel, 42, now), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(keyLogCalls, 0);
    ck_assert_uint_eq(checkSymHeader(&testChannel, 43, now), UA_STATUSCODE_GOOD);

    /* The client has already set the local keys when the OPN response arrived */
    ck_assert_uint_eq(keyLogCalls, isClient ? 1 : 2);
    for(size_t i = 0; i < keyLogCalls; i++) {
        ck_assert_uint_eq(keyLogEntries[i].channelId, 1);
        ck_assert_uint_eq(keyLogEntries[i].tokenId, 43);
    }
    ck_assert(!keyLogEntries[0].fromClient);
} END_TEST
#endif

START_TEST(SecureChannel_renewalExpiredOldToken) {
    setupRenewedTokens(_i != 0);
    /* The old token's own lifetime applies even while a fresh token exists. */
    ck_assert_uint_eq(checkSymHeader(&testChannel, 42, 1001 * UA_DATETIME_MSEC),
                      UA_STATUSCODE_BADSECURECHANNELCLOSED);
} END_TEST

START_TEST(SecureChannel_renewalFreshTokenAfterOldExpiry) {
    setupRenewedTokens(_i != 0);
    ck_assert_uint_eq(checkSymHeader(&testChannel, 43, 1001 * UA_DATETIME_MSEC),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(testChannel.securityToken.tokenId, 43);
    ck_assert_int_eq(testChannel.renewState, UA_SECURECHANNELRENEWSTATE_NORMAL);
} END_TEST

/* Model both ends after the first OPN of a new channel. There is no old token
 * yet, only the placeholder with TokenId zero for which no keys exist. */
static void
setupFirstToken(UA_Boolean clientSide) {
    UA_ChannelSecurityToken_init(&testChannel.securityToken);
    UA_ChannelSecurityToken_init(&testChannel.altSecurityToken);
    testChannel.securityToken.channelId = 1;
    testChannel.altSecurityToken.channelId = 1;
    if(clientSide) {
        testChannel.securityToken.tokenId = 1;
        testChannel.securityToken.revisedLifetime = 1000;
        testChannel.renewState = UA_SECURECHANNELRENEWSTATE_NEWTOKEN_CLIENT;
    } else {
        testChannel.securityToken.revisedLifetime = 10000;
        testChannel.altSecurityToken.tokenId = 1;
        testChannel.altSecurityToken.revisedLifetime = 1000;
        testChannel.renewState = UA_SECURECHANNELRENEWSTATE_NEWTOKEN_SERVER;
    }
    memset(&fCalled, 0, sizeof(fCalled));
}

START_TEST(SecureChannel_firstTokenRejectsPlaceholder) {
    setupFirstToken(_i != 0);
    UA_SecureChannelRenewState before = testChannel.renewState;
    UA_DateTime now = 100 * UA_DATETIME_MSEC;

    /* The placeholder is not a token */
    ck_assert_uint_eq(checkSymHeader(&testChannel, 0, now),
                      UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN);
    ck_assert_int_eq(testChannel.renewState, before);
    ck_assert(!fCalled.generateKey);

    /* The issued token is accepted */
    ck_assert_uint_eq(checkSymHeader(&testChannel, 1, now), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(testChannel.renewState, UA_SECURECHANNELRENEWSTATE_NORMAL);
    ck_assert_uint_eq(testChannel.securityToken.tokenId, 1);
} END_TEST

START_TEST(SecureChannel_serverTimeoutRotatesToken) {
    setupRenewedTokens(false);
    ck_assert(!UA_SecureChannel_checkTimeout(&testChannel, 1001 * UA_DATETIME_MSEC));
    ck_assert_int_eq(testChannel.renewState, UA_SECURECHANNELRENEWSTATE_NORMAL);
    ck_assert_uint_eq(testChannel.securityToken.tokenId, 43);
    ck_assert(fCalled.setLocalSymSigningKey);
    ck_assert(fCalled.setRemoteSymSigningKey);
    ck_assert_uint_eq(checkSymHeader(&testChannel, 42, 1001 * UA_DATETIME_MSEC),
                      UA_STATUSCODE_BADSECURECHANNELTOKENUNKNOWN);
    ck_assert_uint_eq(checkSymHeader(&testChannel, 43, 1001 * UA_DATETIME_MSEC),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_SecureChannel_checkTimeout(&testChannel, 1751 * UA_DATETIME_MSEC));
} END_TEST

START_TEST(SecureChannel_assemblePartialChunks) {
    int chunks_processed = 0;
    UA_ByteString buffer = UA_BYTESTRING_NULL;

    buffer.data = (UA_Byte *)"HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff";
    buffer.length = 32;

    UA_StatusCode retval =
        UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_int_eq(chunks_processed, 1);

    buffer.length = 16;

    UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_int_eq(chunks_processed, 1);

    buffer.data = &buffer.data[16];
    UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_int_eq(chunks_processed, 2);

    buffer.data = (UA_Byte *)"HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff"
                             "HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff"
                             "HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff";
    buffer.length = 48;

    UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_int_eq(chunks_processed, 3);

    buffer.data = &buffer.data[48];
    buffer.length = 32;

    UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_int_eq(chunks_processed, 4);

    buffer.data = &buffer.data[32];
    buffer.length = 16;
    UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_msg(retval == UA_STATUSCODE_GOOD, "Expected success");
    ck_assert_int_eq(chunks_processed, 5);
} END_TEST

START_TEST(SecureChannel_countFinalChunkAgainstLimit) {
    /* Queue one intermediate chunk for a channel limited to one chunk. */
    UA_Chunk *intermediate = (UA_Chunk*)UA_calloc(1, sizeof(UA_Chunk));
    ck_assert_ptr_ne(intermediate, NULL);
    intermediate->messageType = UA_MESSAGETYPE_HEL;
    intermediate->chunkType = UA_CHUNKTYPE_INTERMEDIATE;
    intermediate->requestId = 0;
    UA_ByteString intermediateBytes = UA_BYTESTRING_STATIC("x");
    intermediate->bytes = intermediateBytes;
    TAILQ_INSERT_TAIL(&testChannel.chunks, intermediate, pointers);
    testChannel.chunksCount = 1;
    testChannel.chunksLength = 1;
    testChannel.config.localMaxChunkCount = 1;

    /* A final HEL chunk would make this a two-chunk message. */
    UA_ByteString buffer =
        UA_BYTESTRING_STATIC("HELF\x10\x00\x00\x00\x00\x00\x00\x00"
                             "\x00\x00\x00\x00");
    ck_assert_uint_eq(UA_SecureChannel_loadBuffer(&testChannel, buffer),
                      UA_STATUSCODE_GOOD);

    UA_MessageType messageType;
    UA_UInt32 requestId = 0;
    UA_ByteString payload = UA_BYTESTRING_NULL;
    UA_Boolean copied = false;
    UA_StatusCode retval =
        UA_SecureChannel_getCompleteMessage(&testChannel, &messageType, &requestId,
                                            &payload, &copied,
                                            UA_DateTime_nowMonotonic());
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTCPMESSAGETOOLARGE);
} END_TEST

/* ==== UA_SecureChannel.maxMessageSizeOverride ====
 *
 * Reuses the single-chunk "HELF" fixture above: a full 32-byte chunk
 * (8-byte header + 24-byte body) whose declared MessageSize (bytes 4-7,
 * little-endian) is 32. In the server, maxMessageSizeOverride is only ever
 * written through UA_Server_setSecureChannelAttribute (see
 * check_server_http_protocol.c) -- these tests set the field directly to
 * exercise the enforcement logic in isolation from that public API. */

START_TEST(SecureChannel_maxMessageSizeOverride_tightensBelowStaticLimit) {
    /* The static localMaxMessageSize (from UA_ConnectionConfig_default) is
     * generous enough to admit the 32-byte test message on its own. An
     * override below the message size must still reject it. */
    int chunks_processed = 0;
    testChannel.maxMessageSizeOverride = 16;

    UA_ByteString buffer = UA_BYTESTRING_NULL;
    buffer.data = (UA_Byte *)"HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff";
    buffer.length = 32;

    UA_StatusCode retval =
        UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTCPMESSAGETOOLARGE);
    ck_assert_int_eq(chunks_processed, 0);
} END_TEST

START_TEST(SecureChannel_maxMessageSizeOverride_zeroMeansUnset) {
    /* maxMessageSizeOverride == 0 is the default (never written) state --
     * the static localMaxMessageSize (large enough here) applies unmodified
     * and the 32-byte message is accepted. */
    int chunks_processed = 0;
    ck_assert_uint_eq(testChannel.maxMessageSizeOverride, 0);

    UA_ByteString buffer = UA_BYTESTRING_NULL;
    buffer.data = (UA_Byte *)"HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff";
    buffer.length = 32;

    UA_StatusCode retval =
        UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(chunks_processed, 1);
} END_TEST

START_TEST(SecureChannel_maxMessageSizeOverride_cannotExceedStaticLimit) {
    /* The override can only tighten the static ceiling, never loosen it --
     * an application cannot use it to bypass the administrator-configured
     * tcpMaxMsgSize. */
    int chunks_processed = 0;
    testChannel.config.localMaxMessageSize = 8; /* smaller than the 32-byte message */
    testChannel.maxMessageSizeOverride = 1000;  /* would admit it on its own */

    UA_ByteString buffer = UA_BYTESTRING_NULL;
    buffer.data = (UA_Byte *)"HELF \x00\x00\x00\x00\x00\x00\x00\x00\x10\x00\x00\x00"
                             "\x10\x00\x00\x00@\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff";
    buffer.length = 32;

    UA_StatusCode retval =
        UA_SecureChannel_processBuffer(&testChannel, &chunks_processed, buffer);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTCPMESSAGETOOLARGE);
    ck_assert_int_eq(chunks_processed, 0);
} END_TEST

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) && !defined(LIBRESSL_VERSION_NUMBER)
/* OPC UA Part 6 v1.05.07 §6.8.1 step 2 "Extract" — IKM chaining on
 * SecureChannel renewal. This exercises the OpenSSL helper directly
 * to verify the chained-IKM semantics end-to-end. */

#include "crypto/openssl/securitypolicy_common.h"
#include <openssl/evp.h>
#include <openssl/ec.h>

/* Generate a fresh P-256 ephemeral key pair. The public key is
 * returned in uncompressed X9.62 form (65 bytes, leading 0x04). */
static EVP_PKEY *
makeP256Key(void) {
    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);
    if(!pctx) return NULL;
    if(EVP_PKEY_keygen_init(pctx) != 1 ||
       EVP_PKEY_CTX_set_ec_paramgen_curve_nid(pctx, NID_X9_62_prime256v1) != 1) {
        EVP_PKEY_CTX_free(pctx);
        return NULL;
    }
    EVP_PKEY *kp = NULL;
    if(EVP_PKEY_keygen(pctx, &kp) != 1) {
        EVP_PKEY_CTX_free(pctx);
        return NULL;
    }
    EVP_PKEY_CTX_free(pctx);
    return kp;
}

/* Extract the local public key as the 64-byte x||y form used by
 * UA_OpenSSL_ECC_DeriveKeys. */
static UA_StatusCode
exportP256PublicXY(EVP_PKEY *kp, UA_Byte *out64) {
    UA_Byte *enc = NULL;
#if(OPENSSL_VERSION_NUMBER >= 0x30000000L)
    size_t encLen = EVP_PKEY_get1_encoded_public_key(kp, &enc);
#else
    size_t encLen = EVP_PKEY_get1_tls_encodedpoint(kp, &enc);
#endif
    if(encLen != 65 || enc[0] != 0x04) {
        OPENSSL_free(enc);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    memcpy(out64, enc + 1, 64);
    OPENSSL_free(enc);
    return UA_STATUSCODE_GOOD;
}

START_TEST(SecureChannel_IKMChaining_accumulatorChainsOnRenewal) {
    /* Two ephemeral key pairs (P-256). The helper takes the accumulator as its
     * own argument, XORs it with the raw shared secret, and writes the chained
     * IKM back into that slot.
     * We exercise the helper twice with different accumulators on the
     * same ephemeral key pair, and verify that the XOR difference
     * of the two resulting slot values equals the XOR difference
     * of the two accumulators (the shared secret is identical in both
     * calls, so it cancels out: (P1^SS) XOR (P2^SS) = P1 XOR P2). */
    EVP_PKEY *localKp = makeP256Key();
    EVP_PKEY *remoteKp = makeP256Key();
    ck_assert_ptr_ne(localKp, NULL);
    ck_assert_ptr_ne(remoteKp, NULL);

    UA_Byte localPubXY[64];
    UA_Byte remotePubXY[64];
    ck_assert_int_eq(exportP256PublicXY(localKp, localPubXY), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(exportP256PublicXY(remoteKp, remotePubXY), UA_STATUSCODE_GOOD);

    /* Build two distinct 32-byte accumulators. */
    UA_Byte initial1[32];
    UA_Byte initial2[32];
    for(int i = 0; i < 32; i++) {
        initial1[i] = (UA_Byte)(0xA0 + i);
        initial2[i] = (UA_Byte)(0x40 + i);
    }
    /* The accumulator and nonces have independent storage. */
    UA_Byte slot1[32], slot2[32];
    memcpy(slot1, initial1, sizeof(slot1));
    memcpy(slot2, initial2, sizeof(slot2));
    UA_ByteString ikm1 = {sizeof(slot1), slot1};
    UA_ByteString ikm2 = {sizeof(slot2), slot2};
    UA_ByteString nonce1 = {sizeof(localPubXY), localPubXY};
    UA_ByteString nonce2 = nonce1;
    UA_ByteString seed1 = {sizeof(remotePubXY), remotePubXY};
    UA_ByteString seed2 = seed1;

    UA_ByteString out;
    ck_assert_int_eq(UA_ByteString_allocBuffer(&out, 32), UA_STATUSCODE_GOOD);

    /* First call: initial1 -> chained IKM written back to slot1. */
    ck_assert_int_eq(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, localKp, UA_KEYDERIVATION_REMOTE,
        &nonce1, &seed1, &ikm1, &out),
                     UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&out);
    ck_assert_int_eq(UA_ByteString_allocBuffer(&out, 32), UA_STATUSCODE_GOOD);

    /* Second call: initial2 -> chained IKM written back to slot2.
     * Same ephemeral keys => same shared secret as call 1. */
    ck_assert_int_eq(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, localKp, UA_KEYDERIVATION_REMOTE,
        &nonce2, &seed2, &ikm2, &out),
                     UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&out);

    /* slot1[i] = initial1[i] XOR sharedSecret[i]
     * slot2[i] = initial2[i] XOR sharedSecret[i]
     *   => slot1[i] XOR slot2[i] = initial1[i] XOR initial2[i] */
    for(int i = 0; i < 32; i++) {
        UA_Byte xorSlots   = (UA_Byte)(slot1[i] ^ slot2[i]);
        UA_Byte xorInitial = (UA_Byte)(initial1[i] ^ initial2[i]);
        ck_assert_msg(xorSlots == xorInitial,
                      "IKM chaining invariant violated at byte %d: "
                      "slot1^slot2=0x%02x, initial1^initial2=0x%02x",
                      i, xorSlots, xorInitial);
    }

    /* Also: the slots must have changed (i.e. XOR actually happened).
     * Compare the buffers as a whole — a *per-byte* "changed" assertion
     * would be flaky, since slot[i] == initial[i] whenever the shared
     * secret byte ss[i] is 0x00 (a ~1/256 event per byte). The XOR only
     * leaves the whole 32-byte buffer unchanged in the astronomically
     * unlikely case that the entire shared secret is zero. */
    ck_assert_msg(memcmp(slot1, initial1, 32) != 0, "slot1 was not XORed");
    ck_assert_msg(memcmp(slot2, initial2, 32) != 0, "slot2 was not XORed");

    EVP_PKEY_free(localKp);
    EVP_PKEY_free(remoteKp);
} END_TEST

static int xdhKeyTypes[] = {EVP_PKEY_X25519, EVP_PKEY_X448};
static const size_t xdhKeyLengths[] = {32, 56};

static UA_StatusCode
generateXdhKey(size_t curve, EVP_PKEY **key, UA_ByteString *publicKey) {
    if(curve == 0)
        return UA_OpenSSL_X25519_GenerateKey(key, publicKey);
    return UA_OpenSSL_X448_GenerateKey(key, publicKey);
}

static EVP_PKEY *
makeXdhKey(size_t curve, UA_ByteString *publicKey) {
    EVP_PKEY *key = NULL;
    ck_assert_uint_eq(generateXdhKey(curve, &key, publicKey), UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(key, NULL);
    ck_assert_uint_eq(publicKey->length, xdhKeyLengths[curve]);
    UA_Byte exported[56];
    size_t length = sizeof(exported);
    ck_assert_int_eq(EVP_PKEY_get_raw_public_key(key, exported, &length), 1);
    ck_assert_uint_eq(length, publicKey->length);
    ck_assert_mem_eq(exported, publicKey->data, length);
    return key;
}

START_TEST(SecureChannel_XDH_clientServerAgreement) {
    size_t curve = (size_t)_i;
    UA_Byte clientBytes[56], serverBytes[56];
    UA_ByteString clientPublic = {sizeof(clientBytes), clientBytes};
    UA_ByteString serverPublic = {sizeof(serverBytes), serverBytes};
    EVP_PKEY *clientKey = makeXdhKey(curve, &clientPublic);
    EVP_PKEY *serverKey = makeXdhKey(curve, &serverPublic);
    UA_Byte keyBytes[6][64] = {{0}};
    UA_ByteString keys[6];
    for(size_t i = 0; i < 6; i++) {
        keys[i].length = sizeof(keyBytes[i]);
        keys[i].data = keyBytes[i];
    }

    /* A sender's local keys must match the receiver's remote keys. */
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_SERVER, serverKey, UA_KEYDERIVATION_LOCAL,
        &serverPublic, &clientPublic, NULL, &keys[0]),
        UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_CLIENT, clientKey, UA_KEYDERIVATION_REMOTE,
        &clientPublic, &serverPublic, NULL, &keys[1]),
        UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&keys[0], &keys[1]));
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_CLIENT, clientKey, UA_KEYDERIVATION_LOCAL,
        &clientPublic, &serverPublic, NULL, &keys[2]),
        UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_SERVER, serverKey, UA_KEYDERIVATION_REMOTE,
        &serverPublic, &clientPublic, NULL, &keys[3]),
        UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&keys[2], &keys[3]));
    ck_assert(!UA_ByteString_equal(&keys[0], &keys[2]));

    /* The EccEncryptedSecret key uses its own label */
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveSessionKey(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_CLIENT, clientKey, &serverPublic, &clientPublic, &keys[4]),
        UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveSessionKey(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_SERVER, serverKey, &serverPublic, &clientPublic, &keys[5]),
        UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&keys[4], &keys[5]));
    ck_assert(!UA_ByteString_equal(&keys[4], &keys[0]));
    ck_assert(!UA_ByteString_equal(&keys[4], &keys[2]));
    EVP_PKEY_free(clientKey);
    EVP_PKEY_free(serverKey);
} END_TEST

START_TEST(SecureChannel_XDH_chainedRenewals) {
    size_t curve = (size_t)_i;
    size_t keyLength = xdhKeyLengths[curve];
    UA_Byte previous[56];
    memset(previous, 0xa5, sizeof(previous));
    for(size_t renewal = 0; renewal < 2; renewal++) {
        UA_Byte clientBytes[56], serverBytes[56];
        UA_ByteString clientPublic = {sizeof(clientBytes), clientBytes};
        UA_ByteString serverPublic = {sizeof(serverBytes), serverBytes};
        EVP_PKEY *clientKey = makeXdhKey(curve, &clientPublic);
        EVP_PKEY *serverKey = makeXdhKey(curve, &serverPublic);

        /* Obtain the raw shared secret independently of the UA derivation helper. */
        EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(clientKey, NULL);
        ck_assert_ptr_ne(ctx, NULL);
        ck_assert_int_eq(EVP_PKEY_derive_init(ctx), 1);
        ck_assert_int_eq(EVP_PKEY_derive_set_peer(ctx, serverKey), 1);
        UA_Byte shared[56];
        size_t sharedLength = sizeof(shared);
        ck_assert_int_eq(EVP_PKEY_derive(ctx, shared, &sharedLength), 1);
        ck_assert_uint_eq(sharedLength, keyLength);
        EVP_PKEY_CTX_free(ctx);

        UA_Byte serverSlot[112], clientSlot[112];
        memcpy(serverSlot, previous, keyLength);
        memcpy(serverSlot + keyLength, clientPublic.data, keyLength);
        memcpy(clientSlot, serverSlot, 2 * keyLength);
        UA_ByteString serverSecret = {2 * keyLength, serverSlot};
        UA_ByteString clientSecret = {2 * keyLength, clientSlot};
        UA_Byte serverOutput[64] = {0}, clientOutput[64] = {0};
        UA_ByteString serverKeys = {sizeof(serverOutput), serverOutput};
        UA_ByteString clientKeys = {sizeof(clientOutput), clientOutput};
        /* Accumulator and nonce are passed as separate byte strings. */
        UA_ByteString serverIkm = {keyLength, serverSlot};
        UA_ByteString serverNonce = {keyLength, serverSlot + keyLength};
        UA_ByteString clientIkm = {keyLength, clientSlot};
        UA_ByteString clientNonce = {keyLength, clientSlot + keyLength};
        ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_SERVER, serverKey, UA_KEYDERIVATION_LOCAL,
        &serverPublic, &serverNonce, &serverIkm, &serverKeys), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], "SHA256",
        UA_APPLICATIONTYPE_CLIENT, clientKey, UA_KEYDERIVATION_REMOTE,
        &clientNonce, &serverPublic, &clientIkm, &clientKeys), UA_STATUSCODE_GOOD);
        ck_assert(UA_ByteString_equal(&serverKeys, &clientKeys));
        ck_assert(UA_ByteString_equal(&serverSecret, &clientSecret));
        ck_assert_mem_eq(serverSlot + keyLength, clientPublic.data, keyLength);
        /* Part 6 section 6.8.1: IKM_n = IKM_(n-1) XOR sharedSecret_n. */
        for(size_t i = 0; i < keyLength; i++)
            ck_assert_uint_eq(serverSlot[i], (UA_Byte)(previous[i] ^ shared[i]));
        memcpy(previous, serverSlot, keyLength);
        EVP_PKEY_free(clientKey);
        EVP_PKEY_free(serverKey);
    }
} END_TEST

START_TEST(SecureChannel_XDH_rejectsInvalidInputs) {
    size_t curve = (size_t)_i / 5;
    size_t scenario = (size_t)_i % 5;
    UA_Byte localBytes[56], remoteBytes[56];
    UA_Byte shortIkmBytes[1] = {0xa5};
    UA_ByteString shortIkm = {sizeof(shortIkmBytes), shortIkmBytes};
    UA_ByteString *ikm = NULL;
    UA_ByteString local = {sizeof(localBytes), localBytes};
    UA_ByteString remote = {sizeof(remoteBytes), remoteBytes};
    EVP_PKEY *localKey = makeXdhKey(curve, &local);
    EVP_PKEY *remoteKey = makeXdhKey(curve, &remote);
    const char *hash = "SHA256";
    UA_KeyDerivationDirection direction = UA_KEYDERIVATION_REMOTE;
    if(scenario == 0) {
        direction = (UA_KeyDerivationDirection)42; /* Invalid enum value. */
    } else if(scenario == 1) {
        remote.length--;
    } else if(scenario == 2) {
        memset(remote.data, 0, remote.length); /* Invalid all-zero shared secret. */
    } else if(scenario == 3) {
        ikm = &shortIkm; /* Accumulator length must equal the shared-secret length. */
    } else {
        hash = "not-a-digest";
    }
    UA_Byte output[64], original[64];
    memset(output, 0xa5, sizeof(output));
    memcpy(original, output, sizeof(output));
    UA_ByteString out = {sizeof(output), output};
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[curve], hash,
        UA_APPLICATIONTYPE_CLIENT, localKey, direction,
        &local, &remote, ikm, &out),
        scenario == 0 ? UA_STATUSCODE_BADINVALIDARGUMENT : UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_uint_eq(out.length, sizeof(output));
    ck_assert_ptr_eq(out.data, output);
    ck_assert_mem_eq(output, original, sizeof(output));
    if(scenario == 3)
        ck_assert_uint_eq(shortIkmBytes[0], 0xa5); /* not written back */
    EVP_PKEY_free(localKey);
    EVP_PKEY_free(remoteKey);
} END_TEST

START_TEST(SecureChannel_XDH_rejectsNonRawLocalKey) {
    EVP_PKEY *key = EVP_PKEY_new();
    ck_assert_ptr_ne(key, NULL);
    UA_Byte keyBytes[56] = {0}, output[64] = {0};
    UA_ByteString publicKey = {xdhKeyLengths[_i], keyBytes};
    UA_ByteString out = {sizeof(output), output};
    ck_assert_uint_eq(UA_OpenSSL_XDHE_DeriveKeys(xdhKeyTypes[_i], "SHA256",
        UA_APPLICATIONTYPE_CLIENT, key, UA_KEYDERIVATION_REMOTE,
        &publicKey, &publicKey, NULL, &out),
        UA_STATUSCODE_BADINTERNALERROR);
    for(size_t i = 0; i < sizeof(output); i++)
        ck_assert_uint_eq(output[i], 0);
    EVP_PKEY_free(key);
} END_TEST

START_TEST(SecureChannel_XDH_rejectsShortPublicBuffer) {
    UA_Byte buffer[56];
    memset(buffer, 0xa5, sizeof(buffer));
    size_t length = xdhKeyLengths[_i] - 1;
    UA_ByteString publicKey = {length, buffer};
    EVP_PKEY *key = NULL;
    ck_assert_uint_eq(generateXdhKey((size_t)_i, &key, &publicKey),
                      UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_uint_eq(publicKey.length, length);
    ck_assert_ptr_eq(publicKey.data, buffer);
    for(size_t i = 0; i < sizeof(buffer); i++)
        ck_assert_uint_eq(buffer[i], 0xa5);
    EVP_PKEY_free(key);
} END_TEST

/* The raw ECDH shared secret, computed without the helper */
static void
p256SharedSecret(EVP_PKEY *localKp, EVP_PKEY *remoteKp, UA_Byte *out32) {
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(localKp, NULL);
    ck_assert_ptr_ne(ctx, NULL);
    ck_assert_int_eq(EVP_PKEY_derive_init(ctx), 1);
    ck_assert_int_eq(EVP_PKEY_derive_set_peer(ctx, remoteKp), 1);
    size_t len = 32;
    ck_assert_int_eq(EVP_PKEY_derive(ctx, out32, &len), 1);
    ck_assert_uint_eq(len, 32);
    EVP_PKEY_CTX_free(ctx);
}

/* An ephemeral key pair and its 64-byte public key, i.e. the nonce */
typedef struct {
    EVP_PKEY *kp;
    UA_Byte nonce[64];
} P256Ephemeral;

static void
newEphemeral(P256Ephemeral *e) {
    e->kp = makeP256Key();
    ck_assert_ptr_ne(e->kp, NULL);
    ck_assert_int_eq(exportP256PublicXY(e->kp, e->nonce), UA_STATUSCODE_GOOD);
}

/* One key derivation with an explicit direction and separate accumulator.
 * Nonces are always passed in local/remote order. */
static UA_StatusCode
deriveP256(UA_ApplicationType role, EVP_PKEY *localKp, UA_KeyDerivationDirection direction,
        UA_Byte *accumulator, const UA_Byte *nonce1, const UA_Byte *nonce2, UA_Byte *out32) {
    UA_Byte ikmBuf[32];
    if(accumulator)
        memcpy(ikmBuf, accumulator, 32);
    UA_ByteString ikm = {accumulator ? 32 : 0, ikmBuf};
    UA_ByteString key1 = {64, (UA_Byte *)(uintptr_t)nonce1};
    UA_ByteString key2 = {64, (UA_Byte *)(uintptr_t)nonce2};
    UA_ByteString out = {32, out32};
    UA_StatusCode res =
        UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        role, localKp, direction,
        &key1, &key2, &ikm, &out);
    if(accumulator)
        memcpy(accumulator, ikmBuf, 32);
    return res;
}

/* Both peers derive the same keys per direction, the two directions differ,
 * and a zero accumulator (the first OPN) is the same as no chaining: the
 * accumulator becomes the shared secret, IKM_1 = ss_1. */
START_TEST(SecureChannel_IKMChaining_firstOpnAndPeersAgree) {
    P256Ephemeral c, s;
    newEphemeral(&c);
    newEphemeral(&s);
    UA_Byte ss[32];
    p256SharedSecret(c.kp, s.kp, ss);

    /* Client to server: the client's local keys, the server's remote keys */
    UA_Byte accC[32] = {0};
    UA_Byte accS[32] = {0};
    UA_Byte clientLocal[32], serverRemote[32];
    ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        accC, c.nonce, s.nonce, clientLocal), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_SERVER, s.kp, UA_KEYDERIVATION_REMOTE,
        accS, s.nonce, c.nonce, serverRemote), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(memcmp(clientLocal, serverRemote, 32), 0);
    ck_assert_int_eq(memcmp(accC, ss, 32), 0);
    ck_assert_int_eq(memcmp(accS, ss, 32), 0);

    /* Server to client */
    UA_Byte serverLocal[32], clientRemote[32];
    ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_SERVER, s.kp, UA_KEYDERIVATION_LOCAL,
        NULL, s.nonce, c.nonce, serverLocal), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_REMOTE,
        NULL, c.nonce, s.nonce, clientRemote), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(memcmp(serverLocal, clientRemote, 32), 0);
    ck_assert_int_ne(memcmp(serverLocal, clientLocal, 32), 0);

    /* No chaining at all gives the same keys as the zero accumulator */
    UA_Byte unchained[32];
    ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        NULL, c.nonce, s.nonce, unchained), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(memcmp(unchained, clientLocal, 32), 0);

    EVP_PKEY_free(c.kp);
    EVP_PKEY_free(s.kp);
} END_TEST

/* Over several OPNs with fresh ephemeral keys the accumulator is the XOR of
 * all shared secrets so far, IKM_n = ss_1 ^ ... ^ ss_n, and from the first
 * renewal on this history changes the keys. */
START_TEST(SecureChannel_IKMChaining_accumulatesSharedSecrets) {
    UA_Byte acc[32] = {0};
    UA_Byte expected[32] = {0};
    for(int opn = 0; opn < 3; opn++) {
        P256Ephemeral c, s;
        newEphemeral(&c);
        newEphemeral(&s);
        UA_Byte ss[32];
        p256SharedSecret(c.kp, s.kp, ss);
        for(int i = 0; i < 32; i++)
            expected[i] ^= ss[i];

        UA_Byte keys[32], unchained[32];
        ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        acc, c.nonce, s.nonce, keys), UA_STATUSCODE_GOOD);
        ck_assert_int_eq(memcmp(acc, expected, 32), 0);
        ck_assert_uint_eq(deriveP256(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        NULL, c.nonce, s.nonce, unchained), UA_STATUSCODE_GOOD);
        if(opn == 0)
            ck_assert_int_eq(memcmp(keys, unchained, 32), 0);
        else
            ck_assert_int_ne(memcmp(keys, unchained, 32), 0);

        EVP_PKEY_free(c.kp);
        EVP_PKEY_free(s.kp);
    }
} END_TEST


/* The Edwards curves: X25519's nonce IS its raw public key, so the shared
 * secret and the nonce are both 32 bytes and the accumulator is as wide as the
 * nonce - not half of it. This is what the old `nonceLength / 2` got wrong:
 * it handed the backend a 16-byte prefix, which fails the length check. */
typedef struct {
    EVP_PKEY *kp;
    UA_Byte nonce[32];
} X25519Ephemeral;

static void
newX25519Ephemeral(X25519Ephemeral *e) {
    UA_ByteString pub = {sizeof(e->nonce), e->nonce};
    e->kp = makeXdhKey(0, &pub); /* raw, no 0x04 point-format prefix */
}

/* One X25519 derivation, shaped as the SecureChannel calls it. `accumulatorLength`
 * lets the test pass a deliberately wrong accumulator width. */
static UA_StatusCode
deriveX25519(UA_ApplicationType role, EVP_PKEY *localKp, UA_KeyDerivationDirection direction,
        UA_Byte *accumulator, size_t accumulatorLength, const UA_Byte *nonce1, const UA_Byte *nonce2, UA_Byte *out32) {
    UA_Byte ikmBuf[64];
    if(accumulator)
        memcpy(ikmBuf, accumulator, accumulatorLength);
    UA_ByteString ikm = {accumulator ? accumulatorLength : 0, ikmBuf};
    UA_ByteString key1 = {32, (UA_Byte *)(uintptr_t)nonce1};
    UA_ByteString key2 = {32, (UA_Byte *)(uintptr_t)nonce2};
    UA_ByteString out = {32, out32};
    UA_StatusCode res = UA_OpenSSL_XDHE_DeriveKeys(EVP_PKEY_X25519, "SHA256",
        role, localKp, direction,
        &key1, &key2, &ikm, &out);
    if(accumulator && res == UA_STATUSCODE_GOOD)
        memcpy(accumulator, ikmBuf, accumulatorLength);
    return res;
}

START_TEST(SecureChannel_IKMChaining_x25519AccumulatorIsFullWidth) {
    X25519Ephemeral c, s;
    newX25519Ephemeral(&c);
    newX25519Ephemeral(&s);

    /* A 32-byte accumulator (secretLength for X25519) chains correctly and
     * changes the derived keys once it is non-zero. */
    UA_Byte acc[32] = {0};
    UA_Byte first[32], second[32], unchained[32];
    ck_assert_uint_eq(deriveX25519(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        acc, 32, c.nonce, s.nonce, first),
                      UA_STATUSCODE_GOOD);
    /* First OPN: a zero accumulator is the same as no chaining at all */
    ck_assert_uint_eq(deriveX25519(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        NULL, 0, c.nonce, s.nonce, unchained),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(memcmp(first, unchained, 32), 0);
    /* The accumulator now holds the shared secret, so the next derivation
     * with it differs from the unchained one. */
    ck_assert_uint_eq(deriveX25519(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        acc, 32, c.nonce, s.nonce, second),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_ne(memcmp(second, unchained, 32), 0);

    /* A half-width accumulator - what nonceLength/2 used to produce - must be
     * refused, not silently reinterpreted as part of the public key. */
    UA_Byte halfAcc[16] = {0};
    UA_Byte ignored[32];
    ck_assert_uint_ne(deriveX25519(UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        halfAcc, 16, c.nonce, s.nonce, ignored),
                      UA_STATUSCODE_GOOD);

    EVP_PKEY_free(c.kp);
    EVP_PKEY_free(s.kp);
} END_TEST


/* The key of an EccEncryptedSecret (UserIdentityToken): both peers derive the
 * same key material from (server key, client key) with the "opcua-secret"
 * label. That label sets it apart from the SecureChannel keys of the same
 * ephemeral keys. Whatever the output buffer holds beforehand does not matter
 * (it used to carry a 0x03 0x03 0x04 marker that selected the label).
 * SecureChannel_XDH_clientServerAgreement covers X25519 and X448. */
START_TEST(SecureChannel_EncryptedSecretKey_p256) {
    P256Ephemeral c, s;
    newEphemeral(&c);
    newEphemeral(&s);
    UA_ByteString serverPub = {64, s.nonce};
    UA_ByteString clientPub = {64, c.nonce};

    UA_Byte clientKey[32], serverKey[32];
    UA_ByteString out = {32, clientKey};
    ck_assert_uint_eq(UA_OpenSSL_ECC_DeriveSessionKey(
                          EC_curve_nist2nid("P-256"), "SHA256",
                          UA_APPLICATIONTYPE_CLIENT, c.kp,
                          &serverPub, &clientPub, &out), UA_STATUSCODE_GOOD);
    out.data = serverKey;
    ck_assert_uint_eq(UA_OpenSSL_ECC_DeriveSessionKey(
                          EC_curve_nist2nid("P-256"), "SHA256",
                          UA_APPLICATIONTYPE_SERVER, s.kp,
                          &serverPub, &clientPub, &out), UA_STATUSCODE_GOOD);
    ck_assert_int_eq(memcmp(clientKey, serverKey, 32), 0);

    /* The SecureChannel keys from the same nonces differ, also when the
     * output buffer starts with the former marker */
    UA_Byte channelKey[32] = {0x03, 0x03, 0x04};
    out.data = channelKey;
    ck_assert_uint_eq(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        &clientPub, &serverPub, NULL, &out),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_ne(memcmp(channelKey, clientKey, 32), 0);

    UA_Byte channelKeyZero[32] = {0};
    out.data = channelKeyZero;
    ck_assert_uint_eq(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_LOCAL,
        &clientPub, &serverPub, NULL, &out),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(memcmp(channelKey, channelKeyZero, 32), 0);

    EVP_PKEY_free(c.kp);
    EVP_PKEY_free(s.kp);
} END_TEST

/* Reject nonces whose length does not match the selected curve. */
START_TEST(SecureChannel_ECC_rejectsOverlongNonce) {
    P256Ephemeral c, s;
    newEphemeral(&c);
    newEphemeral(&s);

    /* Starts with the local nonce, then 64 more bytes */
    UA_Byte longBytes[128];
    memcpy(longBytes, c.nonce, 64);
    memset(longBytes + 64, 0xab, 64);
    UA_ByteString overlong = {sizeof(longBytes), longBytes};
    UA_ByteString remote = {64, s.nonce};

    UA_Byte keyBytes[32];
    UA_ByteString out = {32, keyBytes};
    ck_assert_uint_ne(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_REMOTE,
        &overlong, &remote, NULL, &out),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_REMOTE,
        &remote, &overlong, NULL, &out),
                      UA_STATUSCODE_GOOD);

    /* Check an overlong remote nonce with a correctly sized local nonce. */
    UA_ByteString local = {64, c.nonce};
    ck_assert_uint_ne(UA_OpenSSL_ECC_DeriveKeys(EC_curve_nist2nid("P-256"), "SHA256",
        UA_APPLICATIONTYPE_CLIENT, c.kp, UA_KEYDERIVATION_REMOTE,
        &overlong, &local, NULL, &out),
                      UA_STATUSCODE_GOOD);

    EVP_PKEY_free(c.kp);
    EVP_PKEY_free(s.kp);
} END_TEST

#endif /* UA_ENABLE_ENCRYPTION_OPENSSL && !LIBRESSL_VERSION_NUMBER */

#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/plugin/log_stdout.h>
#include "encryption/certificates.h"

static UA_StatusCode
sweepAttachedPolicy(void *application, UA_SecureChannel *channel,
                    const UA_AsymmetricAlgorithmSecurityHeader *header) {
    (void)application; (void)channel; (void)header;
    /* Both peers already have their authenticated peer certificate attached. */
    return UA_STATUSCODE_GOOD;
}

START_TEST(SecureChannel_signedRenewalSequence) {
    UA_ByteString cert = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString key = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_SecurityPolicy policy;
    ck_assert_uint_eq(UA_SecurityPolicy_Basic256Sha256(&policy, cert, key,
                                                     UA_Log_Stdout), UA_STATUSCODE_GOOD);
    UA_SecureChannel sender, receiver;
    UA_SecureChannel_init(&sender);
    UA_SecureChannel_init(&receiver);
    sender.config = receiver.config = UA_ConnectionConfig_default;
    ck_assert_uint_eq(UA_SecureChannel_setSecurityPolicy(&sender, &policy, &cert),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_SecureChannel_setSecurityPolicy(&receiver, &policy, &cert),
                      UA_STATUSCODE_GOOD);
    sender.securityMode = receiver.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    sender.state = receiver.state = UA_SECURECHANNELSTATE_OPEN;
    sender.securityToken.channelId = receiver.securityToken.channelId = 1;
    sender.securityToken.tokenId = receiver.securityToken.tokenId = 42;
    receiver.processOPNHeader = sweepAttachedPolicy;
    receiver.receiveSequenceNumber = 100;
    /* Successor, backwards, duplicate, gap, first client/server handshake,
     * and the legacy sequence rollover boundary. */
    const UA_UInt32 previous[] = {100, 100, 100, 100, 100, 100, 4294966271u};
    const UA_UInt32 sending[] = {100, 0, 99, 101, 0, 0, 4294966271u};
    const UA_Boolean accepted[] = {true, false, false, false, true, true, true};
    receiver.receiveSequenceNumber = previous[_i];
    sender.sendSequenceNumber = sending[_i];
    if(_i == 4) receiver.state = UA_SECURECHANNELSTATE_ACK_SENT;
    if(_i == 5) receiver.state = UA_SECURECHANNELSTATE_OPN_SENT;
    UA_ConnectionManager *cm = TestConnectionManager_new("tcp", NULL);
    sender.connectionManager = cm;
    UA_OpenSecureChannelRequest req;
    UA_OpenSecureChannelRequest_init(&req);
    req.requestType = UA_SECURITYTOKENREQUESTTYPE_RENEW;
    req.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    req.clientNonce = UA_BYTESTRING("0123456789abcdef0123456789abcdef");
    req.requestedLifetime = 60000;
    ck_assert_uint_eq(UA_SecureChannel_sendOPN(&sender, 7, &req,
                         &UA_TYPES[UA_TYPES_OPENSECURECHANNELREQUEST]), UA_STATUSCODE_GOOD);
    UA_ByteString wire = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_ByteString_copy(TestConnectionManager_getLastSent(cm), &wire),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_SecureChannel_loadBuffer(&receiver, wire), UA_STATUSCODE_GOOD);
    UA_MessageType mt; UA_UInt32 requestId;
    UA_ByteString payload = UA_BYTESTRING_NULL; UA_Boolean copied = false;
    UA_StatusCode res = UA_SecureChannel_getCompleteMessage(&receiver, &mt,
        &requestId, &payload, &copied, UA_DateTime_nowMonotonic());
    UA_UInt32 receivedSequence = receiver.receiveSequenceNumber;
    if(copied) UA_ByteString_clear(&payload);
    UA_SecureChannel_clear(&receiver);
    UA_SecureChannel_clear(&sender);
    UA_ByteString_clear(&wire);
    cm->eventSource.free(&cm->eventSource);
    policy.clear(&policy);
    ck_assert_uint_eq(res, accepted[_i] ? UA_STATUSCODE_GOOD :
                      UA_STATUSCODE_BADSECURITYCHECKSFAILED);
    ck_assert_uint_eq(receivedSequence, accepted[_i] ?
                      ((_i >= 4) ? 1 : 101) : previous[_i]);
} END_TEST
#endif

static Suite *
testSuite_SecureChannel(void) {
    Suite *s = suite_create("SecureChannel");

    TCase *tc_initAndDelete = tcase_create("Initialize and delete Securechannel");
    tcase_add_checked_fixture(tc_initAndDelete, setup_funcs_called, teardown_funcs_called);
    tcase_add_checked_fixture(tc_initAndDelete, setup_key_sizes, teardown_key_sizes);
    tcase_add_test(tc_initAndDelete, SecureChannel_initAndDelete);
    suite_add_tcase(s, tc_initAndDelete);

    TCase *tc_keys = tcase_create("Derived key length");
    tcase_add_checked_fixture(tc_keys, setup_funcs_called, teardown_funcs_called);
    tcase_add_checked_fixture(tc_keys, setup_key_sizes, teardown_key_sizes);
    tcase_add_checked_fixture(tc_keys, setup_secureChannel, teardown_secureChannel);
    tcase_add_loop_test(tc_keys, SecureChannel_derivedKeyLength, 0,
                        sizeof(keyLengthCases) / sizeof(keyLengthCases[0]));
    tcase_add_loop_test(tc_keys, SecureChannel_IKM_explicitCallback, 0, 3);
    tcase_add_loop_test(tc_keys, SecureChannel_IKM_failedDerivationDoesNotPublish, 0, 2);
#ifdef UA_ENABLE_KEYLOG
    tcase_add_loop_test(tc_keys, SecureChannel_keyLog_direction, 0, 2);
    tcase_add_test(tc_keys, SecureChannel_keyLog_onlySignAndEncrypt);
    tcase_add_test(tc_keys, SecureChannel_keyLog_notInstalled);
    tcase_add_loop_test(tc_keys, SecureChannel_keyLog_renewal, 0, 2);
#endif
    suite_add_tcase(s, tc_keys);

    TCase *tc_open = tcase_create("OpenSecureChannel security modes");
    tcase_add_checked_fixture(tc_open, setup_funcs_called, teardown_funcs_called);
    tcase_add_checked_fixture(tc_open, setup_key_sizes, teardown_key_sizes);
    tcase_add_checked_fixture(tc_open, setup_secureChannel, teardown_secureChannel);
    tcase_add_loop_test(tc_open, SecureChannel_open_invalidSecurityMode, 0, 10);
    tcase_add_loop_test(tc_open, SecureChannel_open_validSecurityMode, 1, 4);
    suite_add_tcase(s, tc_open);

    TCase *tc_sendAsymmetricOPNMessage = tcase_create("Test sendAsymmetricOPNMessage function");
    tcase_add_checked_fixture(tc_sendAsymmetricOPNMessage, setup_funcs_called, teardown_funcs_called);
    tcase_add_checked_fixture(tc_sendAsymmetricOPNMessage, setup_key_sizes, teardown_key_sizes);
    tcase_add_checked_fixture(tc_sendAsymmetricOPNMessage, setup_secureChannel, teardown_secureChannel);
    tcase_add_test(tc_sendAsymmetricOPNMessage, SecureChannel_sendAsymmetricOPNMessage_invalidParameters);
    tcase_add_test(tc_sendAsymmetricOPNMessage, SecureChannel_sendAsymmetricOPNMessage_SecurityModeNone);
    tcase_add_test(tc_sendAsymmetricOPNMessage, SecureChannel_sendAsymmetricOPNMessage_sentDataIsValid);
    tcase_add_test(tc_sendAsymmetricOPNMessage, SecureChannel_sendAsymmetricOPNMessage_SecurityModeSign);
    tcase_add_test(tc_sendAsymmetricOPNMessage, SecureChannel_sendAsymmetricOPNMessage_SecurityModeSignAndEncrypt);
    tcase_add_test(tc_sendAsymmetricOPNMessage,
                   SecureChannel_sendAsymmetricOPNMessage_oversizedSecurityHeader);
    tcase_add_test(tc_sendAsymmetricOPNMessage,
                   SecureChannel_sendAsymmetricOPNMessage_requiresEncryptedBlock);
    tcase_add_test(tc_sendAsymmetricOPNMessage,
                   SecureChannel_sendAsymmetricOPNMessage_acceptsOneEncryptedBlock);
    tcase_add_test(tc_sendAsymmetricOPNMessage,
                   Securechannel_sendAsymmetricOPNMessage_extraPaddingPresentWhenKeyLargerThan2048Bits);
    suite_add_tcase(s, tc_sendAsymmetricOPNMessage);

    TCase *tc_sendSymmetricMessage = tcase_create("Test sendSymmetricMessage function");
    tcase_add_checked_fixture(tc_sendSymmetricMessage, setup_funcs_called, teardown_funcs_called);
    tcase_add_checked_fixture(tc_sendSymmetricMessage, setup_key_sizes, teardown_key_sizes);
    tcase_add_checked_fixture(tc_sendSymmetricMessage, setup_secureChannel, teardown_secureChannel);
    tcase_add_test(tc_sendSymmetricMessage, SecureChannel_sendSymmetricMessage);
    tcase_add_test(tc_sendSymmetricMessage, SecureChannel_sendSymmetricMessage_invalidParameters);
    tcase_add_test(tc_sendSymmetricMessage, SecureChannel_sendSymmetricMessage_modeNone);
    tcase_add_test(tc_sendSymmetricMessage, SecureChannel_sendSymmetricMessage_modeSign);
    tcase_add_test(tc_sendSymmetricMessage, SecureChannel_sendSymmetricMessage_modeSignAndEncrypt);
    tcase_add_loop_test(tc_sendSymmetricMessage, SecureChannel_receiveSymmetricMessage_minimumPayload, 0, 12);
    suite_add_tcase(s, tc_sendSymmetricMessage);

    TCase *tc_processBuffer = tcase_create("Test chunk assembly");
    tcase_add_checked_fixture(tc_processBuffer, setup_funcs_called, teardown_funcs_called);
    tcase_add_checked_fixture(tc_processBuffer, setup_key_sizes, teardown_key_sizes);
    tcase_add_checked_fixture(tc_processBuffer, setup_secureChannel, teardown_secureChannel);
    tcase_add_loop_test(tc_processBuffer, SecureChannel_validateMessageToken, 0, 4);
    tcase_add_loop_test(tc_processBuffer, SecureChannel_finalChunkOneByteBody, 0, 2);
    tcase_add_test(tc_processBuffer, SecureChannel_assemblePartialChunks);
    tcase_add_test(tc_processBuffer, SecureChannel_countFinalChunkAgainstLimit);
    tcase_add_loop_test(tc_processBuffer, SecureChannel_renewalTokenTransition, 0, 2);
    tcase_add_loop_test(tc_processBuffer, SecureChannel_renewalExpiredOldToken, 0, 2);
    tcase_add_loop_test(tc_processBuffer, SecureChannel_renewalFreshTokenAfterOldExpiry, 0, 2);
    tcase_add_loop_test(tc_processBuffer, SecureChannel_firstTokenRejectsPlaceholder, 0, 2);
    tcase_add_test(tc_processBuffer, SecureChannel_serverTimeoutRotatesToken);
    tcase_add_test(tc_processBuffer, SecureChannel_maxMessageSizeOverride_tightensBelowStaticLimit);
    tcase_add_test(tc_processBuffer, SecureChannel_maxMessageSizeOverride_zeroMeansUnset);
    tcase_add_test(tc_processBuffer, SecureChannel_maxMessageSizeOverride_cannotExceedStaticLimit);
    suite_add_tcase(s, tc_processBuffer);

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) && !defined(LIBRESSL_VERSION_NUMBER)
    TCase *tc_ikmChaining = tcase_create("v1.05.07 IKM chaining on renewal");
    tcase_add_test(tc_ikmChaining, SecureChannel_IKMChaining_accumulatorChainsOnRenewal);
    tcase_add_test(tc_ikmChaining, SecureChannel_IKMChaining_firstOpnAndPeersAgree);
    tcase_add_test(tc_ikmChaining, SecureChannel_IKMChaining_accumulatesSharedSecrets);
    tcase_add_test(tc_ikmChaining, SecureChannel_IKMChaining_x25519AccumulatorIsFullWidth);
    tcase_add_test(tc_ikmChaining, SecureChannel_EncryptedSecretKey_p256);
    tcase_add_test(tc_ikmChaining, SecureChannel_ECC_rejectsOverlongNonce);
    suite_add_tcase(s, tc_ikmChaining);

    TCase *tc_xdh = tcase_create("XDH key derivation");
    tcase_add_loop_test(tc_xdh, SecureChannel_XDH_clientServerAgreement, 0, 2);
    tcase_add_loop_test(tc_xdh, SecureChannel_XDH_chainedRenewals, 0, 2);
    tcase_add_loop_test(tc_xdh, SecureChannel_XDH_rejectsInvalidInputs, 0, 10);
    tcase_add_loop_test(tc_xdh, SecureChannel_XDH_rejectsNonRawLocalKey, 0, 2);
    tcase_add_loop_test(tc_xdh, SecureChannel_XDH_rejectsShortPublicBuffer, 0, 2);
    suite_add_tcase(s, tc_xdh);
#endif

#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    TCase *tc_sequence = tcase_create("Signed renewal sequence");
    tcase_add_loop_test(tc_sequence, SecureChannel_signedRenewalSequence, 0, 7);
    suite_add_tcase(s, tc_sequence);
#endif
    return s;
}

int
main(void) {
    Suite *s = testSuite_SecureChannel();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
