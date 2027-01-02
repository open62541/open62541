/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 *
 */

#include <open62541/client.h>
#include <open62541/client_config_default.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/server.h>
#include <open62541/server_config_default.h>

#include "client/ua_client_internal.h"
#include "ua_server_internal.h"

#include <stdio.h>
#include <stdlib.h>
#ifdef __linux__
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "test_helpers.h"
#include "../common.h"
#include "certificates.h"
#include "certificate_eku.h"
#include "certificates_keyusage.h"
#include "check.h"
#include "thread_wrapper.h"

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) || \
    defined(__APPLE__) || defined(__OpenBSD__)
#include "mp_printf.h"
#endif

#ifdef __linux__
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
#define TEST_PATH_MAX 256
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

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

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          &certificate, 1,
                                                          NULL, 0,
                                                          NULL, 0);
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
            UA_STRING_ALLOC("urn:open62541.unconfigured.application");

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

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          NULL, 0,
                                                          NULL, 0,
                                                          NULL, 0);

    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);

    char storePathDir[TEST_PATH_MAX];
    getcwd(storePathDir, TEST_PATH_MAX - 4);
    mp_snprintf(storePathDir, TEST_PATH_MAX, "%s/pki", storePathDir);

    const UA_String storePath = UA_STRING(storePathDir);

    UA_ServerConfig_setDefaultWithFilestore(config, 4840, &certificate, &privateKey, storePath);
    config->eventLoop->dateTime_now= UA_DateTime_now_fake;
    config->eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    config->tcpReuseAddr = true;

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
            UA_STRING_ALLOC("urn:open62541.unconfigured.application");

    /* Clear old certificates */
    UA_ByteString empty[2] = {0};
    UA_NodeId defaultApplicationGroup = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_StatusCode retval = UA_Server_addCertificates(server, defaultApplicationGroup,
                                                     empty, 0, empty, 0, true, false);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_Server_addCertificates(server, defaultApplicationGroup, empty, 0, empty,
                                       0, false, false);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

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

START_TEST(set_trustlist) {

    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Load certificate and private key */
    UA_ByteString trustedCertificate;
    trustedCertificate.length = CERT_DER_LENGTH;
    trustedCertificate.data = CERT_DER_DATA;

    UA_ByteString issuerCertificate;
    issuerCertificate.length = CERT_PEM_LENGTH;
    issuerCertificate.data = CERT_PEM_DATA;

    /* Add the specified list to the default application group */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));

    trustListTmp.specifiedLists = (UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCERTIFICATES);
    trustListTmp.trustedCertificates = &trustedCertificate;
    trustListTmp.trustedCertificatesSize = 1;
    trustListTmp.issuerCertificates = &issuerCertificate;
    trustListTmp.issuerCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.setTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.setTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(add_to_trustlist) {

    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Load certificate and private key */
    UA_ByteString trustedCertificate;
    trustedCertificate.length = CERT_DER_LENGTH;
    trustedCertificate.data = CERT_DER_DATA;

    UA_ByteString issuerCertificate;
    issuerCertificate.length = CERT_PEM_LENGTH;
    issuerCertificate.data = CERT_PEM_DATA;

    /* Add the specified list to the default application group */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));

    trustListTmp.specifiedLists = (UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCERTIFICATES);
    trustListTmp.trustedCertificates = &trustedCertificate;
    trustListTmp.trustedCertificatesSize = 1;
    trustListTmp.issuerCertificates = &issuerCertificate;
    trustListTmp.issuerCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.addToTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.addToTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(check_cert_common_name) {
    UA_String commonName;
    UA_String expected = UA_STRING("open62541Server@localhost"); // from certificates.h

    /* Load certificate and private key */
    UA_ByteString trustedCertificate;
    trustedCertificate.length = APPLICATION_CERT_DER_DATA_WITH_EMAIL_LENGTH;
    trustedCertificate.data = APPLICATION_CERT_DER_DATA_WITH_EMAIL;

    UA_CertificateUtils_getCertCommonName(&trustedCertificate, &commonName);

    ck_assert_uint_eq(commonName.length, expected.length);
    ck_assert(UA_String_equal(&commonName, &expected));

    UA_String_clear(&commonName);
}
END_TEST

START_TEST(get_extended_key_usage) {
    UA_CertificateEku eku = UA_CERTIFICATEEKU_NONE;

    /* CERT_DER_DATA contains both serverAuth and clientAuth. */
    UA_ByteString cert = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_StatusCode retval =
        UA_CertificateUtils_getExtendedKeyUsage(&cert, &eku);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(eku, UA_CERTIFICATEEKU_SERVERAUTH |
                      UA_CERTIFICATEEKU_CLIENTAUTH);

    /* The same certificate in PEM encoding produces the same result. */
    cert = (UA_ByteString){CERT_PEM_LENGTH, CERT_PEM_DATA};
    eku = UA_CERTIFICATEEKU_NONE;
    retval = UA_CertificateUtils_getExtendedKeyUsage(&cert, &eku);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(eku, UA_CERTIFICATEEKU_SERVERAUTH |
                      UA_CERTIFICATEEKU_CLIENTAUTH);

    /* APPLICATION_CERT_DER_DATA does not contain an EKU extension. */
    cert = (UA_ByteString){APPLICATION_CERT_DER_LENGTH,
                           APPLICATION_CERT_DER_DATA};
    eku = UA_CERTIFICATEEKU_OTHER;
    retval = UA_CertificateUtils_getExtendedKeyUsage(&cert, &eku);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(eku, UA_CERTIFICATEEKU_NONE);

    UA_ByteString invalid = UA_BYTESTRING("not a certificate");
    eku = UA_CERTIFICATEEKU_OTHER;
    retval = UA_CertificateUtils_getExtendedKeyUsage(&invalid, &eku);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(eku, UA_CERTIFICATEEKU_NONE);

    retval = UA_CertificateUtils_getExtendedKeyUsage(&cert, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST

START_TEST(check_extended_key_usage_profile) {
    UA_ByteString both = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_StatusCode retval = UA_CertificateUtils_checkExtendedKeyUsage(
        &both, UA_CERTIFICATEEKU_SERVERAUTH, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_CertificateUtils_checkExtendedKeyUsage(
        &both, UA_CERTIFICATEEKU_CLIENTAUTH, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString wrongClient = {RSA_CLIENT_WRONG_EKU_LENGTH,
                                 RSA_CLIENT_WRONG_EKU_PEM};
    retval = UA_CertificateUtils_checkExtendedKeyUsage(
        &wrongClient, UA_CERTIFICATEEKU_CLIENTAUTH, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    UA_ByteString wrongServer = {RSA_SERVER_WRONG_EKU_LENGTH,
                                 RSA_SERVER_WRONG_EKU_PEM};
    retval = UA_CertificateUtils_checkExtendedKeyUsage(
        &wrongServer, UA_CERTIFICATEEKU_SERVERAUTH, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    UA_ByteString missing = {APPLICATION_CERT_DER_LENGTH,
                             APPLICATION_CERT_DER_DATA};
    retval = UA_CertificateUtils_checkExtendedKeyUsage(
        &missing, UA_CERTIFICATEEKU_SERVERAUTH, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    UA_ByteString eccMissing = {ECC_SERVER_MISSING_EKU_LENGTH,
                                ECC_SERVER_MISSING_EKU_PEM};
    retval = UA_CertificateUtils_checkExtendedKeyUsage(
        &eccMissing, UA_CERTIFICATEEKU_SERVERAUTH, false);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

static UA_StatusCode
checkKeyUsage(UA_Byte *data, size_t length) {
    UA_ByteString certificate = {length, data};
    return UA_CertificateUtils_checkApplicationKeyUsage(&certificate);
}

/* RSA keys require digitalSignature, nonRepudiation, keyEncipherment and
 * dataEncipherment. Self-signed certificates also require keyCertSign. The
 * critical flag of the extension is not evaluated. */
START_TEST(check_application_key_usage_rsa) {
    const UA_StatusCode notAllowed = UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED;
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_PEM, KEYUSAGE_RSA_LENGTH),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_NONCRITICAL_PEM,
                                    KEYUSAGE_RSA_NONCRITICAL_LENGTH),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(checkKeyUsage(CERT_DER_DATA, CERT_DER_LENGTH),
                      UA_STATUSCODE_GOOD);

    /* keyCertSign is only required for self-signed certificates */
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_ISSUED_PEM,
                                    KEYUSAGE_RSA_ISSUED_LENGTH),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_MISSING_PEM,
                                    KEYUSAGE_RSA_MISSING_LENGTH),
                      notAllowed);
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_NO_DIGITALSIGNATURE_PEM,
                                    KEYUSAGE_RSA_NO_DIGITALSIGNATURE_LENGTH),
                      notAllowed);
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_NO_NONREPUDIATION_PEM,
                                    KEYUSAGE_RSA_NO_NONREPUDIATION_LENGTH),
                      notAllowed);
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_NO_KEYENCIPHERMENT_PEM,
                                    KEYUSAGE_RSA_NO_KEYENCIPHERMENT_LENGTH),
                      notAllowed);
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_NO_DATAENCIPHERMENT_PEM,
                                    KEYUSAGE_RSA_NO_DATAENCIPHERMENT_LENGTH),
                      notAllowed);
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_RSA_NO_KEYCERTSIGN_PEM,
                                    KEYUSAGE_RSA_NO_KEYCERTSIGN_LENGTH),
                      notAllowed);
}
END_TEST

/* ECC keys require only digitalSignature (and keyCertSign if self-signed) */
START_TEST(check_application_key_usage_ecc) {
    const UA_StatusCode notAllowed = UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED;
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_ECC_PEM, KEYUSAGE_ECC_LENGTH),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(checkKeyUsage(CERT_P256_DER_DATA, CERT_P256_DER_LENGTH),
                      UA_STATUSCODE_GOOD);

    /* Other bits are allowed, also encipherOnly with keyAgreement */
    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_ECC_ENCIPHERONLY_PEM,
                                    KEYUSAGE_ECC_ENCIPHERONLY_LENGTH),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(checkKeyUsage(KEYUSAGE_ECC_NO_DIGITALSIGNATURE_PEM,
                                    KEYUSAGE_ECC_NO_DIGITALSIGNATURE_LENGTH),
                      notAllowed);
}
END_TEST

START_TEST(check_application_key_usage_invalid) {
    /* A CA certificate is checked like an application certificate. The root
     * CA has only keyCertSign and cRLSign. */
    ck_assert_uint_eq(checkKeyUsage(ROOT_CERT_DER_DATA, ROOT_CERT_DER_LENGTH),
                      UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    UA_ByteString invalid = UA_BYTESTRING("not a certificate");
    ck_assert_uint_eq(UA_CertificateUtils_checkApplicationKeyUsage(&invalid),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    UA_ByteString empty = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_CertificateUtils_checkApplicationKeyUsage(&empty),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(UA_CertificateUtils_checkApplicationKeyUsage(NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST

START_TEST(client_certificate_eku_rule) {
    UA_ClientConfig config;
    memset(&config, 0, sizeof(config));
    config.logging = UA_Server_getConfig(server)->logging;

    UA_SecurityPolicy policy;
    memset(&policy, 0, sizeof(policy));
    policy.policyType = UA_SECURITYPOLICYTYPE_RSA;

    UA_ByteString wrong = {RSA_SERVER_WRONG_EKU_LENGTH,
                           RSA_SERVER_WRONG_EKU_PEM};
    UA_StatusCode retval = verifyServerCertificateEku(&config, &policy, &wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    config.certificateEkuRule = UA_RULEHANDLING_WARN;
    retval = verifyServerCertificateEku(&config, &policy, &wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    config.certificateEkuRule = UA_RULEHANDLING_ACCEPT;
    retval = verifyServerCertificateEku(&config, &policy, &wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString missing = {APPLICATION_CERT_DER_LENGTH,
                             APPLICATION_CERT_DER_DATA};
    config.certificateEkuRule = UA_RULEHANDLING_ABORT;
    retval = verifyServerCertificateEku(&config, &policy, &missing);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    policy.policyType = UA_SECURITYPOLICYTYPE_ECC;
    UA_ByteString eccMissing = {ECC_SERVER_MISSING_EKU_LENGTH,
                                ECC_SERVER_MISSING_EKU_PEM};
    retval = verifyServerCertificateEku(&config, &policy, &eccMissing);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

static UA_StatusCode
acceptCertificate(UA_CertificateGroup *certGroup,
                  const UA_ByteString *certificate) {
    return UA_STATUSCODE_GOOD;
}

START_TEST(server_certificate_eku_rule) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_StatusCode (*applicationVerify)(UA_CertificateGroup*, const UA_ByteString*) =
        config->secureChannelPKI.verifyCertificate;
    UA_StatusCode (*userVerify)(UA_CertificateGroup*, const UA_ByteString*) =
        config->sessionPKI.verifyCertificate;
    config->secureChannelPKI.verifyCertificate = acceptCertificate;
    config->sessionPKI.verifyCertificate = acceptCertificate;

    UA_SecurityPolicy policy;
    memset(&policy, 0, sizeof(policy));
    policy.policyType = UA_SECURITYPOLICYTYPE_RSA;

    UA_ByteString wrong = {RSA_CLIENT_WRONG_EKU_LENGTH,
                           RSA_CLIENT_WRONG_EKU_PEM};
    UA_StatusCode retval = validateCertificate(
        server, &config->secureChannelPKI, &policy, NULL, NULL,
        "EkuTest", NULL, wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    config->certificateEkuRule = UA_RULEHANDLING_WARN;
    retval = validateCertificate(server, &config->secureChannelPKI, &policy,
                                 NULL, NULL, "EkuTest", NULL, wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    config->certificateEkuRule = UA_RULEHANDLING_ACCEPT;
    retval = validateCertificate(server, &config->secureChannelPKI, &policy,
                                 NULL, NULL, "EkuTest", NULL, wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString missing = {APPLICATION_CERT_DER_LENGTH,
                             APPLICATION_CERT_DER_DATA};
    config->certificateEkuRule = UA_RULEHANDLING_ABORT;
    retval = validateCertificate(server, &config->secureChannelPKI, &policy,
                                 NULL, NULL, "EkuTest", NULL, missing);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    /* User certificates may omit EKU, but a present incompatible EKU is
     * restrictive. */
    retval = validateCertificate(server, &config->sessionPKI, &policy,
                                 NULL, NULL, "EkuTest", NULL, missing);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = validateCertificate(server, &config->sessionPKI, &policy,
                                 NULL, NULL, "EkuTest", NULL, wrong);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUSENOTALLOWED);

    config->secureChannelPKI.verifyCertificate = applicationVerify;
    config->sessionPKI.verifyCertificate = userVerify;
    config->certificateEkuRule = UA_RULEHANDLING_DEFAULT;
}
END_TEST

START_TEST(add_to_trustlist_with_email) {

    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Load certificate and private key */
    UA_ByteString trustedCertificate;
    trustedCertificate.length = APPLICATION_CERT_DER_DATA_WITH_EMAIL_LENGTH;
    trustedCertificate.data = APPLICATION_CERT_DER_DATA_WITH_EMAIL;

    UA_ByteString issuerCertificate;
    issuerCertificate.length = APPLICATION_CERT_DER_DATA_WITH_EMAIL_LENGTH;
    issuerCertificate.data = APPLICATION_CERT_DER_DATA_WITH_EMAIL;

    /* Add the specified list to the default application group */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));

    trustListTmp.specifiedLists = (UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCERTIFICATES);
    trustListTmp.trustedCertificates = &trustedCertificate;
    trustListTmp.trustedCertificatesSize = 1;
    trustListTmp.issuerCertificates = &issuerCertificate;
    trustListTmp.issuerCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.addToTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.addToTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(get_trustlist) {
    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Load certificate and private key */
    UA_ByteString trustedCertificate;
    trustedCertificate.length = CERT_DER_LENGTH;
    trustedCertificate.data = CERT_DER_DATA;

    UA_ByteString issuerCertificate;
    issuerCertificate.length = CERT_PEM_LENGTH;
    issuerCertificate.data = CERT_PEM_DATA;

    /* Add the specified list to the default application group */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));

    trustListTmp.specifiedLists = (UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCERTIFICATES);
    trustListTmp.trustedCertificates = &trustedCertificate;
    trustListTmp.trustedCertificatesSize = 1;
    trustListTmp.issuerCertificates = &issuerCertificate;
    trustListTmp.issuerCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.addToTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.addToTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;

    retval = config->secureChannelPKI.getTrustList(&config->secureChannelPKI, &trustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(trustList.trustedCertificatesSize, 1);
    ck_assert_uint_eq(trustList.issuerCertificatesSize, 1);
    ck_assert_uint_eq(trustList.trustedCrlsSize, 0);
    ck_assert_uint_eq(trustList.issuerCrlsSize, 0);

    ck_assert(UA_ByteString_equal(&trustedCertificate, &trustList.trustedCertificates[0]));
    ck_assert(UA_ByteString_equal(&issuerCertificate, &trustList.issuerCertificates[0]));

    UA_TrustListDataType_clear(&trustList);
}
END_TEST

START_TEST(get_trustlist_with_mask) {
    UA_ServerConfig *config = UA_Server_getConfig(server);

    UA_ByteString rootCa = {ROOT_CERT_DER_LENGTH, ROOT_CERT_DER_DATA};
    UA_ByteString rootCaCrl = {ROOT_EMPTY_CRL_PEM_LENGTH, ROOT_EMPTY_CRL_PEM_DATA};
    UA_ByteString intermediateCa = {INTERMEDIATE_CERT_DER_LENGTH,
                                    INTERMEDIATE_CERT_DER_DATA};
    UA_ByteString intermediateCaCrl = {INTERMEDIATE_EMPTY_CRL_PEM_LENGTH,
                                       INTERMEDIATE_EMPTY_CRL_PEM_DATA};

    UA_TrustListDataType all;
    UA_TrustListDataType_init(&all);
    all.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    all.trustedCertificates = &rootCa;
    all.trustedCertificatesSize = 1;
    all.trustedCrls = &rootCaCrl;
    all.trustedCrlsSize = 1;
    all.issuerCertificates = &intermediateCa;
    all.issuerCertificatesSize = 1;
    all.issuerCrls = &intermediateCaCrl;
    all.issuerCrlsSize = 1;

    UA_StatusCode retval =
        config->secureChannelPKI.setTrustList(&config->secureChannelPKI, &all);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    for(UA_UInt32 mask = 0; mask <= UA_TRUSTLISTMASKS_ALL; mask++) {
        UA_TrustListDataType trustList;
        UA_TrustListDataType_init(&trustList);
        trustList.specifiedLists = mask;
        retval = config->secureChannelPKI.getTrustList(&config->secureChannelPKI,
                                                       &trustList);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(trustList.specifiedLists, mask);

        UA_Boolean trusted = (mask & UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES) != 0;
        UA_Boolean trustedCrls = (mask & UA_TRUSTLISTMASKS_TRUSTEDCRLS) != 0;
        UA_Boolean issuer = (mask & UA_TRUSTLISTMASKS_ISSUERCERTIFICATES) != 0;
        UA_Boolean issuerCrls = (mask & UA_TRUSTLISTMASKS_ISSUERCRLS) != 0;
        ck_assert_uint_eq(trustList.trustedCertificatesSize, trusted ? 1 : 0);
        ck_assert_uint_eq(trustList.trustedCrlsSize, trustedCrls ? 1 : 0);
        ck_assert_uint_eq(trustList.issuerCertificatesSize, issuer ? 1 : 0);
        ck_assert_uint_eq(trustList.issuerCrlsSize, issuerCrls ? 1 : 0);
        if(trusted)
            ck_assert(UA_ByteString_equal(&rootCa, &trustList.trustedCertificates[0]));
        if(trustedCrls)
            ck_assert(UA_ByteString_equal(&rootCaCrl, &trustList.trustedCrls[0]));
        if(issuer)
            ck_assert(UA_ByteString_equal(&intermediateCa,
                                          &trustList.issuerCertificates[0]));
        if(issuerCrls)
            ck_assert(UA_ByteString_equal(&intermediateCaCrl, &trustList.issuerCrls[0]));

        UA_TrustListDataType_clear(&trustList);
    }

    /* Bits outside of the defined lists are not returned */
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = 0xFFFFFFFF;
    retval = config->secureChannelPKI.getTrustList(&config->secureChannelPKI,
                                                   &trustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(trustList.specifiedLists, UA_TRUSTLISTMASKS_ALL);
    UA_TrustListDataType_clear(&trustList);
}
END_TEST

START_TEST(remove_from_trustlist) {

    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* Load certificate and private key */
    UA_ByteString trustedCertificate;
    trustedCertificate.length = CERT_DER_LENGTH;
    trustedCertificate.data = CERT_DER_DATA;

    UA_ByteString issuerCertificate;
    issuerCertificate.length = CERT_PEM_LENGTH;
    issuerCertificate.data = CERT_PEM_DATA;

    /* Add the specified list to the default application group */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));

    trustListTmp.specifiedLists = (UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES | UA_TRUSTLISTMASKS_ISSUERCERTIFICATES);
    trustListTmp.trustedCertificates = &trustedCertificate;
    trustListTmp.trustedCertificatesSize = 1;
    trustListTmp.issuerCertificates = &issuerCertificate;
    trustListTmp.issuerCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.setTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.setTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = config->secureChannelPKI.removeFromTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.removeFromTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}
END_TEST

#ifdef __linux__
/* An old certificate file that cannot be removed would stay in the trust list.
 * The failure must be reported. */
START_TEST(remove_from_trustlist_file_not_removable) {
    /* Permissions are not enforced for root */
    if(geteuid() == 0)
        return;

    UA_ServerConfig *config = UA_Server_getConfig(server);

    UA_ByteString trustedCertificate;
    trustedCertificate.length = CERT_DER_LENGTH;
    trustedCertificate.data = CERT_DER_DATA;

    UA_TrustListDataType trustList;
    memset(&trustList, 0, sizeof(UA_TrustListDataType));
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    trustList.trustedCertificates = &trustedCertificate;
    trustList.trustedCertificatesSize = 1;

    UA_StatusCode retval =
        config->secureChannelPKI.setTrustList(&config->secureChannelPKI, &trustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Files cannot be removed from a folder without write permission */
    char certFolder[TEST_PATH_MAX];
    char cwd[TEST_PATH_MAX - 32];
    ck_assert(getcwd(cwd, sizeof(cwd)) != NULL);
    mp_snprintf(certFolder, TEST_PATH_MAX, "%s/pki/ApplCerts/trusted/certs", cwd);
    ck_assert_int_eq(chmod(certFolder, 0555), 0);

    retval = config->secureChannelPKI.removeFromTrustList(&config->secureChannelPKI,
                                                          &trustList);

    ck_assert_int_eq(chmod(certFolder, 0755), 0);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
}
END_TEST
#endif /* __linux__ */

START_TEST(get_rejectedlist) {
    /* Init client and connect to server */
    UA_Client *client = NULL;
    UA_ByteString *trustList = NULL;
    size_t trustListSize = 0;
    UA_ByteString *revocationList = NULL;
    size_t revocationListSize = 0;

    /* Load certificate and private key.
     * Use a certificate that is not in the trustlist of the server. */
    UA_ByteString certificate;
    certificate.length = APPLICATION_CERT_DER_LENGTH;
    certificate.data = APPLICATION_CERT_DER_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = APPLICATION_KEY_DER_LENGTH;
    privateKey.data = APPLICATION_KEY_DER_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* Secure client initialization */
    client = UA_Client_newForUnitTest();
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         trustList, trustListSize,
                                         revocationList, revocationListSize);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityPolicyUri =
            UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256");
    ck_assert(client != NULL);

    /* Set server config */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    /* Load certificate and private key */
    UA_ByteString issuerCertificate;
    issuerCertificate.length = CERT_DER_LENGTH;
    issuerCertificate.data = CERT_DER_DATA;

    /* Add the specified list to the default application group */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));

    trustListTmp.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCERTIFICATES;
    trustListTmp.issuerCertificates = &issuerCertificate;
    trustListTmp.issuerCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.setTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.setTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Secure client connect */
    retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADSECURITYCHECKSFAILED);

    UA_ByteString *rejectedList = NULL;
    size_t rejectedListSize = 0;
    retval = config->secureChannelPKI.getRejectedList(&config->secureChannelPKI, &rejectedList, &rejectedListSize);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rejectedListSize, 1);

    UA_Array_delete(rejectedList, rejectedListSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Client_delete(client);
}
END_TEST

START_TEST(verify_expired_certificate_status_depends_on_trust) {
    UA_ServerConfig *config = UA_Server_getConfig(server);

    /* CERT_DER_DATA is expired at the current test date. */
    UA_ByteString expiredCertificate;
    expiredCertificate.length = CERT_DER_LENGTH;
    expiredCertificate.data = CERT_DER_DATA;

    /* First, explicitly trust the certificate and verify that validity period
     * checks are applied after trust has been established. */
    UA_TrustListDataType trustListTmp;
    memset(&trustListTmp, 0, sizeof(UA_TrustListDataType));
    trustListTmp.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    trustListTmp.trustedCertificates = &expiredCertificate;
    trustListTmp.trustedCertificatesSize = 1;

    UA_StatusCode retval = config->secureChannelPKI.setTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.setTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = config->secureChannelPKI.verifyCertificate(&config->secureChannelPKI, &expiredCertificate);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATETIMEINVALID);
    retval = config->sessionPKI.verifyCertificate(&config->sessionPKI, &expiredCertificate);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATETIMEINVALID);

    /* Then remove trust and verify that the status is no longer dominated by
     * expiration, but by missing trust. */
    retval = config->secureChannelPKI.removeFromTrustList(&config->secureChannelPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = config->sessionPKI.removeFromTrustList(&config->sessionPKI, &trustListTmp);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = config->secureChannelPKI.verifyCertificate(&config->secureChannelPKI, &expiredCertificate);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUNTRUSTED);
    retval = config->sessionPKI.verifyCertificate(&config->sessionPKI, &expiredCertificate);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEUNTRUSTED);
}
END_TEST

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) || \
    defined(__APPLE__) || defined(__OpenBSD__)
START_TEST(filestore_uses_crl_issuer_in_filename) {
    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NS0ID(
        SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_String storePath = UA_STRING("pki-crl-filename-test");
    UA_StatusCode retval = UA_CertificateGroup_Filestore(
        &group, &groupId, storePath, UA_Log_Stdout, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString caCertificate = {ROOT_CERT_DER_LENGTH, ROOT_CERT_DER_DATA};
    UA_ByteString crl = {ROOT_EMPTY_CRL_PEM_LENGTH, ROOT_EMPTY_CRL_PEM_DATA};
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES |
                               UA_TRUSTLISTMASKS_TRUSTEDCRLS;
    trustList.trustedCertificates = &caCertificate;
    trustList.trustedCertificatesSize = 1;
    trustList.trustedCrls = &crl;
    trustList.trustedCrlsSize = 1;
    retval = group.setTrustList(&group, &trustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_String issuer = UA_STRING_NULL;
    retval = UA_CertificateUtils_getSubjectName(&crl, &issuer);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < issuer.length; i++) {
        if(issuer.data[i] == '/' || issuer.data[i] == '\\' || issuer.data[i] < 0x20)
            issuer.data[i] = '_';
    }

    UA_Byte thumbprintData[40];
    UA_String thumbprint = {sizeof(thumbprintData), thumbprintData};
    retval = UA_CertificateUtils_getThumbprint(&crl, &thumbprint);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    char filename[2048];
    int len = mp_snprintf(
        filename, sizeof(filename),
        "pki-crl-filename-test/ApplCerts/trusted/crl/%.*s[%.*s].crl",
        (int)issuer.length, (char*)issuer.data,
        (int)thumbprint.length, (char*)thumbprint.data);
    ck_assert_int_ge(len, 0);
    ck_assert_uint_lt((size_t)len, sizeof(filename));

    UA_ByteString storedCrl = loadFile(filename);
    ck_assert(UA_ByteString_equal(&storedCrl, &crl));

    UA_ByteString_clear(&storedCrl);
    UA_String_clear(&issuer);
    group.clear(&group);
}
END_TEST
#endif

#ifdef __linux__
START_TEST(filestore_folders_are_not_accessible_for_others) {
    /* Use a store of our own. mkdir keeps the mode of a folder that already
     * exists, so a store left behind by an earlier run would hide the mode the
     * folders are created with. */
    char storePathDir[TEST_PATH_MAX];
    int len = mp_snprintf(storePathDir, TEST_PATH_MAX,
                          "pki-folder-mode-test-%i", (int)getpid());
    ck_assert_int_ge(len, 0);
    ck_assert_uint_lt((size_t)len, TEST_PATH_MAX);

    /* A permissive umask must not widen the folders of the store */
    mode_t oldMask = umask(0);

    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NS0ID(
        SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_String storePath = UA_STRING(storePathDir);
    UA_StatusCode retval = UA_CertificateGroup_Filestore(
        &group, &groupId, storePath, UA_Log_Stdout, NULL);
    umask(oldMask);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* own/private holds the application instance private key, trusted/certs
     * the trust anchors used to verify peer certificates */
    const char *folders[3] = {"", "/ApplCerts/own/private", "/ApplCerts/trusted/certs"};
    for(size_t i = 0; i < 3; i++) {
        char folder[TEST_PATH_MAX];
        len = mp_snprintf(folder, TEST_PATH_MAX, "%s%s", storePathDir, folders[i]);
        ck_assert_int_ge(len, 0);
        ck_assert_uint_lt((size_t)len, TEST_PATH_MAX);

        struct stat info;
        ck_assert_int_eq(stat(folder, &info), 0);
        ck_assert_uint_eq(info.st_mode & (S_IRWXG | S_IRWXO), 0);
    }

    group.clear(&group);
}
END_TEST
#endif

#ifdef UA_ENABLE_ENCRYPTION
/* Create a Memorystore with the parameters in the map */
static UA_StatusCode
memorystoreWithParams(UA_CertificateGroup *group, const UA_KeyValueMap *params) {
    memset(group, 0, sizeof(UA_CertificateGroup));
    UA_NodeId groupId = UA_NODEID_NUMERIC(0, 1);
    return UA_CertificateGroup_Memorystore(group, &groupId, NULL, NULL, params);
}

/* Create a Memorystore with a single parameter */
static UA_StatusCode
memorystoreWithParam(UA_CertificateGroup *group, UA_UInt16 ns, const char *name,
                     void *value, const UA_DataType *type) {
    UA_KeyValueMap *params = UA_KeyValueMap_new();
    ck_assert_ptr_nonnull(params);
    UA_StatusCode retval = UA_KeyValueMap_setScalar(
        params, UA_QUALIFIEDNAME(ns, (char*)(uintptr_t)name), value, type);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = memorystoreWithParams(group, params);
    UA_KeyValueMap_delete(params);
    return retval;
}

/* Add the test certificate to the trust list */
static UA_StatusCode
addTestCertificate(UA_CertificateGroup *group) {
    UA_ByteString cert = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    trustList.trustedCertificates = &cert;
    trustList.trustedCertificatesSize = 1;
    return group->addToTrustList(group, &trustList);
}

START_TEST(memorystore_param_max_trust_listsize) {
    /* The documented key limits the trust list */
    UA_UInt32 limit = (UA_UInt32)CERT_DER_LENGTH - 1;
    UA_CertificateGroup group;
    UA_StatusCode retval = memorystoreWithParam(&group, 0, "max-trust-listsize", &limit,
                                                &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = addTestCertificate(&group);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
    group.clear(&group);

    /* The same certificate fits when the limit is large enough */
    limit = (UA_UInt32)CERT_DER_LENGTH;
    retval = memorystoreWithParam(&group, 0, "max-trust-listsize", &limit,
                                  &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = addTestCertificate(&group);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    group.clear(&group);
}
END_TEST

START_TEST(memorystore_rejects_unknown_param) {
    UA_UInt32 value = 1;
    UA_CertificateGroup group;
    UA_StatusCode retval = memorystoreWithParam(&group, 0, "no-such-param", &value,
                                                &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_ptr_null(group.context);
}
END_TEST

START_TEST(memorystore_rejects_param_with_wrong_type) {
    UA_UInt16 shortValue = 1;
    UA_CertificateGroup group;
    UA_StatusCode retval = memorystoreWithParam(&group, 0, "max-trust-listsize", &shortValue,
                                                &UA_TYPES[UA_TYPES_UINT16]);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(group.context);

    UA_String text = UA_STRING("100");
    retval = memorystoreWithParam(&group, 0, "max-rejected-listsize", &text,
                                  &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(group.context);
}
END_TEST

START_TEST(memorystore_ignores_param_of_other_namespace) {
    /* Only namespace zero is reserved for the plugin */
    UA_UInt32 value = 1;
    UA_CertificateGroup group;
    UA_StatusCode retval = memorystoreWithParam(&group, 1, "no-such-param", &value,
                                                &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    group.clear(&group);

    /* A key of another namespace is not a plugin key, even with the same name */
    UA_UInt32 limit = 1;
    retval = memorystoreWithParam(&group, 1, "max-trust-listsize", &limit,
                                  &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = addTestCertificate(&group);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    group.clear(&group);
}
END_TEST

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
START_TEST(memorystore_deprecated_param_names) {
    /* The old OpenSSL names still work */
    UA_UInt32 limit = (UA_UInt32)CERT_DER_LENGTH - 1;
    UA_CertificateGroup group;
    UA_StatusCode retval = memorystoreWithParam(&group, 0, "maxTrustListSize", &limit,
                                                &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = addTestCertificate(&group);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
    group.clear(&group);

    UA_UInt32 rejected = 1;
    retval = memorystoreWithParam(&group, 0, "maxRejectedListSize", &rejected,
                                  &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    group.clear(&group);

    /* A deprecated key is type-checked like the current one */
    UA_UInt16 shortValue = 1;
    retval = memorystoreWithParam(&group, 0, "maxTrustListSize", &shortValue,
                                  &UA_TYPES[UA_TYPES_UINT16]);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(memorystore_current_param_name_wins) {
    UA_UInt32 deprecatedLimit = 1;
    UA_UInt32 currentLimit = (UA_UInt32)CERT_DER_LENGTH;

    /* Independent of the order in the map */
    for(size_t currentFirst = 0; currentFirst < 2; currentFirst++) {
        UA_KeyValueMap *params = UA_KeyValueMap_new();
        ck_assert_ptr_nonnull(params);
        UA_StatusCode retval = UA_STATUSCODE_GOOD;
        if(currentFirst) {
            retval |= UA_KeyValueMap_setScalar(
                params, UA_QUALIFIEDNAME(0, "max-trust-listsize"),
                &currentLimit, &UA_TYPES[UA_TYPES_UINT32]);
        }
        retval |= UA_KeyValueMap_setScalar(
            params, UA_QUALIFIEDNAME(0, "maxTrustListSize"),
            &deprecatedLimit, &UA_TYPES[UA_TYPES_UINT32]);
        if(!currentFirst) {
            retval |= UA_KeyValueMap_setScalar(
                params, UA_QUALIFIEDNAME(0, "max-trust-listsize"),
                &currentLimit, &UA_TYPES[UA_TYPES_UINT32]);
        }
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

        UA_CertificateGroup group;
        retval = memorystoreWithParams(&group, params);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        retval = addTestCertificate(&group);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        group.clear(&group);
        UA_KeyValueMap_delete(params);
    }
}
END_TEST
#else
START_TEST(memorystore_rejects_openssl_param_names) {
    /* Only the OpenSSL backend ever used these names */
    UA_UInt32 value = 1;
    UA_CertificateGroup group;
    UA_StatusCode retval = memorystoreWithParam(&group, 0, "maxTrustListSize", &value,
                                                &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST
#endif
#endif /* UA_ENABLE_ENCRYPTION */

#ifdef UA_ENABLE_ENCRYPTION_MBEDTLS
START_TEST(memorystore_rejects_invalid_initial_trust_material) {
    UA_Byte invalidData[] = {0x01, 0x02, 0x03};
    UA_ByteString invalidCertificate = {sizeof(invalidData), invalidData};
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    trustList.trustedCertificates = &invalidCertificate;
    trustList.trustedCertificatesSize = 1;

    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NODEID_NUMERIC(0, 1);
    UA_StatusCode retval =
        UA_CertificateGroup_Memorystore(&group, &groupId, &trustList, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_ptr_null(group.context);
}
END_TEST

START_TEST(memorystore_evicts_only_oldest_rejected_certificate) {
    UA_KeyValueMap *params = UA_KeyValueMap_new();
    ck_assert_ptr_nonnull(params);
    UA_UInt32 maxRejectedListSize = 2;
    UA_StatusCode retval = UA_KeyValueMap_setScalar(
        params, UA_QUALIFIEDNAME(0, "max-rejected-listsize"),
        &maxRejectedListSize, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NODEID_NUMERIC(0, 1);
    retval = UA_CertificateGroup_Memorystore(&group, &groupId, NULL, NULL, params);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Byte rejectedData[3] = {0x01, 0x02, 0x03};
    UA_ByteString rejected[3] = {
        {1, &rejectedData[0]}, {1, &rejectedData[1]}, {1, &rejectedData[2]}
    };
    for(size_t i = 0; i < 3; i++) {
        retval = group.verifyCertificate(&group, &rejected[i]);
        ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);
    }

    UA_ByteString *rejectedList = NULL;
    size_t rejectedListSize = 0;
    retval = group.getRejectedList(&group, &rejectedList, &rejectedListSize);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(rejectedListSize, 2);
    ck_assert(UA_ByteString_equal(&rejectedList[0], &rejected[1]));
    ck_assert(UA_ByteString_equal(&rejectedList[1], &rejected[2]));

    UA_Array_delete(rejectedList, rejectedListSize,
                    &UA_TYPES[UA_TYPES_BYTESTRING]);
    group.clear(&group);
    UA_KeyValueMap_delete(params);
}
END_TEST

START_TEST(memorystore_trust_updates_are_transactional) {
    UA_ByteString trustedCertificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_TrustListDataType initialTrustList;
    UA_TrustListDataType_init(&initialTrustList);
    initialTrustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    initialTrustList.trustedCertificates = &trustedCertificate;
    initialTrustList.trustedCertificatesSize = 1;

    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NODEID_NUMERIC(0, 1);
    UA_StatusCode retval = UA_CertificateGroup_Memorystore(
        &group, &groupId, &initialTrustList, NULL, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Byte invalidData[] = {0x01, 0x02, 0x03};
    UA_ByteString replacements[2] = {
        trustedCertificate, {sizeof(invalidData), invalidData}
    };
    UA_TrustListDataType invalidReplacement;
    UA_TrustListDataType_init(&invalidReplacement);
    invalidReplacement.specifiedLists =
        UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    invalidReplacement.trustedCertificates = replacements;
    invalidReplacement.trustedCertificatesSize = 2;

    retval = group.setTrustList(&group, &invalidReplacement);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    UA_TrustListDataType retainedTrustList;
    UA_TrustListDataType_init(&retainedTrustList);
    retainedTrustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    retval = group.getTrustList(&group, &retainedTrustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(retainedTrustList.trustedCertificatesSize, 1);
    ck_assert(UA_ByteString_equal(
        &retainedTrustList.trustedCertificates[0], &trustedCertificate));

    /* The parsed store also remains usable after the rejected update. */
    retval = group.verifyCertificate(&group, &trustedCertificate);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATETIMEINVALID);

    UA_TrustListDataType_clear(&retainedTrustList);
    group.clear(&group);
}
END_TEST

START_TEST(memorystore_limits_final_trust_list) {
    UA_ByteString trustedCertificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_TrustListDataType initialTrustList;
    UA_TrustListDataType_init(&initialTrustList);
    initialTrustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    initialTrustList.trustedCertificates = &trustedCertificate;
    initialTrustList.trustedCertificatesSize = 1;

    UA_KeyValueMap *params = UA_KeyValueMap_new();
    ck_assert_ptr_nonnull(params);
    UA_UInt32 maxTrustListSize = (UA_UInt32)CERT_DER_LENGTH + 1;
    UA_StatusCode retval = UA_KeyValueMap_setScalar(
        params, UA_QUALIFIEDNAME(0, "max-trust-listsize"),
        &maxTrustListSize, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_CertificateGroup group;
    memset(&group, 0, sizeof(group));
    UA_NodeId groupId = UA_NODEID_NUMERIC(0, 1);
    retval = UA_CertificateGroup_Memorystore(
        &group, &groupId, &initialTrustList, NULL, params);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Adding a duplicate does not consume additional capacity. */
    retval = group.addToTrustList(&group, &initialTrustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Replacing another section is checked against the complete result. */
    UA_TrustListDataType issuerUpdate;
    UA_TrustListDataType_init(&issuerUpdate);
    issuerUpdate.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCERTIFICATES;
    issuerUpdate.issuerCertificates = &trustedCertificate;
    issuerUpdate.issuerCertificatesSize = 1;
    retval = group.setTrustList(&group, &issuerUpdate);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADOUTOFRANGE);

    UA_TrustListDataType retainedTrustList;
    UA_TrustListDataType_init(&retainedTrustList);
    retainedTrustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    retval = group.getTrustList(&group, &retainedTrustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(retainedTrustList.trustedCertificatesSize, 1);
    ck_assert_uint_eq(retainedTrustList.issuerCertificatesSize, 0);

    UA_TrustListDataType_clear(&retainedTrustList);
    group.clear(&group);
    UA_KeyValueMap_delete(params);
}
END_TEST
#endif

#ifdef UA_ENABLE_ENCRYPTION
/* The public key of a certificate against the ApplicationCertificateTypes
 * (Part 12, 7.8.4) */
START_TEST(check_certificate_type) {
    const UA_NodeId types[6] = {
        UA_NODEID_NUMERIC(0, UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCNISTP256APPLICATIONCERTIFICATETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCNISTP384APPLICATIONCERTIFICATETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCBRAINPOOLP256R1APPLICATIONCERTIFICATETYPE),
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCBRAINPOOLP384R1APPLICATIONCERTIFICATETYPE)
    };

    /* Each certificate fits the types with a set bit. Brainpool and NIST
     * curves of the same size must not be confused. */
    struct {
        UA_ByteString certificate;
        UA_Byte matchingTypes;
    } cases[] = {
        {{CERT_DER_LENGTH, CERT_DER_DATA}, 0x03},
        {{CERT_P256_DER_LENGTH, CERT_P256_DER_DATA}, 0x04},
        {{CERT_P256_PEM_LENGTH, CERT_P256_PEM_DATA}, 0x04},
        {{CERT_P384_DER_LENGTH, CERT_P384_DER_DATA}, 0x08},
        {{CERT_P384_PEM_LENGTH, CERT_P384_PEM_DATA}, 0x08},
        {{CERT_BP256R1_DER_LENGTH, CERT_BP256R1_DER_DATA}, 0x10},
        {{CERT_BP384R1_DER_LENGTH, CERT_BP384R1_DER_DATA}, 0x20}
    };

    for(size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for(size_t t = 0; t < 6; t++) {
            UA_StatusCode expected = (cases[c].matchingTypes & (1 << t)) ?
                UA_STATUSCODE_GOOD : UA_STATUSCODE_BADCERTIFICATEINVALID;
            UA_StatusCode res =
                UA_CertificateUtils_checkCertificateType(&cases[c].certificate,
                                                         &types[t]);
            ck_assert_msg(res == expected,
                          "Certificate %u, type %u: %s instead of %s",
                          (unsigned)c, (unsigned)t, UA_StatusCode_name(res),
                          UA_StatusCode_name(expected));
        }
    }

    const UA_NodeId curve25519 =
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCCURVE25519APPLICATIONCERTIFICATETYPE);
    const UA_NodeId curve448 =
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCCURVE448APPLICATIONCERTIFICATETYPE);
    UA_ByteString p256 = {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA};
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    UA_ByteString ed25519 = {CERT_ED25519_DER_LENGTH, CERT_ED25519_DER_DATA};
    UA_ByteString ed448 = {CERT_ED448_DER_LENGTH, CERT_ED448_DER_DATA};
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&ed25519, &curve25519),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&ed448, &curve448),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&ed25519, &curve448),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&ed448, &types[2]),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, &curve25519),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
#endif
#ifdef UA_ENABLE_ENCRYPTION_MBEDTLS
    /* mbedTLS has no curve25519 and curve448 certificates */
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, &curve25519),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, &curve448),
                      UA_STATUSCODE_BADNOTSUPPORTED);
#endif

    /* Abstract and unknown certificate types */
    const UA_NodeId applicationType =
        UA_NODEID_NUMERIC(0, UA_NS0ID_APPLICATIONCERTIFICATETYPE);
    const UA_NodeId eccType =
        UA_NODEID_NUMERIC(0, UA_NS0ID_ECCAPPLICATIONCERTIFICATETYPE);
    const UA_NodeId customType = UA_NODEID_NUMERIC(1, UA_NS0ID_ECCNISTP256APPLICATIONCERTIFICATETYPE);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, &applicationType),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, &eccType),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, &customType),
                      UA_STATUSCODE_BADNOTSUPPORTED);

    /* Garbage and missing arguments */
    UA_Byte garbageData[16] = {0x30, 0x82, 0x01, 0x00};
    UA_ByteString garbage = {sizeof(garbageData), garbageData};
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&garbage, &types[2]),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    UA_ByteString empty = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&empty, &types[2]),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(NULL, &types[2]),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&p256, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
}
END_TEST
#endif /* UA_ENABLE_ENCRYPTION */

static Suite* testSuite_encryption(void) {
    Suite *s = suite_create("CertificateGroup");
    TCase *tc_encryption_memorystore = tcase_create("CertificateGroup Memorystore");
    tcase_add_checked_fixture(tc_encryption_memorystore, setup, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_encryption_memorystore, get_trustlist);
    tcase_add_test(tc_encryption_memorystore, get_trustlist_with_mask);
    tcase_add_test(tc_encryption_memorystore, set_trustlist);
    tcase_add_test(tc_encryption_memorystore, add_to_trustlist);
    tcase_add_test(tc_encryption_memorystore, add_to_trustlist_with_email);
    tcase_add_test(tc_encryption_memorystore, check_cert_common_name);
    tcase_add_test(tc_encryption_memorystore, get_extended_key_usage);
    tcase_add_test(tc_encryption_memorystore, check_extended_key_usage_profile);
    tcase_add_test(tc_encryption_memorystore, check_application_key_usage_rsa);
    tcase_add_test(tc_encryption_memorystore, check_application_key_usage_ecc);
    tcase_add_test(tc_encryption_memorystore, check_application_key_usage_invalid);
    tcase_add_test(tc_encryption_memorystore, client_certificate_eku_rule);
    tcase_add_test(tc_encryption_memorystore, server_certificate_eku_rule);
    tcase_add_test(tc_encryption_memorystore, remove_from_trustlist);
    tcase_add_test(tc_encryption_memorystore, get_rejectedlist);
    tcase_add_test(tc_encryption_memorystore, verify_expired_certificate_status_depends_on_trust);
#endif /* UA_ENABLE_ENCRYPTION */
    suite_add_tcase(s,tc_encryption_memorystore);

#ifdef UA_ENABLE_ENCRYPTION
    TCase *tc_memorystore_params =
        tcase_create("CertificateGroup Memorystore parameters");
    tcase_add_test(tc_memorystore_params, memorystore_param_max_trust_listsize);
    tcase_add_test(tc_memorystore_params, memorystore_rejects_unknown_param);
    tcase_add_test(tc_memorystore_params, memorystore_rejects_param_with_wrong_type);
    tcase_add_test(tc_memorystore_params, memorystore_ignores_param_of_other_namespace);
#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
    tcase_add_test(tc_memorystore_params, memorystore_deprecated_param_names);
    tcase_add_test(tc_memorystore_params, memorystore_current_param_name_wins);
#else
    tcase_add_test(tc_memorystore_params, memorystore_rejects_openssl_param_names);
#endif
    suite_add_tcase(s, tc_memorystore_params);
#endif /* UA_ENABLE_ENCRYPTION */

#ifdef UA_ENABLE_ENCRYPTION
    TCase *tc_certificate_utils = tcase_create("CertificateUtils");
    tcase_add_test(tc_certificate_utils, check_certificate_type);
    suite_add_tcase(s, tc_certificate_utils);
#endif

#ifdef UA_ENABLE_ENCRYPTION_MBEDTLS
    TCase *tc_mbedtls_memorystore =
        tcase_create("CertificateGroup mbedTLS Memorystore");
    tcase_add_test(tc_mbedtls_memorystore,
                   memorystore_rejects_invalid_initial_trust_material);
    tcase_add_test(tc_mbedtls_memorystore,
                   memorystore_evicts_only_oldest_rejected_certificate);
    tcase_add_test(tc_mbedtls_memorystore,
                   memorystore_trust_updates_are_transactional);
    tcase_add_test(tc_mbedtls_memorystore,
                   memorystore_limits_final_trust_list);
    suite_add_tcase(s, tc_mbedtls_memorystore);
#endif

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
    TCase *tc_encryption_filestore = tcase_create("CertificateGroup Filestore");
    tcase_add_checked_fixture(tc_encryption_filestore, setup2, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_encryption_filestore, get_trustlist);
    tcase_add_test(tc_encryption_filestore, get_trustlist_with_mask);
    tcase_add_test(tc_encryption_filestore, set_trustlist);
    tcase_add_test(tc_encryption_filestore, add_to_trustlist);
    tcase_add_test(tc_encryption_filestore, add_to_trustlist_with_email);
    tcase_add_test(tc_encryption_filestore, check_cert_common_name);
    tcase_add_test(tc_encryption_filestore, get_extended_key_usage);
    tcase_add_test(tc_encryption_filestore, remove_from_trustlist);
    tcase_add_test(tc_encryption_filestore, get_rejectedlist);
    tcase_add_test(tc_encryption_filestore, verify_expired_certificate_status_depends_on_trust);
#ifdef __linux__
    tcase_add_test(tc_encryption_filestore, remove_from_trustlist_file_not_removable);
#endif
    suite_add_tcase(s,tc_encryption_filestore);
#endif /* UA_ENABLE_ENCRYPTION */
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) || \
    defined(__APPLE__) || defined(__OpenBSD__)
    TCase *tc_filestore_filename = tcase_create("CertificateGroup filenames");
    tcase_add_test(tc_filestore_filename, filestore_uses_crl_issuer_in_filename);
    suite_add_tcase(s, tc_filestore_filename);
#endif

#ifdef __linux__
    TCase *tc_filestore_mode = tcase_create("CertificateGroup Filestore mode");
    tcase_add_test(tc_filestore_mode, filestore_folders_are_not_accessible_for_others);
    suite_add_tcase(s, tc_filestore_mode);
#endif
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
