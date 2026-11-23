/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/plugin/pki_default.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "client/ua_client_internal.h"
#include "ua_server_internal.h"

#include <stdlib.h>

#include "certificates.h"
#include "check.h"
#include "testing_clock.h"
#include "thread_wrapper.h"

/* A Session that was created on a SecureChannel with a client certificate can
 * only be re-activated on a SecureChannel that uses the same certificate,
 * SecurityPolicy and SecurityMode. */

#define POLICY_BASIC256SHA256 "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256"
#define POLICY_AES128 "http://opcfoundation.org/UA/SecurityPolicy#Aes128_Sha256_RsaOaep"

UA_Server *server;
UA_Boolean running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(running)
        UA_Server_run_iterate(server, true);
    return 0;
}

static void
setup(void) {
    running = true;

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    server = UA_Server_new();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefaultWithSecurityPolicies(config, 4840, &certificate,
                                                   &privateKey, NULL, 0, NULL, 0,
                                                   NULL, 0);
    config->certificateVerification.clear(&config->certificateVerification);
    UA_CertificateVerification_AcceptAll(&config->certificateVerification);

    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");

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
newClient(const UA_ByteString *certificate, const UA_ByteString *privateKey) {
    UA_Client *client = UA_Client_new();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    if(!certificate) {
        UA_ClientConfig_setDefault(cc);
        return client;
    }

    UA_ClientConfig_setDefaultEncryption(cc, *certificate, *privateKey,
                                         NULL, 0, NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateVerification_AcceptAll(&cc->certificateVerification);
    cc->securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    cc->securityPolicyUri =
        UA_STRING_ALLOC(POLICY_BASIC256SHA256);
    return client;
}

/* Connect only the SecureChannel. Derive the endpoint from the endpoint selected
 * by the client "owner". Otherwise the SecureChannel remains with #None. */
static void
connectChannel(UA_Client *client, const UA_Client *owner,
               UA_MessageSecurityMode mode, char *policyUri) {
    UA_EndpointDescription *ed = &UA_Client_getConfig(client)->endpoint;
    ck_assert_uint_eq(UA_EndpointDescription_copy(&owner->config.endpoint, ed),
                      UA_STATUSCODE_GOOD);
    ed->securityMode = mode;
    UA_String_clear(&ed->securityPolicyUri);
    ed->securityPolicyUri = UA_STRING_ALLOC(policyUri);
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

/* Sign the server certificate and the last server nonce of the Session with the
 * key of the SecureChannel */
static void
signRequest(UA_Client *owner, UA_Client *other, UA_ActivateSessionRequest *request) {
    UA_SecureChannel *channel = &other->channel;
    if(channel->securityMode == UA_MESSAGESECURITYMODE_NONE)
        return;

    const UA_ByteString *cert = &channel->remoteCertificate;
    const UA_ByteString *nonce = &owner->remoteNonce;
    UA_ByteString data;
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&data, cert->length + nonce->length),
                      UA_STATUSCODE_GOOD);
    memcpy(data.data, cert->data, cert->length);
    memcpy(data.data + cert->length, nonce->data, nonce->length);

    const UA_SecurityPolicySignatureAlgorithm *alg =
        &channel->securityPolicy->certificateSigningAlgorithm;
    UA_SignatureData *sd = &request->clientSignature;
    ck_assert_uint_eq(UA_String_copy(&alg->uri, &sd->algorithm), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&sd->signature,
                          alg->getLocalSignatureSize(channel->channelContext)),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(alg->sign(channel->channelContext, &data, &sd->signature),
                      UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&data);
}

/* Try to move the Session of the client "owner" to the SecureChannel of the
 * client "other" with an anonymous ActivateSession request */
static UA_StatusCode
moveSession(UA_Client *owner, UA_Client *other) {
    /* Use the authenticationToken of the existing Session */
    UA_NodeId_clear(&other->authenticationToken);
    ck_assert_uint_eq(UA_NodeId_copy(&owner->authenticationToken,
                                     &other->authenticationToken),
                      UA_STATUSCODE_GOOD);

    UA_ActivateSessionRequest request;
    UA_ActivateSessionRequest_init(&request);
    UA_AnonymousIdentityToken *token = UA_AnonymousIdentityToken_new();
    ck_assert(token != NULL);
    token->policyId = UA_STRING_ALLOC("open62541-anonymous-policy");
    request.userIdentityToken.encoding = UA_EXTENSIONOBJECT_DECODED;
    request.userIdentityToken.content.decoded.type =
        &UA_TYPES[UA_TYPES_ANONYMOUSIDENTITYTOKEN];
    request.userIdentityToken.content.decoded.data = token;
    signRequest(owner, other, &request);

    UA_ActivateSessionResponse response;
    __UA_Client_Service(other, &request, &UA_TYPES[UA_TYPES_ACTIVATESESSIONREQUEST],
                        &response, &UA_TYPES[UA_TYPES_ACTIVATESESSIONRESPONSE]);
    UA_StatusCode res = response.responseHeader.serviceResult;
    UA_ActivateSessionRequest_clear(&request);
    UA_ActivateSessionResponse_clear(&response);
    return res;
}

/* The Session is not moved to a SecureChannel with the #None SecurityPolicy */
START_TEST(activateSessionOnNoneChannel) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(NULL, NULL);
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

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
/* The Session is not moved to a SecureChannel with a different certificate */
START_TEST(activateSessionWithDifferentCertificate) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    /* Generate another client certificate */
    UA_String subject[2] = {UA_STRING_STATIC("C=DE"),
                            UA_STRING_STATIC("CN=OtherClient@localhost")};
    UA_String altName[2] = {UA_STRING_STATIC("DNS:localhost"),
                            UA_STRING_STATIC("URI:urn:unconfigured:application")};
    UA_ByteString otherCertificate = UA_BYTESTRING_NULL;
    UA_ByteString otherPrivateKey = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_CreateCertificate(UA_Log_Stdout, subject, 2, altName, 2, 0,
                                           UA_CERTIFICATEFORMAT_DER, &otherPrivateKey,
                                           &otherCertificate), UA_STATUSCODE_GOOD);

    UA_Client *owner = newClient(&certificate, &privateKey);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&otherCertificate, &otherPrivateKey);
    connectChannel(other, owner, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
                   POLICY_BASIC256SHA256);

    UA_StatusCode res = moveSession(owner, other);
    ck_assert_uint_eq(res, UA_STATUSCODE_BADSECURITYCHECKSFAILED);

    /* The Session remains with the original SecureChannel */
    ck_assert_uint_eq(readServerState(owner), UA_STATUSCODE_GOOD);

    UA_Client_delete(other);
    UA_Client_delete(owner);
    UA_ByteString_clear(&otherCertificate);
    UA_ByteString_clear(&otherPrivateKey);
}
END_TEST
#endif

/* The Session is not moved to a SecureChannel with a different SecurityMode */
START_TEST(activateSessionWithDifferentMode) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&certificate, &privateKey);
    connectChannel(other, owner, UA_MESSAGESECURITYMODE_SIGN,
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
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&certificate, &privateKey);
    connectChannel(other, owner, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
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
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    UA_Client *owner = newClient(&certificate, &privateKey);
    ck_assert_uint_eq(UA_Client_connect(owner, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_Client *other = newClient(&certificate, &privateKey);
    connectChannel(other, owner, UA_MESSAGESECURITYMODE_SIGNANDENCRYPT,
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
#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
    tcase_add_test(tc, activateSessionWithDifferentCertificate);
#endif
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
