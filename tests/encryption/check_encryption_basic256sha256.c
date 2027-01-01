/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2019 (c) Kalycito Infotech Private Limited
 *
 */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/securitypolicy.h>
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "client/ua_client_internal.h"
#include "ua_server_internal.h"

#include <stdio.h>
#include <stdlib.h>

#include "test_helpers.h"
#include "certificates.h"
#include "check.h"
#include "testing_clock.h"
#include "testing_networklayers.h"
#include "thread_wrapper.h"

UA_Server *server;
UA_atomic(uintptr_t) running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static void setup(void) {
    UA_atomic_store(&running, true);

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;

    /* Load the trustlist */
    size_t trustListSize = 0;
    UA_ByteString *trustList = NULL;

    /* Load the issuerList */
    size_t issuerListSize = 0;
    UA_ByteString *issuerList = NULL;

    /* TODO test trustList
    if(argc > 3)
        trustListSize = (size_t)argc-3;
    UA_STACKARRAY(UA_ByteString, trustList, trustListSize);
    for(size_t i = 0; i < trustListSize; i++)
        trustList[i] = loadFile(argv[i+3]);
    */

    /* Revocation lists are supported, but not used here */
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          trustList, trustListSize,
                                                          issuerList, issuerListSize,
                                                          revocationList, revocationListSize);
    ck_assert(server != NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup_AcceptAll(&config->secureChannelPKI);
    UA_CertificateGroup_AcceptAll(&config->sessionPKI);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    for(size_t i = 0; i < trustListSize; i++)
        UA_ByteString_clear(&trustList[i]);

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
static void setup2(void) {
    UA_atomic_store(&running, true);

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;

    char storePathDir[4096];
    getcwd(storePathDir, 4096);

    const UA_String storePath = UA_STRING(storePathDir);
    server =
        UA_Server_newForUnitTestWithSecurityPolicies_Filestore(4840, &certificate,
                                                               &privateKey, storePath);
    ck_assert(server != NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup_AcceptAll(&config->secureChannelPKI);
    UA_CertificateGroup_AcceptAll(&config->sessionPKI);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

static void teardown(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(encryption_connect) {
    UA_Client *client = NULL;
    UA_EndpointDescription* endpointArray = NULL;
    size_t endpointArraySize = 0;
    UA_ByteString *trustList = NULL;
    size_t trustListSize = 0;
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* The Get endpoint (discovery service) is done with
     * security mode as none to see the server's capability
     * and certificate */
    client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_StatusCode retval = UA_Client_getEndpoints(client, "opc.tcp://localhost:4840",
                                                  &endpointArraySize, &endpointArray);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(endpointArraySize > 0);

    UA_Array_delete(endpointArray, endpointArraySize,
                    &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);

    /* Revocation lists are supported, but not used here
    if(argc > MIN_ARGS) {
        trustListSize = (size_t)argc-MIN_ARGS;
        retval = UA_ByteString_allocBuffer(trustList, trustListSize);
        if(retval != UA_STATUSCODE_GOOD) {
            cleanupClient(client, remoteCertificate);
            return (int)retval;
        }

        for(size_t trustListCount = 0; trustListCount < trustListSize; trustListCount++) {
            trustList[trustListCount] = loadFile(argv[trustListCount+3]);
        }
    }
    */

    UA_Client_delete(client);

    /* Secure client initialization */
    client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         trustList, trustListSize,
                                         revocationList, revocationListSize);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    ck_assert(client != NULL);

    for(size_t deleteCount = 0; deleteCount < trustListSize; deleteCount++) {
        UA_ByteString_clear(&trustList[deleteCount]);
    }

    /* Secure client connect */
    retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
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

static UA_Client *
connectAnonymous(UA_Boolean secure) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    if(secure) {
        UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
        UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
        UA_ClientConfig *cc = UA_Client_getConfig(client);
        UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                             NULL, 0, NULL, 0);
        UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
        cc->securityPolicyUri =
            UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    }
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    return client;
}

#ifdef UA_ENABLE_SUBSCRIPTIONS
static UA_StatusCode
transferSubscription(UA_Client *client, UA_UInt32 subscriptionId) {
    UA_TransferSubscriptionsRequest req;
    UA_TransferSubscriptionsRequest_init(&req);
    req.subscriptionIdsSize = 1;
    req.subscriptionIds = &subscriptionId;
    UA_TransferSubscriptionsResponse resp;
    UA_TransferSubscriptionsResponse_init(&resp);
    __UA_Client_Service(client, &req, &UA_TYPES[UA_TYPES_TRANSFERSUBSCRIPTIONSREQUEST],
                        &resp, &UA_TYPES[UA_TYPES_TRANSFERSUBSCRIPTIONSRESPONSE]);
    ck_assert_uint_eq(resp.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(resp.resultsSize, 1);
    UA_StatusCode res = resp.results[0].statusCode;
    UA_TransferSubscriptionsResponse_clear(&resp);
    return res;
}

/* An anonymous client closes its Session without deleting the Subscription
 * (CloseSession with DeleteSubscriptions=false). A new anonymous Session of the
 * same client application over a secure SecureChannel can transfer the
 * detached Subscription. A Session over an insecure SecureChannel cannot. */
START_TEST(transfer_detached_subscription_anonymous) {
    UA_Client *client = connectAnonymous(true);

    UA_CreateSubscriptionRequest csReq = UA_CreateSubscriptionRequest_default();
    UA_CreateSubscriptionResponse csResp;
    UA_CreateSubscriptionResponse_init(&csResp);
    __UA_Client_Service(client, &csReq, &UA_TYPES[UA_TYPES_CREATESUBSCRIPTIONREQUEST],
                        &csResp, &UA_TYPES[UA_TYPES_CREATESUBSCRIPTIONRESPONSE]);
    ck_assert_uint_eq(csResp.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_UInt32 subscriptionId = csResp.subscriptionId;
    UA_CreateSubscriptionResponse_clear(&csResp);

    UA_CloseSessionRequest clReq;
    UA_CloseSessionRequest_init(&clReq);
    clReq.deleteSubscriptions = false;
    UA_CloseSessionResponse clResp;
    UA_CloseSessionResponse_init(&clResp);
    __UA_Client_Service(client, &clReq, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &clResp, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);
    ck_assert_uint_eq(clResp.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    UA_CloseSessionResponse_clear(&clResp);
    UA_Client_disconnect(client);
    UA_Client_delete(client);

    /* Insecure SecureChannel: the ApplicationUri is not verified */
    client = connectAnonymous(false);
    ck_assert_uint_eq(transferSubscription(client, subscriptionId),
                      UA_STATUSCODE_BADUSERACCESSDENIED);
    UA_Client_disconnect(client);
    UA_Client_delete(client);

    /* Same client application over a secure SecureChannel */
    client = connectAnonymous(true);
    ck_assert_uint_eq(transferSubscription(client, subscriptionId),
                      UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST
#endif /* UA_ENABLE_SUBSCRIPTIONS */

static UA_StatusCode
readServerState(UA_Client *client) {
    UA_Variant val;
    UA_Variant_init(&val);
    UA_StatusCode res = UA_Client_readValueAttribute(
        client, UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE), &val);
    UA_Variant_clear(&val);
    return res;
}

/* Connect only the SecureChannel */
static UA_Client *
connectChannel(UA_MessageSecurityMode mode, const UA_ByteString certificate,
               const UA_ByteString privateKey) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    if(mode != UA_MESSAGESECURITYMODE_NONE) {
        ck_assert_uint_eq(UA_ClientConfig_setDefaultEncryption(
            cc, certificate, privateKey, NULL, 0, NULL, 0), UA_STATUSCODE_GOOD);
        UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
        cc->securityPolicyUri =
            UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    }
    cc->securityMode = mode;
    cc->noNewSession = true;
    ck_assert_uint_eq(UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    return client;
}

/* Try to activate the Session of the client on a different SecureChannel. The
 * Session stays on the SecureChannel of the client. */
static void
rejectOtherChannel(UA_Client *client, UA_Client *other, UA_StatusCode expected) {
    UA_NodeId token;
    UA_ByteString nonce;
    ck_assert_uint_eq(UA_Client_getSessionAuthenticationToken(client, &token, &nonce),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_activateSession(other, token, nonce), expected);
    ck_assert_uint_eq(readServerState(client), UA_STATUSCODE_GOOD);
    UA_NodeId_clear(&token);
    UA_ByteString_clear(&nonce);
    UA_Client_delete(other);
}

/* A Session can only be moved to a SecureChannel with the same Certificate,
 * SecurityPolicy and SecurityMode as the original one (Part 4, 5.7.3.1). */
START_TEST(activateSession_differentSecureChannel) {
    const UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    const UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    /* A different certificate for the same ApplicationUri */
    UA_String subject[2] = {UA_STRING_STATIC("C=DE"),
                            UA_STRING_STATIC("CN=OtherClient@localhost")};
    UA_String altName[2] = {UA_STRING_STATIC("DNS:localhost"),
        UA_STRING_STATIC("URI:urn:open62541.unconfigured.application")};
    UA_ByteString otherCertificate = UA_BYTESTRING_NULL;
    UA_ByteString otherKey = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_CreateCertificate(
        UA_Log_Stdout, subject, 2, altName, 2, UA_CERTIFICATEFORMAT_DER, NULL,
        &otherKey, &otherCertificate), UA_STATUSCODE_GOOD);

    UA_Client *client = connectAnonymous(true);
    rejectOtherChannel(client, connectChannel(UA_MESSAGESECURITYMODE_NONE,
                                              UA_BYTESTRING_NULL, UA_BYTESTRING_NULL),
                       UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    rejectOtherChannel(client, connectChannel(UA_MESSAGESECURITYMODE_SIGN,
                                              certificate, privateKey),
                       UA_STATUSCODE_BADSECURITYPOLICYREJECTED);
    rejectOtherChannel(client, connectChannel(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
                                              otherCertificate, otherKey),
                       UA_STATUSCODE_BADSECURITYCHECKSFAILED);

    /* The same security. Also when the original SecureChannel is gone. */
    UA_NodeId token;
    UA_ByteString nonce;
    ck_assert_uint_eq(UA_Client_getSessionAuthenticationToken(client, &token, &nonce),
                      UA_STATUSCODE_GOOD);
    UA_Client *other = connectChannel(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
                                      certificate, privateKey);
    ck_assert_uint_eq(UA_Client_disconnectSecureChannel(client), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Client_activateSession(other, token, nonce), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readServerState(other), UA_STATUSCODE_GOOD);

    UA_Client_delete(client);
    UA_Client_disconnect(other);
    UA_Client_delete(other);
    UA_NodeId_clear(&token);
    UA_ByteString_clear(&nonce);
    UA_ByteString_clear(&otherCertificate);
    UA_ByteString_clear(&otherKey);
}
END_TEST

START_TEST(encryption_connect_pem) {
    UA_Client *client = NULL;
    UA_EndpointDescription* endpointArray = NULL;
    size_t endpointArraySize = 0;
    UA_ByteString *trustList = NULL;
    size_t trustListSize = 0;
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_PEM_LENGTH;
    certificate.data = CERT_PEM_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = KEY_PEM_LENGTH;
    privateKey.data = KEY_PEM_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* The Get endpoint (discovery service) is done with
     * security mode as none to see the server's capability
     * and certificate */
    client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_StatusCode retval = UA_Client_getEndpoints(client, "opc.tcp://localhost:4840",
                                                  &endpointArraySize, &endpointArray);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(endpointArraySize > 0);

    UA_Array_delete(endpointArray, endpointArraySize,
                    &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);

    /* Revocation lists are supported, but not used here
    if(argc > MIN_ARGS) {
        trustListSize = (size_t)argc-MIN_ARGS;
        retval = UA_ByteString_allocBuffer(trustList, trustListSize);
        if(retval != UA_STATUSCODE_GOOD) {
            cleanupClient(client, remoteCertificate);
            return (int)retval;
        }

        for(size_t trustListCount = 0; trustListCount < trustListSize; trustListCount++) {
            trustList[trustListCount] = loadFile(argv[trustListCount+3]);
        }
    }
    */

    UA_Client_delete(client);

    /* Secure client initialization */
    client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         trustList, trustListSize,
                                         revocationList, revocationListSize);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    ck_assert(client != NULL);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");

    for(size_t deleteCount = 0; deleteCount < trustListSize; deleteCount++) {
        UA_ByteString_clear(&trustList[deleteCount]);
    }

    /* Secure client connect */
    retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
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

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
START_TEST(securitypolicy_basic256sha256_null_cert_no_underflow) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey  = {KEY_DER_LENGTH,  KEY_DER_DATA};

    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);

    UA_SecurityPolicy policy;
    memset(&policy, 0, sizeof(policy));
    UA_StatusCode retval = UA_SecurityPolicy_Basic256Sha256(&policy, certificate,
                                                           privateKey, cc->logging);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    unsigned char fakeCtx[256];
    memset(fakeCtx, 0, sizeof(fakeCtx));

    size_t result = policy.asymEncryptionAlgorithm
                        .getRemotePlainTextBlockSize(&policy, fakeCtx);

    ck_assert_uint_eq(result, 0);

    policy.clear(&policy);
    UA_Client_delete(client);
}
END_TEST
#endif /* defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL) */

/* Discover the leaf certificate, then make the server include a chain in
 * CreateSession. The same leaf must still identify the server. */
START_TEST(encryption_connect_session_chain) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_StatusCode res = UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                                              NULL, 0, NULL, 0);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri = UA_STRING_ALLOC(
        "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    cc->securityMode = (_i == 0) ? UA_MESSAGESECURITYMODE_SIGN :
        UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;

    /* Discover while the server presents its leaf certificate. */
    UA_Client *discovery = UA_Client_newForUnitTest();
    ck_assert(discovery != NULL);
    UA_EndpointDescription *endpoints = NULL;
    size_t endpointsSize = 0;
    ck_assert_uint_eq(UA_Client_getEndpoints(discovery, "opc.tcp://localhost:4840",
                      &endpointsSize, &endpoints), UA_STATUSCODE_GOOD);
    UA_Client_delete(discovery);
    for(size_t i = 0; i < endpointsSize; i++) {
        if(endpoints[i].securityMode == cc->securityMode &&
           UA_String_equal(&endpoints[i].securityPolicyUri, &cc->securityPolicyUri)) {
            ck_assert_uint_eq(UA_EndpointDescription_copy(&endpoints[i], &client->endpoint),
                              UA_STATUSCODE_GOOD);
            break;
        }
    }
    UA_Array_delete(endpoints, endpointsSize, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    ck_assert(client->endpoint.serverCertificate.length == CERT_DER_LENGTH);
    ck_assert_uint_eq(UA_String_copy(&client->endpoint.endpointUrl,
                      &client->discoveryUrl), UA_STATUSCODE_GOOD);

    /* Now the server sends a chain with the same leaf. */
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    UA_SecurityPolicy *sp = NULL;
    for(size_t i = 0; i < sc->securityPoliciesSize; i++) {
        if(UA_String_equal(&sc->securityPolicies[i].policyUri, &cc->securityPolicyUri))
            sp = &sc->securityPolicies[i];
    }
    ck_assert(sp != NULL);
    ck_assert_uint_eq(sp->localCertificate.length, CERT_DER_LENGTH);
    lockServer(server);
    res = UA_String_append(&sp->localCertificate, certificate);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static Suite* testSuite_encryption(void) {
    Suite *s = suite_create("Encryption");
    TCase *tc_encryption = tcase_create("Encryption basic256sha256");
    tcase_add_checked_fixture(tc_encryption, setup, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_encryption, encryption_connect);
    tcase_add_test(tc_encryption, encryption_connect_pem);
    tcase_add_test(tc_encryption, activateSession_differentSecureChannel);
#ifdef UA_ENABLE_SUBSCRIPTIONS
    tcase_add_test(tc_encryption, transfer_detached_subscription_anonymous);
#endif
    tcase_add_loop_test(tc_encryption, encryption_connect_session_chain, 0, 2);
#endif /* UA_ENABLE_ENCRYPTION */
    suite_add_tcase(s,tc_encryption);

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
    TCase *tc_unit = tcase_create("Security policy unit tests (OpenSSL/LibreSSL)");
    tcase_add_test(tc_unit, securitypolicy_basic256sha256_null_cert_no_underflow);
    suite_add_tcase(s, tc_unit);
#endif /* defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL) */

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
    TCase *tc_encryption_filestore = tcase_create("Encryption basic256sha256 security policy filestore");
    tcase_add_checked_fixture(tc_encryption_filestore, setup2, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_encryption_filestore, encryption_connect);
    tcase_add_test(tc_encryption_filestore, encryption_connect_pem);
#endif /* UA_ENABLE_ENCRYPTION */
    suite_add_tcase(s,tc_encryption_filestore);
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

    return s;
}

int main(void) {
    Suite *s = testSuite_encryption();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
