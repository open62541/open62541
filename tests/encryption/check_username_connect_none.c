/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include <open62541/client_config_default.h>
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/plugin/accesscontrol_default.h>
#include <open62541/server_config_default.h>

#include "ua_server_internal.h"
#include "client/ua_client_internal.h"

#include <check.h>
#include <stdio.h>
#include <stdlib.h>

#include "certificates.h"
#include "thread_wrapper.h"
#include "test_helpers.h"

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

/* The certificate of the running server */
static UA_ByteString serverCertificate;
static UA_ByteString generatedCertificate;
static UA_ByteString generatedPrivateKey;

static void setupWith(UA_ByteString certificate, UA_ByteString privateKey) {
    UA_atomic_store(&running, true);
    serverCertificate = certificate;

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          NULL, 0, NULL, 0, NULL, 0);
    ck_assert(server != NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup_AcceptAll(&config->secureChannelPKI);
    UA_AccessControl_default(config, false, NULL, usernamePasswordsSize, usernamePasswords);

    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void setup(void) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    setupWith(certificate, privateKey);
}

/* A certificate that is valid now, so that a client can verify it */
static void setupGeneratedCertificate(void) {
    UA_String subject[2] = {UA_STRING_STATIC("O=open62541"),
                            UA_STRING_STATIC("CN=open62541Server@localhost")};
    UA_String subjectAltName[2] = {
        UA_STRING_STATIC("DNS:localhost"),
        UA_STRING_STATIC("URI:urn:open62541.unconfigured.application")};
    UA_KeyValueMap *params = UA_KeyValueMap_new();
    UA_UInt16 expiresIn = 14;
    UA_KeyValueMap_setScalar(params, UA_QUALIFIEDNAME(0, "expires-in-days"),
                             &expiresIn, &UA_TYPES[UA_TYPES_UINT16]);
    UA_UInt16 keySize = 2048;
    UA_KeyValueMap_setScalar(params, UA_QUALIFIEDNAME(0, "key-size-bits"),
                             &keySize, &UA_TYPES[UA_TYPES_UINT16]);
    UA_StatusCode res =
        UA_CreateCertificate(UA_Log_Stdout, subject, 2, subjectAltName, 2,
                             UA_CERTIFICATEFORMAT_DER, params,
                             &generatedPrivateKey, &generatedCertificate);
    UA_KeyValueMap_delete(params);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    setupWith(generatedCertificate, generatedPrivateKey);
}

static void teardown(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static void teardownGeneratedCertificate(void) {
    teardown();
    UA_ByteString_clear(&generatedCertificate);
    UA_ByteString_clear(&generatedPrivateKey);
}

START_TEST(none_policy_connect) {
    server->config.allowNonePolicyPassword = true;
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");

    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(none_policy_connect_fail) {
    server->config.allowNonePolicyPassword = false;

    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");

    ck_assert_uint_eq(retval, UA_STATUSCODE_BADIDENTITYTOKENREJECTED);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(none_policy_createSession_serverCertWithoutClientCert) {
    server->config.allowNonePolicyPassword = false;

    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest createReq;
    UA_CreateSessionRequest_init(&createReq);
    createReq.endpointUrl = UA_STRING("opc.tcp://localhost:4840");
    createReq.requestedSessionTimeout = 10000;
    UA_CreateSessionResponse createRes;
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* The username token of the #None endpoint requires encryption */
    UA_Boolean encryptedTokenPolicy = false;
    for(size_t i = 0; i < createRes.serverEndpointsSize; i++) {
        const UA_EndpointDescription *ed = &createRes.serverEndpoints[i];
        if(!UA_String_equal(&ed->securityPolicyUri, &UA_SECURITY_POLICY_NONE_URI))
            continue;
        for(size_t j = 0; j < ed->userIdentityTokensSize; j++) {
            if(ed->userIdentityTokens[j].tokenType == UA_USERTOKENTYPE_USERNAME &&
               ed->userIdentityTokens[j].securityPolicyUri.length > 0)
                encryptedTokenPolicy = true;
        }
    }
    ck_assert(encryptedTokenPolicy);

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    ck_assert(UA_ByteString_equal(&createRes.serverCertificate, &certificate));

    UA_CloseSessionRequest closeReq;
    UA_CloseSessionRequest_init(&closeReq);
    closeReq.requestHeader.authenticationToken = createRes.authenticationToken;
    closeReq.deleteSubscriptions = true;
    UA_CloseSessionResponse closeRes;
    __UA_Client_Service(client, &closeReq, &UA_TYPES[UA_TYPES_CLOSESESSIONREQUEST],
                        &closeRes, &UA_TYPES[UA_TYPES_CLOSESESSIONRESPONSE]);
    UA_CloseSessionResponse_clear(&closeRes);
    UA_CreateSessionResponse_clear(&createRes);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* An unusable client certificate is ignored for SecurityPolicy None. Also if the
 * server has an encrypted SecurityPolicy to protect the UserIdentityToken. */
START_TEST(none_policy_ignore_certificate) {
    UA_Client *client = UA_Client_newForUnitTest();
    UA_StatusCode retval =
        UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CreateSessionRequest createReq;
    UA_CreateSessionResponse createRes;
    UA_CreateSessionRequest_init(&createReq);
    createReq.clientCertificate = UA_BYTESTRING("certificate");
    createReq.clientDescription.applicationUri = UA_STRING("urn:wrong:uri");
    __UA_Client_Service(client, &createReq, &UA_TYPES[UA_TYPES_CREATESESSIONREQUEST],
                        &createRes, &UA_TYPES[UA_TYPES_CREATESESSIONRESPONSE]);
    ck_assert_uint_eq(createRes.responseHeader.serviceResult, UA_STATUSCODE_GOOD);

    /* The server certificate is returned to encrypt the UserIdentityToken */
    ck_assert_uint_gt(createRes.serverCertificate.length, 0);

    /* The unusable certificate is not used later on */
    lockServer(server);
    UA_Session *session = getSessionById(server, &createRes.sessionId);
    ck_assert_ptr_ne(session, NULL);
    ck_assert_uint_eq(session->clientCertificate.length, 0);
    ck_assert_ptr_eq(session->sessionSpContext, NULL);
    unlockServer(server);

    UA_CreateSessionResponse_clear(&createRes);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Verify the server certificate against a trust list that holds it, or
 * against an empty one */
static void
strictVerification(UA_ClientConfig *cc, UA_Boolean trustServer) {
    if(cc->certificateVerification.clear)
        cc->certificateVerification.clear(&cc->certificateVerification);
    UA_ByteString certificate = serverCertificate;
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    if(trustServer) {
        trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
        trustList.trustedCertificates = &certificate;
        trustList.trustedCertificatesSize = 1;
    }
    UA_NodeId group =
        UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_StatusCode res =
        UA_CertificateGroup_Memorystore(&cc->certificateVerification, &group,
                                        &trustList, cc->logging, NULL);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

/* Configure the #None endpoint from GetEndpoints before connecting, as clients
 * do that let the user pick an endpoint. It carries the server certificate. */
static void
preselectNoneEndpoint(UA_Client *client) {
    UA_Client *discovery = UA_Client_newForUnitTest();
    size_t endpointsSize = 0;
    UA_EndpointDescription *endpoints = NULL;
    UA_StatusCode res = UA_Client_getEndpoints(discovery, "opc.tcp://localhost:4840",
                                               &endpointsSize, &endpoints);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_Boolean found = false;
    for(size_t i = 0; i < endpointsSize && !found; i++) {
        if(endpoints[i].securityMode != UA_MESSAGESECURITYMODE_NONE)
            continue;
        ck_assert_uint_gt(endpoints[i].serverCertificate.length, 0);
        UA_EndpointDescription_clear(&cc->endpoint);
        res = UA_EndpointDescription_copy(&endpoints[i], &cc->endpoint);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        found = true;
    }
    ck_assert(found);
    UA_Array_delete(endpoints, endpointsSize, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    UA_Client_delete(discovery);
}

/* RSA SecurityPolicies for encrypting the password, but a #None SecureChannel */
static void
noneChannelWithEncryption(UA_ClientConfig *cc) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_StatusCode res =
        UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey, NULL, 0, NULL, 0);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    cc->securityMode = UA_MESSAGESECURITYMODE_NONE;
    UA_String_clear(&cc->securityPolicyUri);
    cc->securityPolicyUri = UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#None");
}

/* OPC UA Part 4, 5.7.2.2: with SecurityPolicy None and no encrypted token the
 * client ignores the server certificate, also an untrusted one */
START_TEST(none_policy_unencrypted_token_ignores_untrusted_certificate) {
    server->config.allowNonePolicyPassword = true;
    UA_Client *client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    strictVerification(cc, false);
    preselectNoneEndpoint(client);
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* A password encrypted with the server certificate needs a trusted one, also
 * when the endpoint is selected after GetEndpoints on the #None channel */
START_TEST(none_policy_username_rejects_untrusted_certificate) {
    server->config.allowNonePolicyPassword = false;
    UA_Client *client = UA_Client_newForUnitTest();
    noneChannelWithEncryption(UA_Client_getConfig(client));
    strictVerification(UA_Client_getConfig(client), false);
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUNTRUSTED);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(none_policy_username_trusted_certificate) {
    server->config.allowNonePolicyPassword = false;
    UA_Client *client = UA_Client_newForUnitTest();
    noneChannelWithEncryption(UA_Client_getConfig(client));
    strictVerification(UA_Client_getConfig(client), true);
    UA_StatusCode retval =
        UA_Client_connectUsername(client, "opc.tcp://localhost:4840", "user1", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* A secured SecureChannel still needs a trusted server certificate */
START_TEST(secure_policy_rejects_untrusted_certificate) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_Client *client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_StatusCode retval =
        UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey, NULL, 0, NULL, 0);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    strictVerification(cc, false);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    retval = UA_Client_connectUsername(client, "opc.tcp://localhost:4840",
                                       "user1", "password");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUNTRUSTED);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static Suite* testSuite_encryption(void) {
    Suite *s = suite_create("NoneClientWithEncryptionServer");
    TCase *tc_encryption = tcase_create("Client without certificate and server with certificate");
    tcase_add_checked_fixture(tc_encryption, setup, teardown);
    tcase_add_test(tc_encryption, none_policy_connect);
    tcase_add_test(tc_encryption, none_policy_connect_fail);
    tcase_add_test(tc_encryption, none_policy_createSession_serverCertWithoutClientCert);
    tcase_add_test(tc_encryption, none_policy_ignore_certificate);
    suite_add_tcase(s,tc_encryption);

    /* OPC UA Part 4, 5.7.2.2: the client verifies the server certificate only
     * when the SecureChannel or the UserIdentityToken uses it */
    TCase *tc_verify = tcase_create("Server certificate verification by the client");
    tcase_add_checked_fixture(tc_verify, setupGeneratedCertificate,
                              teardownGeneratedCertificate);
    tcase_add_test(tc_verify, none_policy_unencrypted_token_ignores_untrusted_certificate);
    tcase_add_test(tc_verify, none_policy_username_rejects_untrusted_certificate);
    tcase_add_test(tc_verify, none_policy_username_trusted_certificate);
    tcase_add_test(tc_verify, secure_policy_rejects_untrusted_certificate);
    suite_add_tcase(s, tc_verify);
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
