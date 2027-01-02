/* This Source Code Form is subject to the terms of the Mozilla Public
* License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2024 (c) Fraunhofer IOSB (Author: Noel Graf)
 */

#include <open62541/server_config_default.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/driver/gds_receiver.h>
#include <stdlib.h>

#include "ua_server_internal.h"

#include <check.h>
#include <thread_wrapper.h>
#include "test_helpers.h"
#include "certificates.h"
#include "certificates_crl.h"
#include "certificates_push.h"

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
#include "mp_printf.h"
#define TEST_PATH_MAX 256
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

UA_Server *server;
UA_GDSReceiver *receiver;
UA_atomic(uintptr_t) running;
THREAD_HANDLE server_thread;

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static void startServerWithReceiver(void);

static void setup(void) {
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

    /* Loading of a revocation list currently unsupported */
    size_t revocationListSize = 2;
    UA_STACKARRAY(UA_ByteString, revocationList, revocationListSize);
    revocationList[0] = rootCaCrl;
    revocationList[1] = intermediateCaCrl;

    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          trustList, trustListSize, issuerList, issuerListSize,
                                                          revocationList, revocationListSize);
    ck_assert(server != NULL);

    startServerWithReceiver();
}

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
/* Same TrustList as setup, but kept in a filestore */
static void setupFilestore(void) {
    UA_atomic_store(&running, true);
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};

    char storePathDir[TEST_PATH_MAX];
    getcwd(storePathDir, TEST_PATH_MAX - 32);
    mp_snprintf(storePathDir, TEST_PATH_MAX, "%s/pki-gds-informationmodel",
                storePathDir);
    server = UA_Server_newForUnitTestWithSecurityPolicies_Filestore(4840, &certificate,
                                                                    &privateKey,
                                                                    UA_STRING(storePathDir));
    ck_assert(server != NULL);

    /* Replace the files left over from previous test cases */
    UA_ByteString cas[2] = {
        {INTERMEDIATE_CERT_DER_LENGTH, INTERMEDIATE_CERT_DER_DATA},
        {ROOT_CERT_DER_LENGTH, ROOT_CERT_DER_DATA}};
    UA_ByteString crls[2] = {
        {ROOT_EMPTY_CRL_PEM_LENGTH, ROOT_EMPTY_CRL_PEM_DATA},
        {INTERMEDIATE_EMPTY_CRL_PEM_LENGTH, INTERMEDIATE_EMPTY_CRL_PEM_DATA}};
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    trustList.trustedCertificates = cas;
    trustList.trustedCertificatesSize = 2;
    trustList.trustedCrls = crls;
    trustList.trustedCrlsSize = 2;
    trustList.issuerCertificates = cas;
    trustList.issuerCertificatesSize = 2;
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    UA_StatusCode res = certGroup->setTrustList(certGroup, &trustList);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    startServerWithReceiver();
}
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

static void startServerWithReceiver(void) {
    receiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(receiver);
    UA_StatusCode res = UA_Server_addDriver(server, &receiver->drv);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
            UA_STRING_ALLOC("urn:open62541.unconfigured.application");

#ifdef UA_ENABLE_RBAC
    /* When RBAC is enabled the GDS TrustList methods are restricted to the
     * SecurityAdmin role (see initGDSRolePermissions). This functional test
     * uses an anonymous session, so grant the SecurityAdmin role an Anonymous
     * identity-mapping rule to exercise the GDS mechanics under RBAC. */
    UA_NodeId secAdminId = UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_SECURITYADMIN);
    UA_Role secAdmin;
    UA_StatusCode roleRes = UA_Server_getRoleById(server, secAdminId, &secAdmin);
    ck_assert_uint_eq(roleRes, UA_STATUSCODE_GOOD);
    UA_IdentityMappingRuleType *rules = (UA_IdentityMappingRuleType *)
        UA_realloc(secAdmin.identityMappingRules,
                   (secAdmin.identityMappingRulesSize + 1) *
                   sizeof(UA_IdentityMappingRuleType));
    ck_assert_ptr_nonnull(rules);
    secAdmin.identityMappingRules = rules;
    UA_IdentityMappingRuleType_init(&rules[secAdmin.identityMappingRulesSize]);
    rules[secAdmin.identityMappingRulesSize].criteriaType = UA_IDENTITYCRITERIATYPE_ANONYMOUS;
    secAdmin.identityMappingRulesSize++;
    roleRes = UA_Server_updateRole(server, &secAdmin);
    UA_Role_clear(&secAdmin);
    ck_assert_uint_eq(roleRes, UA_STATUSCODE_GOOD);
#endif

    UA_Server_run_startup(server);
    THREAD_CREATE(server_thread, serverloop);
}

static UA_StatusCode
openTrustList(UA_Client *client, UA_Byte mode, UA_Variant* fileHandler) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(1, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &mode, &UA_TYPES[UA_TYPES_BYTE]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPEN);

    UA_CallRequest callOpenTrustList;
    UA_CallRequest_init(&callOpenTrustList);
    callOpenTrustList.methodsToCallSize = 1;
    callOpenTrustList.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callOpenTrustList);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(1, response.results[0].outputArgumentsSize);
        UA_Variant_copy(&response.results[0].outputArguments[0], fileHandler);
    }

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return res;
}

static UA_StatusCode
openTrustListWithMask(UA_Client *client, UA_UInt32 mask, UA_Variant* fileHandler) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(1, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &mask, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS);

    UA_CallRequest callOpenTrustListWithMask;
    UA_CallRequest_init(&callOpenTrustListWithMask);
    callOpenTrustListWithMask.methodsToCallSize = 1;
    callOpenTrustListWithMask.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callOpenTrustListWithMask);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(1, response.results[0].outputArgumentsSize);
        UA_Variant_copy(&response.results[0].outputArguments[0], fileHandler);
    }

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return res;
}

static UA_StatusCode
readTrustList(UA_Client *client, UA_UInt32 fileHandler, UA_Int32 lengthToRead, UA_Variant* data) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(2, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &fileHandler, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&inputArguments[1], &lengthToRead, &UA_TYPES[UA_TYPES_INT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_READ);

    UA_CallRequest callReadTrustList;
    UA_CallRequest_init(&callReadTrustList);
    callReadTrustList.methodsToCallSize = 1;
    callReadTrustList.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReadTrustList);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_int_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(1, response.results[0].outputArgumentsSize);

    UA_Variant_copy(&response.results[0].outputArguments[0], data);

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
setPositionTrustList(UA_Client *client, UA_UInt32 fileHandler, UA_UInt64 position) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(2, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &fileHandler, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&inputArguments[1], &position, &UA_TYPES[UA_TYPES_UINT64]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_SETPOSITION);

    UA_CallRequest callSetPosition;
    UA_CallRequest_init(&callSetPosition);
    callSetPosition.methodsToCallSize = 1;
    callSetPosition.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callSetPosition);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_int_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(0, response.results[0].outputArgumentsSize);

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
getPositionTrustList(UA_Client *client, UA_UInt32 fileHandler, UA_UInt64 *position) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(1, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &fileHandler, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_GETPOSITION);

    UA_CallRequest callGetPosition;
    UA_CallRequest_init(&callGetPosition);
    callGetPosition.methodsToCallSize = 1;
    callGetPosition.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callGetPosition);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_int_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(1, response.results[0].outputArgumentsSize);
    ck_assert(UA_Variant_hasScalarType(&response.results[0].outputArguments[0],
                                       &UA_TYPES[UA_TYPES_UINT64]));

    *position = *(UA_UInt64*)response.results[0].outputArguments[0].data;

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
writeTrustList(UA_Client *client, UA_UInt32 fileHandler, UA_ByteString data) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(2, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &fileHandler, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&inputArguments[1], &data, &UA_TYPES[UA_TYPES_BYTESTRING]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_WRITE);

    UA_CallRequest callWriteTrustList;
    UA_CallRequest_init(&callWriteTrustList);
    callWriteTrustList.methodsToCallSize = 1;
    callWriteTrustList.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callWriteTrustList);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_int_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(0, response.results[0].outputArgumentsSize);

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
closeTrustList(UA_Client *client, UA_UInt32 fileHandler) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(1, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &fileHandler, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSE);

    UA_CallRequest callCloseTrustList;
    UA_CallRequest_init(&callCloseTrustList);
    callCloseTrustList.methodsToCallSize = 1;
    callCloseTrustList.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callCloseTrustList);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_int_eq(response.results[0].statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(0, response.results[0].outputArgumentsSize);

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
closeAndUpdateTrustList(UA_Client *client, UA_UInt32 fileHandler, UA_Variant* applyRequired) {
    UA_Variant *inputArguments = (UA_Variant *) UA_calloc(1, (sizeof(UA_Variant)));
    UA_Variant_setScalar(&inputArguments[0], &fileHandler, &UA_TYPES[UA_TYPES_UINT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 1;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE);

    UA_CallRequest callCloseTrustList;
    UA_CallRequest_init(&callCloseTrustList);
    callCloseTrustList.methodsToCallSize = 1;
    callCloseTrustList.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callCloseTrustList);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(1, response.results[0].outputArgumentsSize);
        UA_Variant_copy(&response.results[0].outputArguments[0], applyRequired);
    }

    UA_free(inputArguments);
    UA_CallResponse_clear(&response);

    return res;
}

static UA_StatusCode
applyChanges(UA_Client *client) {
    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 0;
    callMethodRequest.inputArguments = NULL;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES);

    UA_CallRequest callApplyChanges;
    UA_CallRequest_init(&callApplyChanges);
    callApplyChanges.methodsToCallSize = 1;
    callApplyChanges.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callApplyChanges);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_uint_eq(0, response.results[0].outputArgumentsSize);
    UA_StatusCode res = response.results[0].statusCode;

    UA_CallResponse_clear(&response);

    return res;
}

/* Helper: create a secure client with the certificate, not yet connected */
static UA_Client *
newSecureClient(UA_ByteString certificate, UA_ByteString privateKey) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         NULL, 0,
                                         NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);

    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");

    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Aes128_Sha256_RsaOaep");
    return client;
}

/* Helper: create a secure client connected to the test server */
static UA_Client *
createSecureClient(void) {
    UA_ByteString certificate;
    certificate.length = APPLICATION_CERT_DER_LENGTH;
    certificate.data = APPLICATION_CERT_DER_DATA;

    UA_ByteString privateKey;
    privateKey.length = APPLICATION_KEY_DER_LENGTH;
    privateKey.data = APPLICATION_KEY_DER_DATA;

    UA_Client *client = newSecureClient(certificate, privateKey);
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    return client;
}

/* Helper: read and decode the TrustList opened with OpenWithMasks */
static void
readTrustListWithMask(UA_Client *client, UA_UInt32 mask,
                      UA_TrustListDataType *trustList) {
    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_StatusCode retval = openTrustListWithMask(client, mask, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;

    UA_Variant data;
    UA_Variant_init(&data);
    retval = readTrustList(client, fd, 65535, &data);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = UA_decodeBinary((UA_ByteString*)data.data, trustList,
                             &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&data);
    UA_Variant_clear(&fileHandler);
}

static void
assertMaskedList(const UA_ByteString *list, size_t listSize, UA_Boolean selected,
                 const UA_ByteString *all, size_t allSize) {
    ck_assert_uint_eq(listSize, selected ? allSize : 0);
    for(size_t i = 0; i < listSize; i++)
        ck_assert(UA_ByteString_equal(&list[i], &all[i]));
}

/* Helper: call AddCertificate on the DefaultApplicationGroup TrustList */
static UA_StatusCode
callAddCertificate(UA_Client *client, UA_ByteString *cert, UA_Boolean isTrusted) {
    UA_Variant inputArguments[2];
    UA_Variant_setScalar(&inputArguments[0], cert, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&inputArguments[1], &isTrusted, &UA_TYPES[UA_TYPES_BOOLEAN]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE);

    UA_CallRequest callReq;
    UA_CallRequest_init(&callReq);
    callReq.methodsToCallSize = 1;
    callReq.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReq);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    UA_CallResponse_clear(&response);
    return res;
}

/* Helper: call RemoveCertificate on the DefaultApplicationGroup TrustList */
static UA_StatusCode
callRemoveCertificate(UA_Client *client, UA_String *thumbprint, UA_Boolean isTrusted) {
    UA_Variant inputArguments[2];
    UA_Variant_setScalar(&inputArguments[0], thumbprint, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&inputArguments[1], &isTrusted, &UA_TYPES[UA_TYPES_BOOLEAN]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE);

    UA_CallRequest callReq;
    UA_CallRequest_init(&callReq);
    callReq.methodsToCallSize = 1;
    callReq.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReq);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    UA_CallResponse_clear(&response);
    return res;
}

/* Test: UpdateCertificate without a PrivateKey rejects a certificate that does
 * not parse, instead of staging it into the transaction */
START_TEST(update_certificate_reject_unparseable) {
    UA_Client *client = createSecureClient();

    UA_NodeId groupId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId typeId = UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
    UA_ByteString cert = UA_BYTESTRING("not a certificate");
    UA_String keyFormat = UA_STRING_NULL;
    UA_ByteString key = UA_BYTESTRING_NULL;

    UA_Variant inputArguments[6];
    UA_Variant_setScalar(&inputArguments[0], &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&inputArguments[1], &typeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&inputArguments[2], &cert, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setArray(&inputArguments[3], NULL, 0, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&inputArguments[4], &keyFormat, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&inputArguments[5], &key, &UA_TYPES[UA_TYPES_BYTESTRING]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 6;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE);

    UA_CallRequest callReq;
    UA_CallRequest_init(&callReq);
    callReq.methodsToCallSize = 1;
    callReq.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReq);
    ck_assert_uint_eq(1, response.resultsSize);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_BADCERTIFICATEINVALID);
    UA_CallResponse_clear(&response);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: SupportedPrivateKeyFormats contains only the values defined in Part 12,
 * 7.10.3: "PEM" (RFC 5958), "PFX" (PKCS #12) or "PKCS8" (PKCS #8) */
START_TEST(supported_private_key_formats) {
    UA_Client *client = createSecureClient();

    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode res = UA_Client_readValueAttribute(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS),
        &value);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_STRING]));

    /* UpdateCertificate accepts a PrivateKey. So the array is not empty. */
    ck_assert_uint_gt(value.arrayLength, 0);

    const UA_String validFormats[3] = {
        UA_STRING_STATIC("PEM"), UA_STRING_STATIC("PFX"), UA_STRING_STATIC("PKCS8")};
    const UA_String *formats = (const UA_String*)value.data;
    for(size_t i = 0; i < value.arrayLength; i++) {
        UA_Boolean valid = false;
        for(size_t j = 0; j < 3; j++)
            valid |= UA_String_equal(&formats[i], &validFormats[j]);
        ck_assert_msg(valid, "Invalid SupportedPrivateKeyFormats entry \"%.*s\"",
                      (int)formats[i].length, (const char*)formats[i].data);
    }
    UA_Variant_clear(&value);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: call UpdateCertificate on the DefaultApplicationGroup. An empty
 * PrivateKey selects the update without a new private key. */
static UA_StatusCode
callUpdateCertificateWithKey(UA_Client *client, UA_UInt32 certificateTypeId,
                             UA_ByteString *certificate, UA_String *privateKeyFormat,
                             UA_ByteString *privateKey) {
    UA_NodeId groupId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId typeId = UA_NODEID_NUMERIC(0, certificateTypeId);

    UA_Variant inputArguments[6];
    UA_Variant_setScalar(&inputArguments[0], &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&inputArguments[1], &typeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&inputArguments[2], certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setArray(&inputArguments[3], NULL, 0, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&inputArguments[4], privateKeyFormat, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&inputArguments[5], privateKey, &UA_TYPES[UA_TYPES_BYTESTRING]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 6;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE);

    UA_CallRequest callReq;
    UA_CallRequest_init(&callReq);
    callReq.methodsToCallSize = 1;
    callReq.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReq);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    UA_CallResponse_clear(&response);
    return res;
}

/* Helper: stage the current server certificate again with UpdateCertificate
 * for the given certificate type */
static UA_StatusCode
callUpdateCertificateOfType(UA_Client *client, UA_UInt32 certificateTypeId) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_String privateKeyFormat = UA_STRING("PKCS8");
    return callUpdateCertificateWithKey(client, certificateTypeId, &certificate,
                                        &privateKeyFormat, &privateKey);
}

/* Helper: stage the current server certificate again with UpdateCertificate */
static UA_StatusCode
callUpdateCertificate(UA_Client *client) {
    return callUpdateCertificateOfType(client,
                                       UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
}

/* Helper: stage the TrustList in the transaction of the client with Open,
 * Write and CloseAndUpdate */
static void
stageTrustList(UA_Client *client, const UA_TrustListDataType *trustList) {
    UA_ByteString encTrustList = UA_BYTESTRING_NULL;
    UA_StatusCode retval = UA_encodeBinary(trustList,
                                           &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                                           &encTrustList, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    UA_Variant_clear(&fileHandler);
    retval = writeTrustList(client, fd, encTrustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant applyRequiredVar;
    UA_Variant_init(&applyRequiredVar);
    retval = closeAndUpdateTrustList(client, fd, &applyRequiredVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&applyRequiredVar);
    UA_ByteString_clear(&encTrustList);
}

/* Helper: stage an empty TrustList in the transaction of the client. The CAs
 * of the client certificate are no longer trusted after ApplyChanges. */
static void
stageEmptyTrustList(UA_Client *client) {
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    stageTrustList(client, &trustList);
}

/* Helper: wait until the server has closed the SecureChannel of the client */
static UA_Boolean
secureChannelClosed(UA_Client *client) {
    UA_SecureChannelState channelState = UA_SECURECHANNELSTATE_OPEN;
    for(size_t i = 0; i < 100; i++) {
        UA_Client_run_iterate(client, 10);
        UA_Client_getState(client, &channelState, NULL, NULL);
        if(channelState == UA_SECURECHANNELSTATE_CLOSED)
            return true;
    }
    return false;
}

/* ApplyChanges re-verifies the open SecureChannels against the new TrustList.
 * The SecureChannel of a client that is no longer trusted is closed. */
START_TEST(apply_trustlist_closes_untrusted_channel) {
    UA_Client *client = createSecureClient();
    UA_Client_getConfig(client)->noReconnect = true;

    stageEmptyTrustList(client);
    UA_StatusCode retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(secureChannelClosed(client));

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Same as above, but the transaction also updates the certificate of a type
 * the SecureChannel of the client does not use (RsaMin, the client uses
 * Aes128_Sha256_RsaOaep with RsaSha256). The SecureChannel is still re-verified
 * against the new TrustList and closed. */
START_TEST(apply_trustlist_and_certificate_closes_untrusted_channel) {
    UA_Client *client = createSecureClient();
    UA_Client_getConfig(client)->noReconnect = true;

    UA_StatusCode retval =
        callUpdateCertificateOfType(client, UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    stageEmptyTrustList(client);
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(secureChannelClosed(client));

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: push a TrustList with CRL_CA_CERT_DER, the trusted certificates and
 * the CRLs, and apply it. The client of the push is no longer trusted. */
static void
pushCrlTestTrustList(const UA_ByteString *certificates, size_t certificatesSize,
                     const UA_ByteString *crls, size_t crlsSize) {
    UA_Client *client = createSecureClient();
    UA_Client_getConfig(client)->noReconnect = true;

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_ByteString ca = {CRL_CA_CERT_DER_LENGTH, CRL_CA_CERT_DER_DATA};
    UA_StatusCode retval =
        UA_Array_appendCopy((void**)&trustList.trustedCertificates,
                            &trustList.trustedCertificatesSize, &ca,
                            &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < certificatesSize; i++) {
        retval = UA_Array_appendCopy((void**)&trustList.trustedCertificates,
                                     &trustList.trustedCertificatesSize,
                                     &certificates[i], &UA_TYPES[UA_TYPES_BYTESTRING]);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    }
    trustList.trustedCrls = (UA_ByteString*)(uintptr_t)crls;
    trustList.trustedCrlsSize = crlsSize;
    stageTrustList(client, &trustList);
    UA_Array_delete(trustList.trustedCertificates, trustList.trustedCertificatesSize,
                    &UA_TYPES[UA_TYPES_BYTESTRING]);

    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(secureChannelClosed(client));
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}

/* Helper: connect with CRL_CLIENT_CERT_DER, which CRL_CA_CERT_DER issued */
static UA_StatusCode
connectCrlTestClient(void) {
    UA_ByteString certificate = {CRL_CLIENT_CERT_DER_LENGTH, CRL_CLIENT_CERT_DER_DATA};
    UA_ByteString privateKey = {CRL_CLIENT_KEY_DER_LENGTH, CRL_CLIENT_KEY_DER_DATA};
    UA_Client *client = newSecureClient(certificate, privateKey);
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    return retval;
}

/* The TrustList Methods push one CA and two CRLs with the same
 * Issuer. Only one CRL is signed by the CA. The other CRL revokes a
 * certificate of the CA that the valid CRL does not contain. The forged CRL
 * must not revoke the certificate, so the client can connect. */
START_TEST(push_forged_crl_accepts_client) {
    UA_ByteString crls[2] = {
        {CRL_CA_EMPTY_CRL_DER_LENGTH, CRL_CA_EMPTY_CRL_DER_DATA},
        {CRL_FORGED_CRL_DER_LENGTH, CRL_FORGED_CRL_DER_DATA}};
    pushCrlTestTrustList(NULL, 0, crls, 2);
    ck_assert_uint_eq(connectCrlTestClient(), UA_STATUSCODE_GOOD);
}
END_TEST

/* Same as above, with the forged CRL before the valid CRL */
START_TEST(push_forged_crl_first_accepts_client) {
    UA_ByteString crls[2] = {
        {CRL_FORGED_CRL_DER_LENGTH, CRL_FORGED_CRL_DER_DATA},
        {CRL_CA_EMPTY_CRL_DER_LENGTH, CRL_CA_EMPTY_CRL_DER_DATA}};
    pushCrlTestTrustList(NULL, 0, crls, 2);
    ck_assert_uint_eq(connectCrlTestClient(), UA_STATUSCODE_GOOD);
}
END_TEST

/* A pushed CRL that is signed by the CA revokes the client certificate */
START_TEST(push_revoking_crl_rejects_client) {
    UA_ByteString crl = {CRL_CA_REVOKING_CRL_DER_LENGTH, CRL_CA_REVOKING_CRL_DER_DATA};
    pushCrlTestTrustList(NULL, 0, &crl, 1);
    ck_assert_uint_eq(connectCrlTestClient(), UA_STATUSCODE_BADSECURITYCHECKSFAILED);
}
END_TEST

/* CloseAndUpdate validates the trusted certificates with the CRLs of the new
 * TrustList. The forged CRL does not revoke the client certificate. */
START_TEST(push_trusted_certificate_ignores_forged_crl) {
    UA_ByteString certificate = {CRL_CLIENT_CERT_DER_LENGTH, CRL_CLIENT_CERT_DER_DATA};
    UA_ByteString crls[2] = {
        {CRL_CA_EMPTY_CRL_DER_LENGTH, CRL_CA_EMPTY_CRL_DER_DATA},
        {CRL_FORGED_CRL_DER_LENGTH, CRL_FORGED_CRL_DER_DATA}};
    pushCrlTestTrustList(&certificate, 1, crls, 2);
    ck_assert_uint_eq(connectCrlTestClient(), UA_STATUSCODE_GOOD);
}
END_TEST

/* AddCertificate validates the certificate with the CRLs of the TrustList.
 * The forged CRL does not revoke the client certificate. */
START_TEST(add_certificate_ignores_forged_crl) {
    UA_Client *client = createSecureClient();

    /* Add the CA and both CRLs to the current TrustList. The certificate of
     * the client stays trusted. */
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    readTrustListWithMask(client, UA_TRUSTLISTMASKS_ALL, &trustList);
    UA_ByteString ca = {CRL_CA_CERT_DER_LENGTH, CRL_CA_CERT_DER_DATA};
    UA_ByteString crls[2] = {
        {CRL_CA_EMPTY_CRL_DER_LENGTH, CRL_CA_EMPTY_CRL_DER_DATA},
        {CRL_FORGED_CRL_DER_LENGTH, CRL_FORGED_CRL_DER_DATA}};
    UA_StatusCode retval =
        UA_Array_appendCopy((void**)&trustList.trustedCertificates,
                            &trustList.trustedCertificatesSize, &ca,
                            &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        retval = UA_Array_appendCopy((void**)&trustList.trustedCrls,
                                     &trustList.trustedCrlsSize, &crls[i],
                                     &UA_TYPES[UA_TYPES_BYTESTRING]);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    }
    stageTrustList(client, &trustList);
    UA_TrustListDataType_clear(&trustList);
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString certificate = {CRL_CLIENT_CERT_DER_LENGTH, CRL_CLIENT_CERT_DER_DATA};
    retval = callAddCertificate(client, &certificate, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: AddCertificate succeeds for a non-CA end-entity certificate */
START_TEST(add_certificate_success) {
    UA_Client *client = createSecureClient();

    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: AddCertificate rejects CA certificates */
START_TEST(add_certificate_reject_ca) {
    UA_Client *client = createSecureClient();

    UA_ByteString caCert;
    caCert.length = ROOT_CERT_DER_LENGTH;
    caCert.data = ROOT_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callAddCertificate(client, &caCert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: AddCertificate rejects isTrustedCertificate=false */
START_TEST(add_certificate_reject_issuer) {
    UA_Client *client = createSecureClient();

    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = false;
    UA_StatusCode retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: is the certificate in the TrustedCertificates of the
 * DefaultApplicationGroup? */
static UA_Boolean
isTrustedCertificate(const UA_ByteString *cert) {
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    lockServer(server);
    UA_StatusCode retval = certGroup->getTrustList(certGroup, &trustList);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Boolean found = UA_TrustListDataType_contains(&trustList, cert,
                                                     UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES);
    UA_TrustListDataType_clear(&trustList);
    return found;
}

/* Helper: verify a certificate with the DefaultApplicationGroup */
static UA_StatusCode
verifyCertificate(const UA_ByteString *cert) {
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode retval = certGroup->verifyCertificate(certGroup, cert);
    unlockServer(server);
    return retval;
}

/* Part 12 §7.8.2.6: AddCertificate rejects a certificate that does not parse
 * with Bad_CertificateInvalid. The certificate is not added to the TrustList
 * and certificates are still verified afterwards. */
START_TEST(add_certificate_reject_malformed) {
    UA_Client *client = createSecureClient();

    /* A truncated certificate does not parse */
    UA_ByteString malformed = {CERT_DER_LENGTH / 2, CERT_DER_DATA};
    UA_StatusCode retval = callAddCertificate(client, &malformed, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);
    ck_assert(!isTrustedCertificate(&malformed));

    UA_ByteString cert = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    ck_assert_uint_eq(verifyCertificate(&cert), UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.6: AddCertificate rejects a certificate whose issuer CA is not
 * in the TrustList. Building the certificate chain fails first, so the
 * StatusCode is Bad_CertificateChainIncomplete (Part 4, Table 100), not
 * Bad_CertificateUntrusted. Bad_CertificateUntrusted belongs to the Trust List
 * Check, which comes after the Build Certificate Chain step. */
/* Helper: remove the CA certificates from the TrustList of the
 * DefaultApplicationGroup. Open SecureChannels are not re-verified. */
static void
removeTrustedCas(void) {
    UA_TrustListDataType noCas;
    UA_TrustListDataType_init(&noCas);
    noCas.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES |
        UA_TRUSTLISTMASKS_ISSUERCERTIFICATES;
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode retval = certGroup->setTrustList(certGroup, &noCas);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}

START_TEST(add_certificate_reject_unknown_issuer) {
    UA_Client *client = createSecureClient();
    removeTrustedCas();

    UA_ByteString cert = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    ck_assert_uint_eq(verifyCertificate(&cert), UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);

    UA_StatusCode retval = callAddCertificate(client, &cert, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
    ck_assert(!isTrustedCertificate(&cert));

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: APPLICATION_CERT_DER followed by its issuer CAs */
static UA_ByteString
applicationCertificateChain(void) {
    UA_ByteString certs[3] = {
        {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA},
        {INTERMEDIATE_CERT_DER_LENGTH, INTERMEDIATE_CERT_DER_DATA},
        {ROOT_CERT_DER_LENGTH, ROOT_CERT_DER_DATA}};
    UA_ByteString chain;
    UA_StatusCode retval =
        UA_ByteString_allocBuffer(&chain, certs[0].length + certs[1].length +
                                  certs[2].length);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    size_t pos = 0;
    for(size_t i = 0; i < 3; i++) {
        memcpy(&chain.data[pos], certs[i].data, certs[i].length);
        pos += certs[i].length;
    }
    return chain;
}

/* Same as above, but the issuer CAs are appended to the certificate. They
 * complete the chain, which is then only untrusted. AddCertificate verifies the
 * leaf only, so the issuers must still be in the TrustList. */
START_TEST(add_certificate_reject_unknown_issuer_in_chain) {
    UA_Client *client = createSecureClient();
    removeTrustedCas();

    UA_ByteString leaf = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    UA_ByteString chain = applicationCertificateChain();
    ck_assert_uint_eq(verifyCertificate(&chain), UA_STATUSCODE_BADCERTIFICATEUNTRUSTED);

    UA_StatusCode retval = callAddCertificate(client, &chain, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
    ck_assert(!isTrustedCertificate(&chain));
    ck_assert(!isTrustedCertificate(&leaf));

    UA_ByteString_clear(&chain);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* AddCertificate adds the leaf only if the issuer CAs are appended. The CAs
 * are not added to the TrustList with it. */
START_TEST(add_certificate_chain_adds_leaf) {
    UA_Client *client = createSecureClient();

    UA_ByteString leaf = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    UA_ByteString chain = applicationCertificateChain();
    UA_StatusCode retval = callAddCertificate(client, &chain, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(isTrustedCertificate(&leaf));
    ck_assert(!isTrustedCertificate(&chain));

    UA_ByteString_clear(&chain);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: UpdateCertificate with APPLICATION_CERT_DER, which the intermediate
 * CA issued. Without withKey, the PrivateKey argument is empty. */
static UA_StatusCode
callUpdateCertificateIssuedByCa(UA_Client *client, UA_Boolean withKey) {
    UA_ByteString cert = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    UA_ByteString key = {APPLICATION_KEY_DER_LENGTH, APPLICATION_KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PEM");
    if(!withKey) {
        key = UA_BYTESTRING_NULL;
        keyFormat = UA_STRING_NULL;
    }
    return callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                        &cert, &keyFormat, &key);
}

/* Part 12 §7.10.5: UpdateCertificate accepts a certificate whose issuer CA is
 * in the TrustList */
START_TEST(update_certificate_trusted_issuer) {
    UA_Client *client = createSecureClient();

    UA_StatusCode retval = callUpdateCertificateIssuedByCa(client, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.10.5: The Server validates the new certificate with the process
 * of Part 4 and returns its StatusCode. The issuers must already be in the
 * TrustList. If the issuer CA is missing, building the certificate chain fails
 * with Bad_CertificateChainIncomplete (Part 4, Table 100) and nothing is
 * staged. This applies to the update with and without a PrivateKey. */
START_TEST(update_certificate_reject_unknown_issuer) {
    UA_Client *client = createSecureClient();
    removeTrustedCas();

    UA_StatusCode retval = callUpdateCertificateIssuedByCa(client, false);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
    retval = callUpdateCertificateIssuedByCa(client, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);

    /* No transaction was started */
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* The issuer CA is pushed with CloseAndUpdate in the same transaction before
 * UpdateCertificate. The certificate is validated with the TrustList of the
 * transaction, so the update is accepted. */
START_TEST(update_certificate_issuer_in_staged_trustlist) {
    UA_Client *client = createSecureClient();
    removeTrustedCas();

    UA_ByteString cas[2] = {
        {INTERMEDIATE_CERT_DER_LENGTH, INTERMEDIATE_CERT_DER_DATA},
        {ROOT_CERT_DER_LENGTH, ROOT_CERT_DER_DATA}};
    UA_ByteString crls[2] = {
        {ROOT_EMPTY_CRL_PEM_LENGTH, ROOT_EMPTY_CRL_PEM_DATA},
        {INTERMEDIATE_EMPTY_CRL_PEM_LENGTH, INTERMEDIATE_EMPTY_CRL_PEM_DATA}};
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    trustList.trustedCertificates = cas;
    trustList.trustedCertificatesSize = 2;
    trustList.trustedCrls = crls;
    trustList.trustedCrlsSize = 2;
    stageTrustList(client, &trustList);

    UA_StatusCode retval = callUpdateCertificateIssuedByCa(client, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* The issuer CA is removed with CloseAndUpdate in the same transaction before
 * UpdateCertificate. The certificate is validated with the TrustList of the
 * transaction, so the update is rejected although the CA is still trusted. */
START_TEST(update_certificate_issuer_removed_in_staged_trustlist) {
    UA_Client *client = createSecureClient();

    stageEmptyTrustList(client);
    UA_StatusCode retval = callUpdateCertificateIssuedByCa(client, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* UpdateCertificate stages the leaf only if the issuer CAs are appended. After
 * ApplyChanges, the endpoints use the leaf. */
START_TEST(update_certificate_chain_stages_leaf) {
    UA_Client *client = createSecureClient();
    UA_Client_getConfig(client)->noReconnect = true;

    UA_ByteString leaf = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    UA_ByteString chain = applicationCertificateChain();
    UA_ByteString key = {APPLICATION_KEY_DER_LENGTH, APPLICATION_KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PEM");
    UA_StatusCode retval =
        callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                     &chain, &keyFormat, &key);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Assert after unlocking. A failed assertion leaves the test, and the
     * teardown would wait for the server thread forever. */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    size_t leafEndpoints = 0;
    size_t chainEndpoints = 0;
    lockServer(server);
    for(size_t i = 0; i < config->endpointsSize; i++) {
        if(UA_ByteString_equal(&config->endpoints[i].serverCertificate, &leaf))
            leafEndpoints++;
        if(UA_ByteString_equal(&config->endpoints[i].serverCertificate, &chain))
            chainEndpoints++;
    }
    unlockServer(server);
    ck_assert_uint_gt(leafEndpoints, 0);
    ck_assert_uint_eq(chainEndpoints, 0);

    UA_ByteString_clear(&chain);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* A truncated certificate is invalid, also if a PrivateKey is provided */
START_TEST(update_certificate_reject_truncated) {
    UA_Client *client = createSecureClient();

    UA_ByteString cert = {CERT_DER_LENGTH / 2, CERT_DER_DATA};
    UA_ByteString key = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PKCS8");
    UA_StatusCode retval =
        callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                     &cert, &keyFormat, &key);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: trust PUSH_CA_CERT_DER, the issuer of the PUSH_*_APP_CERT_DER
 * certificates */
static void
trustPushCa(void) {
    UA_ByteString ca = {PUSH_CA_CERT_DER_LENGTH, PUSH_CA_CERT_DER_DATA};
    UA_ByteString crl = {PUSH_CA_CRL_DER_LENGTH, PUSH_CA_CRL_DER_DATA};
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES |
        UA_TRUSTLISTMASKS_TRUSTEDCRLS;
    trustList.trustedCertificates = &ca;
    trustList.trustedCertificatesSize = 1;
    trustList.trustedCrls = &crl;
    trustList.trustedCrlsSize = 1;
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode retval = certGroup->addToTrustList(certGroup, &trustList);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
}

/* Helper: call UpdateCertificate with a PUSH_*_APP_CERT_DER certificate and
 * its private key */
static UA_StatusCode
callUpdateCertificateWithPushKey(UA_Client *client, UA_ByteString certificate) {
    UA_ByteString key = {PUSH_APP_KEY_DER_LENGTH, PUSH_APP_KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PKCS8");
    return callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                        &certificate, &keyFormat, &key);
}

/* A certificate with changed bytes is invalid, also if a PrivateKey is
 * provided (Part 12, 7.10.5). The certificate is verified before the
 * PrivateKey is checked against it. A changed public key does not match the
 * PrivateKey, but the certificate is invalid and not the PrivateKey. */
START_TEST(update_certificate_reject_corrupted) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert;
    UA_ByteString original = {PUSH_APP_CERT_DER_LENGTH, PUSH_APP_CERT_DER_DATA};
    ck_assert_uint_eq(UA_ByteString_copy(&original, &cert), UA_STATUSCODE_GOOD);

    /* The signature at the end of the certificate */
    cert.data[cert.length - 1] ^= 0xff;
    UA_StatusCode retval = callUpdateCertificateWithPushKey(client, cert);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    /* The tag of the TBSCertificate. The length of the certificate is kept. */
    cert.data[cert.length - 1] ^= 0xff;
    ck_assert_uint_eq(cert.data[4], 0x30);
    cert.data[4] = 0x31;
    retval = callUpdateCertificateWithPushKey(client, cert);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    /* A byte in the middle of the RSA-2048 modulus. The certificate still
     * parses, but the signature of the issuer does not match. */
    cert.data[4] = 0x30;
    static const UA_Byte rsaPublicKey[] = /* SEQUENCE { INTEGER (257 bytes) */
        {0x30, 0x82, 0x01, 0x0a, 0x02, 0x82, 0x01, 0x01, 0x00};
    size_t modulus = 0;
    for(size_t i = 0; i + sizeof(rsaPublicKey) <= cert.length; i++) {
        if(memcmp(&cert.data[i], rsaPublicKey, sizeof(rsaPublicKey)) == 0) {
            modulus = i + sizeof(rsaPublicKey);
            break;
        }
    }
    ck_assert_uint_gt(modulus, 0);
    cert.data[modulus + 128] ^= 0xff;
    size_t keySize = 0;
    ck_assert_uint_eq(UA_CertificateUtils_getKeySize(&cert, &keySize),
                      UA_STATUSCODE_GOOD);
    retval = callUpdateCertificateWithPushKey(client, cert);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    /* No transaction was started */
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTHINGTODO);

    UA_ByteString_clear(&cert);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.10.5: Bad_NotSupported is for a PrivateKey that is invalid by
 * itself. A valid PrivateKey of another key pair does not belong to the valid
 * certificate. This returns Bad_CertificateInvalid. */
START_TEST(update_certificate_reject_mismatched_key) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert = {PUSH_APP_CERT_DER_LENGTH, PUSH_APP_CERT_DER_DATA};
    UA_ByteString wrongKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PKCS8");
    UA_StatusCode retval =
        callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                     &cert, &keyFormat, &wrongKey);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEINVALID);

    /* No transaction was started */
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: append "name: StatusCode" to a list of unexpected results. A test
 * checks all cases first and then reports every unexpected result at once. */
static void
appendUnexpected(char *list, size_t listSize, const char *name,
                 UA_StatusCode res) {
    const char *parts[4] = {list[0] != '\0' ? ", " : "", name, ": ",
                            UA_StatusCode_name(res)};
    for(size_t i = 0; i < 4; i++)
        strncat(list, parts[i], listSize - strlen(list) - 1);
}

/* Part 12 §7.10.5: Bad_NotSupported if the format of the PrivateKey is not
 * supported. The PrivateKey matches the certificate. SupportedPrivateKeyFormats
 * contains "PEM" and "PKCS8" only. */
START_TEST(update_certificate_reject_unsupported_key_format) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert = {PUSH_APP_CERT_DER_LENGTH, PUSH_APP_CERT_DER_DATA};
    UA_ByteString key = {PUSH_APP_KEY_DER_LENGTH, PUSH_APP_KEY_DER_DATA};
    /* PFX is defined in Part 12, 7.10.3, but not supported. A PrivateKey
     * without a PrivateKeyFormat has no supported format. */
    const char *formats[3] = {"PFX", "DER", ""};
    char unexpected[512] = "";
    for(size_t i = 0; i < 3; i++) {
        UA_String format = {strlen(formats[i]), (UA_Byte*)(uintptr_t)formats[i]};
        UA_StatusCode retval =
            callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                         &cert, &format, &key);
        if(retval != UA_STATUSCODE_BADNOTSUPPORTED)
            appendUnexpected(unexpected, sizeof(unexpected),
                             formats[i][0] != '\0' ? formats[i] : "(empty)", retval);
    }
    ck_assert_msg(unexpected[0] == '\0',
                  "Expected BadNotSupported for the PrivateKeyFormats: %s", unexpected);

    /* No transaction was started */
    ck_assert_uint_eq(applyChanges(client), UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: move *pos from the header of the DER element with the expected tag to
 * its content. Returns the length of the content. Only tags of one byte and
 * lengths of up to two bytes are used in the test keys. */
static size_t
derEnter(const UA_ByteString *der, size_t *pos, UA_Byte tag) {
    ck_assert_uint_lt(*pos + 1, der->length);
    ck_assert_uint_eq(der->data[*pos], tag);
    size_t length = der->data[*pos + 1];
    size_t header = 2;
    if(length & 0x80) {
        size_t lengthBytes = length & 0x7f;
        ck_assert_uint_ge(lengthBytes, 1);
        ck_assert_uint_le(lengthBytes, 2);
        ck_assert_uint_le(*pos + 2 + lengthBytes, der->length);
        length = 0;
        for(size_t i = 0; i < lengthBytes; i++)
            length = (length << 8) | der->data[*pos + 2 + i];
        header += lengthBytes;
    }
    *pos += header;
    ck_assert_uint_le(*pos + length, der->length);
    return length;
}

/* Positions in a PKCS #8 PrivateKeyInfo with an RSA key (RFC 5958, 2 and
 * RFC 8017, A.1.2). The INTEGERs of the RSAPrivateKey are version, n, e, d, p,
 * q, dP, dQ and qInv. */
#define RSA_KEY_INTEGERS 9
typedef struct {
    size_t algorithmOid;       /* Content of the OID of the privateKeyAlgorithm */
    size_t algorithmOidLength;
    size_t rsaPrivateKey;      /* Header of the RSAPrivateKey SEQUENCE */
    size_t integer[RSA_KEY_INTEGERS];       /* Content of the INTEGERs */
    size_t integerLength[RSA_KEY_INTEGERS];
} RsaKeyLayout;

static const char *rsaKeyIntegerNames[RSA_KEY_INTEGERS] =
    {"version", "n", "e", "d", "p", "q", "dP", "dQ", "qInv"};

static RsaKeyLayout
parseRsaKeyLayout(const UA_ByteString *key) {
    RsaKeyLayout layout;
    memset(&layout, 0, sizeof(layout));
    size_t pos = 0;
    derEnter(key, &pos, 0x30);                  /* PrivateKeyInfo */
    pos += derEnter(key, &pos, 0x02);           /* version */
    derEnter(key, &pos, 0x30);                  /* privateKeyAlgorithm */
    layout.algorithmOidLength = derEnter(key, &pos, 0x06);
    layout.algorithmOid = pos;
    pos += layout.algorithmOidLength;
    derEnter(key, &pos, 0x05);                  /* parameters (NULL) */
    derEnter(key, &pos, 0x04);                  /* privateKey */
    layout.rsaPrivateKey = pos;
    derEnter(key, &pos, 0x30);                  /* RSAPrivateKey */
    for(size_t i = 0; i < RSA_KEY_INTEGERS; i++) {
        layout.integerLength[i] = derEnter(key, &pos, 0x02);
        layout.integer[i] = pos;
        pos += layout.integerLength[i];
    }
    ck_assert_uint_eq(pos, key->length);
    return layout;
}

/* Part 12 §7.10.5: Bad_NotSupported if the PrivateKey is invalid. A PrivateKey
 * with changed bytes in its DER structure does not decode. The certificate is
 * valid and the unchanged PrivateKey matches it. */
START_TEST(update_certificate_reject_undecodable_key) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert = {PUSH_APP_CERT_DER_LENGTH, PUSH_APP_CERT_DER_DATA};
    UA_ByteString original = {PUSH_APP_KEY_DER_LENGTH, PUSH_APP_KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PKCS8");
    RsaKeyLayout layout = parseRsaKeyLayout(&original);

    /* rsaEncryption (1.2.840.113549.1.1.1) becomes sha256WithRSAEncryption
     * (1.2.840.113549.1.1.11), which is not a key algorithm */
    size_t oidEnd = layout.algorithmOid + layout.algorithmOidLength - 1;
    ck_assert_uint_eq(original.data[oidEnd], 0x01);
    struct {
        const char *name;
        size_t offset;
        UA_Byte value;
    } changes[3] = {
        {"PrivateKeyInfo tag", 0, 0x31},
        {"privateKeyAlgorithm OID", oidEnd, 0x0b},
        {"RSAPrivateKey tag", layout.rsaPrivateKey, 0x31}};
    char unexpected[512] = "";
    for(size_t i = 0; i < 3; i++) {
        UA_ByteString key;
        ck_assert_uint_eq(UA_ByteString_copy(&original, &key), UA_STATUSCODE_GOOD);
        ck_assert_uint_ne(key.data[changes[i].offset], changes[i].value);
        key.data[changes[i].offset] = changes[i].value;
        UA_StatusCode retval =
            callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                         &cert, &keyFormat, &key);
        UA_ByteString_clear(&key);
        if(retval != UA_STATUSCODE_BADNOTSUPPORTED)
            appendUnexpected(unexpected, sizeof(unexpected), changes[i].name, retval);
    }

    /* The last byte of qInv is missing */
    UA_ByteString truncated = {original.length - 1, original.data};
    UA_StatusCode retval =
        callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                     &cert, &keyFormat, &truncated);
    if(retval != UA_STATUSCODE_BADNOTSUPPORTED)
        appendUnexpected(unexpected, sizeof(unexpected), "truncated key", retval);
    ck_assert_msg(unexpected[0] == '\0',
                  "Expected BadNotSupported for the changed keys: %s", unexpected);

    /* No transaction was started */
    ck_assert_uint_eq(applyChanges(client), UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.10.5: Bad_NotSupported if the PrivateKey is invalid. A changed
 * byte in an INTEGER of the RSAPrivateKey keeps the PrivateKey decodable. But
 * the INTEGERs no longer form a key pair.
 *
 * A change in d, p, q, dP, dQ or qInv keeps n and e. So the public key of the
 * PrivateKey still matches the certificate. Such a PrivateKey can even produce
 * valid signatures with OpenSSL: the CRT path does not use d, and a wrong CRT
 * result is computed again with d. Only a consistency check of the PrivateKey
 * finds the change.
 *
 * A change in n or e changes the public key of the PrivateKey. The PrivateKey is
 * checked by itself before it is compared with the certificate. So this is an
 * invalid PrivateKey and not a valid PrivateKey of another key pair
 * (update_certificate_reject_mismatched_key). */
START_TEST(update_certificate_reject_inconsistent_key) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert = {PUSH_APP_CERT_DER_LENGTH, PUSH_APP_CERT_DER_DATA};
    UA_ByteString original = {PUSH_APP_KEY_DER_LENGTH, PUSH_APP_KEY_DER_DATA};
    UA_String keyFormat = UA_STRING("PKCS8");
    RsaKeyLayout layout = parseRsaKeyLayout(&original);

    /* Change the middle byte of each INTEGER except the version */
    char unexpected[512] = "";
    for(size_t i = 1; i < RSA_KEY_INTEGERS; i++) {
        UA_ByteString key;
        ck_assert_uint_eq(UA_ByteString_copy(&original, &key), UA_STATUSCODE_GOOD);
        key.data[layout.integer[i] + layout.integerLength[i] / 2] ^= 0xff;
        UA_StatusCode retval =
            callUpdateCertificateWithKey(client, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE,
                                         &cert, &keyFormat, &key);
        UA_ByteString_clear(&key);
        if(retval != UA_STATUSCODE_BADNOTSUPPORTED)
            appendUnexpected(unexpected, sizeof(unexpected), rsaKeyIntegerNames[i],
                             retval);
    }
    ck_assert_msg(unexpected[0] == '\0',
                  "Expected BadNotSupported for a changed byte in: %s", unexpected);

    /* No transaction was started */
    ck_assert_uint_eq(applyChanges(client), UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.10.5: Suppressible errors are ignored. The validity period is
 * suppressible (Part 4, 6.1.3). */
START_TEST(update_certificate_accept_expired) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert = {PUSH_EXPIRED_APP_CERT_DER_LENGTH, PUSH_EXPIRED_APP_CERT_DER_DATA};
    UA_StatusCode retval = callUpdateCertificateWithPushKey(client, cert);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.10.5: Suppressible errors are ignored. The host name is
 * suppressible (Part 4, 6.1.3). */
START_TEST(update_certificate_accept_invalid_hostname) {
    UA_Client *client = createSecureClient();
    trustPushCa();

    UA_ByteString cert = {PUSH_HOSTNAME_APP_CERT_DER_LENGTH, PUSH_HOSTNAME_APP_CERT_DER_DATA};
    UA_StatusCode retval = callUpdateCertificateWithPushKey(client, cert);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.6: AddCertificate rejects a certificate that is in the CRL of
 * its issuer CA with Bad_CertificateRevoked */
START_TEST(add_certificate_reject_revoked) {
    UA_Client *client = createSecureClient();

    /* Add the CRL of the intermediate CA that revokes the certificate */
    UA_ByteString revokingCrl = {INTERMEDIATE_CRL_PEM_LENGTH, INTERMEDIATE_CRL_PEM_DATA};
    UA_TrustListDataType crls;
    UA_TrustListDataType_init(&crls);
    crls.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCRLS;
    crls.trustedCrls = &revokingCrl;
    crls.trustedCrlsSize = 1;
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode retval = certGroup->addToTrustList(certGroup, &crls);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString cert = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    ck_assert_uint_eq(verifyCertificate(&cert), UA_STATUSCODE_BADCERTIFICATEREVOKED);

    retval = callAddCertificate(client, &cert, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCERTIFICATEREVOKED);
    ck_assert(!isTrustedCertificate(&cert));

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.6: AddCertificate returns Bad_NotWritable while the
 * TrustList is open for reading */
START_TEST(add_certificate_reject_while_open_read) {
    UA_Client *client = createSecureClient();

    /* Open the TrustList for reading */
    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = 0x01; /* Read */
    UA_StatusCode retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Try to add — should fail because the list is open */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTWRITABLE);

    /* Close the TrustList */
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_clear(&fileHandler);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.6: AddCertificate returns Bad_InvalidState while the
 * TrustList is open for writing and CloseAndUpdate has not been called */
START_TEST(add_certificate_reject_while_open_write) {
    UA_Client *client = createSecureClient();

    /* Open the TrustList for writing */
    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    UA_StatusCode retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Try to add — should fail because the list is open */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDSTATE);

    /* Close without changes ends the transaction. The certificate can be
     * added afterwards. */
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_clear(&fileHandler);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: RemoveCertificate succeeds for a previously added certificate */
START_TEST(remove_certificate_success) {
    UA_Client *client = createSecureClient();

    /* First add the certificate */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Compute the thumbprint of the certificate we just added */
    UA_String thumbprint = UA_STRING_NULL;
    thumbprint.length = 40; /* SHA1 = 20 bytes = 40 hex chars */
    thumbprint.data = (UA_Byte*)UA_malloc(thumbprint.length);
    ck_assert(thumbprint.data != NULL);
    retval = UA_CertificateUtils_getThumbprint(&cert, &thumbprint);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Remove the certificate by thumbprint */
    retval = callRemoveCertificate(client, &thumbprint, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_String_clear(&thumbprint);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: RemoveCertificate fails for a non-existent thumbprint */
START_TEST(remove_certificate_not_found) {
    UA_Client *client = createSecureClient();

    UA_String bogusThumbprint = UA_STRING("0000000000000000000000000000000000000000");
    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callRemoveCertificate(client, &bogusThumbprint, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.7: RemoveCertificate returns Bad_NotWritable while the
 * TrustList is open for reading */
START_TEST(remove_certificate_reject_while_open_read) {
    UA_Client *client = createSecureClient();

    /* First add a certificate so there's something to try removing */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Compute its thumbprint */
    UA_String thumbprint = UA_STRING_NULL;
    thumbprint.length = 40;
    thumbprint.data = (UA_Byte*)UA_malloc(thumbprint.length);
    ck_assert(thumbprint.data != NULL);
    retval = UA_CertificateUtils_getThumbprint(&cert, &thumbprint);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Open the TrustList for reading */
    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = 0x01; /* Read */
    retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Try to remove — should fail because the list is open */
    retval = callRemoveCertificate(client, &thumbprint, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTWRITABLE);

    /* Close the TrustList */
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_clear(&fileHandler);
    UA_String_clear(&thumbprint);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.7: RemoveCertificate returns Bad_InvalidState while the
 * TrustList is open for writing and CloseAndUpdate has not been called */
START_TEST(remove_certificate_reject_while_open_write) {
    UA_Client *client = createSecureClient();

    /* First add a certificate so there's something to try removing */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Compute its thumbprint */
    UA_String thumbprint = UA_STRING_NULL;
    thumbprint.length = 40;
    thumbprint.data = (UA_Byte*)UA_malloc(thumbprint.length);
    ck_assert(thumbprint.data != NULL);
    retval = UA_CertificateUtils_getThumbprint(&cert, &thumbprint);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Open the TrustList for writing */
    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Try to remove — should fail because the list is open */
    retval = callRemoveCertificate(client, &thumbprint, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDSTATE);

    /* Close without changes ends the transaction. The certificate can be
     * removed afterwards. */
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = callRemoveCertificate(client, &thumbprint, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_clear(&fileHandler);
    UA_String_clear(&thumbprint);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

static UA_StatusCode
failingGetTrustList(UA_CertificateGroup *certGroup,
                    UA_TrustListDataType *trustList) {
    return UA_STATUSCODE_BADINTERNALERROR;
}

/* Test: A failed RemoveCertificate leaves no transaction behind */
START_TEST(remove_certificate_failure_clears_transaction) {
    UA_Client *client = createSecureClient();

    /* Copying the TrustList into the transaction fails */
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode (*getTrustList)(UA_CertificateGroup *, UA_TrustListDataType *) =
        certGroup->getTrustList;
    certGroup->getTrustList = failingGetTrustList;
    unlockServer(server);

    UA_String thumbprint = UA_STRING("0000000000000000000000000000000000000000");
    UA_StatusCode retval = callRemoveCertificate(client, &thumbprint, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINTERNALERROR);

    lockServer(server);
    certGroup->getTrustList = getTrustList;
    unlockServer(server);

    /* No transaction is pending, so the TrustList can be changed again */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;
    retval = callAddCertificate(client, &cert, true);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: RemoveCertificate with IsTrustedCertificate=false removes the CRLs of
 * the issuer CA from the issuer CRLs */
START_TEST(remove_issuer_certificate_removes_issuer_crls) {
    UA_Client *client = createSecureClient();

    /* The default configuration puts all CRLs into the TrustedCrls. Move the
     * CRL of the intermediate CA to the IssuerCrls. */
    UA_ByteString intermediateCa = {INTERMEDIATE_CERT_DER_LENGTH,
                                    INTERMEDIATE_CERT_DER_DATA};
    UA_ByteString intermediateCaCrl = {INTERMEDIATE_EMPTY_CRL_PEM_LENGTH,
                                       INTERMEDIATE_EMPTY_CRL_PEM_DATA};
    UA_TrustListDataType trustedCrls;
    UA_TrustListDataType_init(&trustedCrls);
    trustedCrls.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCRLS;
    trustedCrls.trustedCrls = &intermediateCaCrl;
    trustedCrls.trustedCrlsSize = 1;
    UA_TrustListDataType issuerCrls;
    UA_TrustListDataType_init(&issuerCrls);
    issuerCrls.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCRLS;
    issuerCrls.issuerCrls = &intermediateCaCrl;
    issuerCrls.issuerCrlsSize = 1;
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode retval = certGroup->removeFromTrustList(certGroup, &trustedCrls);
    if(retval == UA_STATUSCODE_GOOD)
        retval = certGroup->addToTrustList(certGroup, &issuerCrls);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Byte thumbprintBuf[40]; /* SHA1 = 20 bytes = 40 hex chars */
    UA_String thumbprint = {sizeof(thumbprintBuf), thumbprintBuf};
    retval = UA_CertificateUtils_getThumbprint(&intermediateCa, &thumbprint);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = callRemoveCertificate(client, &thumbprint, false);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    lockServer(server);
    retval = certGroup->getTrustList(certGroup, &trustList);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* The CA and its CRL are removed from the issuer lists */
    ck_assert(!UA_TrustListDataType_contains(&trustList, &intermediateCa,
                                             UA_TRUSTLISTMASKS_ISSUERCERTIFICATES));
    ck_assert(!UA_TrustListDataType_contains(&trustList, &intermediateCaCrl,
                                             UA_TRUSTLISTMASKS_ISSUERCRLS));

    /* The trusted lists are not changed */
    ck_assert(UA_TrustListDataType_contains(&trustList, &intermediateCa,
                                            UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES));

    UA_TrustListDataType_clear(&trustList);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(rw_trustlist) {
    /* Load certificate and private key */
    UA_ByteString certificate;
    certificate.length = APPLICATION_CERT_DER_LENGTH;
    certificate.data = APPLICATION_CERT_DER_DATA;
    ck_assert_uint_ne(certificate.length, 0);

    UA_ByteString privateKey;
    privateKey.length = APPLICATION_KEY_DER_LENGTH;
    privateKey.data = APPLICATION_KEY_DER_DATA;
    ck_assert_uint_ne(privateKey.length, 0);

    /* Secure client initialization */
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                         NULL, 0,
                                         NULL, 0);
    cc->certificateVerification.clear(&cc->certificateVerification);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);

    /* Set the ApplicationUri used in the certificate */
    UA_String_clear(&cc->clientDescription.applicationUri);
    cc->clientDescription.applicationUri =
        UA_STRING_ALLOC("urn:unconfigured:application");

    cc->securityPolicyUri =
        UA_STRING_ALLOC("http://opcfoundation.org/UA/SecurityPolicy#Aes128_Sha256_RsaOaep");
    ck_assert(client != NULL);

    /* Secure client connect */
    UA_StatusCode retval = UA_Client_connect(client, "opc.tcp://localhost:4840");
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_UInt32 mask = UA_TRUSTLISTMASKS_ALL;
    retval = openTrustListWithMask(client, mask, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    UA_Variant bufferVar;
    UA_Variant_init(&bufferVar);
    retval = readTrustList(client, fd, 20000, &bufferVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString data = *(UA_ByteString*)bufferVar.data;
    ck_assert_uint_ne(data.length, 0);

    /* The position is a UInt64. Positions beyond the end of the file are
     * clamped to its length. */
    retval = setPositionTrustList(client, fd, (UA_UInt64)1 << 32);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt64 position = 0;
    retval = getPositionTrustList(client, fd, &position);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(position, data.length);

    UA_TrustListDataType trustList;
    memset(&trustList, 0, sizeof(UA_TrustListDataType));
    retval =
        UA_decodeBinary(&data, &trustList, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE], NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_clear(&fileHandler);
    UA_Variant_clear(&bufferVar);

    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    fd = *(UA_UInt32*)fileHandler.data;
    UA_ByteString encTrustList = UA_BYTESTRING_NULL;
    retval = UA_encodeBinary(&trustList, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE], &encTrustList, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_ByteString chunk1 = {.length = 1000, .data = encTrustList.data};
    UA_ByteString chunk2 = {.length = 1000, .data = encTrustList.data+1000};
    UA_ByteString chunk3 = {.length = encTrustList.length - 2000, .data = encTrustList.data+2000};

    retval = writeTrustList(client, fd, chunk1);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = writeTrustList(client, fd, chunk2);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = writeTrustList(client, fd, chunk3);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant applyRequiredVar;
    UA_Variant_init(&applyRequiredVar);
    retval = closeAndUpdateTrustList(client, fd, &applyRequiredVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Boolean isApplyRequired = *(UA_Boolean*)applyRequiredVar.data;
    ck_assert_uint_eq(isApplyRequired, UA_TRUE);

    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client_disconnect(client);

    UA_Variant_clear(&fileHandler);
    UA_Variant_clear(&bufferVar);
    UA_Variant_clear(&applyRequiredVar);
    UA_TrustListDataType_clear(&trustList);
    UA_ByteString_clear(&encTrustList);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.10.9: ApplyChanges without an active transaction returns
 * Bad_NothingToDo */
START_TEST(apply_changes_without_transaction) {
    UA_Client *client = createSecureClient();

    UA_StatusCode retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.2: Open with the write bit continues the transaction of the
 * session. Other sessions cannot open the TrustList meanwhile. */
START_TEST(open_continues_transaction) {
    UA_Client *client = createSecureClient();
    UA_Client *other = createSecureClient();

    /* The TrustList that is written back */
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    lockServer(server);
    UA_StatusCode retval = certGroup->getTrustList(certGroup, &trustList);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_ByteString encTrustList = UA_BYTESTRING_NULL;
    retval = UA_encodeBinary(&trustList, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                             &encTrustList, NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* UpdateCertificate starts the transaction */
    retval = callUpdateCertificate(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    retval = openTrustList(other, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTRANSACTIONPENDING);

    /* Close discards the written data, but not the certificate update */
    retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    UA_Variant_clear(&fileHandler);
    retval = writeTrustList(client, fd, encTrustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    retval = openTrustList(other, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTRANSACTIONPENDING);

    /* Write the TrustList in the same transaction */
    retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    fd = *(UA_UInt32*)fileHandler.data;
    UA_Variant_clear(&fileHandler);
    retval = writeTrustList(client, fd, encTrustList);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Part 12 §7.10.9: Nothing is applied while the TrustList is open for
     * writing */
    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADINVALIDSTATE);

    UA_Variant applyRequiredVar;
    UA_Variant_init(&applyRequiredVar);
    retval = closeAndUpdateTrustList(client, fd, &applyRequiredVar);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&applyRequiredVar);

    retval = applyChanges(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_TrustListDataType_clear(&trustList);
    UA_ByteString_clear(&encTrustList);
    UA_Client_disconnect(other);
    UA_Client_delete(other);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Part 12 §7.8.2.6, §7.8.2.7: AddCertificate and RemoveCertificate return
 * Bad_TransactionPending while a transaction is pending and the TrustList is
 * closed */
START_TEST(add_remove_certificate_reject_transaction_pending) {
    UA_Client *client = createSecureClient();

    /* First add a certificate so there's something to try removing */
    UA_ByteString cert;
    cert.length = APPLICATION_CERT_DER_LENGTH;
    cert.data = APPLICATION_CERT_DER_DATA;

    UA_Boolean isTrusted = true;
    UA_StatusCode retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Compute its thumbprint */
    UA_String thumbprint = UA_STRING_NULL;
    thumbprint.length = 40;
    thumbprint.data = (UA_Byte*)UA_malloc(thumbprint.length);
    ck_assert(thumbprint.data != NULL);
    retval = UA_CertificateUtils_getThumbprint(&cert, &thumbprint);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* UpdateCertificate starts the transaction */
    retval = callUpdateCertificate(client);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    retval = callAddCertificate(client, &cert, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTRANSACTIONPENDING);
    retval = callRemoveCertificate(client, &thumbprint, isTrusted);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADTRANSACTIONPENDING);

    UA_String_clear(&thumbprint);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Helper: call CreateSigningRequest for the RsaSha256ApplicationCertificate of
 * the DefaultApplicationGroup with the current private key */
static UA_StatusCode
callCreateSigningRequest(UA_Client *client) {
    UA_NodeId groupId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    UA_NodeId typeId = UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
    UA_String subjectName = UA_STRING_NULL;
    UA_Boolean regenerateKey = false;
    UA_ByteString nonce = UA_BYTESTRING_NULL;

    UA_Variant inputArguments[5];
    UA_Variant_setScalar(&inputArguments[0], &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&inputArguments[1], &typeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&inputArguments[2], &subjectName, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&inputArguments[3], &regenerateKey, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_Variant_setScalar(&inputArguments[4], &nonce, &UA_TYPES[UA_TYPES_BYTESTRING]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 5;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    callMethodRequest.methodId =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST);

    UA_CallRequest callReq;
    UA_CallRequest_init(&callReq);
    callReq.methodsToCallSize = 1;
    callReq.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReq);
    ck_assert_uint_eq(1, response.resultsSize);
    UA_StatusCode res = response.results[0].statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(1, response.results[0].outputArgumentsSize);
        UA_Variant *out = &response.results[0].outputArguments[0];
        ck_assert(UA_Variant_hasScalarType(out, &UA_TYPES[UA_TYPES_BYTESTRING]));
        ck_assert_uint_gt(((UA_ByteString*)out->data)->length, 0);
    } else {
        ck_assert_uint_eq(0, response.results[0].outputArgumentsSize);
    }
    UA_CallResponse_clear(&response);
    return res;
}

/* Part 12 §7.10.10: CreateSigningRequest returns Bad_TransactionPending while
 * a transaction is active for another Session. The Session of the transaction
 * can still create a CSR. */
START_TEST(create_signing_request_reject_transaction_pending) {
    UA_Client *client = createSecureClient();
    UA_Client *other = createSecureClient();

    /* No transaction is active */
    ck_assert_uint_eq(callCreateSigningRequest(other), UA_STATUSCODE_GOOD);

    /* UpdateCertificate starts the transaction */
    ck_assert_uint_eq(callUpdateCertificate(client), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callCreateSigningRequest(other),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);
    ck_assert_uint_eq(callCreateSigningRequest(client), UA_STATUSCODE_GOOD);

    /* A local call has no Session. Like UA_GDSReceiver_updateCertificate, it
     * is rejected while any transaction is active. */
    UA_NodeId typeId = UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
    UA_ByteString csr = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_GDSReceiver_createSigningRequest(receiver, UA_NODEID_NULL,
                                                          typeId, NULL, NULL, NULL, &csr),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);
    ck_assert_uint_eq(csr.length, 0);

    /* Closing the Session discards its transaction (Part 12 §7.10.9) */
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    ck_assert_uint_eq(callCreateSigningRequest(other), UA_STATUSCODE_GOOD);

    UA_Client_disconnect(other);
    UA_Client_delete(other);
}
END_TEST

static UA_StatusCode
callGetRejectedList(UA_Client *client) {
    size_t outputSize = 0;
    UA_Variant *output = NULL;
    UA_StatusCode res =
        UA_Client_call(client, UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION),
                       UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST),
                       0, NULL, &outputSize, &output);
    UA_Array_delete(output, outputSize, &UA_TYPES[UA_TYPES_VARIANT]);
    return res;
}

/* Part 12, 7.8.2 and 7.10: The Methods require an authenticated SecureChannel */
START_TEST(methods_reject_unsecured_channel) {
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    UA_StatusCode insufficient = UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT;
    UA_ByteString cert = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    UA_String thumbprint = UA_STRING("0000000000000000000000000000000000000000");
    UA_Variant output;
    UA_Variant_init(&output);
    ck_assert_uint_eq(callUpdateCertificate(client), insufficient);
    ck_assert_uint_eq(callCreateSigningRequest(client), insufficient);
    ck_assert_uint_eq(callGetRejectedList(client), insufficient);
    ck_assert_uint_eq(callAddCertificate(client, &cert, true), insufficient);
    ck_assert_uint_eq(callRemoveCertificate(client, &thumbprint, true), insufficient);
    ck_assert_uint_eq(openTrustList(client, UA_OPENFILEMODE_READ, &output), insufficient);
    ck_assert_uint_eq(openTrustList(client, UA_OPENFILEMODE_WRITE |
                                    UA_OPENFILEMODE_ERASEEXISTING, &output), insufficient);
    ck_assert_uint_eq(openTrustListWithMask(client, UA_TRUSTLISTMASKS_ALL, &output),
                      insufficient);
    ck_assert_uint_eq(closeAndUpdateTrustList(client, 1, &output), insufficient);
    ck_assert_uint_eq(applyChanges(client), insufficient);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* A signed SecureChannel is not enough for a PrivateKey and for its Nonce */
START_TEST(methods_reject_signed_channel_for_keys) {
    UA_ByteString certificate = {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA};
    UA_ByteString privateKey = {APPLICATION_KEY_DER_LENGTH, APPLICATION_KEY_DER_DATA};
    UA_Client *client = newSecureClient(certificate, privateKey);
    UA_Client_getConfig(client)->securityMode = UA_MESSAGESECURITYMODE_SIGN;
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(callUpdateCertificate(client),
                      UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT);
    ck_assert_uint_eq(callCreateSigningRequest(client),
                      UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT);
    ck_assert_uint_eq(callGetRejectedList(client), UA_STATUSCODE_GOOD);
    UA_TrustListDataType trustList;
    readTrustListWithMask(client, UA_TRUSTLISTMASKS_ALL, &trustList);
    UA_TrustListDataType_clear(&trustList);
    ck_assert_uint_eq(applyChanges(client), UA_STATUSCODE_BADNOTHINGTODO);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

START_TEST(read_trustlist_reject_negative_length) {
    UA_Client *client = createSecureClient();

    UA_Variant fileHandler;
    UA_Variant_init(&fileHandler);
    UA_Byte mode = UA_OPENFILEMODE_READ;
    UA_StatusCode retval = openTrustList(client, mode, &fileHandler);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_UInt32 fd = *(UA_UInt32*)fileHandler.data;
    UA_Int32 lengthToRead = -1;
    UA_Variant inputArguments[2];
    UA_Variant_setScalar(&inputArguments[0], &fd, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&inputArguments[1], &lengthToRead, &UA_TYPES[UA_TYPES_INT32]);

    UA_CallMethodRequest callMethodRequest;
    UA_CallMethodRequest_init(&callMethodRequest);
    callMethodRequest.inputArgumentsSize = 2;
    callMethodRequest.inputArguments = inputArguments;
    callMethodRequest.objectId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    callMethodRequest.methodId = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_READ);

    UA_CallRequest callReadTrustList;
    UA_CallRequest_init(&callReadTrustList);
    callReadTrustList.methodsToCallSize = 1;
    callReadTrustList.methodsToCall = &callMethodRequest;

    UA_CallResponse response = UA_Client_Service_call(client, callReadTrustList);
    ck_assert_uint_eq(response.responseHeader.serviceResult, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(response.resultsSize, 1);
    ck_assert_uint_eq(response.results[0].statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);

    UA_CallResponse_clear(&response);
    retval = closeTrustList(client, fd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Variant_clear(&fileHandler);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Test: OpenWithMasks returns only the lists selected by the mask */
START_TEST(open_trustlist_with_mask) {
    /* The default configuration puts all CRLs into the TrustedCrls */
    UA_ByteString intermediateCaCrl = {INTERMEDIATE_EMPTY_CRL_PEM_LENGTH,
                                       INTERMEDIATE_EMPTY_CRL_PEM_DATA};
    UA_TrustListDataType issuerCrls;
    UA_TrustListDataType_init(&issuerCrls);
    issuerCrls.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCRLS;
    issuerCrls.issuerCrls = &intermediateCaCrl;
    issuerCrls.issuerCrlsSize = 1;
    UA_CertificateGroup *certGroup = &UA_Server_getConfig(server)->secureChannelPKI;
    lockServer(server);
    UA_StatusCode retval = certGroup->addToTrustList(certGroup, &issuerCrls);
    unlockServer(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Client *client = createSecureClient();

    UA_TrustListDataType all;
    UA_TrustListDataType_init(&all);
    readTrustListWithMask(client, UA_TRUSTLISTMASKS_ALL, &all);
    ck_assert_uint_ne(all.trustedCertificatesSize, 0);
    ck_assert_uint_ne(all.trustedCrlsSize, 0);
    ck_assert_uint_ne(all.issuerCertificatesSize, 0);
    ck_assert_uint_ne(all.issuerCrlsSize, 0);

    for(UA_UInt32 mask = 0; mask <= UA_TRUSTLISTMASKS_ALL; mask++) {
        UA_TrustListDataType trustList;
        UA_TrustListDataType_init(&trustList);
        readTrustListWithMask(client, mask, &trustList);
        ck_assert_uint_eq(trustList.specifiedLists, mask);
        assertMaskedList(trustList.trustedCertificates, trustList.trustedCertificatesSize,
                         (mask & UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES) != 0,
                         all.trustedCertificates, all.trustedCertificatesSize);
        assertMaskedList(trustList.trustedCrls, trustList.trustedCrlsSize,
                         (mask & UA_TRUSTLISTMASKS_TRUSTEDCRLS) != 0,
                         all.trustedCrls, all.trustedCrlsSize);
        assertMaskedList(trustList.issuerCertificates, trustList.issuerCertificatesSize,
                         (mask & UA_TRUSTLISTMASKS_ISSUERCERTIFICATES) != 0,
                         all.issuerCertificates, all.issuerCertificatesSize);
        assertMaskedList(trustList.issuerCrls, trustList.issuerCrlsSize,
                         (mask & UA_TRUSTLISTMASKS_ISSUERCRLS) != 0,
                         all.issuerCrls, all.issuerCrlsSize);
        UA_TrustListDataType_clear(&trustList);
    }

    UA_TrustListDataType_clear(&all);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
}
END_TEST

/* Check the driver's input count independently of the Method metadata. */
START_TEST(add_certificate_requires_two_arguments) {
    UA_NodeId method = UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE);
    UA_NodeId object = UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    UA_MethodCallback callback = NULL;
    void *context = NULL;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, method, &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeContext(server, method, &context), UA_STATUSCODE_GOOD);
    ck_assert(callback != NULL);

    UA_ByteString certificate = UA_BYTESTRING_NULL;
    UA_Boolean trusted = true;
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[1], &trusted, &UA_TYPES[UA_TYPES_BOOLEAN]);
    ck_assert_uint_eq(callback(server, NULL, NULL, &method, context, &object, NULL,
                               1, input, 0, NULL), UA_STATUSCODE_BADTYPEMISMATCH);
}
END_TEST

/* A file transfer driver serves the TrustList (Part 12, 7.8.2.1) */
START_TEST(trustlist_file_properties) {
    UA_Client *client = createSecureClient();

    /* The Size has no meaning for a TrustList */
    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode retval = UA_Client_readValueAttribute(client,
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_SIZE),
        &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTSUPPORTED);
    UA_Variant_clear(&value);

    /* Closing the Session closes the TrustList */
    UA_Variant fileHandle;
    UA_Variant_init(&fileHandle);
    retval = openTrustList(client, UA_OPENFILEMODE_READ, &fileHandle);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    UA_Variant_clear(&fileHandle);
    const UA_NodeId openCount = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENCOUNT);
    retval = UA_Client_readValueAttribute(client, openCount, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(*(UA_UInt16*)value.data, 1);
    UA_Variant_clear(&value);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    retval = UA_Server_readValue(server, openCount, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(*(UA_UInt16*)value.data, 0);
    UA_Variant_clear(&value);
}
END_TEST

/* The values of the started receiver */
static void
assertReceiverValues(UA_Boolean started) {
    const UA_NodeId privateKeyFormats =
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS);
    const UA_NodeId applicationTypes = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES);
    const UA_NodeId userTokenTypes = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_CERTIFICATETYPES);
    const UA_NodeId lastUpdateTime = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_LASTUPDATETIME);
    const UA_NodeId writable = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_WRITABLE);
    const UA_NodeId size = UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_SIZE);

    UA_Variant value;
    UA_Variant_init(&value);
    UA_StatusCode retval = UA_Server_readValue(server, privateKeyFormats, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_STRING]));
    ck_assert_uint_eq(value.arrayLength, (started ? 2 : 0));
    UA_Variant_clear(&value);

    retval = UA_Server_readValue(server, applicationTypes, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_NODEID]));
    if(started)
        ck_assert_uint_gt(value.arrayLength, 0);
    else
        ck_assert_uint_eq(value.arrayLength, 0);
    UA_Variant_clear(&value);

    /* The DefaultUserTokenGroup has no CertificateTypes (Part 12, 7.8.3.3) */
    retval = UA_Server_readValue(server, userTokenTypes, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_NODEID]));
    ck_assert_uint_eq(value.arrayLength, 0);
    UA_Variant_clear(&value);

    /* DateTime.MinValue without the receiver */
    retval = UA_Server_readValue(server, lastUpdateTime, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    if(started)
        ck_assert_int_ne(*(UA_DateTime*)value.data, 0);
    else
        ck_assert_int_eq(*(UA_DateTime*)value.data, 0);
    UA_Variant_clear(&value);

    retval = UA_Server_readValue(server, writable, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert(*(UA_Boolean*)value.data == started);
    UA_Variant_clear(&value);

    /* The Size has no meaning for a TrustList (Part 12, 7.8.2.1) */
    retval = UA_Server_readValue(server, size, &value);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADNOTSUPPORTED);
    UA_Variant_clear(&value);
}

/* The ServerConfiguration returns to the values without the receiver when it
 * stops */
START_TEST(certificate_groups_after_restart) {
    assertReceiverValues(true);

    /* Stop the server with the receiver */
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    assertReceiverValues(false);

    /* The restarted receiver writes its values again */
    UA_atomic_store(&running, true);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    THREAD_CREATE(server_thread, serverloop);
    assertReceiverValues(true);
}
END_TEST

/* Exercise each callback contract directly, independently of method metadata. */
START_TEST(gds_callback_argument_counts) {
    const struct {
        UA_UInt32 methodId;
        UA_UInt32 objectId;
        size_t inputSize;
        size_t outputSize;
    } contracts[] = {
        {UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE,
         UA_NS0ID_SERVERCONFIGURATION, 6, 1},
        {UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST,
         UA_NS0ID_SERVERCONFIGURATION, 5, 1},
        {UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST,
         UA_NS0ID_SERVERCONFIGURATION, 0, 1},
        {UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
         UA_NS0ID_SERVERCONFIGURATION, 0, 0},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_ADDCERTIFICATE,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST, 2, 0},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_REMOVECERTIFICATE,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST, 2, 0},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST, 1, 1},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSEANDUPDATE,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST, 1, 1},
    };
    UA_Variant input[7];
    UA_Variant output[2];
    memset(input, 0, sizeof(input));
    memset(output, 0, sizeof(output));
    for(size_t i = 0; i < sizeof(contracts) / sizeof(contracts[0]); i++) {
        UA_NodeId methodId = UA_NODEID_NUMERIC(0, contracts[i].methodId);
        UA_NodeId objectId = UA_NODEID_NUMERIC(0, contracts[i].objectId);
        UA_MethodCallback callback = NULL;
        UA_StatusCode retval =
            UA_Server_getMethodNodeCallback(server, methodId, &callback);
        ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
        ck_assert(callback != NULL);

        /* Both too few and too many arguments must be rejected before use. */
        size_t inputCounts[2] = {contracts[i].inputSize + 1,
                                contracts[i].inputSize ? contracts[i].inputSize - 1 : 1};
        size_t outputCounts[2] = {contracts[i].outputSize + 1,
                                 contracts[i].outputSize ? contracts[i].outputSize - 1 : 1};
        for(size_t j = 0; j < 2; j++) {
            retval = callback(server, &UA_NODEID_NULL, NULL, &methodId, NULL,
                              &objectId, NULL, inputCounts[j], input,
                              contracts[i].outputSize, output);
            ck_assert_uint_eq(retval, UA_STATUSCODE_BADTYPEMISMATCH);
            retval = callback(server, &UA_NODEID_NULL, NULL, &methodId, NULL,
                              &objectId, NULL, contracts[i].inputSize, input,
                              outputCounts[j], output);
            UA_StatusCode expectedOutputStatus =
                outputCounts[j] < contracts[i].outputSize ?
                    UA_STATUSCODE_BADARGUMENTSMISSING :
                    UA_STATUSCODE_BADTOOMANYARGUMENTS;
            ck_assert_uint_eq(retval, expectedOutputStatus);
        }
    }

    /* The file transfer driver serves the FileType Methods of the TrustLists */
    const UA_UInt32 fileMethods[6][3] = {
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPEN,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_OPEN,
         UA_NS0ID_FILETYPE_OPEN},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_CLOSE,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_CLOSE,
         UA_NS0ID_FILETYPE_CLOSE},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_READ,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_READ,
         UA_NS0ID_FILETYPE_READ},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_WRITE,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_WRITE,
         UA_NS0ID_FILETYPE_WRITE},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_GETPOSITION,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_GETPOSITION,
         UA_NS0ID_FILETYPE_GETPOSITION},
        {UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_SETPOSITION,
         UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_SETPOSITION,
         UA_NS0ID_FILETYPE_SETPOSITION}
    };
    for(size_t i = 0; i < 6; i++) {
        UA_MethodCallback typeCallback = NULL;
        ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server,
                              UA_NODEID_NUMERIC(0, fileMethods[i][2]), &typeCallback),
                          UA_STATUSCODE_GOOD);
        ck_assert(typeCallback != NULL);
        for(size_t j = 0; j < 2; j++) {
            UA_MethodCallback callback = NULL;
            ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server,
                                  UA_NODEID_NUMERIC(0, fileMethods[i][j]), &callback),
                              UA_STATUSCODE_GOOD);
            ck_assert(callback == typeCallback);
        }
    }
}
END_TEST

static void teardown(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
}

static Suite* testSuite_create_certificate(void) {
    Suite *s = suite_create("GDS TrustList Informationmodel Methods");
    TCase *tc_cert = tcase_create("GDS TrustList Informationmodel Methods");
    tcase_add_checked_fixture(tc_cert, setup, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_cert, rw_trustlist);
    tcase_add_test(tc_cert, trustlist_file_properties);
    tcase_add_test(tc_cert, certificate_groups_after_restart);
    tcase_add_test(tc_cert, open_trustlist_with_mask);
    tcase_add_test(tc_cert, apply_changes_without_transaction);
    tcase_add_test(tc_cert, open_continues_transaction);
    tcase_add_test(tc_cert, gds_callback_argument_counts);
    tcase_add_test(tc_cert, methods_reject_unsecured_channel);
    tcase_add_test(tc_cert, methods_reject_signed_channel_for_keys);
    tcase_add_test(tc_cert, read_trustlist_reject_negative_length);
    tcase_add_test(tc_cert, add_certificate_requires_two_arguments);
    tcase_add_test(tc_cert, update_certificate_reject_unparseable);
    tcase_add_test(tc_cert, supported_private_key_formats);
    tcase_add_test(tc_cert, update_certificate_trusted_issuer);
    tcase_add_test(tc_cert, update_certificate_reject_unknown_issuer);
    tcase_add_test(tc_cert, update_certificate_issuer_in_staged_trustlist);
    tcase_add_test(tc_cert, update_certificate_issuer_removed_in_staged_trustlist);
    tcase_add_test(tc_cert, update_certificate_chain_stages_leaf);
    tcase_add_test(tc_cert, update_certificate_reject_truncated);
    tcase_add_test(tc_cert, update_certificate_reject_corrupted);
    tcase_add_test(tc_cert, update_certificate_reject_mismatched_key);
    tcase_add_test(tc_cert, update_certificate_reject_unsupported_key_format);
    tcase_add_test(tc_cert, update_certificate_reject_undecodable_key);
    tcase_add_test(tc_cert, update_certificate_reject_inconsistent_key);
    tcase_add_test(tc_cert, update_certificate_accept_expired);
    tcase_add_test(tc_cert, update_certificate_accept_invalid_hostname);
    tcase_add_test(tc_cert, add_certificate_success);
    tcase_add_test(tc_cert, add_certificate_chain_adds_leaf);
    tcase_add_test(tc_cert, add_certificate_reject_ca);
    tcase_add_test(tc_cert, add_certificate_reject_issuer);
    tcase_add_test(tc_cert, add_certificate_reject_malformed);
    tcase_add_test(tc_cert, add_certificate_reject_unknown_issuer);
    tcase_add_test(tc_cert, add_certificate_reject_unknown_issuer_in_chain);
    tcase_add_test(tc_cert, add_certificate_reject_revoked);
    tcase_add_test(tc_cert, add_certificate_reject_while_open_read);
    tcase_add_test(tc_cert, add_certificate_reject_while_open_write);
    tcase_add_test(tc_cert, remove_certificate_success);
    tcase_add_test(tc_cert, remove_certificate_not_found);
    tcase_add_test(tc_cert, remove_certificate_reject_while_open_read);
    tcase_add_test(tc_cert, remove_certificate_reject_while_open_write);
    tcase_add_test(tc_cert, remove_certificate_failure_clears_transaction);
    tcase_add_test(tc_cert, remove_issuer_certificate_removes_issuer_crls);
    tcase_add_test(tc_cert, add_remove_certificate_reject_transaction_pending);
    tcase_add_test(tc_cert, create_signing_request_reject_transaction_pending);
    tcase_add_test(tc_cert, push_forged_crl_accepts_client);
    tcase_add_test(tc_cert, push_forged_crl_first_accepts_client);
    tcase_add_test(tc_cert, push_revoking_crl_rejects_client);
    tcase_add_test(tc_cert, push_trusted_certificate_ignores_forged_crl);
    tcase_add_test(tc_cert, add_certificate_ignores_forged_crl);
#endif /* UA_ENABLE_ENCRYPTION */
    suite_add_tcase(s,tc_cert);

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
    TCase *tc_cert_filestore = tcase_create("GDS TrustList Informationmodel Methods Filestore");
    tcase_add_checked_fixture(tc_cert_filestore, setupFilestore, teardown);
#ifdef UA_ENABLE_ENCRYPTION
    tcase_add_test(tc_cert_filestore, add_certificate_success);
    tcase_add_test(tc_cert_filestore, add_certificate_chain_adds_leaf);
    tcase_add_test(tc_cert_filestore, add_certificate_reject_malformed);
    tcase_add_test(tc_cert_filestore, add_certificate_reject_unknown_issuer);
    tcase_add_test(tc_cert_filestore, add_certificate_reject_unknown_issuer_in_chain);
    tcase_add_test(tc_cert_filestore, update_certificate_reject_unknown_issuer);
    tcase_add_test(tc_cert_filestore, add_certificate_reject_revoked);
    tcase_add_test(tc_cert_filestore, apply_trustlist_closes_untrusted_channel);
    tcase_add_test(tc_cert_filestore, apply_trustlist_and_certificate_closes_untrusted_channel);
    tcase_add_test(tc_cert_filestore, push_forged_crl_accepts_client);
    tcase_add_test(tc_cert_filestore, push_revoking_crl_rejects_client);
    tcase_add_test(tc_cert_filestore, add_certificate_ignores_forged_crl);
#endif /* UA_ENABLE_ENCRYPTION */
    suite_add_tcase(s,tc_cert_filestore);
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */
    return s;
}

int main(void) {
    Suite *s = testSuite_create_certificate();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr,CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
