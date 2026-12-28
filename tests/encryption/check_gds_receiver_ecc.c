/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Andreas Ebner)
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

/* Push Management of the GDS Receiver for every ApplicationCertificateType and
 * every SecurityPolicy of the crypto backend (OPC UA Part 12, 7.8.4 and 7.10).
 * The server has an endpoint for every SecurityPolicy of the table below. The
 * SecurityPolicies of a certificate type share the certificate and the key.
 * RsaMin and RsaSha256 start with the same certificate, which
 * SecurityPolicy#None presents as well.
 *
 * The main flow is CreateSigningRequest, a CA signs the CSR, and
 * UpdateCertificate without a PrivateKey. The server must then use the key of
 * the CSR for the SecurityPolicies of the certificate type. After a change, a
 * client connects through every SecurityPolicy of the type. The handshake
 * fails if the private key of the server does not match the certificate it
 * presents. */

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

#if defined(UA_ENABLE_ENCRYPTION_MBEDTLS)
#include <mbedtls/version.h>
#endif

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || \
    (defined(UA_ENABLE_ENCRYPTION_MBEDTLS) && MBEDTLS_VERSION_NUMBER >= 0x03000000)
#define HAS_ECC
#endif

#if defined(UA_ENABLE_ENCRYPTION_OPENSSL)
#include <openssl/opensslv.h>
#define HAS_ECC_AEAD
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
#define HAS_EDDSA
#endif
#endif

/* Not the port of another GDS test. The server sets SO_REUSEPORT. */
#define SERVER_PORT 4852
#define SERVER_URL "opc.tcp://localhost:4852"

/* The ApplicationUri of CERT_DER_DATA. The other certificates of the server
 * are created with it. */
#define SERVER_URI "urn:open62541.unconfigured.application"
#define CLIENT_URI "urn:open62541.gdsreceiver.test.client"

/******************************/
/* Certificate types and keys */
/******************************/

typedef UA_StatusCode (*ServerPolicyAdd)(UA_ServerConfig *, const UA_ByteString *,
                                         const UA_ByteString *);
typedef UA_StatusCode (*ClientPolicyCtor)(UA_SecurityPolicy *, const UA_ByteString,
                                          const UA_ByteString, const UA_Logger *);

typedef struct {
    const char *uri;
    ServerPolicyAdd addServerPolicy;
    ClientPolicyCtor clientPolicy;
} Policy;

#define MAX_POLICIES 3

/* An ApplicationCertificateType and its SecurityPolicies. The curve is the
 * ecc-curve of UA_CreateCertificate, NULL for RSA. */
typedef struct {
    const char *name;
    UA_UInt32 typeId;
    const char *curve;
    Policy policies[MAX_POLICIES];
} CertificateType;

/* The ECC SecurityPolicies of a client take the ApplicationType */
#define ECC_CLIENT_POLICY(NAME)                                              \
    static UA_StatusCode                                                     \
    client##NAME(UA_SecurityPolicy *sp, const UA_ByteString certificate,     \
                 const UA_ByteString privateKey, const UA_Logger *logger) {  \
        return UA_SecurityPolicy_##NAME(sp, UA_APPLICATIONTYPE_CLIENT,       \
                                        certificate, privateKey, logger);    \
    }

#ifdef HAS_ECC_AEAD
#define ECC_CLIENT_POLICIES(NAME)                                            \
    ECC_CLIENT_POLICY(NAME)                                                  \
    ECC_CLIENT_POLICY(NAME##AesGcm)                                          \
    ECC_CLIENT_POLICY(NAME##ChaChaPoly)
#else
#define ECC_CLIENT_POLICIES(NAME) ECC_CLIENT_POLICY(NAME)
#endif

#ifdef HAS_ECC
ECC_CLIENT_POLICIES(EccNistP256)
ECC_CLIENT_POLICIES(EccNistP384)
ECC_CLIENT_POLICIES(EccBrainpoolP256r1)
ECC_CLIENT_POLICIES(EccBrainpoolP384r1)
#endif
#ifdef HAS_EDDSA
ECC_CLIENT_POLICIES(EccCurve25519)
ECC_CLIENT_POLICIES(EccCurve448)
#endif

#define POLICY_URI(FRAGMENT) "http://opcfoundation.org/UA/SecurityPolicy#" FRAGMENT

#define RSA_POLICY(FRAGMENT, NAME)                                           \
    {POLICY_URI(FRAGMENT), UA_ServerConfig_addSecurityPolicy##NAME,          \
     UA_SecurityPolicy_##NAME}

#define ECC_POLICY(FRAGMENT, NAME)                                           \
    {POLICY_URI(FRAGMENT), UA_ServerConfig_addSecurityPolicy##NAME, client##NAME}

#ifdef HAS_ECC_AEAD
#define ECC_POLICIES(FRAGMENT, NAME)                                         \
    {ECC_POLICY(FRAGMENT, NAME),                                             \
     ECC_POLICY(FRAGMENT "_AesGcm", NAME##AesGcm),                           \
     ECC_POLICY(FRAGMENT "_ChaChaPoly", NAME##ChaChaPoly)}
#else
#define ECC_POLICIES(FRAGMENT, NAME) {ECC_POLICY(FRAGMENT, NAME)}
#endif

/* Every SecurityPolicy of the crypto backend except SecurityPolicy#None. The
 * test certificate_types fails if the server has a SecurityPolicy that is not
 * listed. */
#define TYPE(NAME, ID) #NAME, UA_NS0ID_##ID##APPLICATIONCERTIFICATETYPE

static const CertificateType types[] = {
    {TYPE(RsaSha256, RSASHA256), NULL,
     {RSA_POLICY("Basic256Sha256", Basic256Sha256),
      RSA_POLICY("Aes128_Sha256_RsaOaep", Aes128Sha256RsaOaep),
      RSA_POLICY("Aes256_Sha256_RsaPss", Aes256Sha256RsaPss)}},
    {TYPE(RsaMin, RSAMIN), NULL,
     {RSA_POLICY("Basic128Rsa15", Basic128Rsa15),
      RSA_POLICY("Basic256", Basic256)}},
#ifdef HAS_ECC
    {TYPE(EccNistP256, ECCNISTP256), "prime256v1",
     ECC_POLICIES("ECC_nistP256", EccNistP256)},
    {TYPE(EccNistP384, ECCNISTP384), "secp384r1",
     ECC_POLICIES("ECC_nistP384", EccNistP384)},
    {TYPE(EccBrainpoolP256r1, ECCBRAINPOOLP256R1), "brainpoolP256r1",
     ECC_POLICIES("ECC_brainpoolP256r1", EccBrainpoolP256r1)},
    {TYPE(EccBrainpoolP384r1, ECCBRAINPOOLP384R1), "brainpoolP384r1",
     ECC_POLICIES("ECC_brainpoolP384r1", EccBrainpoolP384r1)},
#endif
#ifdef HAS_EDDSA
    {TYPE(EccCurve25519, ECCCURVE25519), "ed25519",
     ECC_POLICIES("ECC_curve25519", EccCurve25519)},
    {TYPE(EccCurve448, ECCCURVE448), "ed448",
     ECC_POLICIES("ECC_curve448", EccCurve448)},
#endif
};

#define TYPES (sizeof(types) / sizeof(types[0]))

typedef struct {
    UA_ByteString certificate;
    UA_ByteString privateKey;
} KeyPair;

/* The keys of a certificate type, created once in main. The SecurityPolicies
 * of the server start with `server`. `update` is a self-signed replacement.
 * The client connects with `client`. Types with the same key share the client
 * certificate. */
typedef struct {
    KeyPair server;
    KeyPair update;
    KeyPair client;
} TypeKeys;

static TypeKeys keys[TYPES];

static UA_NodeId
typeIdOf(size_t i) {
    return UA_NODEID_NUMERIC(0, types[i].typeId);
}

/* TYPES if the type is not in the table */
static size_t
typeIndex(const UA_NodeId *typeId) {
    size_t i = 0;
    while(i < TYPES && (typeId->namespaceIndex != 0 ||
                        typeId->identifierType != UA_NODEIDTYPE_NUMERIC ||
                        typeId->identifier.numeric != types[i].typeId))
        i++;
    return i;
}

/* The message names the certificate type */
#define ASSERT_STATUS(i, res, expected)                                      \
    do {                                                                     \
        UA_StatusCode status_ = (res);                                       \
        ck_assert_msg(status_ == (expected), "%s: %s instead of %s",         \
                      types[i].name, UA_StatusCode_name(status_),            \
                      UA_StatusCode_name(expected));                         \
    } while(0)

static size_t
policiesSize(size_t i) {
    size_t size = 0;
    while(size < MAX_POLICIES && types[i].policies[size].uri)
        size++;
    return size;
}

/* RsaMin and RsaSha256 both take an RSA key */
static UA_Boolean
sameKey(size_t a, size_t b) {
    if(!types[a].curve || !types[b].curve)
        return types[a].curve == types[b].curve;
    return strcmp(types[a].curve, types[b].curve) == 0;
}

/* The next type of the table with another key. TYPES if all types take the
 * same key. */
static size_t
otherType(size_t i) {
    for(size_t j = 1; j < TYPES; j++) {
        size_t other = (i + j) % TYPES;
        if(!sameKey(i, other))
            return other;
    }
    return TYPES;
}

/* A self-signed certificate. A NULL curve creates an RSA key. */
static UA_StatusCode
createKeyPair(const char *subjectAltName, const char *curve, KeyPair *kp) {
    UA_String subject[2] = {UA_STRING_STATIC("C=DE"),
                            UA_STRING_STATIC("CN=open62541 GDS Receiver Test")};
    UA_String san = UA_STRING((char*)(uintptr_t)subjectAltName);
    UA_String keyType = UA_STRING_STATIC("EC");
    UA_String eccCurve = UA_STRING_NULL;
    UA_UInt16 keySize = 2048;
    UA_KeyValuePair params[2];
    UA_KeyValueMap map = {1, params};
    if(curve) {
        eccCurve = UA_STRING((char*)(uintptr_t)curve);
        params[0].key = UA_QUALIFIEDNAME(0, "key-type");
        UA_Variant_setScalar(&params[0].value, &keyType, &UA_TYPES[UA_TYPES_STRING]);
        params[1].key = UA_QUALIFIEDNAME(0, "ecc-curve");
        UA_Variant_setScalar(&params[1].value, &eccCurve, &UA_TYPES[UA_TYPES_STRING]);
        map.mapSize = 2;
    } else {
        params[0].key = UA_QUALIFIEDNAME(0, "key-size-bits");
        UA_Variant_setScalar(&params[0].value, &keySize, &UA_TYPES[UA_TYPES_UINT16]);
    }
    UA_ByteString_init(&kp->certificate);
    UA_ByteString_init(&kp->privateKey);
    return UA_CreateCertificate(UA_Log_Stdout, subject, 2, &san, 1,
                                UA_CERTIFICATEFORMAT_DER, &map, &kp->privateKey,
                                &kp->certificate);
}

static UA_StatusCode
copyKeyPair(const KeyPair *src, KeyPair *dst) {
    UA_StatusCode res = UA_ByteString_copy(&src->certificate, &dst->certificate);
    res |= UA_ByteString_copy(&src->privateKey, &dst->privateKey);
    return res;
}

static void
clearKeyPair(KeyPair *kp) {
    UA_ByteString_clear(&kp->certificate);
    UA_ByteString_clear(&kp->privateKey);
}

static void
clearKeys(void) {
    for(size_t i = 0; i < TYPES; i++) {
        clearKeyPair(&keys[i].server);
        clearKeyPair(&keys[i].update);
        clearKeyPair(&keys[i].client);
    }
}

static UA_StatusCode
createKeys(void) {
    const KeyPair rsa = {{CERT_DER_LENGTH, CERT_DER_DATA}, {KEY_DER_LENGTH, KEY_DER_DATA}};
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < TYPES && res == UA_STATUSCODE_GOOD; i++) {
        TypeKeys *k = &keys[i];
        if(types[i].curve)
            res = createKeyPair("URI:" SERVER_URI, types[i].curve, &k->server);
        else
            res = copyKeyPair(&rsa, &k->server);
        res |= createKeyPair("URI:" SERVER_URI, types[i].curve, &k->update);

        size_t same = 0;
        while(same < i && !sameKey(same, i))
            same++;
        if(same < i)
            res |= copyKeyPair(&keys[same].client, &k->client);
        else
            res |= createKeyPair("URI:" CLIENT_URI, types[i].curve, &k->client);
    }
    return res;
}

/****************/
/* Server setup */
/****************/

UA_Server *server;
UA_GDSReceiver *receiver;
UA_atomic(uintptr_t) running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static UA_SecurityPolicy *
findPolicy(UA_ServerConfig *config, const char *policyUri) {
    UA_String uri = UA_STRING((char*)(uintptr_t)policyUri);
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        if(UA_String_equal(&config->securityPolicies[i].policyUri, &uri))
            return &config->securityPolicies[i];
    }
    return NULL;
}

/* The default configuration has some SecurityPolicies already */
static void
addServerPolicies(size_t i) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_NodeId typeId = typeIdOf(i);
    for(size_t j = 0; j < policiesSize(i); j++) {
        const Policy *p = &types[i].policies[j];
        UA_SecurityPolicy *sp = findPolicy(config, p->uri);
        if(!sp) {
            UA_StatusCode res = p->addServerPolicy(config, &keys[i].server.certificate,
                                                   &keys[i].server.privateKey);
            ck_assert_msg(res == UA_STATUSCODE_GOOD, "Adding %s failed with %s",
                          p->uri, UA_StatusCode_name(res));
            sp = findPolicy(config, p->uri);
        }
        ck_assert_ptr_nonnull(sp);
        ck_assert(UA_NodeId_equal(&sp->certificateTypeId, &typeId));
    }
}

static void setup(void) {
    UA_atomic_store(&running, true);

    /* The CA that signs the CSRs of the server. UpdateCertificate verifies the
     * issuer. The self-signed client certificates are trusted as well. */
    UA_ByteString trustList[1 + TYPES];
    size_t trustListSize = 0;
    trustList[trustListSize++] =
        (UA_ByteString){CSR_CA_CERT_DER_LENGTH, CSR_CA_CERT_DER_DATA};
    for(size_t i = 0; i < TYPES; i++) {
        size_t j = 0;
        while(j < trustListSize &&
              !UA_ByteString_equal(&trustList[j], &keys[i].client.certificate))
            j++;
        if(j == trustListSize)
            trustList[trustListSize++] = keys[i].client.certificate;
    }
    UA_ByteString revocationList[1] = {
        {CSR_CA_EMPTY_CRL_DER_LENGTH, CSR_CA_EMPTY_CRL_DER_DATA}};

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    server = UA_Server_newForUnitTestWithSecurityPolicies(SERVER_PORT, &certificate,
                                                          &privateKey, trustList,
                                                          trustListSize, NULL, 0,
                                                          revocationList, 1);
    ck_assert_ptr_nonnull(server);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri = UA_STRING_ALLOC(SERVER_URI);

    for(size_t i = 0; i < TYPES; i++)
        addServerPolicies(i);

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

/***************************/
/* Certificates and checks */
/***************************/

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

/* The certificate of the type in a snapshot */
static const UA_ByteString *
typeCertificate(const UA_ByteString *certificates, const UA_NodeId *type) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        const UA_SecurityPolicy *sp = &config->securityPolicies[i];
        if(sp->policyType != UA_SECURITYPOLICYTYPE_NONE &&
           UA_NodeId_equal(&sp->certificateTypeId, type))
            return &certificates[i];
    }
    ck_abort_msg("No SecurityPolicy has the certificate type");
    return NULL;
}

/* GetEndpoints returns the certificate of the SecurityPolicy of every endpoint.
 * The certificates are a snapshot. */
static void
checkEndpointCertificates(const UA_ByteString *certificates) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_ptr_nonnull(client);
    size_t endpointsSize = 0;
    UA_EndpointDescription *endpoints = NULL;
    UA_StatusCode res =
        UA_Client_getEndpoints(client, SERVER_URL, &endpointsSize, &endpoints);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(endpointsSize, 0);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    for(size_t i = 0; i < endpointsSize; i++) {
        const UA_String *uri = &endpoints[i].securityPolicyUri;
        size_t j = 0;
        while(j < config->securityPoliciesSize &&
              !UA_String_equal(&config->securityPolicies[j].policyUri, uri))
            j++;
        ck_assert_uint_lt(j, config->securityPoliciesSize);
        ck_assert_msg(UA_ByteString_equal(&endpoints[i].serverCertificate,
                                          &certificates[j]),
                      "The endpoint of %.*s presents another certificate",
                      (int)uri->length, (const char*)uri->data);
    }
    UA_Array_delete(endpoints, endpointsSize, &UA_TYPES[UA_TYPES_ENDPOINTDESCRIPTION]);
    UA_Client_delete(client);
}

/* The certificates after the updates of the types in that order. The
 * SecurityPolicies of an updated type have its new certificate. A
 * SecurityPolicy#None has the new certificate of the first updated type whose
 * certificate it presented. All others are unchanged. Without updates, nothing
 * has changed. The endpoints present the new certificates. Deletes the
 * snapshot. */
static void
checkCertificates(UA_ByteString *before, size_t updatesSize,
                  const UA_NodeId *updateTypes,
                  const UA_ByteString *newCertificates) {
    size_t afterSize = 0;
    UA_ByteString *after = snapshotCertificates(&afterSize);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    for(size_t i = 0; i < afterSize; i++) {
        const UA_SecurityPolicy *sp = &config->securityPolicies[i];
        const UA_ByteString *expected = &before[i];
        for(size_t u = 0; u < updatesSize; u++) {
            if(sp->policyType == UA_SECURITYPOLICYTYPE_NONE) {
                if(UA_ByteString_equal(&before[i],
                                       typeCertificate(before, &updateTypes[u]))) {
                    expected = &newCertificates[u];
                    break;
                }
            } else if(UA_NodeId_equal(&sp->certificateTypeId, &updateTypes[u])) {
                expected = &newCertificates[u];
            }
        }
        ck_assert_msg(UA_ByteString_equal(&after[i], expected),
                      "Unexpected certificate of %.*s",
                      (int)sp->policyUri.length, (const char*)sp->policyUri.data);
    }
    checkEndpointCertificates(after);
    UA_Array_delete(before, afterSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Array_delete(after, afterSize, &UA_TYPES[UA_TYPES_BYTESTRING]);
}

/**********/
/* Client */
/**********/

/* A client with the client certificate of the type */
static UA_StatusCode
connectClient(size_t i, const Policy *policy) {
    const KeyPair *kp = &keys[i].client;
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_ptr_nonnull(client);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, kp->certificate, kp->privateKey,
                                         NULL, 0, NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);

    /* Add the policy if it is not in the default policy set of the client */
    UA_String uri = UA_STRING((char*)(uintptr_t)policy->uri);
    UA_Boolean found = false;
    for(size_t j = 0; j < cc->securityPoliciesSize; j++)
        found |= UA_String_equal(&cc->securityPolicies[j].policyUri, &uri);
    if(!found) {
        UA_SecurityPolicy *policies = (UA_SecurityPolicy*)
            UA_realloc(cc->securityPolicies,
                       sizeof(UA_SecurityPolicy) * (cc->securityPoliciesSize + 1));
        ck_assert_ptr_nonnull(policies);
        cc->securityPolicies = policies;
        ck_assert_uint_eq(policy->clientPolicy(&cc->securityPolicies[cc->securityPoliciesSize],
                                               kp->certificate, kp->privateKey,
                                               cc->logging), UA_STATUSCODE_GOOD);
        cc->securityPoliciesSize++;
    }
    UA_String_clear(&cc->securityPolicyUri);
    cc->securityPolicyUri = UA_STRING_ALLOC(policy->uri);
    cc->securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;

    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri = UA_STRING_ALLOC(CLIENT_URI);

    UA_StatusCode res = UA_Client_connect(client, SERVER_URL);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    return res;
}

/* Connect through every SecurityPolicy of the type */
static void
connectType(size_t i) {
    for(size_t j = 0; j < policiesSize(i); j++) {
        const Policy *p = &types[i].policies[j];
        UA_StatusCode res = connectClient(i, p);
        ck_assert_msg(res == UA_STATUSCODE_GOOD, "Connecting through %s failed with %s",
                      p->uri, UA_StatusCode_name(res));
    }
}

static void
connectAll(void) {
    for(size_t i = 0; i < TYPES; i++)
        connectType(i);
}

/***********/
/* Methods */
/***********/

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

/* CreateSigningRequest of the GDS Receiver API */
static UA_StatusCode
requestSigning(const UA_NodeId type, UA_Boolean regenerateKey, UA_ByteString *csr) {
    UA_Byte nonceData[32];
    memset(nonceData, 0x2a, sizeof(nonceData));
    UA_ByteString nonce = {sizeof(nonceData), nonceData};
    UA_ByteString_init(csr);
    return UA_GDSReceiver_createSigningRequest(receiver, UA_NODEID_NULL, type, NULL,
                                               &regenerateKey, &nonce, csr);
}

/*********/
/* Tests */
/*********/

/* The CertificateTypes are the types of the table. Each type is listed once.
 * Every SecurityPolicy of the server is in the table. */
START_TEST(certificate_types) {
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES),
        &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_NODEID]));
    ck_assert_uint_eq(value.arrayLength, TYPES);
    const UA_NodeId *ids = (const UA_NodeId*)value.data;
    for(size_t i = 0; i < TYPES; i++) {
        UA_NodeId expected = typeIdOf(i);
        size_t found = 0;
        for(size_t j = 0; j < value.arrayLength; j++) {
            if(UA_NodeId_equal(&ids[j], &expected))
                found++;
        }
        ck_assert_msg(found == 1, "%s is listed %u times", types[i].name,
                      (unsigned)found);
    }
    UA_Variant_clear(&value);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        const UA_SecurityPolicy *sp = &config->securityPolicies[i];
        if(sp->policyType == UA_SECURITYPOLICYTYPE_NONE)
            continue;
        UA_Boolean listed = false;
        for(size_t t = 0; t < TYPES; t++) {
            for(size_t j = 0; j < policiesSize(t); j++) {
                UA_String uri = UA_STRING((char*)(uintptr_t)types[t].policies[j].uri);
                listed |= UA_String_equal(&sp->policyUri, &uri);
            }
        }
        ck_assert_msg(listed, "%.*s is not in the table of the test",
                      (int)sp->policyUri.length, (const char*)sp->policyUri.data);
    }
} END_TEST

/* A certificate type without a SecurityPolicy is not a CertificateType of the
 * group. UpdateCertificate and CreateSigningRequest reject it. */
START_TEST(unsupported_types) {
    const UA_UInt32 ids[] = {
        UA_NS0ID_APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCAPPLICATIONCERTIFICATETYPE,
        UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE,
        UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCNISTP256APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCNISTP384APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCBRAINPOOLP256R1APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCBRAINPOOLP384R1APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCCURVE25519APPLICATIONCERTIFICATETYPE,
        UA_NS0ID_ECCCURVE448APPLICATIONCERTIFICATETYPE};
    size_t tested = 0;
    for(size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        UA_NodeId type = UA_NODEID_NUMERIC(0, ids[i]);
        if(typeIndex(&type) < TYPES)
            continue;
        ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL, type,
                                                           keys[0].update.certificate,
                                                           &keys[0].update.privateKey),
                          UA_STATUSCODE_BADINVALIDARGUMENT);
        UA_ByteString csr;
        ck_assert_uint_eq(requestSigning(type, false, &csr),
                          UA_STATUSCODE_BADINVALIDARGUMENT);
        UA_ByteString_clear(&csr);
        tested++;
    }
    ck_assert_uint_gt(tested, 0);
} END_TEST

/* A certificate with its private key changes only the SecurityPolicies of its
 * type. Clients connect through every SecurityPolicy of the type. */
START_TEST(update_with_private_key) {
    for(size_t i = 0; i < TYPES; i++) {
        UA_NodeId type = typeIdOf(i);
        size_t size = 0;
        UA_ByteString *before = snapshotCertificates(&size);

        /* The server need not trust its own self-signed certificate */
        ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL, type,
                                                          keys[i].update.certificate,
                                                          &keys[i].update.privateKey),
                      UA_STATUSCODE_GOOD);
        checkCertificates(before, 1, &type, &keys[i].update.certificate);
        connectType(i);
    }
} END_TEST

/* The key of the certificate must fit the certificate type (Part 12, 7.8.4).
 * Before, a P-384 certificate was installed for EccNistP256. For every type,
 * the certificates of every other key are rejected, with and without a
 * PrivateKey and also by the UpdateCertificate Method. */
START_TEST(update_wrong_key_type) {
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);

    for(size_t i = 0; i < TYPES; i++) {
        UA_NodeId type = typeIdOf(i);
        for(size_t o = 0; o < TYPES; o++) {
            if(sameKey(i, o))
                continue;
            KeyPair *other = &keys[o].update;
            ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                              type, other->certificate,
                                                              &other->privateKey),
                          UA_STATUSCODE_BADCERTIFICATEINVALID);
            ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                              type,
                                                              keys[o].server.certificate,
                                                              NULL),
                          UA_STATUSCODE_BADCERTIFICATEINVALID);
            ASSERT_STATUS(i, callUpdateCertificate(type, &other->certificate,
                                                   &other->privateKey),
                          UA_STATUSCODE_BADCERTIFICATEINVALID);
            ASSERT_STATUS(i, callUpdateCertificate(type, &keys[o].server.certificate,
                                                   NULL),
                          UA_STATUSCODE_BADCERTIFICATEINVALID);
        }
    }

    checkCertificates(before, 0, NULL, NULL);
    connectAll();
} END_TEST

/* A failed update in the SecurityPolicy changes nothing. Before, the OpenSSL
 * ECC policies cleared the certificate first and freed their context on an
 * error. The next handshake then used freed memory. */
START_TEST(failed_policy_update_keeps_policy) {
    UA_Byte garbageData[64];
    memset(garbageData, 0x30, sizeof(garbageData));
    UA_ByteString garbage = {sizeof(garbageData), garbageData};
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);

    /* Every SecurityPolicy except SecurityPolicy#None. No assertions while
     * the server is locked. */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_EventLoop *el = config->eventLoop;
    el->lock(el);
    size_t tested = 0;
    const UA_SecurityPolicy *accepted = NULL;
    const UA_SecurityPolicy *withoutContext = NULL;
    for(size_t j = 0; j < config->securityPoliciesSize; j++) {
        UA_SecurityPolicy *sp = &config->securityPolicies[j];
        size_t i = typeIndex(&sp->certificateTypeId);
        if(sp->policyType == UA_SECURITYPOLICYTYPE_NONE || i == TYPES)
            continue;
        tested++;
        size_t o = otherType(i);
        KeyPair *update = &keys[i].update;
        UA_Boolean failed = true;
        /* An undecodable certificate */
        failed &= sp->updateCertificate(sp, garbage, update->privateKey) !=
            UA_STATUSCODE_GOOD;
        /* A certificate with another key */
        if(o < TYPES)
            failed &= sp->updateCertificate(sp, keys[o].update.certificate,
                                            keys[o].update.privateKey) !=
                UA_STATUSCODE_GOOD;
        /* A valid key of the same algorithm that does not belong to the
         * certificate */
        failed &= sp->updateCertificate(sp, update->certificate,
                                        keys[i].client.privateKey) !=
            UA_STATUSCODE_GOOD;
        /* Without a key, for an unknown key */
        failed &= sp->updateCertificate(sp, update->certificate, UA_BYTESTRING_NULL) !=
            UA_STATUSCODE_GOOD;
        if(!failed && !accepted)
            accepted = sp;
        if(!sp->policyContext && !withoutContext)
            withoutContext = sp;
    }
    el->unlock(el);

    size_t policies = 0;
    for(size_t i = 0; i < TYPES; i++)
        policies += policiesSize(i);
    ck_assert_uint_eq(tested, policies);
    ck_assert_msg(!accepted, "%.*s accepted an invalid update",
                  accepted ? (int)accepted->policyUri.length : 0,
                  accepted ? (const char*)accepted->policyUri.data : "");
    ck_assert_msg(!withoutContext, "%.*s lost its context",
                  withoutContext ? (int)withoutContext->policyUri.length : 0,
                  withoutContext ? (const char*)withoutContext->policyUri.data : "");
    checkCertificates(before, 0, NULL, NULL);
    connectAll();
} END_TEST

#ifdef CAN_SIGN_CSR

static UA_ByteString
createSigningRequest(size_t i, UA_Boolean regenerateKey) {
    UA_ByteString csr;
    ASSERT_STATUS(i, requestSigning(typeIdOf(i), regenerateKey, &csr),
                  UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(csr.length, 0);
    return csr;
}

/* CreateSigningRequest, the CA signs the CSR and UpdateCertificate without a
 * PrivateKey. With a new key, the server uses the key of the CSR. Without,
 * the server keeps its key. The handshake succeeds only with the key that
 * belongs to the certificate. */
static void
signingRequestRoundtrip(size_t i, UA_Boolean regenerateKey) {
    UA_NodeId type = typeIdOf(i);
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    const UA_ByteString *oldCertificate = typeCertificate(before, &type);

    UA_ByteString csr = createSigningRequest(i, regenerateKey);
    UA_StatusCode sameKey = UA_CertificateUtils_comparePublicKeys(&csr, oldCertificate);
    ck_assert_msg((sameKey == UA_STATUSCODE_GOOD) != regenerateKey,
                  "%s: The CSR has the %s key", types[i].name,
                  regenerateKey ? "old" : "wrong");

    UA_ByteString certificate = UA_BYTESTRING_NULL;
    signCsr(&csr, &certificate);
    ASSERT_STATUS(i, UA_CertificateUtils_checkCertificateType(&certificate, &type),
                  UA_STATUSCODE_GOOD);
    ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL, type,
                                                      certificate, NULL),
                  UA_STATUSCODE_GOOD);
    checkCertificates(before, 1, &type, &certificate);
    connectType(i);
    UA_ByteString_clear(&certificate);
    UA_ByteString_clear(&csr);
}

START_TEST(signing_request_new_key) {
    for(size_t i = 0; i < TYPES; i++)
        signingRequestRoundtrip(i, true);
} END_TEST

START_TEST(signing_request_current_key) {
    for(size_t i = 0; i < TYPES; i++)
        signingRequestRoundtrip(i, false);
} END_TEST

/* A second CreateSigningRequest discards the key of the first. A certificate
 * for the first key is rejected and the server stays reachable. */
START_TEST(signing_request_discarded_key) {
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    for(size_t i = 0; i < TYPES; i++) {
        UA_ByteString csr1 = createSigningRequest(i, true);
        UA_ByteString csr2 = createSigningRequest(i, true);
        UA_ByteString certificate = UA_BYTESTRING_NULL;
        signCsr(&csr1, &certificate);
        ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL,
                                                          typeIdOf(i), certificate,
                                                          NULL),
                      UA_STATUSCODE_BADCERTIFICATEINVALID);
        UA_ByteString_clear(&certificate);
        UA_ByteString_clear(&csr2);
        UA_ByteString_clear(&csr1);
    }
    checkCertificates(before, 0, NULL, NULL);
    connectAll();
} END_TEST

/* The CreateSigningRequest Method in the admin Session. The CA signs the CSR. */
static void
callCreateSigningRequest(size_t i, UA_Boolean regenerateKey,
                         UA_ByteString *certificate) {
    UA_NodeId group = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId type = typeIdOf(i);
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
    ASSERT_STATUS(i, callServerConfigurationMethod(
                      UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
                      5, input, &out), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&out, &UA_TYPES[UA_TYPES_BYTESTRING]));
    signCsr((UA_ByteString*)out.data, certificate);
    UA_Variant_clear(&out);
}

static UA_StatusCode
callApplyChanges(void) {
    return callServerConfigurationMethod(UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
                                         0, NULL, NULL);
}

/* Keep one policy in a different certificate group while renewing the
 * default group's certificate. Bring it back with its original key after
 * staging a second renewal. ApplyChanges must detect the mismatch before
 * committing the other certificate type. */
START_TEST(apply_changes_different_policy_keys) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_EventLoop *el = config->eventLoop;
#ifdef HAS_ECC_AEAD
    UA_NodeId type = UA_NODEID_NUMERIC(0, UA_NS0ID_ECCNISTP256APPLICATIONCERTIFICATETYPE);
#else
    UA_NodeId type = UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
#endif
    UA_NodeId first = UA_NODEID_NUMERIC(0, UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE);
    size_t i = typeIndex(&type);
    ck_assert_uint_lt(i, TYPES);
    ck_assert_uint_gt(policiesSize(i), 1);
    UA_SecurityPolicy *other = findPolicy(config, types[i].policies[1].uri);
    ck_assert_ptr_nonnull(other);
    UA_NodeId group = other->certificateGroupId;
    el->lock(el);
    other->certificateGroupId = UA_NODEID_NUMERIC(1, 1234);
    el->unlock(el);

    /* A policy of the same type in another group keeps its certificate. */
    KeyPair *replacement = &keys[i].update;
    ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL, type,
                                                      replacement->certificate,
                                                      &replacement->privateKey),
                  UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&other->localCertificate, &keys[i].server.certificate));
    connectType(i);

    UA_ByteString firstCert, renewal;
    callCreateSigningRequest(typeIndex(&first), true, &firstCert);
    /* Exercise a current-key CSR and a newly generated key that the
     * other group did not receive. */
    callCreateSigningRequest(i, _i != 0, &renewal);
    ck_assert_uint_eq(callUpdateCertificate(first, &firstCert, NULL), UA_STATUSCODE_GOOD);
    ASSERT_STATUS(i, callUpdateCertificate(type, &renewal, NULL), UA_STATUSCODE_GOOD);

    el->lock(el);
    other->certificateGroupId = group;
    el->unlock(el);
    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    ck_assert_uint_eq(callApplyChanges(), UA_STATUSCODE_BADCERTIFICATEINVALID);

    /* Reject the same mismatch at staging and through the immediate API. */
    ASSERT_STATUS(i, callUpdateCertificate(type, &renewal, NULL),
                  UA_STATUSCODE_BADCERTIFICATEINVALID);
    ASSERT_STATUS(i, UA_GDSReceiver_updateCertificate(receiver, UA_NODEID_NULL, type,
                                                      renewal, NULL),
                  UA_STATUSCODE_BADCERTIFICATEINVALID);
    checkCertificates(before, 0, NULL, NULL);
    UA_ByteString_clear(&firstCert);
    UA_ByteString_clear(&renewal);
} END_TEST

/* The Methods: CreateSigningRequest, UpdateCertificate without a PrivateKey
 * and ApplyChanges. The certificates of all types are applied together. */
START_TEST(methods_with_apply_changes) {
    UA_NodeId typeIds[TYPES];
    UA_ByteString certificates[TYPES];

    size_t size = 0;
    UA_ByteString *before = snapshotCertificates(&size);
    for(size_t i = 0; i < TYPES; i++) {
        typeIds[i] = typeIdOf(i);
        callCreateSigningRequest(i, true, &certificates[i]);
    }

    for(size_t i = 0; i < TYPES; i++)
        ASSERT_STATUS(i, callUpdateCertificate(typeIds[i], &certificates[i], NULL),
                      UA_STATUSCODE_GOOD);

    /* Staged, not yet applied */
    size_t stagedSize = 0;
    UA_ByteString *staged = snapshotCertificates(&stagedSize);
    for(size_t i = 0; i < stagedSize; i++)
        ck_assert(UA_ByteString_equal(&staged[i], &before[i]));
    UA_Array_delete(staged, stagedSize, &UA_TYPES[UA_TYPES_BYTESTRING]);

    ck_assert_uint_eq(callApplyChanges(), UA_STATUSCODE_GOOD);
    checkCertificates(before, TYPES, typeIds, certificates);
    connectAll();
    for(size_t i = 0; i < TYPES; i++)
        UA_ByteString_clear(&certificates[i]);
} END_TEST

/* ApplyChanges changes all certificate types of the transaction or none. The
 * staged certificate without a PrivateKey belongs to the key of a CSR. A later
 * CSR for the current key discards that key (Part 12, 7.10.10). Then
 * ApplyChanges fails and the certificate of the other type, staged first, is
 * not applied either. Every type is the failing type once. */
START_TEST(apply_changes_failed_type_changes_nothing) {
    for(size_t i = 0; i < TYPES; i++) {
        size_t first = (i == TYPES - 1) ? 0 : TYPES - 1;
        size_t staged[2] = {first, i};
        UA_ByteString certificates[2];

        size_t size = 0;
        UA_ByteString *before = snapshotCertificates(&size);
        for(size_t j = 0; j < 2; j++) {
            callCreateSigningRequest(staged[j], true, &certificates[j]);
            ASSERT_STATUS(staged[j], callUpdateCertificate(typeIdOf(staged[j]),
                                                           &certificates[j], NULL),
                          UA_STATUSCODE_GOOD);
        }

        UA_ByteString discard = UA_BYTESTRING_NULL;
        callCreateSigningRequest(i, false, &discard);
        UA_ByteString_clear(&discard);

        ASSERT_STATUS(i, callApplyChanges(), UA_STATUSCODE_BADCERTIFICATEINVALID);
        checkCertificates(before, 0, NULL, NULL);

        /* The transaction is discarded. The key of the CSR of the first type
         * is still pending, so its certificate can be applied in a new
         * transaction. Connecting runs the server until the queued
         * ApplyChanges has completed. */
        UA_NodeId firstType = typeIdOf(first);
        before = snapshotCertificates(&size);
        ASSERT_STATUS(first, callUpdateCertificate(firstType, &certificates[0], NULL),
                      UA_STATUSCODE_GOOD);
        ASSERT_STATUS(first, callApplyChanges(), UA_STATUSCODE_GOOD);
        checkCertificates(before, 1, &firstType, &certificates[0]);
        connectType(first);

        UA_ByteString_clear(&certificates[0]);
        UA_ByteString_clear(&certificates[1]);
    }
} END_TEST

#endif /* CAN_SIGN_CSR */

static Suite *testSuite_gds_receiver_certificate_types(void) {
    Suite *s = suite_create("GDS Receiver Certificate Types");
    TCase *tc = tcase_create("Push Management");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, certificate_types);
    tcase_add_test(tc, unsupported_types);
    tcase_add_test(tc, update_with_private_key);
    tcase_add_test(tc, update_wrong_key_type);
    tcase_add_test(tc, failed_policy_update_keeps_policy);
#ifdef CAN_SIGN_CSR
    tcase_add_test(tc, signing_request_new_key);
    tcase_add_test(tc, signing_request_current_key);
    tcase_add_test(tc, signing_request_discarded_key);
    tcase_add_loop_test(tc, apply_changes_different_policy_keys, 0, 2);
    tcase_add_test(tc, methods_with_apply_changes);
    tcase_add_test(tc, apply_changes_failed_type_changes_nothing);
#endif
    suite_add_tcase(s, tc);
    return s;
}

int main(void) {
    if(createKeys() != UA_STATUSCODE_GOOD) {
        clearKeys();
        return EXIT_FAILURE;
    }
    Suite *s = testSuite_gds_receiver_certificate_types();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    clearKeys();
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
