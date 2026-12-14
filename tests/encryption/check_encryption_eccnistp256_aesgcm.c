/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH
 *
 * In-process handshake test for the ECC_nistP256_AesGcm SecurityPolicy
 * (v1.05.07 secureChannelEnhancements). Exercises the full OPN -> first
 * symmetric MSG (CreateSession) -> CreateSession/ActivateSession flow,
 * which is what fails against the Prosys server. */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/client_highlevel_async.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/plugin/securitypolicy.h>
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/plugin/accesscontrol_default.h>

#include "client/ua_client_internal.h"
#include "ua_server_internal.h"

#include <stdio.h>
#include <stdlib.h>

#include "test_helpers.h"
#include "certificates.h"
#include "check.h"
#include "testing_clock.h"
#include "testing_ecc_renewal.h"
#include "testing_networklayers.h"
#include "thread_wrapper.h"

#define AESGCM_URI "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256_AesGcm"

UA_Server *server;
UA_atomic(uintptr_t) running;
THREAD_HANDLE server_thread;

static const size_t usernamePasswordsSize = 2;
static UA_UsernamePasswordLogin usernamePasswords[2] = {
    {UA_STRING_STATIC("user1"), UA_STRING_STATIC("password")},
    {UA_STRING_STATIC("user2"), UA_STRING_STATIC("password1")}};

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

/* Configure the test server and start its thread */
static void startServer(void) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup_AcceptAll(&config->secureChannelPKI);
    UA_CertificateGroup_AcceptAll(&config->sessionPKI);

    /* Allow anonymous and username/password. Bind the username token policy to
     * the ECC_nistP256_AesGcm policy so the password is carried in an
     * EccEncryptedSecret (exercises the ECC user-token decrypt path). */
    UA_String utpUri = UA_STRING(AESGCM_URI);
    UA_AccessControl_default(config, true, &utpUri,
                             usernamePasswordsSize, usernamePasswords);

    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");

    UA_VariableAttributes vattr = UA_VariableAttributes_default;
    UA_Int32 initValue = 42;
    UA_Variant_setScalar(&vattr.value, &initValue, &UA_TYPES[UA_TYPES_INT32]);
    vattr.accessLevel = UA_ACCESSLEVELMASK_READ | UA_ACCESSLEVELMASK_WRITE;
    UA_Server_addVariableNode(server, UA_NODEID_NUMERIC(1, 50000),
                              UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER),
                              UA_NODEID_NUMERIC(0, UA_NS0ID_HASCOMPONENT),
                              UA_QUALIFIEDNAME(1, "TestVar"),
                              UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE),
                              vattr, NULL, NULL);

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void setup(void) {
    UA_atomic_store(&running, true);

    UA_ByteString certificate;
    certificate.length = CERT_P256_DER_LENGTH;
    certificate.data = CERT_P256_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_P256_DER_LENGTH;
    privateKey.data = KEY_P256_DER_DATA;

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          NULL, 0, NULL, 0, NULL, 0);
    ck_assert(server != NULL);
    startServer();
}

/* The server sends its certificate chain: the leaf followed by an issuer
 * certificate (Part 6, 6.2.6). The client only reads the leaf, so any DER
 * certificate can stand in for the issuer. */
static void setup_chain(void) {
    UA_atomic_store(&running, true);

    UA_ByteString certificate;
    certificate.length = CERT_P256_DER_LENGTH;
    certificate.data = CERT_P256_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_P256_DER_LENGTH;
    privateKey.data = KEY_P256_DER_DATA;

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          NULL, 0, NULL, 0, NULL, 0);
    ck_assert(server != NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_String aesGcmUri = UA_STRING(AESGCM_URI);
    UA_SecurityPolicy *sp = NULL;
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        if(UA_String_equal(&config->securityPolicies[i].policyUri, &aesGcmUri))
            sp = &config->securityPolicies[i];
    }
    ck_assert(sp != NULL);
    ck_assert_uint_eq(sp->localCertificate.length, CERT_P256_DER_LENGTH);

    UA_ByteString chain;
    UA_StatusCode res =
        UA_ByteString_allocBuffer(&chain, CERT_P256_DER_LENGTH + CERT_DER_LENGTH);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    memcpy(chain.data, CERT_P256_DER_DATA, CERT_P256_DER_LENGTH);
    memcpy(chain.data + CERT_P256_DER_LENGTH, CERT_DER_DATA, CERT_DER_LENGTH);
    UA_ByteString_clear(&sp->localCertificate);
    sp->localCertificate = chain;

    startServer();
}

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
/* The same policy behind the Filestore wrapper, which must forward the AEAD
 * slots (IV length, per-message nonce and AAD) to the wrapped policy */
static void setup_filestore(void) {
    UA_atomic_store(&running, true);

    UA_ByteString certificate;
    certificate.length = CERT_P256_DER_LENGTH;
    certificate.data = CERT_P256_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_P256_DER_LENGTH;
    privateKey.data = KEY_P256_DER_DATA;

    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);

    UA_SecurityPolicy *inner = (UA_SecurityPolicy*)UA_calloc(1, sizeof(UA_SecurityPolicy));
    ck_assert(inner != NULL);
    UA_StatusCode res = UA_SecurityPolicy_EccNistP256AesGcm(inner, UA_APPLICATIONTYPE_SERVER,
                                    certificate, privateKey, config->logging);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    char storePathDir[4096];
    ck_assert(getcwd(storePathDir, sizeof(storePathDir)) != NULL);
    res = UA_ServerConfig_addSecurityPolicy_Filestore(config, inner, UA_STRING(storePathDir));
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    res = UA_ServerConfig_addEndpoint(config, UA_STRING(AESGCM_URI),
                                      UA_MESSAGESECURITYMODE_SIGN);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    res = UA_ServerConfig_addEndpoint(config, UA_STRING(AESGCM_URI),
                                      UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    startServer();
}
#endif

static void pauseServer(void) {
    if(UA_atomic_load(&running)) {
        UA_atomic_store(&running, false);
        THREAD_JOIN(server_thread);
    }
}

static void teardown(void) {
    pauseServer();
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static void runServer(void) {
    UA_atomic_store(&running, true);
    THREAD_CREATE(server_thread, serverloop);
}

static UA_Client *
createAesGcmClient(UA_MessageSecurityMode mode) {
    UA_ByteString certificate;
    certificate.length = CERT_P256_DER_LENGTH;
    certificate.data = CERT_P256_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_P256_DER_LENGTH;
    privateKey.data = KEY_P256_DER_DATA;

    UA_Client *client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         NULL, 0, NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri = UA_STRING_ALLOC(AESGCM_URI);
    cc->securityMode = mode;

    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");
    return client;
}

/* Sign mode (matches the observed Prosys handshake) */
START_TEST(aesgcm_connect_sign) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGN);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant val;
    UA_Variant_init(&val);
    UA_NodeId nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    retval = UA_Client_readValueAttribute(client, nodeId, &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* SignAndEncrypt mode */
START_TEST(aesgcm_connect_signandencrypt) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_NodeId testVarId = UA_NODEID_NUMERIC(1, 50000);
    UA_Int32 writeValue = 1234;
    UA_Variant val;
    UA_Variant_setScalar(&val, &writeValue, &UA_TYPES[UA_TYPES_INT32]);
    retval = UA_Client_writeValueAttribute(client, testVarId, &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant readVal;
    UA_Variant_init(&readVal);
    retval = UA_Client_readValueAttribute(client, testVarId, &readVal);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Int32 *)readVal.data, 1234);
    UA_Variant_clear(&readVal);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Username/password over ECC: exercises the EccEncryptedSecret password
 * encryption (client) + decryption (server) and the ECDH ephemeral-key
 * exchange via the request/response AdditionalHeader. */
START_TEST(aesgcm_connect_username) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);

    UA_UserNameIdentityToken *u = UA_UserNameIdentityToken_new();
    ck_assert(u != NULL);
    u->userName = UA_STRING_ALLOC("user1");
    u->password = UA_BYTESTRING_ALLOC("password");
    UA_ExtensionObject_clear(&cc->userIdentityToken);
    UA_ExtensionObject_setValue(&cc->userIdentityToken, u,
                                &UA_TYPES[UA_TYPES_USERNAMEIDENTITYTOKEN]);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant val;
    UA_Variant_init(&val);
    retval = UA_Client_readValueAttribute(client,
                 UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* X.509 certificate authentication over ECC: the client proves possession of
 * the user certificate's private key via the ActivateSession userTokenSignature.
 * The server (sessionPKI = AcceptAll) advertises a CERTIFICATE UserTokenPolicy
 * bound to the AesGcm policy. Exercises signUserTokenSignature (client) and
 * checkActivateSessionX509 (server) under secureChannelEnhancements. */
START_TEST(aesgcm_connect_certificate) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);

    /* Generate a DISTINCT P-256 user certificate (different DER from the
     * application/channel cert CERT_P256_DER). This is essential: the
     * user-token signature is bound to the client APPLICATION certificate, not
     * the user cert, so reusing one cert for both would let a wrong cert in the
     * signed data slip through (it did - the bug only showed against servers
     * that use a separate user cert). */
    UA_ByteString userCert = UA_BYTESTRING_NULL, userKey = UA_BYTESTRING_NULL;
    UA_String userSubj[3] = {UA_STRING_STATIC("C=DE"),
                             UA_STRING_STATIC("O=Test"),
                             UA_STRING_STATIC("CN=iama.tester@example.com")};
    UA_String userSan[2] = {UA_STRING_STATIC("DNS:localhost"),
                            UA_STRING_STATIC("URI:urn:open62541.tester")};
    UA_KeyValueMap *kvm = UA_KeyValueMap_new();
    UA_String ecType = UA_STRING("ec");
    UA_String ecCurve = UA_STRING("prime256v1");
    UA_KeyValueMap_setScalar(kvm, UA_QUALIFIEDNAME(0, "key-type"),
                             &ecType, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(kvm, UA_QUALIFIEDNAME(0, "ecc-curve"),
                             &ecCurve, &UA_TYPES[UA_TYPES_STRING]);
    UA_StatusCode retval =
        UA_CreateCertificate(UA_Log_Stdout, userSubj, 3, userSan, 2,
                             UA_CERTIFICATEFORMAT_DER, kvm, &userKey, &userCert);
    UA_KeyValueMap_delete(kvm);
    /* EC certificate generation requires OpenSSL >= 3.0; on older versions
     * UA_CreateCertificate returns BadNotImplemented. Skip the cert-auth case
     * then (the path is covered on OpenSSL 3.x and in live .NET interop). */
    if(retval == UA_STATUSCODE_BADNOTIMPLEMENTED) {
        UA_ByteString_clear(&userCert);
        UA_ByteString_clear(&userKey);
        UA_Client_delete(client);
        return;
    }
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = UA_ClientConfig_setAuthenticationCert(cc, userCert, userKey);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&userCert);
    UA_ByteString_clear(&userKey);

    retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant val;
    UA_Variant_init(&val);
    retval = UA_Client_readValueAttribute(client,
                 UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* SecureChannel renewal across multiple tokens. Exercises the OPN renewal path
 * (no first-OPN ChannelThumbprint request-signature append on renewals - per
 * Part 6 v1.05.07 / UA-.NETStandard, the request signature is appended only on
 * the first OPN, not on renewals) and the IKM chaining accumulator across
 * several renewals (IKM_n = IKM_{n-1} XOR sharedSecret_n). After each renewal a
 * read must still succeed with the rolled-over keys. */
START_TEST(aesgcm_renew_multiple) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 channelId = client->channel.securityToken.channelId;

    /* The server thread keeps running. Each round: advance past 75% of the
     * token lifetime so the next client iteration renews the channel, then a
     * read completes the token rollover (and exercises the new keys). This
     * walks the IKM accumulator across several renewals
     * (IKM_n = IKM_{n-1} XOR sharedSecret_n) and the renewal OPN path (no
     * first-OPN request-signature append on renewals). */
    for(int round = 0; round < 3; round++) {
        /* Drive the renewal deterministically: pause the live server thread so
         * the global mock-clock jump and the OPN renewal exchange cannot race
         * with it. (The race surfaces only under slow execution such as
         * valgrind and is a test-harness artifact, not a protocol issue - the
         * token-overlap and live .NET-interop renewals validate the logic.) */
        pauseServer();
        UA_UInt32 oldToken = client->channel.securityToken.tokenId;
        UA_fakeSleep((UA_UInt32)(client->channel.securityToken.revisedLifetime * 0.8));
        UA_Client_run_iterate(client, 1);     /* client sends the RenewSecureChannel OPN */
        awaitRenewal(server, client, oldToken);
        runServer();

        UA_Variant val;
        UA_Variant_init(&val);
        retval = UA_Client_readValueAttribute(client,
                     UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &val);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        UA_Variant_clear(&val);

        /* Same channel throughout, but the token must have rolled over */
        ck_assert_uint_eq(channelId, client->channel.securityToken.channelId);
    }

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Two renewals back to back, with no symmetric message in between. The client
 * derives its remote keys only once the server sends with the new token (Part 4
 * 5.5.2), so here it derives the local keys of both renewals without the remote
 * keys of the first. Both peers must still advance the IKM accumulator once per
 * renewal, or the keys of the second renewal differ and the next message fails
 * with BadSecurityChecksFailed. aesgcm_renew_multiple reads after every
 * renewal, which drives the client's remote-keys pass and hides the ordering. */
START_TEST(aesgcm_renew_twice_without_traffic) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 channelId = client->channel.securityToken.channelId;

    pauseServer();
    for(int round = 0; round < 2; round++) {
        UA_UInt32 oldToken = client->channel.securityToken.tokenId;
        UA_fakeSleep((UA_UInt32)(client->channel.securityToken.revisedLifetime * 0.8));
        UA_Client_run_iterate(client, 1);     /* client sends the RenewSecureChannel OPN */
        awaitRenewal(server, client, oldToken);
    }
    runServer();

    UA_Variant val;
    UA_Variant_init(&val);
    retval = UA_Client_readValueAttribute(client,
                 UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);
    ck_assert_uint_eq(channelId, client->channel.securityToken.channelId);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* As above, but the client renews the second time right away, before the
 * server's old token expires. The server never rolls over to the first new
 * token: it is still pending when the second renewal arrives. The client chained
 * the IKM of that generation when it adopted the token, so the server must
 * chain it as well, or the next message fails with BadSecurityChecksFailed. */
START_TEST(aesgcm_renew_twice_before_token_expiry) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 channelId = client->channel.securityToken.channelId;

    pauseServer();
    for(int round = 0; round < 2; round++) {
        UA_UInt32 oldToken = client->channel.securityToken.tokenId;
        if(round == 0) {
            UA_fakeSleep((UA_UInt32)(client->channel.securityToken.revisedLifetime * 0.8));
            UA_Client_run_iterate(client, 1);  /* client sends the RenewSecureChannel OPN */
        } else {
            client->nextChannelRenewal = 0;    /* renew again without waiting */
            retval = UA_Client_renewSecureChannel(client);
            ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        }
        awaitRenewal(server, client, oldToken);
    }
    runServer();

    UA_Variant val;
    UA_Variant_init(&val);
    retval = UA_Client_readValueAttribute(client,
                 UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);
    ck_assert_uint_eq(channelId, client->channel.securityToken.channelId);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Token-rollover overlap: the client renews (token T1 -> T2) while a Read
 * request still secured with the OLD token T1 is in flight. The open62541
 * server issues T2 but keeps answering the in-flight request with T1 (Part 4
 * 5.5.2: use the old SecurityToken until a message with the new one arrives).
 * The client processes the OPN response first (its channel now holds T2), then
 * the T1-secured Read response. The AEAD nonce must be masked with the
 * message's TokenId (T1), not the channel's current one (T2) - otherwise the
 * tag verification fails with BadSecurityChecksFailed. */
static UA_Boolean overlapReadDone;
static UA_StatusCode overlapReadStatus;

static void
overlapReadCallback(UA_Client *client, void *userdata,
                    UA_UInt32 requestId, UA_ReadResponse *rr) {
    (void)client; (void)userdata; (void)requestId;
    overlapReadDone = true;
    overlapReadStatus = rr->responseHeader.serviceResult;
}

START_TEST(aesgcm_renew_token_overlap) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_UInt32 oldToken = client->channel.securityToken.tokenId;

    /* Take over manual stepping */
    pauseServer();

    /* Trigger the renewal: the client sends the OPN RenewSecureChannel secured
     * with the old token. The response is not processed yet (server paused), so
     * the channel still holds the old token. */
    UA_fakeSleep((UA_UInt32)(client->channel.securityToken.revisedLifetime * 0.8));
    UA_Client_run_iterate(client, 1);
    ck_assert_uint_eq(oldToken, client->channel.securityToken.tokenId);

    /* Send a Read still secured with the old token, queued after the OPN */
    overlapReadDone = false;
    overlapReadStatus = UA_STATUSCODE_BADINTERNALERROR;
    UA_ReadValueId rvi;
    UA_ReadValueId_init(&rvi);
    rvi.nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    rvi.attributeId = UA_ATTRIBUTEID_VALUE;
    UA_ReadRequest rreq;
    UA_ReadRequest_init(&rreq);
    rreq.nodesToRead = &rvi;
    rreq.nodesToReadSize = 1;
    retval = UA_Client_sendAsyncReadRequest(client, &rreq, overlapReadCallback,
                                            NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Client_run_iterate(client, 1); /* flush the old-token Read */

    awaitReadResponse(server, client, &overlapReadDone);
    runServer();

    /* The token rolled over and the old-token response still verified. */
    ck_assert_uint_ne(oldToken, client->channel.securityToken.tokenId);
    ck_assert_uint_eq(overlapReadStatus, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
/* The Filestore wrapper must forward setMessageSecurityParameters to the inner
 * AEAD policy. Otherwise the server never sets the TokenId / SequenceNumber IV
 * masking and the AAD, and the first symmetric message from the client
 * (CreateSession) fails AES-GCM tag verification. */
START_TEST(aesgcm_connect_signandencrypt_filestore) {
    UA_Client *client = createAesGcmClient(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    ck_assert(client != NULL);

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant val;
    UA_Variant_init(&val);
    UA_NodeId nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    retval = UA_Client_readValueAttribute(client, nodeId, &val);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

static Suite* testSuite_encryption(void) {
    Suite *s = suite_create("EncryptionAesGcm");
    TCase *tc = tcase_create("Encryption ECC_nistP256_AesGcm");
    tcase_add_checked_fixture(tc, setup, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc, aesgcm_connect_sign);
    tcase_add_test(tc, aesgcm_connect_signandencrypt);
    tcase_add_test(tc, aesgcm_connect_username);
    tcase_add_test(tc, aesgcm_connect_certificate);
    tcase_add_test(tc, aesgcm_renew_multiple);
    tcase_add_test(tc, aesgcm_renew_twice_without_traffic);
    tcase_add_test(tc, aesgcm_renew_twice_before_token_expiry);
    tcase_add_test(tc, aesgcm_renew_token_overlap);
#endif
    suite_add_tcase(s, tc);

#ifdef UA_ENABLE_ENCRYPTION
    TCase *tcChain = tcase_create("Encryption ECC_nistP256_AesGcm server chain");
    tcase_add_checked_fixture(tcChain, setup_chain, teardown);
    tcase_add_test(tcChain, aesgcm_connect_sign);
    tcase_add_test(tcChain, aesgcm_connect_signandencrypt);
    suite_add_tcase(s, tcChain);
#endif

#if defined(UA_ENABLE_ENCRYPTION) && (defined(__linux__) || defined(UA_ARCHITECTURE_WIN32))
    TCase *tcFs = tcase_create("Encryption ECC_nistP256_AesGcm Filestore");
    tcase_add_checked_fixture(tcFs, setup_filestore, teardown);
    tcase_add_test(tcFs, aesgcm_connect_sign);
    tcase_add_test(tcFs, aesgcm_connect_signandencrypt);
    tcase_add_test(tcFs, aesgcm_connect_username);
    tcase_add_test(tcFs, aesgcm_renew_multiple);
    tcase_add_test(tcFs, aesgcm_connect_signandencrypt_filestore);
    suite_add_tcase(s, tcFs);
#endif
    return s;
}

int main(void) {
    Suite *s = testSuite_encryption();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
