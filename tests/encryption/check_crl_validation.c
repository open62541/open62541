/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *
 */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>
#include <open62541/plugin/certificategroup_default.h>

#include <stdlib.h>

#include "test_helpers.h"
#include "certificates.h"
#include "certificates_crl.h"
#include "check.h"
#include "thread_wrapper.h"

UA_Server *server;
UA_atomic(uintptr_t) running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static void setup1(void) {
    UA_atomic_store(&running, true);

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;

    UA_ByteString rootCa;
    rootCa.length = ROOT_CERT_DER_LENGTH;
    rootCa.data = ROOT_CERT_DER_DATA;

    UA_ByteString rootCaCrl;
    rootCaCrl.length = ROOT_EMPTY_CRL_PEM_LENGTH;
    rootCaCrl.data = ROOT_EMPTY_CRL_PEM_DATA;

    UA_ByteString intermediateCa;
    intermediateCa.length = INTERMEDIATE_CERT_DER_LENGTH;
    intermediateCa.data = INTERMEDIATE_CERT_DER_DATA;

    UA_ByteString intermediateCaCrl;
    intermediateCaCrl.length = INTERMEDIATE_EMPTY_CRL_PEM_LENGTH;
    intermediateCaCrl.data = INTERMEDIATE_EMPTY_CRL_PEM_DATA;

    /* Load the trustlist */
    size_t trustListSize = 2;
    UA_STACKARRAY(UA_ByteString, trustList, trustListSize);
    trustList[0] = intermediateCa;
    trustList[1] = rootCa;

    /* Load the issuerList */
    size_t issuerListSize = 2;
    UA_STACKARRAY(UA_ByteString, issuerList, issuerListSize);
    issuerList[0] = intermediateCa;
    issuerList[1] = rootCa;

    size_t revocationListSize = 2;
    UA_STACKARRAY(UA_ByteString, revocationList, revocationListSize);
    revocationList[0] = rootCaCrl;
    revocationList[1] = intermediateCaCrl;

    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefaultWithSecurityPolicies(config, 4840, &certificate, &privateKey,
                                                   trustList, trustListSize,
                                                   issuerList, issuerListSize,
                                                   revocationList, revocationListSize);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void setup2(void) {
    UA_atomic_store(&running, true);

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;

    UA_ByteString rootCa;
    rootCa.length = ROOT_CERT_DER_LENGTH;
    rootCa.data = ROOT_CERT_DER_DATA;

    UA_ByteString rootCaCrl;
    rootCaCrl.length = ROOT_EMPTY_CRL_PEM_LENGTH;
    rootCaCrl.data = ROOT_EMPTY_CRL_PEM_DATA;

    UA_ByteString intermediateCa;
    intermediateCa.length = INTERMEDIATE_CERT_DER_LENGTH;
    intermediateCa.data = INTERMEDIATE_CERT_DER_DATA;

    UA_ByteString intermediateCaCrl;
    intermediateCaCrl.length = INTERMEDIATE_CRL_PEM_LENGTH;
    intermediateCaCrl.data = INTERMEDIATE_CRL_PEM_DATA;

    /* Load the trustlist */
    size_t trustListSize = 2;
    UA_STACKARRAY(UA_ByteString, trustList, trustListSize);
    trustList[0] = intermediateCa;
    trustList[1] = rootCa;

    /* Load the issuerList */
    size_t issuerListSize = 2;
    UA_STACKARRAY(UA_ByteString, issuerList, issuerListSize);
    issuerList[0] = intermediateCa;
    issuerList[1] = rootCa;

    size_t revocationListSize = 2;
    UA_STACKARRAY(UA_ByteString, revocationList, revocationListSize);
    revocationList[0] = rootCaCrl;
    revocationList[1] = intermediateCaCrl;

    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefaultWithSecurityPolicies(config, 4840, &certificate, &privateKey,
                                                   trustList, trustListSize,
                                                   issuerList, issuerListSize,
                                                   revocationList, revocationListSize);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static void setup3(void) {
    UA_atomic_store(&running, true);

    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = CERT_DER_LENGTH;
    certificate.data = CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = KEY_DER_LENGTH;
    privateKey.data = KEY_DER_DATA;

    UA_ByteString rootCa;
    rootCa.length = ROOT_CERT_DER_LENGTH;
    rootCa.data = ROOT_CERT_DER_DATA;

    UA_ByteString rootCaCrl;
    rootCaCrl.length = ROOT_CRL_PEM_LENGTH;
    rootCaCrl.data = ROOT_CRL_PEM_DATA;

    UA_ByteString intermediateCa;
    intermediateCa.length = INTERMEDIATE_CERT_DER_LENGTH;
    intermediateCa.data = INTERMEDIATE_CERT_DER_DATA;

    UA_ByteString intermediateCaCrl;
    intermediateCaCrl.length = INTERMEDIATE_EMPTY_CRL_PEM_LENGTH;
    intermediateCaCrl.data = INTERMEDIATE_EMPTY_CRL_PEM_DATA;

    /* Load the trustlist */
    size_t trustListSize = 2;
    UA_STACKARRAY(UA_ByteString, trustList, trustListSize);
    trustList[0] = intermediateCa;
    trustList[1] = rootCa;

    /* Load the issuerList */
    size_t issuerListSize = 2;
    UA_STACKARRAY(UA_ByteString, issuerList, issuerListSize);
    issuerList[0] = rootCa;
    issuerList[1] = intermediateCa;

    size_t revocationListSize = 2;
    UA_STACKARRAY(UA_ByteString, revocationList, revocationListSize);
    revocationList[0] = rootCaCrl;
    revocationList[1] = intermediateCaCrl;

    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefaultWithSecurityPolicies(config, 4840, &certificate, &privateKey,
                                                   trustList, trustListSize,
                                                   issuerList, issuerListSize,
                                                   revocationList, revocationListSize);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

/* The server trusts CRL_CA_CERT_DER and has the CRLs */
static void startCrlTestServer(UA_ByteString *revocationList,
                               size_t revocationListSize) {
    UA_atomic_store(&running, true);

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_ByteString ca = {CRL_CA_CERT_DER_LENGTH, CRL_CA_CERT_DER_DATA};

    server = UA_Server_newForUnitTest();
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_ServerConfig_setDefaultWithSecurityPolicies(config, 4840, &certificate, &privateKey,
                                                   &ca, 1, NULL, 0,
                                                   revocationList, revocationListSize);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

/* One CA and two CRLs with the same Issuer. Only one CRL is signed by the CA.
 * The other CRL revokes a certificate of the CA that the valid CRL does not
 * contain. */
static void setupForgedCrl(void) {
    UA_ByteString revocationList[2] = {
        {CRL_CA_EMPTY_CRL_DER_LENGTH, CRL_CA_EMPTY_CRL_DER_DATA},
        {CRL_FORGED_CRL_DER_LENGTH, CRL_FORGED_CRL_DER_DATA}};
    startCrlTestServer(revocationList, 2);
}

/* Same as above, with the forged CRL before the valid CRL */
static void setupForgedCrlFirst(void) {
    UA_ByteString revocationList[2] = {
        {CRL_FORGED_CRL_DER_LENGTH, CRL_FORGED_CRL_DER_DATA},
        {CRL_CA_EMPTY_CRL_DER_LENGTH, CRL_CA_EMPTY_CRL_DER_DATA}};
    startCrlTestServer(revocationList, 2);
}

/* The CRL is signed by the CA and revokes the client certificate */
static void setupRevokingCrl(void) {
    UA_ByteString revocationList[1] = {
        {CRL_CA_REVOKING_CRL_DER_LENGTH, CRL_CA_REVOKING_CRL_DER_DATA}};
    startCrlTestServer(revocationList, 1);
}

static void teardown(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

START_TEST(encryption_connect_valid) {
/* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = APPLICATION_CERT_DER_LENGTH;
    certificate.data = APPLICATION_CERT_DER_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = APPLICATION_KEY_DER_LENGTH;
    privateKey.data = APPLICATION_KEY_DER_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* Load the trustlist */
    UA_ByteString *trustList = NULL;
    size_t trustListSize = 0;
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    /* Secure client initialization */
    UA_Client *client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         trustList, trustListSize,
                                         revocationList, revocationListSize);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    ck_assert(client != NULL);

    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri = UA_STRING_ALLOC("urn:unconfigured:application");

    /* Secure client connect */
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

START_TEST(encryption_connect_revoked) {
    UA_ByteString certificate;
    certificate.length = APPLICATION_CERT_DER_LENGTH;
    certificate.data = APPLICATION_CERT_DER_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = APPLICATION_KEY_DER_LENGTH;
    privateKey.data = APPLICATION_KEY_DER_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* Load the trustlist */
    UA_ByteString *trustList = NULL;
    size_t trustListSize = 0;
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    /* Secure client initialization */
    UA_Client *client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         trustList, trustListSize,
                                         revocationList, revocationListSize);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    ck_assert(client != NULL);

    /* Secure client connect. The application certificate is revoked by the
     * intermediate CA's CRL, so the server rejects the handshake. */
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYCHECKSFAILED);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(encryption_connect_issuer_revoked) {
    UA_ByteString certificate;
    certificate.length = APPLICATION_CERT_DER_LENGTH;
    certificate.data = APPLICATION_CERT_DER_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = APPLICATION_KEY_DER_LENGTH;
    privateKey.data = APPLICATION_KEY_DER_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* Load the trustlist */
    UA_ByteString *trustList = NULL;
    size_t trustListSize = 0;
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    /* Secure client initialization */
    UA_Client *client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         trustList, trustListSize,
                                         revocationList, revocationListSize);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    ck_assert(client != NULL);

    /* Secure client connect. The intermediate CA certificate is revoked by the
     * root CA's CRL, so the server rejects the handshake. */
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYCHECKSFAILED);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Connect with CRL_CLIENT_CERT_DER, which CRL_CA_CERT_DER issued */
static UA_StatusCode
connectCrlTestClient(void) {
    UA_ByteString certificate = {CRL_CLIENT_CERT_DER_LENGTH, CRL_CLIENT_CERT_DER_DATA};
    UA_ByteString privateKey = {CRL_CLIENT_KEY_DER_LENGTH, CRL_CLIENT_KEY_DER_DATA};

    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         NULL, 0, NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");

    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri = UA_STRING_ALLOC("urn:unconfigured:application");

    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    return retval;
}

/* The forged CRL is not signed by the CA. It must not revoke the client
 * certificate. */
START_TEST(encryption_connect_forged_crl) {
    ck_assert_uint_eq(connectCrlTestClient(), UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(encryption_connect_crl_revoked) {
    ck_assert_uint_eq(connectCrlTestClient(), UA_STATUSCODE_BADSECURITYCHECKSFAILED);
}
END_TEST

/* Verify the client certificate with an (empty) CRL and forged copies of it. The
 * copies have different signatures, as equal entries are added to the TrustList
 * only once. */
static UA_StatusCode
verifyWithCrls(size_t crlsSize) {
    UA_ByteString ca = {CRL_CA_CERT_DER_LENGTH, CRL_CA_CERT_DER_DATA};
    UA_ByteString cert = {CRL_CLIENT_CERT_DER_LENGTH, CRL_CLIENT_CERT_DER_DATA};
    UA_ByteString *crls = (UA_ByteString*)
        UA_Array_new(crlsSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_ptr_ne(crls, NULL);
    for(size_t i = 0; i < crlsSize; i++) {
        UA_StatusCode res2 =
            UA_ByteString_allocBuffer(&crls[i], CRL_CA_EMPTY_CRL_DER_LENGTH);
        ck_assert_uint_eq(res2, UA_STATUSCODE_GOOD);
        memcpy(crls[i].data, CRL_CA_EMPTY_CRL_DER_DATA, CRL_CA_EMPTY_CRL_DER_LENGTH);
        crls[i].data[CRL_CA_EMPTY_CRL_DER_LENGTH - 2] ^= (UA_Byte)(i >> 8);
        crls[i].data[CRL_CA_EMPTY_CRL_DER_LENGTH - 1] ^= (UA_Byte)i;
    }

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES |
        UA_TRUSTLISTMASKS_TRUSTEDCRLS;
    trustList.trustedCertificates = &ca;
    trustList.trustedCertificatesSize = 1;
    trustList.trustedCrls = crls;
    trustList.trustedCrlsSize = crlsSize;

    UA_CertificateGroup group;
    memset(&group, 0, sizeof(UA_CertificateGroup));
    UA_NodeId groupId =
        UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_UInt32 maxTrustListSize = 0; /* No limit */
    UA_KeyValuePair param;
    param.key = UA_QUALIFIEDNAME(0, "max-trust-listsize");
    UA_Variant_setScalar(&param.value, &maxTrustListSize, &UA_TYPES[UA_TYPES_UINT32]);
    UA_KeyValueMap params = {1, &param};
    UA_StatusCode res =
        UA_CertificateGroup_Memorystore(&group, &groupId, &trustList, NULL, &params);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    res = group.verifyCertificate(&group, &cert);
    group.clear(&group);
    UA_Array_delete(crls, crlsSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return res;
}

/* The signature checks of the revocation lists are bounded together with the
 * search for the issuer. The certificate is rejected if the bound is reached. */
START_TEST(verify_bounded_crl_signature_checks) {
    ck_assert_uint_eq(verifyWithCrls(1), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(verifyWithCrls(1001),
                      UA_STATUSCODE_BADCERTIFICATEREVOCATIONUNKNOWN);
}
END_TEST

static Suite* testSuite_encryption(void) {
    Suite *s = suite_create("Certificate Revocation List");
    TCase *tc_encryption_valid = tcase_create("Certificate Revocation Valid");
    tcase_add_checked_fixture(tc_encryption_valid, setup1, teardown);
    TCase *tc_encryption_revoked = tcase_create("Certificate Revocation Revoked");
    tcase_add_checked_fixture(tc_encryption_revoked, setup2, teardown);
    TCase *tc_encryption_revoked2 = tcase_create("Certificate Revocation Revoked2");
    tcase_add_checked_fixture(tc_encryption_revoked2, setup3, teardown);
    TCase *tc_encryption_forged = tcase_create("Certificate Revocation Forged CRL");
    tcase_add_checked_fixture(tc_encryption_forged, setupForgedCrl, teardown);
    TCase *tc_encryption_forged_first =
        tcase_create("Certificate Revocation Forged CRL First");
    tcase_add_checked_fixture(tc_encryption_forged_first, setupForgedCrlFirst, teardown);
    TCase *tc_encryption_ca_revoked = tcase_create("Certificate Revocation CA CRL");
    tcase_add_checked_fixture(tc_encryption_ca_revoked, setupRevokingCrl, teardown);
    TCase *tc_bounded = tcase_create("Certificate Revocation Bounded");
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_bounded, verify_bounded_crl_signature_checks);
    tcase_add_test(tc_encryption_valid, encryption_connect_valid);
    tcase_add_test(tc_encryption_revoked, encryption_connect_revoked);
    tcase_add_test(tc_encryption_revoked2, encryption_connect_issuer_revoked);
    tcase_add_test(tc_encryption_forged, encryption_connect_forged_crl);
    tcase_add_test(tc_encryption_forged_first, encryption_connect_forged_crl);
    tcase_add_test(tc_encryption_ca_revoked, encryption_connect_crl_revoked);
#endif /* UA_ENABLE_ENCRYPTION */
    suite_add_tcase(s,tc_encryption_valid);
    suite_add_tcase(s,tc_encryption_revoked);
    suite_add_tcase(s,tc_encryption_revoked2);
    suite_add_tcase(s,tc_encryption_forged);
    suite_add_tcase(s,tc_encryption_forged_first);
    suite_add_tcase(s,tc_encryption_ca_revoked);
    suite_add_tcase(s,tc_bounded);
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
