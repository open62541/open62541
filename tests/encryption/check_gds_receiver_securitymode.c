/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* Part 12 allows the PushManagement Methods only on an encrypted SecureChannel
 * (7.4). Otherwise they return Bad_SecurityModeInsufficient (7.8.2.2, 7.8.2.3,
 * 7.8.2.5, 7.8.2.6, 7.8.2.7, 7.10.5, 7.10.8, 7.10.9, 7.10.10, 7.10.12).
 *
 * The tests call each Method that the GDS Receiver serves through the Call
 * service. The calling Session has the SecurityAdmin Role, the arguments are
 * valid, and the call succeeds on an encrypted SecureChannel. So the
 * SecurityMode of the SecureChannel is the only reason to reject the call. */

#include <open62541/driver/gds_receiver.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/server_config_default.h>

#include <check.h>
#include "test_helpers.h"
#include "certificates.h"
#include "testing_clock.h"
#include "server/ua_server_internal.h"

static UA_Server *server;
static UA_GDSReceiver *receiver;
static UA_NodeId rsaSha256CertificateType;

/* The Session of the calls and its SecureChannel. The tests set the
 * SecurityMode of the SecureChannel before each call. */
static UA_SecureChannel channel;
static UA_Session *session;

/* The managed application keeps the TrustList of its DefaultApplicationGroup
 * here. appCallbacks counts the calls of all its callbacks. */
static UA_NodeId appId;
static UA_TrustListDataType appTrustList;
static size_t appCallbacks;

/* The handle that the preparation of CloseAndUpdate opens */
static UA_UInt32 preparedHandle;

static UA_ByteString testCertificate = {CERT_DER_LENGTH, CERT_DER_DATA};

/*****************************/
/* Managed application       */
/*****************************/

static UA_StatusCode
getTrustListCallback(UA_Server *s, const UA_NodeId *applicationId,
                     void *applicationContext,
                     const UA_QualifiedName *certificateGroup,
                     UA_TrustListDataType *trustList) {
    appCallbacks++;
    return UA_TrustListDataType_copy(&appTrustList, trustList);
}

static UA_StatusCode
getRejectedListCallback(UA_Server *s, const UA_NodeId *applicationId,
                        void *applicationContext, size_t *rejectedListSize,
                        UA_ByteString **rejectedList) {
    appCallbacks++;
    *rejectedListSize = 0;
    *rejectedList = NULL;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
getCertificatesCallback(UA_Server *s, const UA_NodeId *applicationId,
                        void *applicationContext,
                        const UA_QualifiedName *certificateGroup,
                        size_t *certificatesSize,
                        UA_NodeId **certificateTypeIds,
                        UA_ByteString **certificates) {
    appCallbacks++;
    UA_StatusCode res =
        UA_Array_copy(&rsaSha256CertificateType, 1, (void**)certificateTypeIds,
                      &UA_TYPES[UA_TYPES_NODEID]);
    res |= UA_Array_copy(&testCertificate, 1, (void**)certificates,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    *certificatesSize = 1;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
createSigningRequestCallback(UA_Server *s, const UA_NodeId *applicationId,
                             void *applicationContext,
                             const UA_QualifiedName *certificateGroup,
                             const UA_NodeId *certificateTypeId,
                             const UA_String *subjectName,
                             UA_Boolean regeneratePrivateKey,
                             const UA_ByteString *nonce, UA_ByteString *csr) {
    appCallbacks++;
    UA_ByteString testCsr = UA_BYTESTRING("test-csr");
    return UA_ByteString_copy(&testCsr, csr);
}

/* The application has only the DefaultApplicationGroup */
static UA_StatusCode
applyChangesCallback(UA_Server *s, const UA_NodeId *applicationId,
                     void *applicationContext,
                     const UA_ManagedApplicationChanges *changes) {
    appCallbacks++;
    for(size_t i = 0; i < changes->trustListsSize; i++) {
        UA_TrustListDataType_clear(&appTrustList);
        UA_StatusCode res =
            UA_TrustListDataType_copy(&changes->trustLists[i].trustList,
                                      &appTrustList);
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        appTrustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    }
    return UA_STATUSCODE_GOOD;
}

static void
addManagedApplication(void) {
    static UA_LocalizedText applicationName;
    static UA_String capability = UA_STRING_STATIC("DA");
    applicationName = UA_LOCALIZEDTEXT("en", "App");

    UA_ManagedApplication app;
    memset(&app, 0, sizeof(UA_ManagedApplication));
    app.browseName = UA_QUALIFIEDNAME(1, "App");
    app.applicationUri = UA_STRING("urn:open62541:test:app");
    app.productUri = UA_STRING("urn:open62541:test");
    app.applicationType = UA_APPLICATIONTYPE_SERVER;
    app.enabled = true;
    app.applicationNames = &applicationName;
    app.applicationNamesSize = 1;
    app.serverCapabilities = &capability;
    app.serverCapabilitiesSize = 1;
    app.defaultApplicationGroupCertificateTypes = &rsaSha256CertificateType;
    app.defaultApplicationGroupCertificateTypesSize = 1;
    app.getTrustList = getTrustListCallback;
    app.getRejectedList = getRejectedListCallback;
    app.getCertificates = getCertificatesCallback;
    app.createSigningRequest = createSigningRequestCallback;
    app.applyChanges = applyChangesCallback;

    UA_TrustListDataType_init(&appTrustList);
    appTrustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    appCallbacks = 0;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &appId),
                      UA_STATUSCODE_GOOD);
}

/*****************************/
/* Fixture                   */
/*****************************/

/* A SecurityPolicy that matches the SecurityMode: #None for the NONE mode,
 * another SecurityPolicy for the other modes */
static UA_SecurityPolicy *
findSecurityPolicy(UA_MessageSecurityMode mode) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_Boolean none = (mode == UA_MESSAGESECURITYMODE_NONE);
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        UA_SecurityPolicy *sp = &config->securityPolicies[i];
        if((sp->policyType == UA_SECURITYPOLICYTYPE_NONE) == none)
            return sp;
    }
    ck_abort_msg("No SecurityPolicy for the SecurityMode");
    return NULL;
}

static void
setSecurityMode(UA_MessageSecurityMode mode) {
    channel.securityPolicy = findSecurityPolicy(mode);
    channel.securityMode = mode;
}

static void
setup(void) {
    rsaSha256CertificateType =
        UA_NODEID_NUMERIC(0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    server = UA_Server_newForUnitTestWithSecurityPolicies(
        4840, &testCertificate, &privateKey, NULL, 0, NULL, 0, NULL, 0);
    ck_assert_ptr_nonnull(server);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->tcpEnabled = false;

    /* CertificateGroups that store and update their TrustLists. The unit test
     * configuration accepts all certificates. */
    UA_CertificateGroup *groups[2] = {&config->secureChannelPKI,
                                      &config->sessionPKI};
    UA_NodeId groupIds[2] = {
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP),
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP)
    };
    UA_TrustListDataType emptyTrustList;
    UA_TrustListDataType_init(&emptyTrustList);
    emptyTrustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    for(size_t i = 0; i < 2; i++) {
        groups[i]->clear(groups[i]);
        ck_assert_uint_eq(UA_CertificateGroup_Memorystore(
                              groups[i], &groupIds[i], &emptyTrustList,
                              config->logging, NULL),
                          UA_STATUSCODE_GOOD);
    }

    receiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(receiver);
    ck_assert_uint_eq(UA_Server_addDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);
    addManagedApplication();
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);

    /* A Session on an open SecureChannel */
    UA_SecureChannel_init(&channel);
    channel.state = UA_SECURECHANNELSTATE_OPEN;
    setSecurityMode(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    request.requestedSessionTimeout = 120000;
    session = NULL;
    lockServer(server);
    UA_StatusCode res = UA_Session_create(server, &channel, &request, &session);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(session->channel, &channel);

#ifdef UA_ENABLE_RBAC
    /* Only the SecurityAdmin calls the PushManagement Methods */
    config->allPermissionsForAnonymous = false;
    UA_NodeId securityAdmin =
        UA_NODEID_NUMERIC(0, UA_NS0ID_WELLKNOWNROLE_SECURITYADMIN);
    UA_Variant roles;
    UA_Variant_setArray(&roles, &securityAdmin, 1, &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(
                          server, &session->sessionId,
                          UA_QUALIFIEDNAME(0, "roles"), &roles),
                      UA_STATUSCODE_GOOD);
#endif
    preparedHandle = 0;
}

static void
teardown(void) {
    lockServer(server);
    UA_Session_remove(server, session, UA_SHUTDOWNREASON_CLOSE);
    unlockServer(server);
    session = NULL;
    /* The Session is detached from the SecureChannel when it is freed */
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    UA_Server_delete(server);
    UA_NodeId_clear(&appId);
    UA_TrustListDataType_clear(&appTrustList);
}

/*****************************/
/* Method calls              */
/*****************************/

static UA_NodeId
findChild(const UA_NodeId *nodeId, size_t pathSize,
          const UA_QualifiedName *path) {
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server, *nodeId, pathSize, path);
    ck_assert_uint_eq(bpr.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(bpr.targetsSize, 1);
    UA_NodeId childId;
    ck_assert_uint_eq(UA_NodeId_copy(&bpr.targets[0].targetId.nodeId, &childId),
                      UA_STATUSCODE_GOOD);
    UA_BrowsePathResult_clear(&bpr);
    return childId;
}

/* Call the Method of the Object with the BrowseName from the Session. Copies
 * the first output argument to output if the call succeeds. */
static UA_StatusCode
callMethod(const UA_NodeId *objectId, char *method, size_t inputSize,
           UA_Variant *input, UA_Variant *output) {
    UA_QualifiedName methodName = UA_QUALIFIEDNAME(0, method);
    UA_NodeId methodId = findChild(objectId, 1, &methodName);
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = *objectId;
    request.methodId = methodId;
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    UA_CallMethodResult result;
    UA_CallMethodResult_init(&result);
    lockServer(server);
    ck_assert_uint_eq(pushSession(server, session), UA_STATUSCODE_GOOD);
    Operation_CallMethod(server, &request, &result);
    popSession(server);
    unlockServer(server);
    UA_StatusCode res = result.statusCode;
    if(res == UA_STATUSCODE_GOOD && output) {
        ck_assert_uint_ge(result.outputArgumentsSize, 1);
        res = UA_Variant_copy(&result.outputArguments[0], output);
    }
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&methodId);
    return res;
}

/* A Method that returns a file handle */
static UA_StatusCode
callOpenMethod(const UA_NodeId *objectId, char *method, UA_Variant *input,
               UA_UInt32 *handle) {
    UA_Variant output;
    UA_Variant_init(&output);
    UA_StatusCode res = callMethod(objectId, method, 1, input, &output);
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT32]));
        if(handle)
            *handle = *(UA_UInt32*)output.data;
    }
    UA_Variant_clear(&output);
    return res;
}

static UA_StatusCode
openTrustList(const UA_NodeId *trustListId, UA_Byte mode, UA_UInt32 *handle) {
    UA_Variant input;
    UA_Variant_setScalar(&input, &mode, &UA_TYPES[UA_TYPES_BYTE]);
    return callOpenMethod(trustListId, "Open", &input, handle);
}

/* UpdateCertificate (Part 12, 7.10.5) with the certificate of the Server. A
 * null CertificateGroupId selects the DefaultApplicationGroup. Without a
 * PrivateKey, the Server keeps its key, and the managed application keeps its
 * key. */
static UA_StatusCode
callUpdateCertificate(const UA_NodeId *objectId) {
    UA_NodeId groupId = UA_NODEID_NULL;
    UA_String noFormat = UA_STRING_NULL;
    UA_ByteString noKey = UA_BYTESTRING_NULL;
    UA_Variant input[6];
    UA_Variant_setScalar(&input[0], &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], &rsaSha256CertificateType,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], &testCertificate,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setArray(&input[3], NULL, 0, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[4], &noFormat, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[5], &noKey, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return callMethod(objectId, "UpdateCertificate", 6, input, NULL);
}

/* CreateSigningRequest (Part 12, 7.10.10) with the current private key */
static UA_StatusCode
callCreateSigningRequest(const UA_NodeId *objectId) {
    UA_NodeId groupId = UA_NODEID_NULL;
    UA_String subject = UA_STRING("CN=GdsRequest");
    UA_Boolean regenerateKey = false;
    UA_ByteString nonce = UA_BYTESTRING("01234567890123456789012345678901");
    UA_Variant input[5];
    UA_Variant_setScalar(&input[0], &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], &rsaSha256CertificateType,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], &subject, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[3], &regenerateKey, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_Variant_setScalar(&input[4], &nonce, &UA_TYPES[UA_TYPES_BYTESTRING]);
    return callMethod(objectId, "CreateSigningRequest", 5, input, NULL);
}

/* GetRejectedList (Part 12, 7.10.12) */
static UA_StatusCode
callGetRejectedList(const UA_NodeId *objectId) {
    return callMethod(objectId, "GetRejectedList", 0, NULL, NULL);
}

/* GetCertificates (Part 12, 7.10.8) of the DefaultApplicationGroup */
static UA_StatusCode
callGetCertificates(const UA_NodeId *objectId) {
    UA_NodeId groupId = UA_NODEID_NULL;
    UA_Variant input;
    UA_Variant_setScalar(&input, &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    return callMethod(objectId, "GetCertificates", 1, &input, NULL);
}

/* ApplyChanges (Part 12, 7.10.9) */
static UA_StatusCode
callApplyChanges(const UA_NodeId *objectId) {
    return callMethod(objectId, "ApplyChanges", 0, NULL, NULL);
}

/* Open (Part 12, 7.8.2.2) for reading */
static UA_StatusCode
callOpenForReading(const UA_NodeId *trustListId) {
    return openTrustList(trustListId, UA_OPENFILEMODE_READ, NULL);
}

/* Open (Part 12, 7.8.2.2) for writing */
static UA_StatusCode
callOpenForWriting(const UA_NodeId *trustListId) {
    return openTrustList(trustListId, UA_OPENFILEMODE_WRITE |
                         UA_OPENFILEMODE_ERASEEXISTING, NULL);
}

/* OpenWithMasks (Part 12, 7.8.2.3) */
static UA_StatusCode
callOpenWithMasks(const UA_NodeId *trustListId) {
    UA_UInt32 masks = UA_TRUSTLISTMASKS_ALL;
    UA_Variant input;
    UA_Variant_setScalar(&input, &masks, &UA_TYPES[UA_TYPES_UINT32]);
    return callOpenMethod(trustListId, "OpenWithMasks", &input, NULL);
}

/* CloseAndUpdate (Part 12, 7.8.2.5) of the prepared handle */
static UA_StatusCode
callCloseAndUpdate(const UA_NodeId *trustListId) {
    UA_Variant input;
    UA_Variant_setScalar(&input, &preparedHandle, &UA_TYPES[UA_TYPES_UINT32]);
    return callMethod(trustListId, "CloseAndUpdate", 1, &input, NULL);
}

/* AddCertificate (Part 12, 7.8.2.6) of the test certificate */
static UA_StatusCode
callAddCertificate(const UA_NodeId *trustListId) {
    UA_Boolean isTrusted = true;
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &testCertificate,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[1], &isTrusted, &UA_TYPES[UA_TYPES_BOOLEAN]);
    return callMethod(trustListId, "AddCertificate", 2, input, NULL);
}

/* RemoveCertificate (Part 12, 7.8.2.7) of the test certificate */
static UA_StatusCode
callRemoveCertificate(const UA_NodeId *trustListId) {
    UA_Byte buf[40];
    UA_String thumbprint = {sizeof(buf), buf};
    ck_assert_uint_eq(UA_CertificateUtils_getThumbprint(&testCertificate,
                                                        &thumbprint),
                      UA_STATUSCODE_GOOD);
    UA_Boolean isTrusted = true;
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &thumbprint, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[1], &isTrusted, &UA_TYPES[UA_TYPES_BOOLEAN]);
    return callMethod(trustListId, "RemoveCertificate", 2, input, NULL);
}

/*****************************/
/* Preparations              */
/*****************************/

/* The preparations run on an encrypted SecureChannel */

/* ApplyChanges needs a transaction of the Session */
static void
stageCertificate(const UA_NodeId *objectId) {
    ck_assert_uint_eq(callUpdateCertificate(objectId), UA_STATUSCODE_GOOD);
}

/* CloseAndUpdate needs a handle open for writing with a written TrustList */
static void
writeTrustList(const UA_NodeId *trustListId) {
    ck_assert_uint_eq(openTrustList(trustListId, UA_OPENFILEMODE_WRITE |
                                    UA_OPENFILEMODE_ERASEEXISTING,
                                    &preparedHandle),
                      UA_STATUSCODE_GOOD);
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    trustList.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    trustList.trustedCertificates = &testCertificate;
    trustList.trustedCertificatesSize = 1;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&trustList,
                                      &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                                      &encoded, NULL),
                      UA_STATUSCODE_GOOD);
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &preparedHandle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], &encoded, &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(callMethod(trustListId, "Write", 2, input, NULL),
                      UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&encoded);
}

/* RemoveCertificate needs the certificate in the TrustList */
static void
addCertificate(const UA_NodeId *trustListId) {
    ck_assert_uint_eq(callAddCertificate(trustListId), UA_STATUSCODE_GOOD);
}

/*****************************/
/* Test cases                */
/*****************************/

typedef enum {
    TARGET_SERVERCONFIGURATION,
    TARGET_APPLICATIONTRUSTLIST, /* DefaultApplicationGroup of the Server */
    TARGET_USERTOKENTRUSTLIST,   /* DefaultUserTokenGroup of the Server */
    TARGET_MANAGEDAPPLICATION,
    TARGET_MANAGEDTRUSTLIST      /* DefaultApplicationGroup of the app */
} Target;

static const char *targetNames[5] = {
    "ServerConfiguration",
    "DefaultApplicationGroup TrustList",
    "DefaultUserTokenGroup TrustList",
    "managed application",
    "managed application TrustList"
};

typedef struct {
    const char *method;
    Target target;
    /* The weakest SecurityMode that the Method accepts */
    UA_MessageSecurityMode minimumMode;
    /* Optional. Prepares the call on an encrypted SecureChannel. */
    void (*prepare)(const UA_NodeId *objectId);
    /* Returns Good on an encrypted SecureChannel */
    UA_StatusCode (*call)(const UA_NodeId *objectId);
} MethodCase;

#define ENCRYPTED UA_MESSAGESECURITYMODE_SIGNANDENCRYPT

/* The Methods that the receiver serves for the ServerConfiguration, for the
 * managed applications and for their TrustLists */
static const MethodCase methodCases[] = {
    {"UpdateCertificate", TARGET_SERVERCONFIGURATION, ENCRYPTED,
     NULL, callUpdateCertificate},
    {"CreateSigningRequest", TARGET_SERVERCONFIGURATION, ENCRYPTED,
     NULL, callCreateSigningRequest},
    {"GetRejectedList", TARGET_SERVERCONFIGURATION, ENCRYPTED,
     NULL, callGetRejectedList},
    {"ApplyChanges", TARGET_SERVERCONFIGURATION, ENCRYPTED,
     stageCertificate, callApplyChanges},

    {"Open (Read)", TARGET_APPLICATIONTRUSTLIST, ENCRYPTED,
     NULL, callOpenForReading},
    {"Open (Write)", TARGET_APPLICATIONTRUSTLIST, ENCRYPTED,
     NULL, callOpenForWriting},
    {"OpenWithMasks", TARGET_APPLICATIONTRUSTLIST, ENCRYPTED,
     NULL, callOpenWithMasks},
    {"CloseAndUpdate", TARGET_APPLICATIONTRUSTLIST, ENCRYPTED,
     writeTrustList, callCloseAndUpdate},
    {"AddCertificate", TARGET_APPLICATIONTRUSTLIST, ENCRYPTED,
     NULL, callAddCertificate},
    {"RemoveCertificate", TARGET_APPLICATIONTRUSTLIST, ENCRYPTED,
     addCertificate, callRemoveCertificate},

    {"Open (Read)", TARGET_USERTOKENTRUSTLIST, ENCRYPTED,
     NULL, callOpenForReading},
    {"Open (Write)", TARGET_USERTOKENTRUSTLIST, ENCRYPTED,
     NULL, callOpenForWriting},
    {"OpenWithMasks", TARGET_USERTOKENTRUSTLIST, ENCRYPTED,
     NULL, callOpenWithMasks},
    {"CloseAndUpdate", TARGET_USERTOKENTRUSTLIST, ENCRYPTED,
     writeTrustList, callCloseAndUpdate},
    {"AddCertificate", TARGET_USERTOKENTRUSTLIST, ENCRYPTED,
     NULL, callAddCertificate},
    {"RemoveCertificate", TARGET_USERTOKENTRUSTLIST, ENCRYPTED,
     addCertificate, callRemoveCertificate},

    {"UpdateCertificate", TARGET_MANAGEDAPPLICATION, ENCRYPTED,
     NULL, callUpdateCertificate},
    {"CreateSigningRequest", TARGET_MANAGEDAPPLICATION, ENCRYPTED,
     NULL, callCreateSigningRequest},
    {"GetCertificates", TARGET_MANAGEDAPPLICATION, ENCRYPTED,
     NULL, callGetCertificates},
    {"GetRejectedList", TARGET_MANAGEDAPPLICATION, ENCRYPTED,
     NULL, callGetRejectedList},
    {"ApplyChanges", TARGET_MANAGEDAPPLICATION, ENCRYPTED,
     stageCertificate, callApplyChanges},

    {"Open (Read)", TARGET_MANAGEDTRUSTLIST, ENCRYPTED,
     NULL, callOpenForReading},
    {"Open (Write)", TARGET_MANAGEDTRUSTLIST, ENCRYPTED,
     NULL, callOpenForWriting},
    {"OpenWithMasks", TARGET_MANAGEDTRUSTLIST, ENCRYPTED,
     NULL, callOpenWithMasks},
    {"CloseAndUpdate", TARGET_MANAGEDTRUSTLIST, ENCRYPTED,
     writeTrustList, callCloseAndUpdate},
    {"AddCertificate", TARGET_MANAGEDTRUSTLIST, ENCRYPTED,
     NULL, callAddCertificate},
    {"RemoveCertificate", TARGET_MANAGEDTRUSTLIST, ENCRYPTED,
     addCertificate, callRemoveCertificate}
};

#define METHODCASES_SIZE (sizeof(methodCases) / sizeof(methodCases[0]))

/* Each Method is called on a SecureChannel with each of the modes */
static const UA_MessageSecurityMode securityModes[3] = {
    UA_MESSAGESECURITYMODE_NONE, UA_MESSAGESECURITYMODE_SIGN,
    UA_MESSAGESECURITYMODE_SIGNANDENCRYPT
};

static UA_NodeId
targetNodeId(Target target) {
    switch(target) {
    case TARGET_SERVERCONFIGURATION:
        return UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    case TARGET_APPLICATIONTRUSTLIST:
        return UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    case TARGET_USERTOKENTRUSTLIST:
        return UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST);
    case TARGET_MANAGEDAPPLICATION: {
        UA_NodeId id;
        ck_assert_uint_eq(UA_NodeId_copy(&appId, &id), UA_STATUSCODE_GOOD);
        return id;
    }
    default: {
        UA_QualifiedName path[3] = {
            UA_QUALIFIEDNAME(0, "CertificateGroups"),
            UA_QUALIFIEDNAME(0, "DefaultApplicationGroup"),
            UA_QUALIFIEDNAME(0, "TrustList")
        };
        return findChild(&appId, 3, path);
    }
    }
}

/* The Object whose ApplyChanges applies the transaction of the target */
static UA_NodeId
configurationNodeId(Target target) {
    if(target == TARGET_MANAGEDAPPLICATION || target == TARGET_MANAGEDTRUSTLIST)
        return targetNodeId(TARGET_MANAGEDAPPLICATION);
    return targetNodeId(TARGET_SERVERCONFIGURATION);
}

static UA_Boolean
isTrustList(Target target) {
    return target == TARGET_APPLICATIONTRUSTLIST ||
        target == TARGET_USERTOKENTRUSTLIST ||
        target == TARGET_MANAGEDTRUSTLIST;
}

/* The state that a rejected call must not change */
typedef struct {
    size_t appCallbacks;
    UA_UInt16 openCount;      /* Of a TrustList target */
    UA_DateTime lastUpdate;   /* Of a TrustList target */
} ObservedState;

static void
readProperty(const UA_NodeId *nodeId, char *name, const UA_DataType *type,
             void *out) {
    UA_QualifiedName propertyName = UA_QUALIFIEDNAME(0, name);
    UA_NodeId propertyId = findChild(nodeId, 1, &propertyName);
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, propertyId, &value),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, type));
    memcpy(out, value.data, type->memSize);
    UA_Variant_clear(&value);
    UA_NodeId_clear(&propertyId);
}

static ObservedState
observeState(Target target, const UA_NodeId *objectId) {
    ObservedState state;
    memset(&state, 0, sizeof(ObservedState));
    state.appCallbacks = appCallbacks;
    if(isTrustList(target)) {
        readProperty(objectId, "OpenCount", &UA_TYPES[UA_TYPES_UINT16],
                     &state.openCount);
        readProperty(objectId, "LastUpdateTime", &UA_TYPES[UA_TYPES_UTCTIME],
                     &state.lastUpdate);
    }
    return state;
}

/* Call the Method on a SecureChannel with each SecurityMode. Below the
 * minimum mode, the Method returns Bad_SecurityModeInsufficient and changes
 * nothing. Then the same call succeeds on an encrypted SecureChannel. */
START_TEST(methodChecksSecurityMode) {
    const MethodCase *mc = &methodCases[(size_t)_i / 3];
    UA_MessageSecurityMode mode = securityModes[_i % 3];
    UA_NodeId objectId = targetNodeId(mc->target);
    UA_NodeId configurationId = configurationNodeId(mc->target);

    setSecurityMode(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    if(mc->prepare)
        mc->prepare(&objectId);

    if(mode >= mc->minimumMode) {
        setSecurityMode(mode);
        UA_StatusCode res = mc->call(&objectId);
        ck_assert_msg(res == UA_STATUSCODE_GOOD,
                      "%s of the %s with SecurityMode %s returned %s",
                      mc->method, targetNames[mc->target],
                      securityModeNames[mode], UA_StatusCode_name(res));
        UA_NodeId_clear(&objectId);
        UA_NodeId_clear(&configurationId);
        return;
    }

    /* Rejected because of the SecurityMode */
    ObservedState before = observeState(mc->target, &objectId);
    UA_fakeSleep(1000); /* A change of LastUpdateTime becomes visible */
    setSecurityMode(mode);
    UA_StatusCode res = mc->call(&objectId);
    ck_assert_msg(res == UA_STATUSCODE_BADSECURITYMODEINSUFFICIENT,
                  "%s of the %s with SecurityMode %s returned %s instead of "
                  "BadSecurityModeInsufficient",
                  mc->method, targetNames[mc->target],
                  securityModeNames[mode], UA_StatusCode_name(res));

    /* The rejected call reached no callback of the managed application,
     * opened or closed no file handle and changed no TrustList */
    ObservedState after = observeState(mc->target, &objectId);
    ck_assert_uint_eq(after.appCallbacks, before.appCallbacks);
    ck_assert_uint_eq(after.openCount, before.openCount);
    ck_assert_int_eq(after.lastUpdate, before.lastUpdate);

    /* The rejected call started no transaction */
    setSecurityMode(UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    if(!mc->prepare)
        ck_assert_uint_eq(callApplyChanges(&configurationId),
                          UA_STATUSCODE_BADNOTHINGTODO);

    /* The rejected call kept the prepared state. The call succeeds on an
     * encrypted SecureChannel. */
    res = mc->call(&objectId);
    ck_assert_msg(res == UA_STATUSCODE_GOOD,
                  "%s of the %s on an encrypted SecureChannel after the "
                  "rejected call returned %s",
                  mc->method, targetNames[mc->target], UA_StatusCode_name(res));
    UA_NodeId_clear(&objectId);
    UA_NodeId_clear(&configurationId);
} END_TEST

int
main(void) {
    Suite *suite = suite_create("GDS Receiver SecurityMode");
    TCase *tc = tcase_create("PushManagement Methods");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, methodChecksSecurityMode, 0,
                        (int)(METHODCASES_SIZE * 3));
    suite_add_tcase(suite, tc);

    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return (failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
