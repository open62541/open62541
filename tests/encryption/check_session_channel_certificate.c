/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/pki_default.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "client/ua_client_internal.h"
#include "ua_server_internal.h"

#include <stdlib.h>

#include "certificates_ca.h"
#include "check.h"
#include "testing_clock.h"
#include "thread_wrapper.h"

/* A Session that was created on a SecureChannel with a client certificate can
 * only be re-activated on a SecureChannel that uses the same certificate,
 * SecurityPolicy and SecurityMode. */

#define POLICY_BASIC256SHA256 "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256"
#define POLICY_AES128 "http://opcfoundation.org/UA/SecurityPolicy#Aes128_Sha256_RsaOaep"

#define CLIENT_URI "URN:open62541.catest.client"
#define SERVER_URI "urn:open62541.catest.server"

UA_Server *server;
UA_Boolean running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(running)
        UA_Server_run_iterate(server, true);
    return 0;
}

static UA_StatusCode
privateKeyPasswordServerCallback(UA_ServerConfig *sc, UA_ByteString *password) {
    *password = UA_STRING_ALLOC("ca1passwd");
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
privateKeyPasswordClientCallback(UA_ClientConfig *cc, UA_ByteString *password) {
    *password = UA_STRING_ALLOC("ca1passwd");
    return UA_STATUSCODE_GOOD;
}

static void
setup(void) {
    running = true;

    UA_ByteString certificate = {SERVER_CERT_PEM_LENGTH, SERVER_CERT_PEM_DATA};
    UA_ByteString privateKey = {SERVER_KEY_PEM_LENGTH, SERVER_KEY_PEM_DATA};

    server = UA_Server_new();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->privateKeyPasswordCallback = privateKeyPasswordServerCallback;
    UA_ServerConfig_setDefaultWithSecurityPolicies(config, 4840, &certificate,
                                                   &privateKey, NULL, 0, NULL, 0,
                                                   NULL, 0);
    UA_CertificateVerification_AcceptAll(&config->secureChannelPKI);
    UA_CertificateVerification_AcceptAll(&config->sessionPKI);

    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri = UA_STRING_ALLOC(SERVER_URI);

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void
teardown(void) {
    running = false;
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

/* Create a client. Without certificate, the SecureChannel is #None. */
static UA_Client *
newClient(const UA_ByteString *certificate, const UA_ByteString *privateKey,
          const char *applicationUri) {
    UA_Client *client = UA_Client_new();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    if(!certificate) {
        UA_ClientConfig_setDefault(cc);
        return client;
    }

    cc->privateKeyPasswordCallback = privateKeyPasswordClientCallback;
    UA_ClientConfig_setDefaultEncryption(cc, *certificate, *privateKey,
                                         NULL, 0, NULL, 0);
    UA_CertificateVerification_AcceptAll(&cc->certificateVerification);
    cc->securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    cc->securityPolicyUri =
        UA_STRING_ALLOC(POLICY_BASIC256SHA256);
    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri = UA_STRING_ALLOC(applicationUri);
    return client;
}

/* Connect only the SecureChannel */
static void
connectChannel(UA_Client *client, UA_MessageSecurityMode mode, char *policyUri) {
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    cc->securityMode = mode;
    UA_String_clear(&cc->securityPolicyUri);
    cc->securityPolicyUri = UA_STRING_ALLOC(policyUri);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    UA_String policy = UA_STRING(policyUri);
    ck_assert_uint_eq(client->channel.securityMode, mode);
    ck_assert(UA_String_equal(&client->channel.securityPolicy->policyUri, &policy));
}

static UA_StatusCode
readServerState(UA_Client *client) {
    UA_Variant val;
    UA_Variant_init(&val);
    UA_NodeId stateId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    UA_StatusCode res = UA_Client_readValueAttribute(client, stateId, &val);
    UA_Variant_clear(&val);
    return res;
}

/* Try to move the Session of the client "owner" to the SecureChannel of the
 * client "other" */
static UA_StatusCode
moveSession(UA_Client *owner, UA_Client *other) {
    UA_NodeId authenticationToken = UA_NODEID_NULL;
    UA_ByteString serverNonce = UA_BYTESTRING_NULL;
    UA_StatusCode res =
        UA_Client_getSessionAuthenticationToken(owner, &authenticationToken,
                                                &serverNonce);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    res = UA_Client_activateSession(other, authenticationToken, serverNonce);
    UA_NodeId_clear(&authenticationToken);
    UA_ByteString_clear(&serverNonce);
    return res;
}

/* The Session is not moved to a SecureChannel with the #None SecurityPolicy */
START_TEST(activateSessionOnNoneChannel) {
    UA_ByteString certificate = {CLIENT_CERT_PEM_LENGTH, CLIENT_CERT_PEM_DATA};
    UA_ByteString privateKey = {CLIENT_KEY_PEM_LENGTH, CLIENT_KEY_PEM_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey, CLIENT_URI);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(NULL, NULL, NULL);
    ck_assert_uint_eq(UA_Client_connectSecureChannel(other, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_StatusCode res = moveSession(owner, other);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);

    /* The Session remains with the original SecureChannel */
    ck_assert_uint_eq(readServerState(owner), UA_STATUSCODE_GOOD);

    UA_Client_delete(other);
    UA_Client_delete(owner);
}
END_TEST

/* The Session is not moved to a SecureChannel with a different certificate */
START_TEST(activateSessionWithDifferentCertificate) {
    UA_ByteString certificate = {CLIENT_CERT_PEM_LENGTH, CLIENT_CERT_PEM_DATA};
    UA_ByteString privateKey = {CLIENT_KEY_PEM_LENGTH, CLIENT_KEY_PEM_DATA};
    UA_ByteString otherCertificate = {SERVER_CERT_PEM_LENGTH, SERVER_CERT_PEM_DATA};
    UA_ByteString otherPrivateKey = {SERVER_KEY_PEM_LENGTH, SERVER_KEY_PEM_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey, CLIENT_URI);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&otherCertificate, &otherPrivateKey, SERVER_URI);
    connectChannel(other, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
                   POLICY_BASIC256SHA256);

    UA_StatusCode res = moveSession(owner, other);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADSECURITYCHECKSFAILED);

    ck_assert_uint_eq(readServerState(owner), UA_STATUSCODE_GOOD);

    UA_Client_delete(other);
    UA_Client_delete(owner);
}
END_TEST

/* The Session is not moved to a SecureChannel with a different SecurityMode */
START_TEST(activateSessionWithDifferentMode) {
    UA_ByteString certificate = {CLIENT_CERT_PEM_LENGTH, CLIENT_CERT_PEM_DATA};
    UA_ByteString privateKey = {CLIENT_KEY_PEM_LENGTH, CLIENT_KEY_PEM_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey, CLIENT_URI);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&certificate, &privateKey, CLIENT_URI);
    connectChannel(other, UA_MESSAGESECURITYMODE_SIGN,
                   POLICY_BASIC256SHA256);

    UA_StatusCode res = moveSession(owner, other);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);

    /* The Session remains with the original SecureChannel */
    ck_assert_uint_eq(readServerState(owner), UA_STATUSCODE_GOOD);

    UA_Client_delete(other);
    UA_Client_delete(owner);
}
END_TEST

/* The Session is not moved to a SecureChannel with a different SecurityPolicy */
START_TEST(activateSessionWithDifferentPolicy) {
    UA_ByteString certificate = {CLIENT_CERT_PEM_LENGTH, CLIENT_CERT_PEM_DATA};
    UA_ByteString privateKey = {CLIENT_KEY_PEM_LENGTH, CLIENT_KEY_PEM_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey, CLIENT_URI);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&certificate, &privateKey, CLIENT_URI);
    connectChannel(other, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
                   POLICY_AES128);

    UA_StatusCode res = moveSession(owner, other);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADSECURITYPOLICYREJECTED);

    /* The Session remains with the original SecureChannel */
    ck_assert_uint_eq(readServerState(owner), UA_STATUSCODE_GOOD);

    UA_Client_delete(other);
    UA_Client_delete(owner);
}
END_TEST

/* The Session can move to a new SecureChannel with the same security */
START_TEST(activateSessionWithSameSecurity) {
    UA_ByteString certificate = {CLIENT_CERT_PEM_LENGTH, CLIENT_CERT_PEM_DATA};
    UA_ByteString privateKey = {CLIENT_KEY_PEM_LENGTH, CLIENT_KEY_PEM_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey, CLIENT_URI);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&certificate, &privateKey, CLIENT_URI);
    connectChannel(other, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
                   POLICY_BASIC256SHA256);

    ck_assert_uint_eq(moveSession(owner, other), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(readServerState(other), UA_STATUSCODE_GOOD);

    /* Requests via the old SecureChannel are rejected */
    ck_assert_uint_ne(readServerState(owner), UA_STATUSCODE_GOOD);

    UA_Client_delete(other);
    UA_Client_delete(owner);
}
END_TEST

static Suite *
testSuite(void) {
    Suite *s = suite_create("Session SecureChannel certificate");
    TCase *tc = tcase_create("Session SecureChannel certificate");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, activateSessionOnNoneChannel);
    tcase_add_test(tc, activateSessionWithDifferentCertificate);
    tcase_add_test(tc, activateSessionWithDifferentMode);
    tcase_add_test(tc, activateSessionWithDifferentPolicy);
    tcase_add_test(tc, activateSessionWithSameSecurity);
    suite_add_tcase(s, tc);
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
