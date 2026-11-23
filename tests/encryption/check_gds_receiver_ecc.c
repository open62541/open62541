/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

/* Push Management of the GDS Receiver with ECC application certificates (OPC
 * UA Part 12, 7.8.4 and 7.10). The server has the RSA endpoints of the default
 * configuration and endpoints for EccNistP256 and EccNistP384. With OpenSSL,
 * EccNistP256_AesGcm shares the certificate and the key of EccNistP256. With
 * OpenSSL 3, the server also has an endpoint for EccCurve25519.
 *
 * The main flow is CreateSigningRequest, a CA signs the CSR, and
 * UpdateCertificate without a PrivateKey. The server must then use the key of
 * the CSR for the SecurityPolicies of the certificate type. */

#include <open62541/server_config_default.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/plugin/securitypolicy_default.h>
#include <open62541/driver/gds_receiver.h>

#include <check.h>
#include <stdlib.h>
#include <string.h>
#include <thread_wrapper.h>
#include "test_helpers.h"
#include "certificates.h"
#include "certificates_csr_ca.h"

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
#include <openssl/evp.h>
#include <openssl/opensslv.h>
#include <openssl/x509.h>
#define CAN_SIGN_CSR
#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) && OPENSSL_VERSION_NUMBER >= 0x30000000L
#define HAS_CURVE25519
#endif
#elif defined(UA_ENABLE_ENCRYPTION_MBEDTLS)
#include <mbedtls/version.h>
#if MBEDTLS_VERSION_NUMBER >= 0x03050000
#include "crypto/mbedtls/securitypolicy_mbedtls_compat.h"
#define CAN_SIGN_CSR
#endif
#endif

/* Not the port of another GDS test. The server sets SO_REUSEPORT. */
#define SERVER_PORT 4852
#define SERVER_URL "opc.tcp://localhost:4852"

/* The ApplicationUri of CERT_DER_DATA. The ECC certificates of the server are
 * created with it. */
#define SERVER_URI "urn:open62541.unconfigured.application"

#define POLICY_P256 "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256"
#define POLICY_P256_AESGCM \
    "http://opcfoundation.org/UA/SecurityPolicy#ECC_nistP256_AesGcm"

#define TYPE(ID) UA_NODEID_NUMERIC(0, UA_NS0ID_##ID##APPLICATIONCERTIFICATETYPE)

UA_Server *server;
UA_GDSReceiver *receiver;
UA_atomic(uintptr_t) running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

/* A self-signed certificate with the ApplicationUri of the server. A NULL
 * curve creates an RSA key. */
static void
createCertificate(const char *curve, UA_ByteString *certificate,
                  UA_ByteString *privateKey) {
    UA_String subject[2] = {UA_STRING_STATIC("C=DE"),
                            UA_STRING_STATIC("CN=open62541 ECC Push Test")};
    UA_String subjectAltName = UA_STRING_STATIC("URI:" SERVER_URI);
    UA_String keyType = UA_STRING_STATIC("EC");
    UA_String eccCurve = UA_STRING((char*)(uintptr_t)curve);
    UA_UInt16 keySize = 2048;
    UA_KeyValuePair params[2];
    UA_KeyValueMap map = {1, params};
    if(curve) {
        params[0].key = UA_QUALIFIEDNAME(0, "key-type");
        UA_Variant_setScalar(&params[0].value, &keyType, &UA_TYPES[UA_TYPES_STRING]);
        params[1].key = UA_QUALIFIEDNAME(0, "ecc-curve");
        UA_Variant_setScalar(&params[1].value, &eccCurve, &UA_TYPES[UA_TYPES_STRING]);
        map.mapSize = 2;
    } else {
        params[0].key = UA_QUALIFIEDNAME(0, "key-size-bits");
        UA_Variant_setScalar(&params[0].value, &keySize, &UA_TYPES[UA_TYPES_UINT16]);
    }
    UA_ByteString_init(certificate);
    UA_ByteString_init(privateKey);
    UA_StatusCode res =
        UA_CreateCertificate(UA_Log_Stdout, subject, 2, &subjectAltName, 1,
                             UA_CERTIFICATEFORMAT_DER, &map, privateKey,
                             certificate);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

static void
addEccPolicy(UA_StatusCode (*add)(UA_ServerConfig*, const UA_ByteString*,
                                  const UA_ByteString*),
             const char *curve) {
    UA_ByteString certificate, privateKey;
    createCertificate(curve, &certificate, &privateKey);
    UA_StatusCode res = add(UA_Server_getConfig(server), &certificate, &privateKey);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&certificate);
    UA_ByteString_clear(&privateKey);
}

static void setup(void) {
    UA_atomic_store(&running, true);
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    /* The CA that signs the CSRs of the server. UpdateCertificate verifies the
     * issuer. The self-signed P-256 certificate of the ECC client is trusted
     * as well. */
    UA_ByteString trustList[2] = {
        {CSR_CA_CERT_DER_LENGTH, CSR_CA_CERT_DER_DATA},
        {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA}};
    UA_ByteString revocationList[1] = {
        {CSR_CA_EMPTY_CRL_DER_LENGTH, CSR_CA_EMPTY_CRL_DER_DATA}};
    server = UA_Server_newForUnitTestWithSecurityPolicies(SERVER_PORT, &certificate,
                                                          &privateKey, trustList, 2,
                                                          NULL, 0, revocationList, 1);
    ck_assert_ptr_nonnull(server);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri = UA_STRING_ALLOC(SERVER_URI);

    /* The ECC policies have their own certificates. The policies of a
     * certificate type share the certificate and the key. */
    UA_ByteString p256, p256Key;
    createCertificate("prime256v1", &p256, &p256Key);
    ck_assert_uint_eq(UA_ServerConfig_addSecurityPolicyEccNistP256(
                          config, &p256, &p256Key), UA_STATUSCODE_GOOD);
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    ck_assert_uint_eq(UA_ServerConfig_addSecurityPolicyEccNistP256AesGcm(
                          config, &p256, &p256Key), UA_STATUSCODE_GOOD);
#endif
    UA_ByteString_clear(&p256);
    UA_ByteString_clear(&p256Key);
    addEccPolicy(UA_ServerConfig_addSecurityPolicyEccNistP384, "secp384r1");
#ifdef HAS_CURVE25519
    addEccPolicy(UA_ServerConfig_addSecurityPolicyEccCurve25519, "ed25519");
#endif

    /* Endpoints for the new policies. Endpoints that exist already are not
     * added again. */
    ck_assert_uint_eq(UA_ServerConfig_addAllEndpoints(config), UA_STATUSCODE_GOOD);

    receiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(receiver);
    ck_assert_uint_eq(UA_Server_addDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    THREAD_CREATE(server_thread, serverloop);
}

static void teardown(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
    server = NULL;
    receiver = NULL;
}

/* Copy the certificates of all SecurityPolicies. The server is locked, so the
 * assertions are made afterwards. */
static UA_ByteString *
snapshotCertificates(size_t *size) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_EventLoop *el = config->eventLoop;
    el->lock(el);
    *size = config->securityPoliciesSize;
    UA_ByteString *certificates = (UA_ByteString*)
        UA_Array_new(*size, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_StatusCode res = (certificates) ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADOUTOFMEMORY;
    for(size_t i = 0; certificates && i < *size; i++)
        res |= UA_ByteString_copy(&config->securityPolicies[i].localCertificate,
                                  &certificates[i]);
    el->unlock(el);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    return certificates;
}

/* The SecurityPolicies of the type have the new certificate. All others are
 * unchanged. Without a new certificate, nothing has changed. Deletes the
 * snapshot. */
static void
checkCertificates(UA_ByteString *before, const UA_NodeId type,
                  const UA_ByteString *newCertificate) {
    size_t afterSize = 0;
    UA_ByteString *after = snapshotCertificates(&afterSize);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    size_t updated = 0;
    for(size_t i = 0; i < afterSize; i++) {
        UA_SecurityPolicy *sp = &config->securityPolicies[i];
        if(newCertificate && sp->policyType != UA_SECURITYPOLICYTYPE_NONE &&
           UA_NodeId_equal(&sp->certificateTypeId, &type)) {
            ck_assert(UA_ByteString_equal(&after[i], newCertificate));
            updated++;
        } else {
            ck_assert(UA_ByteString_equal(&after[i], &before[i]));
        }
    }
    if(newCertificate)
        ck_assert_uint_gt(updated, 0);
    UA_Array_delete(before, afterSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Array_delete(after, afterSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
}

typedef UA_StatusCode (*ClientPolicyCtor)(UA_SecurityPolicy *, const UA_ApplicationType,
                                          const UA_ByteString, const UA_ByteString,
                                          const UA_Logger *);

/* A client for the endpoint of the P-256 policy with the P-256 certificate of
 * certificates.h. The handshake fails if the private key of the server does
 * not match the certificate it presents. */
static UA_StatusCode
connectP256ClientWith(const char *policyUri, ClientPolicyCtor ctor) {
    UA_ByteString certificate = {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA};
    UA_ByteString privateKey = {KEY_P256_DER_LENGTH, KEY_P256_DER_DATA};

    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_ptr_nonnull(client);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         NULL, 0, NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);

    /* Add the policy if it is not in the default policy set of the client */
    UA_String uri = UA_STRING((char*)(uintptr_t)policyUri);
    UA_Boolean found = false;
    for(size_t i = 0; i < cc->securityPoliciesSize; i++)
        found |= UA_String_equal(&cc->securityPolicies[i].policyUri, &uri);
    if(!found) {
        UA_SecurityPolicy *policies = (UA_SecurityPolicy*)
            UA_realloc(cc->securityPolicies,
                       sizeof(UA_SecurityPolicy) * (cc->securityPoliciesSize + 1));
        ck_assert_ptr_nonnull(policies);
        cc->securityPolicies = policies;
        ck_assert_uint_eq(ctor(&cc->securityPolicies[cc->securityPoliciesSize],
                               UA_APPLICATIONTYPE_CLIENT, certificate, privateKey,
                               cc->logging), UA_STATUSCODE_GOOD);
        cc->securityPoliciesSize++;
    }
    cc->securityPolicyUri = UA_STRING_ALLOC(policyUri);
    cc->securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;

    /* The ApplicationUri of CERT_P256_DER_DATA */
    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");

    UA_StatusCode res = UA_Client_connect(client, SERVER_URL);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    return res;
}

/* Connect through every P-256 policy of the server */
static UA_StatusCode
connectP256Client(void) {
    UA_StatusCode res = connectP256ClientWith(POLICY_P256, UA_SecurityPolicy_EccNistP256);
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    if(res == UA_STATUSCODE_GOOD)
        res = connectP256ClientWith(POLICY_P256_AESGCM,
                                    UA_SecurityPolicy_EccNistP256AesGcm);
#endif
    return res;
}

/* The certificate of the endpoint as GetEndpoints returns it */
static void
getEndpointCertificate(const char *policyUri, UA_ByteString *certificate) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_ptr_nonnull(client);
    size_t endpointsSize = 0;
    UA_EndpointDescription *endpoints = NULL;
    UA_StatusCode res =
        UA_Client_getEndpoints(client, SERVER_URL, &endpointsSize, &endpoints);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    UA_String uri = UA_STRING((char*)(uintptr_t)policyUri);
    UA_ByteString_init(certificate);
    for(size_t i = 0; i < endpointsSize; i++) {
        if(!UA_String_equal(&endpoints[i].securityPolicyUri, &uri))
            continue;
        res = UA_ByteString_copy(&endpoints[i].serverCertificate, certificate);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        break;
    }
    ck_assert_uint_gt(certificate->length, 0);
    UA_Array_delete(endpoints, endpointsSize, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    UA_Client_delete(client);
}

/* Call a Method of the ServerConfiguration Object in the admin Session. Copies
 * the first output argument to out if out is not NULL. */
static UA_StatusCode
callServerConfigurationMethod(UA_UInt32 methodId, size_t inputSize,
                              UA_Variant *input, UA_Variant *out) {
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    request.methodId = UA_NODEID_NUMERIC(0, methodId);
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode res = result.statusCode;
    if(res == UA_STATUSCODE_GOOD && out) {
        ck_assert_uint_gt(result.outputArgumentsSize, 0);
        res = UA_Variant_copy(&result.outputArguments[0], out);
    }
    UA_CallMethodResult_clear(&result);
    return res;
}

/* The UpdateCertificate Method. Without a PrivateKey if privateKey is NULL. */
static UA_StatusCode
callUpdateCertificate(const UA_NodeId type, UA_ByteString *certificate,
                      UA_ByteString *privateKey) {
    UA_NodeId group = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId typeId = type;
    UA_String format = UA_STRING_NULL;
    UA_ByteString noKey = UA_BYTESTRING_NULL;
    if(privateKey)
        format = UA_STRING("PEM");
    else
        privateKey = &noKey;
    UA_Variant input[6];
    UA_Variant_setScalar(&input[0], &group, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], &typeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setArray(&input[3], NULL, 0, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[4], &format, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[5], privateKey, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return callServerConfigurationMethod(UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE,
                                         6, input, NULL);
}

/* The CertificateTypes are the types that an endpoint uses. Each type is
 * listed once. */
START_TEST(certificate_types) {
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES),
        &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_NODEID]));
    UA_NodeId expected[] = {
        TYPE(RSASHA256), TYPE(ECCNISTP256), TYPE(ECCNISTP384),
#ifdef HAS_CURVE25519
        TYPE(ECCCURVE25519)
#endif
    };
    size_t expectedSize = sizeof(expected) / sizeof(expected[0]);
    const UA_NodeId *types = (const UA_NodeId*)value.data;
    for(size_t i = 0; i < expectedSize; i++) {
        size_t found = 0;
        for(size_t j = 0; j < value.arrayLength; j++) {
            if(UA_NodeId_equal(&types[j], &expected[i]))
                found++;
        }
        ck_assert_uint_eq(found, 1);
    }
    UA_Variant_clear(&value);
} END_TEST

/* An ECC certificate with its private key changes only the SecurityPolicies
 * of its type. The server presents it and clients can connect. */
START_TEST(update_with_private_key) {
    UA_ByteString certificate, privateKey;
    createCertificate("prime256v1", &certificate, &privateKey);
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);

    /* The server need not trust its own self-signed certificate */
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(ECCNISTP256), certificate,
                                                       &privateKey),
                      UA_STATUSCODE_GOOD);
    checkCertificates(before, TYPE(ECCNISTP256), &certificate);

    UA_ByteString endpointCertificate;
    getEndpointCertificate(POLICY_P256, &endpointCertificate);
    ck_assert(UA_ByteString_equal(&endpointCertificate, &certificate));
    UA_ByteString_clear(&endpointCertificate);
#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    getEndpointCertificate(POLICY_P256_AESGCM, &endpointCertificate);
    ck_assert(UA_ByteString_equal(&endpointCertificate, &certificate));
    UA_ByteString_clear(&endpointCertificate);
#endif
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);

    UA_ByteString_clear(&certificate);
    UA_ByteString_clear(&privateKey);
} END_TEST

/* The key of the certificate must fit the certificate type (Part 12, 7.8.4).
 * Before, a P-384 certificate was installed for EccNistP256. */
START_TEST(update_wrong_key_type) {
    UA_ByteString p384, p384Key, bp256, bp256Key;
    createCertificate("secp384r1", &p384, &p384Key);
    createCertificate("brainpoolP256r1", &bp256, &bp256Key);
    UA_ByteString rsa = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString rsaKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_ByteString p256 = {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA};
    UA_ByteString p256Key = {KEY_P256_DER_LENGTH, KEY_P256_DER_DATA};

    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);

    /* Another curve, another curve of the same size and RSA for EccNistP256 */
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(ECCNISTP256), p384, &p384Key),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(ECCNISTP256), bp256, &bp256Key),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(ECCNISTP256), rsa, &rsaKey),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    /* ECC for RsaSha256 */
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(RSASHA256), p256, &p256Key),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    /* No endpoint uses EccBrainpoolP256r1 */
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(ECCBRAINPOOLP256R1), bp256,
                                                       &bp256Key),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    /* The UpdateCertificate Method checks the type as well */
    ck_assert_uint_eq(callUpdateCertificate(TYPE(ECCNISTP256), &p384, &p384Key),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert_uint_eq(callUpdateCertificate(TYPE(ECCNISTP384), &p256, NULL),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);

    checkCertificates(before, TYPE(ECCNISTP256), NULL);
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);

    UA_ByteString_clear(&p384);
    UA_ByteString_clear(&p384Key);
    UA_ByteString_clear(&bp256);
    UA_ByteString_clear(&bp256Key);
} END_TEST

/* A failed update in the SecurityPolicy changes nothing. Before, the OpenSSL
 * ECC policies cleared the certificate first and freed their context on an
 * error. The next handshake then used freed memory. */
START_TEST(failed_policy_update_keeps_policy) {
    UA_ByteString p384, p384Key, p256, p256Key;
    createCertificate("secp384r1", &p384, &p384Key);
    createCertificate("prime256v1", &p256, &p256Key);
    UA_ByteString wrongKey = {KEY_P256_DER_LENGTH, KEY_P256_DER_DATA};
    UA_Byte garbageData[64];
    memset(garbageData, 0x30, sizeof(garbageData));
    UA_ByteString garbage = {sizeof(garbageData), garbageData};

    /* Every SecurityPolicy of EccNistP256. No assertions while the server is
     * locked. */
    UA_NodeId type = TYPE(ECCNISTP256);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_EventLoop *el = config->eventLoop;
    el->lock(el);
    size_t tested = 0;
    UA_Boolean failed = true;
    UA_Boolean unchanged = true;
    UA_Boolean hasContext = true;
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        UA_SecurityPolicy *sp = &config->securityPolicies[i];
        if(sp->policyType == UA_SECURITYPOLICYTYPE_NONE ||
           !UA_NodeId_equal(&sp->certificateTypeId, &type))
            continue;
        tested++;
        UA_ByteString oldCertificate = UA_BYTESTRING_NULL;
        if(UA_ByteString_copy(&sp->localCertificate, &oldCertificate) !=
           UA_STATUSCODE_GOOD) {
            unchanged = false;
            break;
        }
        /* An undecodable certificate */
        failed &= sp->updateCertificate(sp, garbage, p256Key) != UA_STATUSCODE_GOOD;
        /* Another curve */
        failed &= sp->updateCertificate(sp, p384, p384Key) != UA_STATUSCODE_GOOD;
        /* A key that does not belong to the certificate */
        failed &= sp->updateCertificate(sp, p256, wrongKey) != UA_STATUSCODE_GOOD;
        /* Without a key, for an unknown key */
        failed &= sp->updateCertificate(sp, p256, UA_BYTESTRING_NULL) !=
            UA_STATUSCODE_GOOD;
        unchanged &= UA_ByteString_equal(&sp->localCertificate, &oldCertificate);
        hasContext &= (sp->policyContext != NULL);
        UA_ByteString_clear(&oldCertificate);
    }
    el->unlock(el);

#ifdef UA_ENABLE_ENCRYPTION_OPENSSL
    ck_assert_uint_eq(tested, 2); /* ECC_nistP256 and ECC_nistP256_AesGcm */
#else
    ck_assert_uint_eq(tested, 1);
#endif
    ck_assert(failed);
    ck_assert(unchanged);
    ck_assert(hasContext);
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);

    UA_ByteString_clear(&p384);
    UA_ByteString_clear(&p384Key);
    UA_ByteString_clear(&p256);
    UA_ByteString_clear(&p256Key);
} END_TEST

#ifdef CAN_SIGN_CSR

static UA_UInt32 serialNumber = 1;

/* Issue a certificate for the public key, the subject and the SubjectAltName
 * of a CSR with CSR_CA_CERT_DER */
#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_LIBRESSL)
static void
signCsr(const UA_ByteString *csr, UA_ByteString *certificate) {
    const unsigned char *p = csr->data;
    X509_REQ *req = d2i_X509_REQ(NULL, &p, (long)csr->length);
    ck_assert_ptr_nonnull(req);
    p = CSR_CA_CERT_DER_DATA;
    X509 *issuer = d2i_X509(NULL, &p, CSR_CA_CERT_DER_LENGTH);
    ck_assert_ptr_nonnull(issuer);
    p = CSR_CA_KEY_DER_DATA;
    EVP_PKEY *issuerKey = d2i_AutoPrivateKey(NULL, &p, CSR_CA_KEY_DER_LENGTH);
    ck_assert_ptr_nonnull(issuerKey);
    EVP_PKEY *subjectKey = X509_REQ_get_pubkey(req);
    ck_assert_ptr_nonnull(subjectKey);

    X509 *crt = X509_new();
    ck_assert_ptr_nonnull(crt);
    ck_assert_int_eq(X509_set_version(crt, 2), 1);
    ck_assert_int_eq(ASN1_INTEGER_set(X509_get_serialNumber(crt),
                                      (long)serialNumber++), 1);
    ck_assert_int_eq(X509_set_issuer_name(crt, X509_get_subject_name(issuer)), 1);
    ck_assert_int_eq(X509_set_subject_name(crt, X509_REQ_get_subject_name(req)), 1);
    ck_assert_ptr_nonnull(X509_gmtime_adj(X509_getm_notBefore(crt), 0));
    ck_assert_ptr_nonnull(X509_gmtime_adj(X509_getm_notAfter(crt), 60 * 60 * 24));
    ck_assert_int_eq(X509_set_pubkey(crt, subjectKey), 1);

    STACK_OF(X509_EXTENSION) *exts = X509_REQ_get_extensions(req);
    for(int i = 0; i < sk_X509_EXTENSION_num(exts); i++)
        ck_assert_int_eq(X509_add_ext(crt, sk_X509_EXTENSION_value(exts, i), -1), 1);
    sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);

    ck_assert_int_gt(X509_sign(crt, issuerKey, EVP_sha256()), 0);
    int len = i2d_X509(crt, NULL);
    ck_assert_int_gt(len, 0);
    UA_StatusCode res = UA_ByteString_allocBuffer(certificate, (size_t)len);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    unsigned char *out = certificate->data;
    ck_assert_int_eq(i2d_X509(crt, &out), len);

    X509_free(crt);
    EVP_PKEY_free(subjectKey);
    EVP_PKEY_free(issuerKey);
    X509_free(issuer);
    X509_REQ_free(req);
}
#else
#define MAX_SAN_ENTRIES 8
static void
signCsr(const UA_ByteString *csr, UA_ByteString *certificate) {
    mbedtls_x509_csr req;
    mbedtls_x509_crt issuer;
    mbedtls_pk_context issuerKey;
    mbedtls_x509write_cert crt;
    mbedtls_x509_csr_init(&req);
    mbedtls_x509_crt_init(&issuer);
    mbedtls_pk_init(&issuerKey);
    mbedtls_x509write_crt_init(&crt);

    ck_assert_int_eq(mbedtls_x509_csr_parse_der(&req, csr->data, csr->length), 0);
    ck_assert_int_eq(mbedtls_x509_crt_parse_der(&issuer, CSR_CA_CERT_DER_DATA,
                                                CSR_CA_CERT_DER_LENGTH), 0);
    ck_assert_int_eq(UA_mbedTLS_compat_parsePrivateKey(&issuerKey, CSR_CA_KEY_DER_DATA,
                                                       CSR_CA_KEY_DER_LENGTH, NULL, 0), 0);

    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &req.pk);
    mbedtls_x509write_crt_set_issuer_key(&crt, &issuerKey);
    /* The KeyUsage of an application certificate (Part 6, 6.2.2). EC keys do
     * not encrypt (RFC 5480). */
    unsigned char keyUsage = UA_mbedTLS_compat_isRsaKey(&req.pk) ?
        (MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_NON_REPUDIATION |
         MBEDTLS_X509_KU_KEY_ENCIPHERMENT | MBEDTLS_X509_KU_DATA_ENCIPHERMENT) :
        (MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_NON_REPUDIATION |
         MBEDTLS_X509_KU_KEY_AGREEMENT);
    ck_assert_int_eq(mbedtls_x509write_crt_set_key_usage(&crt, keyUsage), 0);
    char name[512];
    ck_assert_int_gt(mbedtls_x509_dn_gets(name, sizeof(name), &req.subject), 0);
    ck_assert_int_eq(mbedtls_x509write_crt_set_subject_name(&crt, name), 0);
    ck_assert_int_gt(mbedtls_x509_dn_gets(name, sizeof(name), &issuer.subject), 0);
    ck_assert_int_eq(mbedtls_x509write_crt_set_issuer_name(&crt, name), 0);
    unsigned char serial[4] = {
        (unsigned char)(serialNumber >> 24), (unsigned char)(serialNumber >> 16),
        (unsigned char)(serialNumber >> 8), (unsigned char)serialNumber};
    serialNumber++;
    ck_assert_int_eq(mbedtls_x509write_crt_set_serial_raw(&crt, serial,
                                                          sizeof(serial)), 0);
    ck_assert_int_eq(mbedtls_x509write_crt_set_validity(&crt, "20240101000000",
                                                        "20991231235959"), 0);

    mbedtls_x509_san_list san[MAX_SAN_ENTRIES];
    size_t sanSize = 0;
    for(const mbedtls_x509_sequence *cur = &req.subject_alt_names;
        cur && cur->buf.p; cur = cur->next) {
        ck_assert_uint_lt(sanSize, MAX_SAN_ENTRIES);
        ck_assert_int_eq(mbedtls_x509_parse_subject_alt_name(&cur->buf,
                                                             &san[sanSize].node), 0);
        san[sanSize].next = NULL;
        if(sanSize > 0)
            san[sanSize - 1].next = &san[sanSize];
        sanSize++;
    }
    if(sanSize > 0)
        ck_assert_int_eq(mbedtls_x509write_crt_set_subject_alternative_name(&crt, san), 0);

    unsigned char buf[4096];
    int len = UA_mbedTLS_compat_writeCertificateDer(&crt, buf, sizeof(buf));
    ck_assert_int_gt(len, 0);
    UA_StatusCode res = UA_ByteString_allocBuffer(certificate, (size_t)len);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    memcpy(certificate->data, buf + sizeof(buf) - (size_t)len, (size_t)len);

    for(size_t i = 0; i < sanSize; i++)
        mbedtls_x509_free_subject_alt_name(&san[i].node);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&issuerKey);
    mbedtls_x509_crt_free(&issuer);
    mbedtls_x509_csr_free(&req);
}
#endif

static UA_ByteString
createSigningRequest(const UA_NodeId type, UA_Boolean regenerateKey) {
    UA_Byte nonceData[32];
    memset(nonceData, 0x2a, sizeof(nonceData));
    UA_ByteString nonce = {sizeof(nonceData), nonceData};
    UA_ByteString csr = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_GDSReceiver_createSigningRequest(receiver, UA_NODEID_NULL,
                                                          type, NULL, &regenerateKey,
                                                          &nonce, &csr),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(csr.length, 0);
    return csr;
}

/* CreateSigningRequest, the CA signs the CSR and UpdateCertificate without a
 * PrivateKey. With a new key, the server uses the key of the CSR. Without,
 * the server keeps its key. */
static void
signingRequestRoundtrip(const UA_NodeId type, UA_Boolean regenerateKey) {
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    UA_ByteString oldCertificate = UA_BYTESTRING_NULL;
    for(size_t i = 0; i < size; i++) {
        UA_SecurityPolicy *sp = &UA_Server_getConfig(server)->securityPolicies[i];
        if(sp->policyType != UA_SECURITYPOLICYTYPE_NONE &&
           UA_NodeId_equal(&sp->certificateTypeId, &type)) {
            oldCertificate = before[i];
            break;
        }
    }
    ck_assert_uint_gt(oldCertificate.length, 0);

    UA_ByteString csr = createSigningRequest(type, regenerateKey);
    UA_StatusCode sameKey = UA_CertificateUtils_comparePublicKeys(&csr, &oldCertificate);
    if(regenerateKey)
        ck_assert_uint_ne(sameKey, UA_STATUSCODE_GOOD);
    else
        ck_assert_uint_eq(sameKey, UA_STATUSCODE_GOOD);

    UA_ByteString certificate = UA_BYTESTRING_NULL;
    signCsr(&csr, &certificate);
    ck_assert_uint_eq(UA_CertificateUtils_checkCertificateType(&certificate, &type),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL, type,
                                                       certificate, NULL),
                      UA_STATUSCODE_GOOD);
    checkCertificates(before, type, &certificate);
    UA_ByteString_clear(&certificate);
    UA_ByteString_clear(&csr);
}

START_TEST(signing_request_new_key_p256) {
    signingRequestRoundtrip(TYPE(ECCNISTP256), true);
    /* The handshake succeeds only with the key of the CSR */
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(signing_request_current_key_p256) {
    signingRequestRoundtrip(TYPE(ECCNISTP256), false);
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(signing_request_new_key_p384) {
    signingRequestRoundtrip(TYPE(ECCNISTP384), true);
} END_TEST

START_TEST(signing_request_current_key_p384) {
    signingRequestRoundtrip(TYPE(ECCNISTP384), false);
} END_TEST

#ifdef HAS_CURVE25519
/* EdDSA signs without a separate digest. A new key is an Ed25519 key. */
START_TEST(signing_request_new_key_curve25519) {
    signingRequestRoundtrip(TYPE(ECCCURVE25519), true);
} END_TEST

START_TEST(signing_request_current_key_curve25519) {
    signingRequestRoundtrip(TYPE(ECCCURVE25519), false);
} END_TEST
#endif

/* A second CreateSigningRequest discards the key of the first. A certificate
 * for the first key is rejected and the server stays reachable. */
START_TEST(signing_request_discarded_key) {
    UA_ByteString csr1 = createSigningRequest(TYPE(ECCNISTP256), true);
    UA_ByteString csr2 = createSigningRequest(TYPE(ECCNISTP256), true);
    UA_ByteString certificate = UA_BYTESTRING_NULL;
    signCsr(&csr1, &certificate);

    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                       TYPE(ECCNISTP256), certificate,
                                                       NULL),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    checkCertificates(before, TYPE(ECCNISTP256), NULL);
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);

    UA_ByteString_clear(&certificate);
    UA_ByteString_clear(&csr2);
    UA_ByteString_clear(&csr1);
} END_TEST

/* The Methods: CreateSigningRequest, UpdateCertificate without a PrivateKey
 * and ApplyChanges. The RSA and the ECC certificate are applied together. */
START_TEST(methods_with_apply_changes) {
    UA_NodeId group = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId types[2] = {TYPE(ECCNISTP384), TYPE(RSASHA256)};
    UA_ByteString certificates[2];
    UA_Byte nonceData[32];
    memset(nonceData, 0x2a, sizeof(nonceData));
    UA_ByteString nonce = {sizeof(nonceData), nonceData};
    UA_String subjectName = UA_STRING_NULL;
    UA_Boolean regenerateKey = true;

    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    for(size_t i = 0; i < 2; i++) {
        UA_Variant input[5];
        UA_Variant_setScalar(&input[0], &group, &UA_TYPES[UA_TYPES_NODEID]);
        UA_Variant_setScalar(&input[1], &types[i], &UA_TYPES[UA_TYPES_NODEID]);
        UA_Variant_setScalar(&input[2], &subjectName, &UA_TYPES[UA_TYPES_STRING]);
        UA_Variant_setScalar(&input[3], &regenerateKey, &UA_TYPES[UA_TYPES_BOOLEAN]);
        UA_Variant_setScalar(&input[4], &nonce, &UA_TYPES[UA_TYPES_BYTESTRING]);
        UA_Variant out;
        UA_Variant_init(&out);
        ck_assert_uint_eq(callServerConfigurationMethod(
                              UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
                              5, input, &out), UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasScalarType(&out, &UA_TYPES[UA_TYPES_BYTESTRING]));
        signCsr((UA_ByteString*)out.data, &certificates[i]);
        UA_Variant_clear(&out);
    }

    for(size_t i = 0; i < 2; i++)
        ck_assert_uint_eq(callUpdateCertificate(types[i], &certificates[i], NULL),
                          UA_STATUSCODE_GOOD);

    /* Staged, not yet applied */
    size_t stagedSize = 0;
    UA_ByteString *staged = snapshotCertificates(&stagedSize);
    for(size_t i = 0; i < stagedSize; i++)
        ck_assert(UA_ByteString_equal(&staged[i], &before[i]));
    UA_Array_delete(staged, stagedSize, &UA_TYPES[UA_TYPES_BYTESTRING]);

    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL, NULL),
                      UA_STATUSCODE_GOOD);

    size_t afterSize = 0;
    UA_ByteString *after = snapshotCertificates(&afterSize);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    for(size_t i = 0; i < afterSize; i++) {
        UA_SecurityPolicy *sp = &config->securityPolicies[i];
        if(sp->policyType == UA_SECURITYPOLICYTYPE_NONE)
            continue;
        if(UA_NodeId_equal(&sp->certificateTypeId, &types[0]))
            ck_assert(UA_ByteString_equal(&after[i], &certificates[0]));
        else if(UA_NodeId_equal(&sp->certificateTypeId, &types[1]))
            ck_assert(UA_ByteString_equal(&after[i], &certificates[1]));
        else
            ck_assert(UA_ByteString_equal(&after[i], &before[i]));
    }
    UA_Array_delete(after, afterSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(connectP256Client(), UA_STATUSCODE_GOOD);

    UA_Array_delete(before, size, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_ByteString_clear(&certificates[0]);
    UA_ByteString_clear(&certificates[1]);
} END_TEST

#endif /* CAN_SIGN_CSR */

static Suite *testSuite_gds_receiver_ecc(void) {
    Suite *s = suite_create("GDS Receiver ECC");
    TCase *tc = tcase_create("ECC Push");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, certificate_types);
    tcase_add_test(tc, update_with_private_key);
    tcase_add_test(tc, update_wrong_key_type);
    tcase_add_test(tc, failed_policy_update_keeps_policy);
#ifdef CAN_SIGN_CSR
    tcase_add_test(tc, signing_request_new_key_p256);
    tcase_add_test(tc, signing_request_current_key_p256);
    tcase_add_test(tc, signing_request_new_key_p384);
    tcase_add_test(tc, signing_request_current_key_p384);
#ifdef HAS_CURVE25519
    tcase_add_test(tc, signing_request_new_key_curve25519);
    tcase_add_test(tc, signing_request_current_key_curve25519);
#endif
    tcase_add_test(tc, signing_request_discarded_key);
    tcase_add_test(tc, methods_with_apply_changes);
#endif
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    Suite *s = testSuite_gds_receiver_ecc();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
