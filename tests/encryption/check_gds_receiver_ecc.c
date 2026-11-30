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
#include "csr_ca_sign.h"

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL)
#include <openssl/opensslv.h>
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
#define HAS_CURVE25519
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
#define POLICY_BASIC256SHA256 \
    "http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256"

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

/* The CreateSigningRequest Method in the admin Session. The CA signs the CSR. */
static void
callCreateSigningRequest(UA_NodeId type, UA_Boolean regenerateKey,
                         UA_ByteString *certificate) {
    UA_NodeId group = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_Byte nonceData[32];
    memset(nonceData, 0x2a, sizeof(nonceData));
    UA_ByteString nonce = {sizeof(nonceData), nonceData};
    UA_String subjectName = UA_STRING_NULL;
    UA_Variant input[5];
    UA_Variant_setScalar(&input[0], &group, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], &type, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], &subjectName, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[3], &regenerateKey, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_Variant_setScalar(&input[4], &nonce, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant out;
    UA_Variant_init(&out);
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
                          5, input, &out), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&out, &UA_TYPES[UA_TYPES_BYTESTRING]));
    signCsr((UA_ByteString*)out.data, certificate);
    UA_Variant_clear(&out);
}

/* The Methods: CreateSigningRequest, UpdateCertificate without a PrivateKey
 * and ApplyChanges. The RSA and the ECC certificate are applied together. */
START_TEST(methods_with_apply_changes) {
    UA_NodeId types[2] = {TYPE(ECCNISTP384), TYPE(RSASHA256)};
    UA_ByteString certificates[2];

    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    for(size_t i = 0; i < 2; i++)
        callCreateSigningRequest(types[i], true, &certificates[i]);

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

/* ApplyChanges changes all certificate types of the transaction or none. The
 * staged P-384 certificate without a PrivateKey belongs to the key of a CSR. A
 * later CSR for the current key discards that key (Part 12, 7.10.10). Then
 * ApplyChanges fails and the staged RSA certificate is not applied either. */
START_TEST(apply_changes_failed_type_changes_nothing) {
    UA_NodeId types[2] = {TYPE(RSASHA256), TYPE(ECCNISTP384)};
    UA_ByteString certificates[2];

    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    UA_ByteString rsaEndpointBefore;
    getEndpointCertificate(POLICY_BASIC256SHA256, &rsaEndpointBefore);

    /* The RSA certificate is applied first */
    for(size_t i = 0; i < 2; i++) {
        callCreateSigningRequest(types[i], true, &certificates[i]);
        ck_assert_uint_eq(callUpdateCertificate(types[i], &certificates[i], NULL),
                          UA_STATUSCODE_GOOD);
    }

    UA_ByteString discard = UA_BYTESTRING_NULL;
    callCreateSigningRequest(types[1], false, &discard);
    UA_ByteString_clear(&discard);

    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL, NULL),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
    checkCertificates(before, types[0], NULL);
    UA_ByteString rsaEndpoint;
    getEndpointCertificate(POLICY_BASIC256SHA256, &rsaEndpoint);
    ck_assert(UA_ByteString_equal(&rsaEndpoint, &rsaEndpointBefore));
    UA_ByteString_clear(&rsaEndpoint);
    UA_ByteString_clear(&rsaEndpointBefore);

    /* The transaction is discarded. The key of the RSA CSR is still pending,
     * so the RSA certificate can be applied in a new transaction. */
    ck_assert_uint_eq(callUpdateCertificate(types[0], &certificates[0], NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    getEndpointCertificate(POLICY_BASIC256SHA256, &rsaEndpoint);
    ck_assert(UA_ByteString_equal(&rsaEndpoint, &certificates[0]));
    UA_ByteString_clear(&rsaEndpoint);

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
    tcase_add_test(tc, apply_changes_failed_type_changes_nothing);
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
