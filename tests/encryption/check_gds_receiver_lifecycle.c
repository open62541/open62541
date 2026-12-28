/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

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
static UA_Boolean serverStarted;

static UA_NodeId defaultApplicationGroup;
static UA_NodeId rsaSha256CertificateType;
static UA_NodeId eccNistP256CertificateType;
static UA_NodeId httpsCertificateType;

static void
setup(void) {
    defaultApplicationGroup = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP);
    rsaSha256CertificateType = UA_NODEID_NUMERIC(
        0, UA_NS0ID_RSASHA256APPLICATIONCERTIFICATETYPE);
    eccNistP256CertificateType = UA_NS0ID(ECCNISTP256APPLICATIONCERTIFICATETYPE);
    httpsCertificateType = UA_NS0ID(HTTPSCERTIFICATETYPE);

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    server = UA_Server_newForUnitTestWithSecurityPolicies(
        4840, &certificate, &privateKey, NULL, 0, NULL, 0, NULL, 0);
    ck_assert_ptr_nonnull(server);

    receiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(receiver);
    ck_assert_uint_eq(UA_Server_addDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);
    serverStarted = false;
}

static void
teardown(void) {
    if(serverStarted)
        ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    UA_Server_delete(server);
}

static void
startup(void) {
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    serverStarted = true;
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);
}

static UA_StatusCode
updateCertificate(void) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    return UA_GDSReceiver_updateCertificate(
        receiver, defaultApplicationGroup, rsaSha256CertificateType,
        certificate, &privateKey);
}

static UA_StatusCode
createSigningRequest(void) {
    UA_ByteString csr = UA_BYTESTRING_NULL;
    UA_StatusCode res = UA_GDSReceiver_createSigningRequest(
        receiver, defaultApplicationGroup, rsaSha256CertificateType,
        NULL, NULL, NULL, &csr);
    UA_ByteString_clear(&csr);
    return res;
}

static void
checkHelpersDuringShutdown(void *application, void *context) {
    UA_Server *server_ = (UA_Server*)application;
    ck_assert_ptr_eq(server_, server);
    ck_assert_uint_eq(UA_Server_getLifecycleState(server),
                      UA_LIFECYCLESTATE_STOPPING);
    ck_assert_uint_eq(updateCertificate(), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(createSigningRequest(), UA_STATUSCODE_BADINVALIDSTATE);
    *(UA_Boolean*)context = true;
}

static UA_StatusCode
callServerConfigurationMethod(UA_UInt32 methodId, size_t inputSize,
                              UA_Variant *input) {
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    request.methodId = UA_NODEID_NUMERIC(0, methodId);
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;

    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode res = result.statusCode;
    UA_CallMethodResult_clear(&result);
    return res;
}

/* The UpdateCertificate Method with the test certificate. An empty
 * privateKey updates the certificate without a key. */
static UA_StatusCode
callUpdateCertificateWithKey(UA_NodeId *certificateGroupId,
                             UA_NodeId *certificateTypeId,
                             UA_String privateKeyFormat,
                             UA_ByteString privateKey) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};

    UA_Variant input[6];
    memset(input, 0, sizeof(input));
    UA_Variant_setScalar(&input[0], certificateGroupId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], certificateTypeId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], &certificate,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setArray(&input[3], NULL, 0, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[4], &privateKeyFormat,
                         &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[5], &privateKey,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    return callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE, 6, input);
}

/* The UpdateCertificate Method with the test certificate and key */
static UA_StatusCode
callUpdateCertificate(UA_NodeId *certificateGroupId,
                      UA_NodeId *certificateTypeId) {
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    return callUpdateCertificateWithKey(certificateGroupId, certificateTypeId,
                                        UA_STRING("PKCS8"), privateKey);
}

static UA_StatusCode
stageAndApplyCertificateUpdate(void) {
    UA_StatusCode res = callUpdateCertificate(&defaultApplicationGroup,
                                              &rsaSha256CertificateType);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL);
}

START_TEST(shutdownWhileApplyChangesPending) {
    startup();
    ck_assert_uint_eq(stageAndApplyCertificateUpdate(), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);

    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STOPPED);
} END_TEST

/* The transaction is discarded when the queued ApplyChanges runs. An update
 * staged in between would be lost and must be refused. */
START_TEST(rejectUpdateWhileApplyChangesQueued) {
    startup();
    ck_assert_uint_eq(stageAndApplyCertificateUpdate(), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                            &rsaSha256CertificateType),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);

    /* The delayed ApplyChanges completes the transaction */
    UA_Server_run_iterate(server, false);
    ck_assert_uint_eq(stageAndApplyCertificateUpdate(), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(shutdownWhileCertificateClosurePending) {
    startup();
    ck_assert_uint_eq(updateCertificate(), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);

    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STOPPED);
} END_TEST

/* Part 12, 7.10.5: a null CertificateGroupId selects the
 * DefaultApplicationGroup, an unsupported group or type is an invalid
 * argument */
START_TEST(updateCertificateArguments) {
    startup();
    UA_NodeId nullId = UA_NODEID_NULL;
    UA_NodeId objectsFolder = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    ck_assert_uint_eq(callUpdateCertificate(&objectsFolder,
                                            &rsaSha256CertificateType),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup, &nullId),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(callUpdateCertificate(&nullId, &rsaSha256CertificateType),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                      UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(rejectDuplicateReceiver) {
    UA_GDSReceiver *duplicate = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(duplicate);
    ck_assert_uint_eq(UA_Server_addDriver(server, &duplicate->drv),
                      UA_STATUSCODE_BADALREADYEXISTS);
    ck_assert_uint_eq(duplicate->drv.free(&duplicate->drv),
                      UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(helpersBeforeStartupAndDuringShutdown) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(
                          NULL, defaultApplicationGroup,
                          rsaSha256CertificateType, certificate, &privateKey),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_GDSReceiver_updateCertificate(
                          receiver, defaultApplicationGroup,
                          rsaSha256CertificateType, UA_BYTESTRING_NULL,
                          &privateKey),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_GDSReceiver_createSigningRequest(
                          receiver, defaultApplicationGroup,
                          rsaSha256CertificateType, NULL, NULL, NULL, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(updateCertificate(), UA_STATUSCODE_BADINVALIDSTATE);
    ck_assert_uint_eq(createSigningRequest(), UA_STATUSCODE_BADINVALIDSTATE);

    startup();
    ck_assert_uint_eq(updateCertificate(), UA_STATUSCODE_GOOD);
    UA_Boolean callbackCalled = false;
    UA_DelayedCallback callback = {0};
    callback.callback = checkHelpersDuringShutdown;
    callback.application = server;
    callback.context = &callbackCalled;
    UA_EventLoop *eventLoop = UA_Server_getConfig(server)->eventLoop;
    eventLoop->addDelayedCallback(eventLoop, &callback);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    ck_assert(callbackCalled);
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STOPPED);
} END_TEST

START_TEST(partialReceiverVariableTransfer) {
    UA_NodeId formats = UA_NS0ID(SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS);
    UA_NodeId types =
        UA_NS0ID(SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES);
    UA_String custom = UA_STRING("Custom");
    UA_Variant value;
    UA_Variant_setArray(&value, &custom, 1, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_uint_eq(UA_Server_writeValue(server, formats, value), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_transferNodeOwnership(server, types, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.start(&receiver->drv), UA_STATUSCODE_BADINVALIDSTATE);

    /* Only the first Variable was acquired. It returns with the NS0 default. */
    const void *owner;
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, types, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(owner);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, formats, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, server);
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, formats, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_STRING]));
    ck_assert_uint_eq(value.arrayLength, 0);
    UA_Variant_clear(&value);
} END_TEST

START_TEST(lockedMethodRollsBackReceiverStartup) {
    UA_NodeId first = UA_NS0ID(SERVERCONFIGURATION_UPDATECERTIFICATE);
    UA_NodeId locked = UA_NS0ID(SERVERCONFIGURATION_APPLYCHANGES);
    UA_NodeLockMask mask;
    ck_assert_uint_eq(UA_Server_setNodeContext(server, first, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, locked, UA_NODELOCK_CALLBACKS),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.start(&receiver->drv), UA_STATUSCODE_BADNOTWRITABLE);
    const void *owner;
    UA_NodeId formats = UA_NS0ID(SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS);
    ck_assert_uint_eq(UA_Server_getNodeOwner(server, formats, &owner), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(owner, server);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, locked, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, UA_NODELOCK_CALLBACKS);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, first, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, 0);
    void *context;
    ck_assert_uint_eq(UA_Server_getNodeContext(server, first, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(context, &mask);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, locked, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    startup();
} END_TEST

START_TEST(retryReceiverCleanup) {
    startup();
    UA_NodeId method = UA_NS0ID(SERVERCONFIGURATION_APPLYCHANGES);
    for(size_t i = 0; i < UA_NODEOWNERSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_pushNodeOwner(server, NULL), UA_STATUSCODE_GOOD);
    receiver->drv.stop(&receiver->drv);
    ck_assert_uint_eq(UA_Server_removeDriver(server, &receiver->drv), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.free(&receiver->drv), UA_STATUSCODE_BADTOOMANYOPERATIONS);
    void *context;
    ck_assert_uint_eq(UA_Server_getNodeContext(server, method, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(context, receiver);
    for(size_t i = 0; i < UA_NODEOWNERSTACK_MAX; i++)
        ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(receiver->drv.free(&receiver->drv), UA_STATUSCODE_GOOD);
    receiver = NULL;
    ck_assert_uint_eq(UA_Server_getNodeContext(server, method, &context), UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(context);
    UA_MethodCallback callback;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, method, &callback), UA_STATUSCODE_GOOD);
    ck_assert(!callback);
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, UA_NS0ID(FILETYPE_OPEN), &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(!callback);
} END_TEST

START_TEST(removeStoppedReceiver) {
    startup();
    UA_NodeId methodId = UA_NS0ID(SERVERCONFIGURATION_APPLYCHANGES);
    UA_NodeLockMask mask;
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, methodId, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STOPPED);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, methodId, &mask), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(mask, 0);
    void *methodContext = receiver;
    ck_assert_uint_eq(UA_Server_getNodeContext(
                          server,
                          UA_NODEID_NUMERIC(
                              0, UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES),
                          &methodContext),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_null(methodContext);
    ck_assert_uint_eq(UA_Server_removeDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.free(&receiver->drv), UA_STATUSCODE_GOOD);
    receiver = NULL;

    receiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(receiver);
    ck_assert_uint_eq(UA_Server_addDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);
    startup();
    methodContext = NULL;
    ck_assert_uint_eq(UA_Server_getNodeContext(
                          server,
                          UA_NODEID_NUMERIC(
                              0, UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES),
                          &methodContext),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(methodContext, receiver);
} END_TEST

static UA_String capabilityDA = UA_STRING_STATIC("DA");
static UA_String capabilityNA = UA_STRING_STATIC("NA");
static UA_String capabilityRCP = UA_STRING_STATIC("RCP");
static UA_String capabilityLDS = UA_STRING_STATIC("LDS");
static UA_String capabilitiesNAandRCP[2] = {
    UA_STRING_STATIC("NA"), UA_STRING_STATIC("RCP")
};
static UA_String capabilitiesNAandDA[2] = {
    UA_STRING_STATIC("NA"), UA_STRING_STATIC("DA")
};
static UA_String capabilitiesRCPandDA[2] = {
    UA_STRING_STATIC("RCP"), UA_STRING_STATIC("DA")
};

static void
setCapabilities(UA_ManagedApplication *app, UA_String *capabilities,
                size_t capabilitiesSize) {
    app->serverCapabilities = capabilities;
    app->serverCapabilitiesSize = capabilitiesSize;
}

static void
removeApplicationNames(UA_ManagedApplication *app) {
    app->applicationNames = NULL;
    app->applicationNamesSize = 0;
}

/* The additional CertificateGroups of the managed applications in the tests:
 * the DefaultHttpsGroup, the DefaultUserTokenGroup and an additional
 * CertificateGroup. The tests change them after the initialization. */
static UA_ManagedCertificateGroup testGroups[3];

static void
initGroup(UA_ManagedCertificateGroup *group, UA_UInt16 nsIndex, char *name,
          UA_NodeId *certificateTypes, size_t certificateTypesSize) {
    memset(group, 0, sizeof(UA_ManagedCertificateGroup));
    group->browseName = UA_QUALIFIEDNAME(nsIndex, name);
    group->certificateTypes = certificateTypes;
    group->certificateTypesSize = certificateTypesSize;
}

/* The other standard CertificateGroups and an additional CertificateGroup
 * with a Purpose */
static void
addAllGroups(UA_ManagedApplication *app) {
    initGroup(&testGroups[0], 0, "DefaultHttpsGroup", &httpsCertificateType, 1);
    initGroup(&testGroups[1], 0, "DefaultUserTokenGroup", NULL, 0);
    initGroup(&testGroups[2], 1, "AdditionalGroup",
              &eccNistP256CertificateType, 1);
    testGroups[2].purpose = UA_NS0ID(APPLICATIONCERTIFICATETYPE);
    app->additionalCertificateGroups = testGroups;
    app->additionalCertificateGroupsSize = 3;
}

/* A Server that meets the conditions of the ApplicationConfigurationType. It
 * has the DefaultApplicationGroup only. */
static void
initManagedApplication(UA_ManagedApplication *app) {
    static UA_LocalizedText applicationName;
    applicationName = UA_LOCALIZEDTEXT("en", "App");
    memset(app, 0, sizeof(UA_ManagedApplication));
    app->browseName = UA_QUALIFIEDNAME(1, "App");
    app->applicationUri = UA_STRING("urn:open62541:test:app");
    app->productUri = UA_STRING("urn:open62541:test");
    app->applicationType = UA_APPLICATIONTYPE_SERVER;
    app->enabled = true;
    app->applicationNames = &applicationName;
    app->applicationNamesSize = 1;
    setCapabilities(app, &capabilityDA, 1);
    app->defaultApplicationGroupCertificateTypes = &rsaSha256CertificateType;
    app->defaultApplicationGroupCertificateTypesSize = 1;
}

static void
initClient(UA_ManagedApplication *app) {
    initManagedApplication(app);
    app->applicationType = UA_APPLICATIONTYPE_CLIENT;
    removeApplicationNames(app);
    setCapabilities(app, &capabilityNA, 1);
}

static void
initDiscoveryServer(UA_ManagedApplication *app) {
    initManagedApplication(app);
    app->applicationType = UA_APPLICATIONTYPE_DISCOVERYSERVER;
    removeApplicationNames(app);
    setCapabilities(app, &capabilityLDS, 1);
}

/* Without an ApplicationUri and with a CertificateType that is not an
 * ApplicationCertificateType */
static void
initNonUaApplication(UA_ManagedApplication *app) {
    initClient(app);
    app->isNonUaApplication = true;
    app->applicationUri = UA_STRING_NULL;
    app->defaultApplicationGroupCertificateTypes = &httpsCertificateType;
}

static void
clearManagedApplication(UA_ManagedApplication *app) {
    UA_NodeId_clear(&app->nodeId);
    UA_QualifiedName_clear(&app->browseName);
    UA_String_clear(&app->applicationUri);
    UA_String_clear(&app->productUri);
    UA_Array_delete(app->applicationNames, app->applicationNamesSize,
                    &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]);
    UA_Array_delete(app->serverCapabilities, app->serverCapabilitiesSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    UA_Array_delete(app->supportedPrivateKeyFormats,
                    app->supportedPrivateKeyFormatsSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    UA_Array_delete(app->defaultApplicationGroupCertificateTypes,
                    app->defaultApplicationGroupCertificateTypesSize,
                    &UA_TYPES[UA_TYPES_NODEID]);
    for(size_t i = 0; i < app->additionalCertificateGroupsSize; i++) {
        UA_ManagedCertificateGroup *group = &app->additionalCertificateGroups[i];
        UA_QualifiedName_clear(&group->browseName);
        UA_NodeId_clear(&group->purpose);
        UA_Array_delete(group->certificateTypes, group->certificateTypesSize,
                        &UA_TYPES[UA_TYPES_NODEID]);
    }
    UA_free(app->additionalCertificateGroups);
    memset(app, 0, sizeof(UA_ManagedApplication));
}

START_TEST(managedApplicationArguments) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(NULL, &app, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, NULL, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);

    /* An array with a size needs data */
    app.defaultApplicationGroupCertificateTypes = NULL;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    app.defaultApplicationGroupCertificateTypes = &rsaSha256CertificateType;
    addAllGroups(&app);
    app.additionalCertificateGroups = NULL;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    app.additionalCertificateGroups = testGroups;
    testGroups[0].certificateTypes = NULL;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    testGroups[0].certificateTypes = &httpsCertificateType;

    /* A CertificateGroup needs a BrowseName */
    testGroups[2].browseName = UA_QUALIFIEDNAME(1, "");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app, NULL),
                      UA_STATUSCODE_BADBROWSENAMEINVALID);

    /* The BrowseName is also the DisplayName */
    initManagedApplication(&app);
    app.browseName = UA_QUALIFIEDNAME(1, "");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app, NULL),
                      UA_STATUSCODE_BADBROWSENAMEINVALID);

    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(
                          NULL, UA_NODEID_NUMERIC(1, 1)),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(
                          receiver, UA_NODEID_NUMERIC(1, 1)),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

/* Each violates one condition of Part 12, 7.10.14 or 7.8.3.3 */
static void
initInvalidManagedApplication(UA_ManagedApplication *app, int variant) {
    switch(variant) {
    case 0: /* A DefaultApplicationGroup without CertificateTypes */
        initManagedApplication(app);
        app->defaultApplicationGroupCertificateTypes = NULL;
        app->defaultApplicationGroupCertificateTypesSize = 0;
        break;
    case 1: /* A Server without ApplicationNames */
        initManagedApplication(app);
        removeApplicationNames(app);
        break;
    case 2: /* A Server without ServerCapabilities */
        initManagedApplication(app);
        setCapabilities(app, NULL, 0);
        break;
    case 3: /* A ClientAndServer without ApplicationNames */
        initManagedApplication(app);
        app->applicationType = UA_APPLICATIONTYPE_CLIENTANDSERVER;
        removeApplicationNames(app);
        break;
    case 4: /* A Client with ApplicationNames */
        initManagedApplication(app);
        app->applicationType = UA_APPLICATIONTYPE_CLIENT;
        setCapabilities(app, &capabilityNA, 1);
        break;
    case 5: /* A Client with a Server capability */
        initClient(app);
        setCapabilities(app, &capabilityDA, 1);
        break;
    case 6: /* A Client with a Server capability besides RCP */
        initClient(app);
        setCapabilities(app, capabilitiesRCPandDA, 2);
        break;
    case 7: /* A Client without ServerCapabilities */
        initClient(app);
        setCapabilities(app, NULL, 0);
        break;
    case 8: /* A DiscoveryServer with ApplicationNames */
        initManagedApplication(app);
        app->applicationType = UA_APPLICATIONTYPE_DISCOVERYSERVER;
        setCapabilities(app, &capabilityLDS, 1);
        break;
    case 9: /* A DiscoveryServer that is no LDS */
        initDiscoveryServer(app);
        setCapabilities(app, &capabilityNA, 1);
        break;
    case 10: /* An OPC UA application without ApplicationUri */
        initManagedApplication(app);
        app->applicationUri = UA_STRING_NULL;
        break;
    case 11: /* An unknown ApplicationType */
        initManagedApplication(app);
        app->applicationType = (UA_ApplicationType)4;
        break;
    case 12: /* A NonUaApplication that is a Server */
        initNonUaApplication(app);
        app->applicationType = UA_APPLICATIONTYPE_SERVER;
        break;
    case 13: { /* A NonUaApplication with ApplicationNames */
        static UA_LocalizedText applicationName;
        applicationName = UA_LOCALIZEDTEXT("en", "App");
        initNonUaApplication(app);
        app->applicationNames = &applicationName;
        app->applicationNamesSize = 1;
        break;
    }
    case 14: /* A NonUaApplication with Reverse Connect */
        initNonUaApplication(app);
        setCapabilities(app, &capabilityRCP, 1);
        break;
    case 15: /* A NonUaApplication with multicast DNS */
        initNonUaApplication(app);
        app->multicastDnsEnabled = true;
        break;
    case 16: /* A Client with NA besides RCP */
        initClient(app);
        setCapabilities(app, capabilitiesNAandRCP, 2);
        break;
    case 17: /* A Server with NA besides DA */
        initManagedApplication(app);
        setCapabilities(app, capabilitiesNAandDA, 2);
        break;
    case 18: /* A Server that is an LDS */
        initManagedApplication(app);
        setCapabilities(app, &capabilityLDS, 1);
        break;
    case 19: /* A NonUaApplication without ServerCapabilities */
        initNonUaApplication(app);
        setCapabilities(app, NULL, 0);
        break;
    case 20: /* An additional DefaultApplicationGroup */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[2].browseName = UA_QUALIFIEDNAME(0, "DefaultApplicationGroup");
        break;
    case 21: /* The Name of the DefaultApplicationGroup in another
              * namespace */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[2].browseName = UA_QUALIFIEDNAME(1, "DefaultApplicationGroup");
        break;
    case 22: /* Two CertificateGroups with the same Name in different
              * namespaces */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[0].browseName = UA_QUALIFIEDNAME(2, "AdditionalGroup");
        break;
    case 23: /* The Name of a standard CertificateGroup in another
              * namespace */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[0].browseName = UA_QUALIFIEDNAME(1, "DefaultHttpsGroup");
        break;
    case 24: /* A DefaultHttpsGroup without CertificateTypes */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[0].certificateTypes = NULL;
        testGroups[0].certificateTypesSize = 0;
        break;
    default: /* A DefaultUserTokenGroup with CertificateTypes */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[1].certificateTypes = &rsaSha256CertificateType;
        testGroups[1].certificateTypesSize = 1;
        break;
    }
}

START_TEST(managedApplicationViolatesConditions) {
    UA_ManagedApplication app;
    initInvalidManagedApplication(&app, _i);
    app.nodeId = UA_NODEID_STRING(1, "managed-app");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
} END_TEST

/* The receiver keeps its own copy. The sanitizer reports a shallow copy when
 * the description of the caller is freed. The receiver is not attached to a
 * server, so it does not check the CertificateTypes, which do not exist. */
START_TEST(managedApplicationCopiesDescription) {
    UA_GDSReceiver *detached = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(detached);
    UA_ManagedApplication app;
    memset(&app, 0, sizeof(UA_ManagedApplication));
    app.nodeId = UA_NODEID_STRING_ALLOC(1, "managed-app");
    app.browseName = UA_QUALIFIEDNAME_ALLOC(1, "App");
    app.applicationUri = UA_STRING_ALLOC("urn:open62541:test:app");
    app.productUri = UA_STRING_ALLOC("urn:open62541:test");
    app.applicationType = UA_APPLICATIONTYPE_SERVER;
    app.enabled = true;
    app.maxTrustListSize = 65535;

    UA_LocalizedText name = UA_LOCALIZEDTEXT("en", "App");
    UA_String capability = UA_STRING("NA");
    UA_String keyFormat = UA_STRING("PEM");
    UA_NodeId certificateType = UA_NODEID_STRING(1, "CertificateType");
    ck_assert_uint_eq(UA_Array_copy(&name, 1, (void**)&app.applicationNames,
                                    &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]),
                      UA_STATUSCODE_GOOD);
    app.applicationNamesSize = 1;
    ck_assert_uint_eq(UA_Array_copy(&capability, 1,
                                    (void**)&app.serverCapabilities,
                                    &UA_TYPES[UA_TYPES_STRING]),
                      UA_STATUSCODE_GOOD);
    app.serverCapabilitiesSize = 1;
    ck_assert_uint_eq(UA_Array_copy(&keyFormat, 1,
                                    (void**)&app.supportedPrivateKeyFormats,
                                    &UA_TYPES[UA_TYPES_STRING]),
                      UA_STATUSCODE_GOOD);
    app.supportedPrivateKeyFormatsSize = 1;
    void *certificateTypes = NULL;
    ck_assert_uint_eq(UA_Array_copy(&certificateType, 1, &certificateTypes,
                                    &UA_TYPES[UA_TYPES_NODEID]),
                      UA_STATUSCODE_GOOD);
    app.defaultApplicationGroupCertificateTypes = (UA_NodeId*)certificateTypes;
    app.defaultApplicationGroupCertificateTypesSize = 1;
    app.additionalCertificateGroups = (UA_ManagedCertificateGroup*)
        UA_calloc(1, sizeof(UA_ManagedCertificateGroup));
    ck_assert_ptr_nonnull(app.additionalCertificateGroups);
    app.additionalCertificateGroupsSize = 1;
    UA_ManagedCertificateGroup *group = &app.additionalCertificateGroups[0];
    group->browseName = UA_QUALIFIEDNAME_ALLOC(1, "AdditionalGroup");
    group->purpose = UA_NODEID_STRING_ALLOC(1, "Purpose");
    ck_assert_uint_eq(UA_Array_copy(&certificateType, 1,
                                    (void**)&group->certificateTypes,
                                    &UA_TYPES[UA_TYPES_NODEID]),
                      UA_STATUSCODE_GOOD);
    group->certificateTypesSize = 1;

    UA_NodeId outNodeId;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(detached, &app,
                                                           &outNodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_NodeId_equal(&outNodeId, &app.nodeId));

    /* A second application with the NodeId is rejected */
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(detached, &app, NULL),
                      UA_STATUSCODE_BADNODEIDEXISTS);

    clearManagedApplication(&app);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(detached,
                                                              outNodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(detached,
                                                              outNodeId),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    UA_NodeId_clear(&outNodeId);
    ck_assert_uint_eq(detached->drv.free(&detached->drv), UA_STATUSCODE_GOOD);
} END_TEST

START_TEST(managedApplicationRandomNodeIds) {
    UA_ManagedApplication app;
    initManagedApplication(&app);

    /* Before the start */
    UA_NodeId first;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &first),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(first.namespaceIndex, 1);
    ck_assert_int_eq(first.identifierType, UA_NODEIDTYPE_GUID);

    /* While started */
    startup();
    UA_NodeId second;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &second),
                      UA_STATUSCODE_GOOD);
    ck_assert(!UA_NodeId_equal(&first, &second));
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver, first),
                      UA_STATUSCODE_GOOD);

    /* The second application is freed with the receiver */
} END_TEST

static UA_StatusCode
readChildValue(const UA_NodeId *nodeId, size_t pathSize,
               const UA_QualifiedName *path, UA_Variant *out) {
    UA_BrowsePathResult bpr =
        UA_Server_browseSimplifiedBrowsePath(server, *nodeId, pathSize, path);
    UA_StatusCode res = bpr.statusCode;
    if(res == UA_STATUSCODE_GOOD && bpr.targetsSize != 1)
        res = UA_STATUSCODE_BADNOTFOUND;
    if(res == UA_STATUSCODE_GOOD)
        res = UA_Server_readValue(server, bpr.targets[0].targetId.nodeId, out);
    UA_BrowsePathResult_clear(&bpr);
    return res;
}

static UA_StatusCode
readPropertyValue(const UA_NodeId *nodeId, char *name, UA_Variant *out) {
    UA_QualifiedName browseName = UA_QUALIFIEDNAME(0, name);
    return readChildValue(nodeId, 1, &browseName, out);
}

static UA_Boolean
nodeExists(const UA_NodeId nodeId) {
    UA_NodeClass nodeClass;
    return UA_Server_readNodeClass(server, nodeId, &nodeClass) ==
        UA_STATUSCODE_GOOD;
}

static UA_NodeId
findChildNodeId(const UA_NodeId *nodeId, size_t pathSize,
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

/* The hierarchical References from the CertificateGroups Folder to Objects */
static UA_BrowseResult
browseCertificateGroups(const UA_NodeId *folderId) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *folderId;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NS0ID(HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.nodeClassMask = UA_NODECLASS_OBJECT;
    bd.resultMask = UA_BROWSERESULTMASK_REFERENCETYPEID;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    return br;
}

/* The CertificateGroup Object of the description. Returns its NodeId. */
static UA_NodeId
assertCertificateGroupNode(const UA_NodeId *folderId,
                           const UA_ManagedCertificateGroup *group) {
    UA_NodeId groupId = findChildNodeId(folderId, 1, &group->browseName);

    UA_NodeId typeId;
    ck_assert_uint_eq(UA_Server_getNodeType(server, groupId, &typeId),
                      UA_STATUSCODE_GOOD);
    UA_NodeId expectedTypeId = UA_NS0ID(CERTIFICATEGROUPTYPE);
    ck_assert(UA_NodeId_equal(&typeId, &expectedTypeId));

    UA_LocalizedText displayName;
    ck_assert_uint_eq(UA_Server_readDisplayName(server, groupId, &displayName),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&displayName.text, &group->browseName.name));
    UA_LocalizedText_clear(&displayName);

    /* The Folder has the standard CertificateGroups as components and
     * organizes the additional ones */
    UA_String name = group->browseName.name;
    UA_String httpsName = UA_STRING("DefaultHttpsGroup");
    UA_String userTokenName = UA_STRING("DefaultUserTokenGroup");
    UA_String applicationName = UA_STRING("DefaultApplicationGroup");
    UA_Boolean standard = UA_String_equal(&name, &applicationName) ||
        UA_String_equal(&name, &httpsName) ||
        UA_String_equal(&name, &userTokenName);
    UA_NodeId expectedRefType = standard ?
        UA_NS0ID(HASCOMPONENT) : UA_NS0ID(ORGANIZES);
    UA_BrowseResult br = browseCertificateGroups(folderId);
    size_t found = 0;
    for(size_t i = 0; i < br.referencesSize; i++) {
        if(!UA_NodeId_equal(&br.references[i].nodeId.nodeId, &groupId))
            continue;
        found++;
        ck_assert(UA_NodeId_equal(&br.references[i].referenceTypeId,
                                  &expectedRefType));
    }
    ck_assert_uint_eq(found, 1);
    UA_BrowseResult_clear(&br);

    /* The CertificateTypes are an array, also when empty */
    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(&groupId, "CertificateTypes", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_NODEID]));
    ck_assert(!UA_Variant_isScalar(&v));
    ck_assert_uint_eq(v.arrayLength, group->certificateTypesSize);
    for(size_t i = 0; i < group->certificateTypesSize; i++)
        ck_assert(UA_NodeId_equal(&((UA_NodeId*)v.data)[i],
                                  &group->certificateTypes[i]));
    UA_Variant_clear(&v);

    UA_StatusCode res = readPropertyValue(&groupId, "Purpose", &v);
    if(UA_NodeId_isNull(&group->purpose)) {
        ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_NODEID]));
        ck_assert(UA_NodeId_equal((UA_NodeId*)v.data, &group->purpose));
        UA_Variant_clear(&v);
    }

    /* The instantiation adds the TrustList */
    UA_QualifiedName trustListName = UA_QUALIFIEDNAME(0, "TrustList");
    UA_NodeId trustListId = findChildNodeId(&groupId, 1, &trustListName);
    ck_assert_uint_eq(UA_Server_getNodeType(server, trustListId, &typeId),
                      UA_STATUSCODE_GOOD);
    expectedTypeId = UA_NS0ID(TRUSTLISTTYPE);
    ck_assert(UA_NodeId_equal(&typeId, &expectedTypeId));
    UA_NodeId_clear(&trustListId);
    return groupId;
}

static void
assertManagedApplicationNode(const UA_ManagedApplication *app) {
    /* The Object in the ManagedApplications Folder */
    UA_BrowsePathResult bpr = UA_Server_browseSimplifiedBrowsePath(
        server, UA_NS0ID(MANAGEDAPPLICATIONS), 1, &app->browseName);
    ck_assert_uint_eq(bpr.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(bpr.targetsSize, 1);
    ck_assert(UA_NodeId_equal(&bpr.targets[0].targetId.nodeId, &app->nodeId));
    UA_BrowsePathResult_clear(&bpr);

    UA_NodeId typeId;
    ck_assert_uint_eq(UA_Server_getNodeType(server, app->nodeId, &typeId),
                      UA_STATUSCODE_GOOD);
    UA_NodeId expectedTypeId = UA_NS0ID(APPLICATIONCONFIGURATIONTYPE);
    ck_assert(UA_NodeId_equal(&typeId, &expectedTypeId));

    UA_LocalizedText displayName;
    ck_assert_uint_eq(UA_Server_readDisplayName(server, app->nodeId,
                                                &displayName),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal(&displayName.text, &app->browseName.name));
    UA_LocalizedText_clear(&displayName);

    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "ApplicationUri", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal((UA_String*)v.data, &app->applicationUri));
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "ProductUri", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_String_equal((UA_String*)v.data, &app->productUri));
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "ApplicationType", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_APPLICATIONTYPE]));
    ck_assert_int_eq(*(UA_ApplicationType*)v.data, app->applicationType);
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "Enabled", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Boolean*)v.data, app->enabled);
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "ServerCapabilities", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_STRING]));
    ck_assert_uint_eq(v.arrayLength, app->serverCapabilitiesSize);
    for(size_t i = 0; i < app->serverCapabilitiesSize; i++)
        ck_assert(UA_String_equal(&((UA_String*)v.data)[i],
                                  &app->serverCapabilities[i]));
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId,
                                        "SupportedPrivateKeyFormats", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_STRING]));
    ck_assert_uint_eq(v.arrayLength, app->supportedPrivateKeyFormatsSize);
    for(size_t i = 0; i < app->supportedPrivateKeyFormatsSize; i++)
        ck_assert(UA_String_equal(&((UA_String*)v.data)[i],
                                  &app->supportedPrivateKeyFormats[i]));
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "MaxTrustListSize", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(*(UA_UInt32*)v.data, app->maxTrustListSize);
    UA_Variant_clear(&v);

    ck_assert_uint_eq(readPropertyValue(&app->nodeId, "MulticastDnsEnabled", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert_int_eq(*(UA_Boolean*)v.data, app->multicastDnsEnabled);
    UA_Variant_clear(&v);

    /* Exactly the CertificateGroups of the description */
    UA_QualifiedName folderName = UA_QUALIFIEDNAME(0, "CertificateGroups");
    UA_NodeId folderId = findChildNodeId(&app->nodeId, 1, &folderName);
    UA_BrowseResult br = browseCertificateGroups(&folderId);
    ck_assert_uint_eq(br.referencesSize,
                      1 + app->additionalCertificateGroupsSize);
    UA_BrowseResult_clear(&br);
    UA_ManagedCertificateGroup defaultGroup;
    memset(&defaultGroup, 0, sizeof(UA_ManagedCertificateGroup));
    defaultGroup.browseName = UA_QUALIFIEDNAME(0, "DefaultApplicationGroup");
    defaultGroup.certificateTypes = app->defaultApplicationGroupCertificateTypes;
    defaultGroup.certificateTypesSize =
        app->defaultApplicationGroupCertificateTypesSize;
    UA_NodeId groupId = assertCertificateGroupNode(&folderId, &defaultGroup);
    UA_NodeId_clear(&groupId);
    for(size_t i = 0; i < app->additionalCertificateGroupsSize; i++) {
        groupId = assertCertificateGroupNode(
            &folderId, &app->additionalCertificateGroups[i]);
        UA_NodeId_clear(&groupId);
    }
    UA_NodeId_clear(&folderId);

    /* Optional Properties */
    UA_StatusCode res = readPropertyValue(&app->nodeId, "ApplicationNames", &v);
    if(app->applicationNamesSize == 0) {
        ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasArrayType(&v, &UA_TYPES[UA_TYPES_LOCALIZEDTEXT]));
        ck_assert_uint_eq(v.arrayLength, app->applicationNamesSize);
        for(size_t i = 0; i < app->applicationNamesSize; i++)
            ck_assert(UA_LocalizedText_equal(&((UA_LocalizedText*)v.data)[i],
                                             &app->applicationNames[i]));
        UA_Variant_clear(&v);
    }

    res = readPropertyValue(&app->nodeId, "IsNonUaApplication", &v);
    if(!app->isNonUaApplication) {
        ck_assert_uint_ne(res, UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(*(UA_Boolean*)v.data);
        UA_Variant_clear(&v);
    }
}

/* The started receiver adds the Objects and removes them when it stops */
START_TEST(managedApplicationNodesOnStart) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    UA_LocalizedText name = UA_LOCALIZEDTEXT("en", "Managed App");
    UA_String capability = UA_STRING("DA");
    UA_String keyFormat = UA_STRING("PEM");
    app.applicationNames = &name;
    app.applicationNamesSize = 1;
    app.serverCapabilities = &capability;
    app.serverCapabilitiesSize = 1;
    app.supportedPrivateKeyFormats = &keyFormat;
    app.supportedPrivateKeyFormatsSize = 1;
    app.maxTrustListSize = 65535;
    app.multicastDnsEnabled = true;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert(!nodeExists(app.nodeId));

    startup();
    assertManagedApplicationNode(&app);

    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    ck_assert(!nodeExists(app.nodeId));

    /* The Method of the type that the Object referenced stays */
    ck_assert(nodeExists(UA_NS0ID(SERVERCONFIGURATIONTYPE_UPDATECERTIFICATE)));

    /* The restarted receiver adds the Object with the same NodeId */
    startup();
    assertManagedApplicationNode(&app);
} END_TEST

START_TEST(managedApplicationNodesAtRuntime) {
    startup();

    UA_ManagedApplication app;
    initNonUaApplication(&app);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    assertManagedApplicationNode(&app);

    /* The empty SupportedPrivateKeyFormats are an array */
    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(&app.nodeId,
                                        "SupportedPrivateKeyFormats", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(!UA_Variant_isEmpty(&v));
    ck_assert(!UA_Variant_isScalar(&v));
    ck_assert_uint_eq(v.arrayLength, 0);
    UA_Variant_clear(&v);

    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert(!nodeExists(app.nodeId));
} END_TEST

/* The Objects that the ManagedApplications Folder organizes */
static size_t
countManagedApplicationObjects(void) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = UA_NS0ID(MANAGEDAPPLICATIONS);
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NS0ID(ORGANIZES);
    bd.nodeClassMask = UA_NODECLASS_OBJECT;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    size_t count = br.referencesSize;
    UA_BrowseResult_clear(&br);
    return count;
}

/* The nodestore gives a new NodeId to a numeric NodeId with the identifier 0.
 * The receiver replaces such a NodeId with a random NodeId in the same
 * namespace. Thus it adds, writes and removes the Object with the NodeId that
 * it knows, and no Object stays in the Folder. */
START_TEST(managedApplicationNumericNodeIdZero) {
    UA_UInt16 nsIndex = UA_Server_addNamespace(server, "urn:open62541:test:ns");
    ck_assert_uint_gt(nsIndex, 1);

    /* Before the start */
    UA_ManagedApplication first;
    initManagedApplication(&first);
    first.nodeId = UA_NODEID_NUMERIC(1, 0);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &first,
                                                           &first.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(first.nodeId.namespaceIndex, 1);
    ck_assert_int_eq(first.nodeId.identifierType, UA_NODEIDTYPE_GUID);

    startup();
    assertManagedApplicationNode(&first);
    ck_assert_uint_eq(countManagedApplicationObjects(), 1);

    /* While started, in another namespace */
    UA_ManagedApplication second;
    initManagedApplication(&second);
    second.nodeId = UA_NODEID_NUMERIC(nsIndex, 0);
    second.browseName = UA_QUALIFIEDNAME(1, "Second");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &second,
                                                           &second.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(second.nodeId.namespaceIndex, nsIndex);
    ck_assert_int_eq(second.nodeId.identifierType, UA_NODEIDTYPE_GUID);
    assertManagedApplicationNode(&second);
    ck_assert_uint_eq(countManagedApplicationObjects(), 2);

    /* The receiver removes the Objects that it added */
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              first.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              second.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert(!nodeExists(first.nodeId));
    ck_assert(!nodeExists(second.nodeId));
    ck_assert_uint_eq(countManagedApplicationObjects(), 0);
} END_TEST

/* Each OPC UA application type that meets the conditions */
static void
initValidManagedApplication(UA_ManagedApplication *app, int variant) {
    switch(variant) {
    case 0:
        initManagedApplication(app);
        break;
    case 1: /* A subtype below a subtype of the ApplicationCertificateType */
        initManagedApplication(app);
        app->applicationType = UA_APPLICATIONTYPE_CLIENTANDSERVER;
        app->defaultApplicationGroupCertificateTypes =
            &eccNistP256CertificateType;
        break;
    case 2:
        initClient(app);
        break;
    case 3:
        initClient(app);
        setCapabilities(app, &capabilityRCP, 1);
        break;
    case 4: /* A Server without capability information */
        initManagedApplication(app);
        setCapabilities(app, &capabilityNA, 1);
        break;
    case 5:
        initDiscoveryServer(app);
        break;
    case 6: /* All standard CertificateGroups and an additional one */
        initManagedApplication(app);
        addAllGroups(app);
        break;
    case 7: /* The Purposes of the standard CertificateGroups. The
             * DefaultUserTokenGroup has no CertificateTypes. */
        initManagedApplication(app);
        addAllGroups(app);
        testGroups[0].purpose = httpsCertificateType;
        testGroups[1].purpose = UA_NS0ID(USERCERTIFICATETYPE);
        break;
    default: /* A NonUaApplication with an additional CertificateGroup that
              * only has a TrustList */
        initNonUaApplication(app);
        addAllGroups(app);
        testGroups[2].certificateTypes = NULL;
        testGroups[2].certificateTypesSize = 0;
        testGroups[2].purpose = httpsCertificateType;
        break;
    }
}

START_TEST(managedApplicationMeetsConditions) {
    startup();
    UA_ManagedApplication app;
    initValidManagedApplication(&app, _i);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    assertManagedApplicationNode(&app);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
} END_TEST

/* The CertificateGroups are removed with the Object. Variant 0 removes the
 * application, variant 1 stops the receiver. */
START_TEST(managedApplicationCertificateGroupNodes) {
    startup();
    UA_ManagedApplication app;
    initValidManagedApplication(&app, 7);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    assertManagedApplicationNode(&app);

    UA_NodeId groupIds[4];
    ck_assert_uint_eq(app.additionalCertificateGroupsSize, 3);
    for(size_t i = 0; i < 4; i++) {
        UA_QualifiedName path[2] = {
            UA_QUALIFIEDNAME(0, "CertificateGroups"),
            (i == 0) ? UA_QUALIFIEDNAME(0, "DefaultApplicationGroup") :
            app.additionalCertificateGroups[i - 1].browseName
        };
        groupIds[i] = findChildNodeId(&app.nodeId, 2, path);
        /* The CertificateGroups are in the namespace of the application */
        ck_assert_uint_eq(groupIds[i].namespaceIndex,
                          app.nodeId.namespaceIndex);
    }

    if(_i == 0) {
        ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                                  app.nodeId),
                          UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
        serverStarted = false;
    }
    for(size_t i = 0; i < 4; i++) {
        ck_assert(!nodeExists(groupIds[i]));
        UA_NodeId_clear(&groupIds[i]);
    }
} END_TEST

/* Each violates a condition of the CertificateTypes or the Purpose of a
 * CertificateGroup (Part 12, 7.8.3.1 and 7.8.3.3) */
static void
initInvalidCertificateTypes(UA_ManagedApplication *app, int variant) {
    static UA_NodeId certificateType;
    static UA_NodeId twoPurposes[2];
    twoPurposes[0] = httpsCertificateType;
    twoPurposes[1] = rsaSha256CertificateType;
    if(variant == 4 || variant == 7)
        initNonUaApplication(app);
    else
        initManagedApplication(app);
    if(variant >= 5)
        addAllGroups(app);
    app->nodeId = UA_NODEID_STRING(1, "managed-app");
    switch(variant) {
    case 0: /* The abstract base type itself */
        certificateType = UA_NS0ID(APPLICATIONCERTIFICATETYPE);
        app->defaultApplicationGroupCertificateTypes = &certificateType;
        break;
    case 1: /* A CertificateType for HTTPS */
        app->defaultApplicationGroupCertificateTypes = &httpsCertificateType;
        break;
    case 2: /* An Object */
        certificateType = UA_NS0ID(SERVER);
        app->defaultApplicationGroupCertificateTypes = &certificateType;
        break;
    case 3: /* No node */
        certificateType = UA_NODEID_STRING(1, "unknown");
        app->defaultApplicationGroupCertificateTypes = &certificateType;
        break;
    case 4: /* The base type of a NonUaApplication itself */
        certificateType = UA_NS0ID(CERTIFICATETYPE);
        app->defaultApplicationGroupCertificateTypes = &certificateType;
        break;
    case 5: /* A DefaultHttpsGroup with an ApplicationCertificateType */
        testGroups[0].certificateTypes = &rsaSha256CertificateType;
        break;
    case 6: /* An additional CertificateGroup with two Purposes */
        testGroups[2].certificateTypes = twoPurposes;
        testGroups[2].certificateTypesSize = 2;
        testGroups[2].purpose = UA_NODEID_NULL;
        break;
    case 7: /* A NonUaApplication with two Purposes in the
             * DefaultApplicationGroup */
        app->defaultApplicationGroupCertificateTypes = twoPurposes;
        app->defaultApplicationGroupCertificateTypesSize = 2;
        break;
    case 8: /* A Purpose that is no direct subtype of the CertificateType */
        testGroups[2].purpose = eccNistP256CertificateType;
        break;
    case 9: /* A Purpose that differs from the CertificateTypes */
        testGroups[0].purpose = UA_NS0ID(APPLICATIONCERTIFICATETYPE);
        break;
    default: /* An additional CertificateGroup with the CertificateType
              * itself */
        certificateType = UA_NS0ID(CERTIFICATETYPE);
        testGroups[2].certificateTypes = &certificateType;
        testGroups[2].purpose = UA_NODEID_NULL;
        break;
    }
}

/* The attached receiver checks the CertificateTypes and the Purposes with the
 * type hierarchy of the server and does not store the application */
static void
assertCertificateTypesRejected(const UA_ManagedApplication *app) {
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, app, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert(!nodeExists(app->nodeId));
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app->nodeId),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
}

/* Before the start, while started and after the stop */
START_TEST(managedApplicationInvalidCertificateTypes) {
    UA_ManagedApplication app;
    initInvalidCertificateTypes(&app, _i);
    assertCertificateTypesRejected(&app);
    startup();
    assertCertificateTypesRejected(&app);
    lockServer(server);
    receiver->drv.stop(&receiver->drv);
    unlockServer(server);
    assertCertificateTypesRejected(&app);
} END_TEST

/* A receiver without a server cannot check the CertificateTypes and the
 * Purposes. The start leaves out the Object of the application and serves
 * the ServerConfiguration and the other applications. */
START_TEST(managedApplicationInvalidCertificateTypesOnStart) {
    /* Replace the receiver with one that is not attached yet */
    ck_assert_uint_eq(UA_Server_removeDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(receiver->drv.free(&receiver->drv), UA_STATUSCODE_GOOD);
    receiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(receiver);

    UA_ManagedApplication invalid;
    initInvalidCertificateTypes(&invalid, _i);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &invalid,
                                                           NULL),
                      UA_STATUSCODE_GOOD);
    UA_ManagedApplication app;
    initManagedApplication(&app);
    app.browseName = UA_QUALIFIEDNAME(1, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_addDriver(server, &receiver->drv),
                      UA_STATUSCODE_GOOD);

    startup();
    ck_assert(!nodeExists(invalid.nodeId));
    assertManagedApplicationNode(&app);
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                      UA_STATUSCODE_BADNOTHINGTODO);

    /* The receiver keeps the application and leaves it out at every start */
    lockServer(server);
    receiver->drv.stop(&receiver->drv);
    UA_StatusCode res = receiver->drv.start(&receiver->drv);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert(!nodeExists(invalid.nodeId));
    assertManagedApplicationNode(&app);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              invalid.nodeId),
                      UA_STATUSCODE_GOOD);
} END_TEST

/* The start leaves out an Object that cannot be added and serves the other
 * applications. The receiver does not remove the node that has the NodeId. */
START_TEST(managedApplicationNodeIdConflict) {
    startup();
    lockServer(server);
    receiver->drv.stop(&receiver->drv);
    unlockServer(server);

    UA_ManagedApplication conflicting;
    initManagedApplication(&conflicting);
    conflicting.nodeId = UA_NS0ID(SERVER);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver,
                                                           &conflicting, NULL),
                      UA_STATUSCODE_GOOD);
    UA_ManagedApplication app;
    initManagedApplication(&app);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);

    lockServer(server);
    ck_assert_uint_eq(receiver->drv.start(&receiver->drv), UA_STATUSCODE_GOOD);
    unlockServer(server);
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);
    assertManagedApplicationNode(&app);
    UA_NodeId typeId;
    ck_assert_uint_eq(UA_Server_getNodeType(server, UA_NS0ID(SERVER), &typeId),
                      UA_STATUSCODE_GOOD);
    UA_NodeId serverType = UA_NS0ID(SERVERTYPE);
    ck_assert(UA_NodeId_equal(&typeId, &serverType));

    /* The receiver keeps the application */
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(
                          receiver, conflicting.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert(nodeExists(UA_NS0ID(SERVER)));

    /* The started receiver rejects the application and does not store it */
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver,
                                                           &conflicting, NULL),
                      UA_STATUSCODE_BADNODEIDEXISTS);
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(
                          receiver, conflicting.nodeId),
                      UA_STATUSCODE_BADNODEIDUNKNOWN);
    ck_assert(nodeExists(UA_NS0ID(SERVER)));
} END_TEST

START_TEST(managedApplicationDetachedReceiver) {
    UA_GDSReceiver *detached = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(detached);
    UA_ManagedApplication app;
    initManagedApplication(&app);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(detached, &app, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(detached->drv.free(&detached->drv), UA_STATUSCODE_GOOD);
} END_TEST

static UA_ByteString testCsr = UA_STRING_STATIC("test-csr");

/* The arguments of the last CreateSigningRequest callback */
static struct {
    size_t calls;
    UA_StatusCode result; /* Returned by the callback */
    UA_NodeId applicationId;
    void *applicationContext;
    UA_QualifiedName certificateGroup;
    UA_NodeId certificateTypeId;
    UA_Boolean hasSubjectName;
    UA_String subjectName;
    UA_Boolean regeneratePrivateKey;
    UA_Boolean hasNonce;
    UA_ByteString nonce;
} csrCallback;

static void
clearCsrCallbackArguments(void) {
    UA_NodeId_clear(&csrCallback.applicationId);
    UA_QualifiedName_clear(&csrCallback.certificateGroup);
    UA_NodeId_clear(&csrCallback.certificateTypeId);
    UA_String_clear(&csrCallback.subjectName);
    UA_ByteString_clear(&csrCallback.nonce);
}

static void
clearCsrCallback(void) {
    clearCsrCallbackArguments();
    memset(&csrCallback, 0, sizeof(csrCallback));
}

static UA_StatusCode
createSigningRequestCallback(UA_Server *server_, const UA_NodeId *applicationId,
                             void *applicationContext,
                             const UA_QualifiedName *certificateGroup,
                             const UA_NodeId *certificateTypeId,
                             const UA_String *subjectName,
                             UA_Boolean regeneratePrivateKey,
                             const UA_ByteString *nonce, UA_ByteString *csr) {
    ck_assert_ptr_eq(server_, server);
    clearCsrCallbackArguments();
    csrCallback.calls++;
    ck_assert_uint_eq(UA_NodeId_copy(applicationId, &csrCallback.applicationId),
                      UA_STATUSCODE_GOOD);
    csrCallback.applicationContext = applicationContext;
    ck_assert_uint_eq(UA_QualifiedName_copy(certificateGroup,
                                            &csrCallback.certificateGroup),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_NodeId_copy(certificateTypeId,
                                     &csrCallback.certificateTypeId),
                      UA_STATUSCODE_GOOD);
    csrCallback.hasSubjectName = (subjectName != NULL);
    if(subjectName)
        ck_assert_uint_eq(UA_String_copy(subjectName, &csrCallback.subjectName),
                          UA_STATUSCODE_GOOD);
    csrCallback.regeneratePrivateKey = regeneratePrivateKey;
    csrCallback.hasNonce = (nonce != NULL);
    if(nonce)
        ck_assert_uint_eq(UA_ByteString_copy(nonce, &csrCallback.nonce),
                          UA_STATUSCODE_GOOD);

    /* A failing callback can leave a CSR behind */
    ck_assert_uint_eq(UA_ByteString_copy(&testCsr, csr), UA_STATUSCODE_GOOD);
    return csrCallback.result;
}

typedef struct {
    UA_NodeId certificateGroupId;
    UA_NodeId certificateTypeId;
    UA_String subjectName;
    UA_Boolean regeneratePrivateKey;
    UA_ByteString nonce;
} CsrArguments;

/* The DefaultApplicationGroup, the subject name of the current certificate
 * and the current private key */
static void
initCsrArguments(CsrArguments *args) {
    memset(args, 0, sizeof(CsrArguments));
    args->certificateTypeId = rsaSha256CertificateType;
}

/* CreateSigningRequest from the Session. Without a Session, the call comes
 * from the administrator Session. */
static UA_StatusCode
callCreateSigningRequestFrom(UA_Session *session, const UA_NodeId objectId,
                             const UA_NodeId methodId, CsrArguments *args,
                             UA_ByteString *csr) {
    UA_Variant input[5];
    UA_Variant_setScalar(&input[0], &args->certificateGroupId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], &args->certificateTypeId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], &args->subjectName,
                         &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[3], &args->regeneratePrivateKey,
                         &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_Variant_setScalar(&input[4], &args->nonce,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);

    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = objectId;
    request.methodId = methodId;
    request.inputArgumentsSize = 5;
    request.inputArguments = input;

    UA_CallMethodResult result;
    if(session) {
        UA_CallMethodResult_init(&result);
        lockServer(server);
        ck_assert_uint_eq(pushSession(server, session), UA_STATUSCODE_GOOD);
        Operation_CallMethod(server, &request, &result);
        popSession(server);
        unlockServer(server);
    } else {
        result = UA_Server_call(server, &request);
    }
    UA_StatusCode res = result.statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(result.outputArgumentsSize, 1);
        ck_assert(UA_Variant_hasScalarType(&result.outputArguments[0],
                                           &UA_TYPES[UA_TYPES_BYTESTRING]));
        ck_assert_uint_eq(UA_ByteString_copy(
                              (UA_ByteString*)result.outputArguments[0].data,
                              csr), UA_STATUSCODE_GOOD);
    }
    UA_CallMethodResult_clear(&result);
    return res;
}

static UA_StatusCode
callCreateSigningRequest(const UA_NodeId objectId, const UA_NodeId methodId,
                         CsrArguments *args, UA_ByteString *csr) {
    return callCreateSigningRequestFrom(NULL, objectId, methodId, args, csr);
}

static void
assertTypeMethodWithoutCallback(void) {
    UA_MethodCallback callback = NULL;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(
                          server,
                          UA_NS0ID(SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST),
                          &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(callback == NULL);
}

/* CreateSigningRequest on the Object of a managed application calls its
 * callback. Variant 1 copies the Methods into the Objects. */
START_TEST(managedApplicationCreateSigningRequest) {
    UA_Boolean copyMethods = (_i == 1);
    UA_Server_getConfig(server)->copyMethodsOnInstances = copyMethods;

    static int applicationContext;
    UA_ManagedApplication app;
    initManagedApplication(&app);
    app.context = &applicationContext;
    app.createSigningRequest = createSigningRequestCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    /* The Method that a Client finds by browsing the Object */
    UA_QualifiedName methodName = UA_QUALIFIEDNAME(0, "CreateSigningRequest");
    UA_NodeId methodId = findChildNodeId(&app.nodeId, 1, &methodName);
    UA_NodeId typeMethodId = UA_NS0ID(SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST);
    ck_assert(UA_NodeId_equal(&methodId, &typeMethodId) == !copyMethods);
    if(copyMethods)
        assertTypeMethodWithoutCallback();

    CsrArguments args;
    initCsrArguments(&args);
    UA_ByteString csr;
    ck_assert_uint_eq(callCreateSigningRequest(app.nodeId, methodId, &args,
                                               &csr), UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&csr, &testCsr));
    UA_ByteString_clear(&csr);
    ck_assert_uint_eq(csrCallback.calls, 1);
    ck_assert(UA_NodeId_equal(&csrCallback.applicationId, &app.nodeId));
    ck_assert_ptr_eq(csrCallback.applicationContext, &applicationContext);
    UA_QualifiedName defaultGroupName =
        UA_QUALIFIEDNAME(0, "DefaultApplicationGroup");
    ck_assert(UA_QualifiedName_equal(&csrCallback.certificateGroup,
                                     &defaultGroupName));
    ck_assert(UA_NodeId_equal(&csrCallback.certificateTypeId,
                              &rsaSha256CertificateType));
    ck_assert(!csrCallback.hasSubjectName);
    ck_assert(!csrCallback.regeneratePrivateKey);
    ck_assert(!csrCallback.hasNonce);

    /* The DefaultApplicationGroup of the Object, a subject name and a new
     * private key. The Method of the type resolves to the Method of the
     * Object. */
    UA_QualifiedName groupPath[2] = {
        UA_QUALIFIEDNAME(0, "CertificateGroups"),
        UA_QUALIFIEDNAME(0, "DefaultApplicationGroup")
    };
    UA_Byte nonce[32];
    memset(nonce, 0x2a, sizeof(nonce));
    args.certificateGroupId = findChildNodeId(&app.nodeId, 2, groupPath);
    args.subjectName = UA_STRING("CN=Managed App");
    args.regeneratePrivateKey = true;
    args.nonce.data = nonce;
    args.nonce.length = sizeof(nonce);
    ck_assert_uint_eq(callCreateSigningRequest(app.nodeId, typeMethodId, &args,
                                               &csr), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&csr);
    ck_assert_uint_eq(csrCallback.calls, 2);
    ck_assert(UA_QualifiedName_equal(&csrCallback.certificateGroup,
                                     &defaultGroupName));
    ck_assert(csrCallback.hasSubjectName);
    ck_assert(UA_String_equal(&csrCallback.subjectName, &args.subjectName));
    ck_assert(csrCallback.regeneratePrivateKey);
    ck_assert(csrCallback.hasNonce);
    ck_assert(UA_ByteString_equal(&csrCallback.nonce, &args.nonce));

    /* The callback gets no Nonce of less than 32 bytes */
    args.regeneratePrivateKey = false;
    args.nonce.length = 16;
    ck_assert_uint_eq(callCreateSigningRequest(app.nodeId, methodId, &args,
                                               &csr), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&csr);
    ck_assert_uint_eq(csrCallback.calls, 3);
    ck_assert(!csrCallback.hasNonce);

    /* The stopped receiver removes the callback from the Method of the
     * type */
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    assertTypeMethodWithoutCallback();

    UA_NodeId_clear(&args.certificateGroupId);
    UA_NodeId_clear(&methodId);
    UA_NodeId_clear(&app.nodeId);
    clearCsrCallback();
} END_TEST

/* The receiver checks the arguments before it calls the callback. The error
 * of the callback is returned. */
START_TEST(managedApplicationCreateSigningRequestFails) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    app.createSigningRequest = createSigningRequestCallback;
    CsrArguments args;
    initCsrArguments(&args);
    UA_Byte nonce[31];
    memset(nonce, 0x2a, sizeof(nonce));
    UA_Boolean unmanagedObject = false;
    UA_StatusCode expected = UA_STATUSCODE_BADINVALIDARGUMENT;
    switch(_i) {
    case 0: /* The DefaultApplicationGroup of the server */
        args.certificateGroupId = defaultApplicationGroup;
        break;
    case 1: /* A CertificateType that the application does not have */
        args.certificateTypeId = UA_NS0ID(ECCNISTP256APPLICATIONCERTIFICATETYPE);
        break;
    case 2: /* A new private key with a Nonce of less than 32 bytes */
        args.regeneratePrivateKey = true;
        args.nonce.data = nonce;
        args.nonce.length = sizeof(nonce);
        break;
    case 3: /* Without a callback */
        app.createSigningRequest = NULL;
        expected = UA_STATUSCODE_BADNOTSUPPORTED;
        break;
    case 4: /* An Object of the type that the receiver does not manage */
        unmanagedObject = true;
        expected = UA_STATUSCODE_BADNOTIMPLEMENTED;
        break;
    default: /* The callback fails */
        csrCallback.result = UA_STATUSCODE_BADCERTIFICATEINVALID;
        expected = UA_STATUSCODE_BADCERTIFICATEINVALID;
        break;
    }
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_NodeId objectId;
    if(unmanagedObject) {
        ck_assert_uint_eq(UA_Server_addObjectNode(
                              server, UA_NODEID_NUMERIC(1, 0),
                              UA_NS0ID(OBJECTSFOLDER), UA_NS0ID(ORGANIZES),
                              UA_QUALIFIEDNAME(1, "Unmanaged"),
                              UA_NS0ID(APPLICATIONCONFIGURATIONTYPE),
                              UA_ObjectAttributes_default, NULL, &objectId),
                          UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(UA_NodeId_copy(&app.nodeId, &objectId),
                          UA_STATUSCODE_GOOD);
    }

    UA_ByteString csr = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(callCreateSigningRequest(
                          objectId,
                          UA_NS0ID(SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST),
                          &args, &csr), expected);
    ck_assert_uint_eq(csr.length, 0);
    ck_assert_uint_eq(csrCallback.calls, (_i >= 5) ? 1 : 0);

    UA_NodeId_clear(&objectId);
    UA_NodeId_clear(&app.nodeId);
    clearCsrCallback();
} END_TEST

/* CreateSigningRequest for the CertificateGroups of the Object. The
 * CertificateType is one of the CertificateGroup. */
START_TEST(managedApplicationCreateSigningRequestGroups) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    app.createSigningRequest = createSigningRequestCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    UA_ManagedApplication other = app;
    other.nodeId = UA_NODEID_NULL;
    other.browseName = UA_QUALIFIEDNAME(1, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &other,
                                                           &other.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    CsrArguments args;
    initCsrArguments(&args);
    const UA_NodeId *groupOwner = &app.nodeId;
    size_t groupIndex = SIZE_MAX; /* The null CertificateGroupId */
    UA_StatusCode expected = UA_STATUSCODE_BADINVALIDARGUMENT;
    switch(_i) {
    case 0: /* The DefaultHttpsGroup */
        groupIndex = 0;
        args.certificateTypeId = httpsCertificateType;
        expected = UA_STATUSCODE_GOOD;
        break;
    case 1: /* An additional CertificateGroup */
        groupIndex = 2;
        args.certificateTypeId = eccNistP256CertificateType;
        expected = UA_STATUSCODE_GOOD;
        break;
    case 2: /* A CertificateType of the DefaultApplicationGroup */
        groupIndex = 2;
        break;
    case 3: /* A CertificateGroup without CertificateTypes */
        groupIndex = 1;
        break;
    case 4: /* The DefaultApplicationGroup with a CertificateType of an
             * additional CertificateGroup */
        args.certificateTypeId = eccNistP256CertificateType;
        break;
    default: /* A CertificateGroup of another managed application */
        groupIndex = 0;
        groupOwner = &other.nodeId;
        args.certificateTypeId = httpsCertificateType;
        break;
    }
    if(groupIndex != SIZE_MAX) {
        UA_QualifiedName path[2] = {
            UA_QUALIFIEDNAME(0, "CertificateGroups"),
            testGroups[groupIndex].browseName
        };
        args.certificateGroupId = findChildNodeId(groupOwner, 2, path);
    }

    UA_ByteString csr = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(callCreateSigningRequest(
                          app.nodeId,
                          UA_NS0ID(SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST),
                          &args, &csr), expected);
    if(expected == UA_STATUSCODE_GOOD) {
        ck_assert(UA_ByteString_equal(&csr, &testCsr));
        ck_assert_uint_eq(csrCallback.calls, 1);
        ck_assert(UA_NodeId_equal(&csrCallback.applicationId, &app.nodeId));
        ck_assert(UA_QualifiedName_equal(&csrCallback.certificateGroup,
                                         &testGroups[groupIndex].browseName));
        ck_assert(UA_NodeId_equal(&csrCallback.certificateTypeId,
                                  &args.certificateTypeId));
    } else {
        ck_assert_uint_eq(csr.length, 0);
        ck_assert_uint_eq(csrCallback.calls, 0);
    }

    UA_ByteString_clear(&csr);
    UA_NodeId_clear(&args.certificateGroupId);
    clearCsrCallback();
} END_TEST

/* One entry for each list of the TrustList of the getTrustList callback */
static UA_ByteString testTrustListEntries[4] = {
    UA_STRING_STATIC("trusted-certificate"), UA_STRING_STATIC("trusted-crl"),
    UA_STRING_STATIC("issuer-certificate"), UA_STRING_STATIC("issuer-crl")
};

/* The arguments of the last getTrustList callback */
static struct {
    size_t calls;
    UA_StatusCode result; /* Returned by the callback */
    const UA_TrustListDataType *trustList; /* Returned if set */
    UA_NodeId applicationId;
    UA_QualifiedName certificateGroup;
    UA_UInt32 specifiedLists;
} trustListCallback;

static void
clearTrustListCallback(void) {
    UA_NodeId_clear(&trustListCallback.applicationId);
    UA_QualifiedName_clear(&trustListCallback.certificateGroup);
    memset(&trustListCallback, 0, sizeof(trustListCallback));
}

static void
getTestTrustListLists(UA_TrustListDataType *trustList,
                      UA_ByteString **lists[4], size_t *sizes[4]) {
    lists[0] = &trustList->trustedCertificates;
    sizes[0] = &trustList->trustedCertificatesSize;
    lists[1] = &trustList->trustedCrls;
    sizes[1] = &trustList->trustedCrlsSize;
    lists[2] = &trustList->issuerCertificates;
    sizes[2] = &trustList->issuerCertificatesSize;
    lists[3] = &trustList->issuerCrls;
    sizes[3] = &trustList->issuerCrlsSize;
}

/* Returns all lists, also the ones that were not requested */
static UA_StatusCode
getTrustListCallback(UA_Server *s, const UA_NodeId *applicationId,
                     void *applicationContext,
                     const UA_QualifiedName *certificateGroup,
                     UA_TrustListDataType *trustList) {
    trustListCallback.calls++;
    UA_NodeId_clear(&trustListCallback.applicationId);
    UA_QualifiedName_clear(&trustListCallback.certificateGroup);
    ck_assert_uint_eq(UA_NodeId_copy(applicationId,
                                     &trustListCallback.applicationId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_QualifiedName_copy(certificateGroup,
                                            &trustListCallback.certificateGroup),
                      UA_STATUSCODE_GOOD);
    trustListCallback.specifiedLists = trustList->specifiedLists;
    if(trustListCallback.result != UA_STATUSCODE_GOOD)
        return trustListCallback.result;
    if(trustListCallback.trustList)
        return UA_TrustListDataType_copy(trustListCallback.trustList,
                                         trustList);
    UA_ByteString **lists[4];
    size_t *sizes[4];
    getTestTrustListLists(trustList, lists, sizes);
    for(size_t i = 0; i < 4; i++) {
        ck_assert_uint_eq(UA_Array_copy(&testTrustListEntries[i], 1,
                                        (void**)lists[i],
                                        &UA_TYPES[UA_TYPES_BYTESTRING]),
                          UA_STATUSCODE_GOOD);
        *sizes[i] = 1;
    }
    trustList->specifiedLists = UA_TRUSTLISTMASKS_ALL;
    return UA_STATUSCODE_GOOD;
}

/* The TrustList Object of a CertificateGroup of a managed application */
static UA_NodeId
findManagedTrustList(const UA_NodeId *applicationId,
                     const UA_QualifiedName *groupName) {
    UA_QualifiedName path[3] = {
        UA_QUALIFIEDNAME(0, "CertificateGroups"), *groupName,
        UA_QUALIFIEDNAME(0, "TrustList")
    };
    return findChildNodeId(applicationId, 3, path);
}

/* Call a Method of the Object that the Object references by the
 * BrowseName */
static UA_StatusCode
callObjectMethod(const UA_NodeId *objectId, char *method, size_t inputSize,
                 UA_Variant *input, UA_Variant *output) {
    UA_QualifiedName methodName = UA_QUALIFIEDNAME(0, method);
    UA_NodeId methodId = findChildNodeId(objectId, 1, &methodName);
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = *objectId;
    request.methodId = methodId;
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode res = result.statusCode;
    if(res == UA_STATUSCODE_GOOD && output) {
        ck_assert_uint_eq(result.outputArgumentsSize, 1);
        res = UA_Variant_copy(&result.outputArguments[0], output);
    }
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&methodId);
    return res;
}

static UA_StatusCode
openFile(const UA_NodeId *fileId, UA_Byte mode, UA_UInt32 *handle) {
    UA_Variant input, output;
    UA_Variant_setScalar(&input, &mode, &UA_TYPES[UA_TYPES_BYTE]);
    UA_Variant_init(&output);
    UA_StatusCode res = callObjectMethod(fileId, "Open", 1, &input, &output);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT32]));
    *handle = *(UA_UInt32*)output.data;
    UA_Variant_clear(&output);
    return UA_STATUSCODE_GOOD;
}

/* Read the open TrustList and close it */
static UA_StatusCode
readOpenTrustListFile(const UA_NodeId *fileId, UA_UInt32 handle,
                      UA_TrustListDataType *trustList) {
    UA_Int32 length = 65536;
    UA_Variant input[2], output;
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], &length, &UA_TYPES[UA_TYPES_INT32]);
    UA_Variant_init(&output);
    UA_StatusCode res = callObjectMethod(fileId, "Read", 2, input, &output);
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert(UA_Variant_hasScalarType(&output,
                                           &UA_TYPES[UA_TYPES_BYTESTRING]));
        res = UA_decodeBinary((UA_ByteString*)output.data, trustList,
                              &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE], NULL);
    }
    UA_Variant_clear(&output);
    ck_assert_uint_eq(callObjectMethod(fileId, "Close", 1, input, NULL),
                      UA_STATUSCODE_GOOD);
    return res;
}

/* Open, read and close the TrustList */
static UA_StatusCode
readTrustListFile(const UA_NodeId *fileId, UA_TrustListDataType *trustList) {
    UA_UInt32 handle = 0;
    UA_StatusCode res = openFile(fileId, UA_OPENFILEMODE_READ, &handle);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    return readOpenTrustListFile(fileId, handle, trustList);
}

static UA_StatusCode
openTrustListWithMasks(const UA_NodeId *fileId, UA_UInt32 masks,
                       UA_UInt32 *handle) {
    UA_Variant input, output;
    UA_Variant_setScalar(&input, &masks, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_init(&output);
    UA_StatusCode res =
        callObjectMethod(fileId, "OpenWithMasks", 1, &input, &output);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT32]));
    *handle = *(UA_UInt32*)output.data;
    UA_Variant_clear(&output);
    return UA_STATUSCODE_GOOD;
}

static void
assertTestTrustList(const UA_TrustListDataType *trustList) {
    ck_assert_uint_eq(trustList->specifiedLists, UA_TRUSTLISTMASKS_ALL);
    UA_ByteString **lists[4];
    size_t *sizes[4];
    getTestTrustListLists((UA_TrustListDataType*)(uintptr_t)trustList,
                          lists, sizes);
    for(size_t i = 0; i < 4; i++) {
        ck_assert_uint_eq(*sizes[i], 1);
        ck_assert(UA_ByteString_equal(&(*lists[i])[0],
                                      &testTrustListEntries[i]));
    }
}

/* The name of the CertificateGroup at the index: the
 * DefaultApplicationGroup, then the testGroups */
static UA_QualifiedName
testGroupName(size_t index) {
    if(index == 0)
        return UA_QUALIFIEDNAME(0, "DefaultApplicationGroup");
    return testGroups[index - 1].browseName;
}

/* A Client reads the TrustList of each CertificateGroup from the getTrustList
 * callback. The TrustLists are read-only. */
START_TEST(managedApplicationTrustListRead) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    app.getTrustList = getTrustListCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName((size_t)_i);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    ck_assert_uint_eq(readTrustListFile(&fileId, &trustList),
                      UA_STATUSCODE_GOOD);
    assertTestTrustList(&trustList);
    UA_TrustListDataType_clear(&trustList);
    ck_assert_uint_eq(trustListCallback.calls, 1);
    ck_assert(UA_NodeId_equal(&trustListCallback.applicationId, &app.nodeId));
    ck_assert(UA_QualifiedName_equal(&trustListCallback.certificateGroup,
                                     &groupName));
    ck_assert_uint_eq(trustListCallback.specifiedLists, UA_TRUSTLISTMASKS_ALL);

    /* Read-only */
    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(&fileId, "Writable", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_BOOLEAN]));
    ck_assert(!*(UA_Boolean*)v.data);
    UA_Variant_clear(&v);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(&fileId, UA_OPENFILEMODE_WRITE |
                               UA_OPENFILEMODE_ERASEEXISTING, &handle),
                      UA_STATUSCODE_BADNOTWRITABLE);

    /* The Properties of the TrustList */
    ck_assert_uint_eq(readPropertyValue(&fileId, "LastUpdateTime", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_UTCTIME]));
    ck_assert_int_ne(*(UA_UtcTime*)v.data, 0);
    UA_Variant_clear(&v);
    ck_assert_uint_eq(readPropertyValue(&fileId, "ActivityTimeout", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_DURATION]));
    ck_assert(*(UA_Double*)v.data == 60000.0);
    UA_Variant_clear(&v);

    /* The restarted receiver serves the TrustList again */
    if(_i == 0) {
        ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
        serverStarted = false;
        startup();
        UA_NodeId_clear(&fileId);
        fileId = findManagedTrustList(&app.nodeId, &groupName);
        ck_assert_uint_eq(readTrustListFile(&fileId, &trustList),
                          UA_STATUSCODE_GOOD);
        assertTestTrustList(&trustList);
        UA_TrustListDataType_clear(&trustList);
    }

    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
} END_TEST

/* Without the getTrustList callback, or if it fails, Open fails */
START_TEST(managedApplicationTrustListUnavailable) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    UA_StatusCode expected = UA_STATUSCODE_BADNOTSUPPORTED;
    if(_i == 1) {
        app.getTrustList = getTrustListCallback;
        trustListCallback.result = UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
        expected = UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    }
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName(0);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(&fileId, UA_OPENFILEMODE_READ, &handle),
                      expected);
    ck_assert_uint_eq(trustListCallback.calls, (_i == 1) ? 1 : 0);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
} END_TEST

/* The MaxTrustListSize of the application and the ActivityTimeout of the
 * receiver apply to the TrustLists of the application */
START_TEST(managedApplicationTrustListLimits) {
    UA_Double activityTimeout = 5000.0;
    ck_assert_uint_eq(UA_KeyValueMap_setScalar(
                          &receiver->drv.params,
                          UA_QUALIFIEDNAME(0, "activity-timeout"),
                          &activityTimeout, &UA_TYPES[UA_TYPES_DOUBLE]),
                      UA_STATUSCODE_GOOD);
    startup();
    UA_ManagedApplication app;
    initManagedApplication(&app);
    app.maxTrustListSize = 2u << 20;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);

    UA_QualifiedName groupName = testGroupName(0);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(&fileId, "MaxByteStringLength", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_UINT32]));
    ck_assert_uint_eq(*(UA_UInt32*)v.data, app.maxTrustListSize);
    UA_Variant_clear(&v);
    ck_assert_uint_eq(readPropertyValue(&fileId, "ActivityTimeout", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(*(UA_Double*)v.data == activityTimeout);
    UA_Variant_clear(&v);
    UA_NodeId_clear(&fileId);
} END_TEST

/* OpenWithMasks returns only the lists of the masks, also if the callback
 * returns more lists (Part 12, 7.8.2.3). Variants 4 to 7 copy the Methods
 * into the Objects. */
START_TEST(managedApplicationTrustListOpenWithMasks) {
    UA_Server_getConfig(server)->copyMethodsOnInstances = (_i >= 4);
    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    app.getTrustList = getTrustListCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_UInt32 masks = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES |
        UA_TRUSTLISTMASKS_ISSUERCRLS;
    UA_QualifiedName groupName = testGroupName((size_t)_i % 4);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openTrustListWithMasks(&fileId, masks, &handle),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(trustListCallback.calls, 1);
    ck_assert_uint_eq(trustListCallback.specifiedLists, masks);
    ck_assert(UA_QualifiedName_equal(&trustListCallback.certificateGroup,
                                     &groupName));

    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    ck_assert_uint_eq(readOpenTrustListFile(&fileId, handle, &trustList),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(trustList.specifiedLists, masks);
    ck_assert_uint_eq(trustList.trustedCertificatesSize, 1);
    ck_assert(UA_ByteString_equal(&trustList.trustedCertificates[0],
                                  &testTrustListEntries[0]));
    ck_assert_uint_eq(trustList.trustedCrlsSize, 0);
    ck_assert_uint_eq(trustList.issuerCertificatesSize, 0);
    ck_assert_uint_eq(trustList.issuerCrlsSize, 1);
    ck_assert(UA_ByteString_equal(&trustList.issuerCrls[0],
                                  &testTrustListEntries[3]));
    UA_TrustListDataType_clear(&trustList);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
} END_TEST

/* The TrustLists of the additional CertificateGroups share the OpenWithMasks
 * Method of the CertificateGroupType with other Objects of the type. The
 * receiver does not serve the TrustList of another Object. */
START_TEST(managedApplicationTrustListTypeMethod) {
    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    app.getTrustList = getTrustListCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_NodeId otherId;
    UA_ObjectAttributes attr = UA_ObjectAttributes_default;
    attr.displayName = UA_LOCALIZEDTEXT("", "OtherGroup");
    ck_assert_uint_eq(UA_Server_addObjectNode(server, UA_NODEID_NUMERIC(1, 0),
                                              UA_NS0ID(OBJECTSFOLDER),
                                              UA_NS0ID(ORGANIZES),
                                              UA_QUALIFIEDNAME(1, "OtherGroup"),
                                              UA_NS0ID(CERTIFICATEGROUPTYPE),
                                              attr, NULL, &otherId),
                      UA_STATUSCODE_GOOD);
    UA_QualifiedName path[2] = {
        UA_QUALIFIEDNAME(0, "TrustList"), UA_QUALIFIEDNAME(0, "OpenWithMasks")
    };
    UA_NodeId methodId = findChildNodeId(&otherId, 2, path);
    UA_NodeId otherTrustListId = findChildNodeId(&otherId, 1, path);
    UA_QualifiedName groupName = testGroupName(3);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_NodeId managedMethodId = findChildNodeId(&fileId, 1, &path[1]);
    ck_assert(UA_NodeId_equal(&methodId, &managedMethodId));

    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openTrustListWithMasks(&otherTrustListId,
                                             UA_TRUSTLISTMASKS_ALL, &handle),
                      UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_uint_eq(trustListCallback.calls, 0);

    /* The callback stays on the Method of the type until the receiver
     * stops */
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
    UA_MethodCallback callback = NULL;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, methodId,
                                                      &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(callback != NULL);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, methodId,
                                                      &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(callback == NULL);
    UA_NodeId_clear(&otherId);
    UA_NodeId_clear(&otherTrustListId);
    UA_NodeId_clear(&methodId);
    UA_NodeId_clear(&managedMethodId);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
} END_TEST

static UA_StatusCode
applicationMethodCallback(UA_Server *s, const UA_NodeId *sessionId,
                          void *sessionContext, const UA_NodeId *methodId,
                          void *methodContext, const UA_NodeId *objectId,
                          void *objectContext, size_t inputSize,
                          const UA_Variant *input, size_t outputSize,
                          UA_Variant *output) {
    return UA_STATUSCODE_BADNOTIMPLEMENTED;
}

static int applicationMethodContext;

/* The receiver installed the Method, or it has the callback and the context
 * of the application */
static void
assertMethodInstalled(const UA_NodeId *methodId, UA_Boolean installed) {
    UA_MethodCallback callback = NULL;
    void *context = NULL;
    UA_NodeLockMask mask = 0;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, *methodId,
                                                      &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeContext(server, *methodId, &context),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeLocks(server, *methodId, &mask),
                      UA_STATUSCODE_GOOD);
    if(!installed) {
        ck_assert(callback == applicationMethodCallback);
        ck_assert_ptr_eq(context, &applicationMethodContext);
        ck_assert_uint_eq(mask, 0);
        return;
    }
    ck_assert(callback != NULL && callback != applicationMethodCallback);
    ck_assert_ptr_eq(context, receiver);
    ck_assert_uint_eq(mask, UA_NODELOCK_CONTEXT | UA_NODELOCK_CALLBACKS);
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, *methodId,
                                                      applicationMethodCallback),
                      UA_STATUSCODE_BADNOTWRITABLE);
}

/* The receiver installs the Methods of the types that the Object references
 * like the Methods of the ServerConfiguration: it locks them and restores the
 * callback and the context of the application when it stops. Variant 1 copies
 * the Methods into the Object. The receiver locks the copies and leaves the
 * Methods of the types alone that the Object does not reference. */
START_TEST(managedApplicationTypeMethodsRestored) {
    UA_Boolean copyMethods = (_i == 1);
    UA_Server_getConfig(server)->copyMethodsOnInstances = copyMethods;

    /* GetCertificates is optional and never copied */
    const UA_NodeId typeMethods[2] = {
        UA_NS0ID(SERVERCONFIGURATIONTYPE_GETCERTIFICATES),
        UA_NS0ID(SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST)
    };
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_Server_setMethodNodeCallback(
                              server, typeMethods[i], applicationMethodCallback),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_Server_setNodeContext(server, typeMethods[i],
                                                   &applicationMethodContext),
                          UA_STATUSCODE_GOOD);
    }

    UA_ManagedApplication app;
    initManagedApplication(&app);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();
    assertMethodInstalled(&typeMethods[0], true);
    assertMethodInstalled(&typeMethods[1], !copyMethods);
    if(copyMethods) {
        UA_QualifiedName methodName = UA_QUALIFIEDNAME(0, "CreateSigningRequest");
        UA_NodeId copyId = findChildNodeId(&app.nodeId, 1, &methodName);
        ck_assert_uint_ne(copyId.namespaceIndex, 0);
        assertMethodInstalled(&copyId, true);
        UA_NodeId_clear(&copyId);
    }

    /* The Methods stay installed until the receiver stops */
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
    assertMethodInstalled(&typeMethods[0], true);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    serverStarted = false;
    for(size_t i = 0; i < 2; i++)
        assertMethodInstalled(&typeMethods[i], false);
    UA_NodeId_clear(&app.nodeId);
} END_TEST

/* The receiver cannot add an application whose Object references a Method of
 * a type that the application locked */
START_TEST(managedApplicationTypeMethodLocked) {
    UA_NodeId methodId = UA_NS0ID(SERVERCONFIGURATIONTYPE_GETCERTIFICATES);
    ck_assert_uint_eq(UA_Server_setMethodNodeCallback(server, methodId,
                                                      applicationMethodCallback),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, methodId,
                                             UA_NODELOCK_CALLBACKS),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    startup();

    UA_ManagedApplication app;
    initManagedApplication(&app);
    app.nodeId = UA_NODEID_NUMERIC(1, 70001);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert(!nodeExists(app.nodeId));
    UA_MethodCallback callback = NULL;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, methodId,
                                                      &callback),
                      UA_STATUSCODE_GOOD);
    ck_assert(callback == applicationMethodCallback);

    /* After the unlock, the receiver adds the application */
    ck_assert_uint_eq(UA_Server_pushNodeOwner(server, server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_setNodeLocks(server, methodId, 0),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_popNodeOwner(server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           NULL),
                      UA_STATUSCODE_GOOD);
    assertManagedApplicationNode(&app);
} END_TEST

/* Removing the application closes its open TrustLists */
START_TEST(managedApplicationRemoveWithOpenTrustList) {
    startup();
    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    app.getTrustList = getTrustListCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    UA_NodeId fileIds[4];
    for(size_t i = 0; i < 4; i++) {
        UA_QualifiedName groupName = testGroupName(i);
        fileIds[i] = findManagedTrustList(&app.nodeId, &groupName);
        UA_UInt32 handle = 0;
        ck_assert_uint_eq(openFile(&fileIds[i], UA_OPENFILEMODE_READ, &handle),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 4; i++) {
        ck_assert(!nodeExists(fileIds[i]));
        UA_NodeId_clear(&fileIds[i]);
    }
    clearTrustListCallback();
} END_TEST

/* The changes of the last applyChanges callback */
static struct {
    size_t calls;
    UA_StatusCode result; /* Returned by the callback */
    UA_NodeId applicationId;
    size_t trustListsSize;
    UA_QualifiedName certificateGroups[4];
    UA_TrustListDataType trustLists[4];
    size_t certificatesSize;
    UA_ManagedApplicationCertificate certificates[2];
} applyCallback;

static void
clearAppliedCertificate(UA_ManagedApplicationCertificate *c) {
    UA_QualifiedName_clear(&c->certificateGroup);
    UA_NodeId_clear(&c->certificateTypeId);
    UA_ByteString_clear(&c->certificate);
    UA_Array_delete(c->issuerCertificates, c->issuerCertificatesSize,
                    &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_String_clear(&c->privateKeyFormat);
    UA_ByteString_clear(&c->privateKey);
    memset(c, 0, sizeof(UA_ManagedApplicationCertificate));
}

static void
copyAppliedCertificate(const UA_ManagedApplicationCertificate *src,
                       UA_ManagedApplicationCertificate *dst) {
    memset(dst, 0, sizeof(UA_ManagedApplicationCertificate));
    UA_StatusCode res =
        UA_QualifiedName_copy(&src->certificateGroup, &dst->certificateGroup);
    res |= UA_NodeId_copy(&src->certificateTypeId, &dst->certificateTypeId);
    res |= UA_ByteString_copy(&src->certificate, &dst->certificate);
    res |= UA_Array_copy(src->issuerCertificates, src->issuerCertificatesSize,
                         (void**)&dst->issuerCertificates,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    dst->issuerCertificatesSize = src->issuerCertificatesSize;
    res |= UA_String_copy(&src->privateKeyFormat, &dst->privateKeyFormat);
    res |= UA_ByteString_copy(&src->privateKey, &dst->privateKey);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

static void
clearApplyCallbackChanges(void) {
    UA_NodeId_clear(&applyCallback.applicationId);
    for(size_t i = 0; i < applyCallback.trustListsSize; i++) {
        UA_QualifiedName_clear(&applyCallback.certificateGroups[i]);
        UA_TrustListDataType_clear(&applyCallback.trustLists[i]);
    }
    applyCallback.trustListsSize = 0;
    for(size_t i = 0; i < applyCallback.certificatesSize; i++)
        clearAppliedCertificate(&applyCallback.certificates[i]);
    applyCallback.certificatesSize = 0;
}

static void
clearApplyCallback(void) {
    clearApplyCallbackChanges();
    memset(&applyCallback, 0, sizeof(applyCallback));
}

static UA_StatusCode
applyChangesCallback(UA_Server *s, const UA_NodeId *applicationId,
                     void *applicationContext,
                     const UA_ManagedApplicationChanges *changes) {
    applyCallback.calls++;
    clearApplyCallbackChanges();
    ck_assert_uint_le(changes->trustListsSize, 4);
    ck_assert_uint_eq(UA_NodeId_copy(applicationId,
                                     &applyCallback.applicationId),
                      UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < changes->trustListsSize; i++) {
        ck_assert_uint_eq(UA_QualifiedName_copy(
                              &changes->trustLists[i].certificateGroup,
                              &applyCallback.certificateGroups[i]),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(UA_TrustListDataType_copy(
                              &changes->trustLists[i].trustList,
                              &applyCallback.trustLists[i]),
                          UA_STATUSCODE_GOOD);
    }
    applyCallback.trustListsSize = changes->trustListsSize;
    ck_assert_uint_le(changes->certificatesSize, 2);
    for(size_t i = 0; i < changes->certificatesSize; i++)
        copyAppliedCertificate(&changes->certificates[i],
                               &applyCallback.certificates[i]);
    applyCallback.certificatesSize = changes->certificatesSize;
    return applyCallback.result;
}

/* A managed application with all CertificateGroups, an empty TrustList and
 * the applyChanges callback */
static UA_TrustListDataType emptyTrustList = {
    UA_TRUSTLISTMASKS_ALL, 0, NULL, 0, NULL, 0, NULL, 0, NULL
};

static void
initWritableApplication(UA_ManagedApplication *app, char *name) {
    initManagedApplication(app);
    app->browseName = UA_QUALIFIEDNAME(1, name);
    addAllGroups(app);
    app->getTrustList = getTrustListCallback;
    app->applyChanges = applyChangesCallback;
    trustListCallback.trustList = &emptyTrustList;
}

/* Write the TrustList to the TrustList open for writing */
static UA_StatusCode
writeOpenTrustListFile(const UA_NodeId *fileId, UA_UInt32 handle,
                       const UA_TrustListDataType *trustList) {
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(trustList,
                                      &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                                      &encoded, NULL),
                      UA_STATUSCODE_GOOD);
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], &encoded, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_StatusCode res = callObjectMethod(fileId, "Write", 2, input, NULL);
    UA_ByteString_clear(&encoded);
    return res;
}

/* Open, write and CloseAndUpdate. A failed CloseAndUpdate keeps the handle,
 * so it is closed. */
static UA_StatusCode
writeTrustListFile(const UA_NodeId *fileId,
                   const UA_TrustListDataType *trustList) {
    UA_UInt32 handle = 0;
    UA_StatusCode res = openFile(fileId, UA_OPENFILEMODE_WRITE |
                                 UA_OPENFILEMODE_ERASEEXISTING, &handle);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    res = writeOpenTrustListFile(fileId, handle, trustList);
    UA_Variant input, output;
    UA_Variant_setScalar(&input, &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_init(&output);
    if(res == UA_STATUSCODE_GOOD)
        res = callObjectMethod(fileId, "CloseAndUpdate", 1, &input, &output);
    if(res == UA_STATUSCODE_GOOD) {
        /* ApplyChanges is required */
        ck_assert(UA_Variant_hasScalarType(&output,
                                           &UA_TYPES[UA_TYPES_BOOLEAN]));
        ck_assert(*(UA_Boolean*)output.data);
        UA_Variant_clear(&output);
    } else {
        callObjectMethod(fileId, "Close", 1, &input, NULL);
    }
    return res;
}

static UA_StatusCode
callApplyChanges(const UA_NodeId *objectId) {
    return callObjectMethod(objectId, "ApplyChanges", 0, NULL, NULL);
}

/* Open the TrustList for reading with Open and with OpenWithMasks. A handle
 * that opens is closed again. */
static void
assertTrustListReadable(const UA_NodeId *fileId, UA_StatusCode expected) {
    UA_TrustListDataType trustList;
    UA_TrustListDataType_init(&trustList);
    ck_assert_uint_eq(readTrustListFile(fileId, &trustList), expected);
    UA_TrustListDataType_clear(&trustList);
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openTrustListWithMasks(fileId, UA_TRUSTLISTMASKS_ALL,
                                             &handle), expected);
    if(expected != UA_STATUSCODE_GOOD)
        return;
    UA_Variant input;
    UA_Variant_setScalar(&input, &handle, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(callObjectMethod(fileId, "Close", 1, &input, NULL),
                      UA_STATUSCODE_GOOD);
}

static UA_UtcTime
readLastUpdateTime(const UA_NodeId *fileId) {
    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(fileId, "LastUpdateTime", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&v, &UA_TYPES[UA_TYPES_UTCTIME]));
    UA_UtcTime time = *(UA_UtcTime*)v.data;
    UA_Variant_clear(&v);
    return time;
}

/* The changes of the applyChanges callback: one TrustList with a single
 * trusted certificate */
static void
assertAppliedTrustList(const UA_ManagedApplication *app,
                       const UA_QualifiedName *groupName,
                       const UA_ByteString *trustedCertificate) {
    ck_assert_uint_eq(applyCallback.calls, 1);
    ck_assert(UA_NodeId_equal(&applyCallback.applicationId, &app->nodeId));
    ck_assert_uint_eq(applyCallback.trustListsSize, 1);
    ck_assert_uint_eq(applyCallback.certificatesSize, 0);
    ck_assert(UA_QualifiedName_equal(&applyCallback.certificateGroups[0],
                                     groupName));
    const UA_TrustListDataType *trustList = &applyCallback.trustLists[0];
    ck_assert_uint_eq(trustList->specifiedLists, UA_TRUSTLISTMASKS_ALL);
    ck_assert_uint_eq(trustList->trustedCertificatesSize,
                      trustedCertificate ? 1 : 0);
    if(trustedCertificate)
        ck_assert(UA_ByteString_equal(&trustList->trustedCertificates[0],
                                      trustedCertificate));
    ck_assert_uint_eq(trustList->trustedCrlsSize, 0);
    ck_assert_uint_eq(trustList->issuerCertificatesSize, 0);
    ck_assert_uint_eq(trustList->issuerCrlsSize, 0);
}

/* CloseAndUpdate stages the new TrustList. ApplyChanges on the Object of the
 * application passes it to the applyChanges callback. */
START_TEST(managedApplicationTrustListUpdate) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName((size_t)_i);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_Variant v;
    ck_assert_uint_eq(readPropertyValue(&fileId, "Writable", &v),
                      UA_STATUSCODE_GOOD);
    ck_assert(*(UA_Boolean*)v.data);
    UA_Variant_clear(&v);
    UA_UtcTime lastUpdateTime = readLastUpdateTime(&fileId);

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_TrustListDataType update;
    UA_TrustListDataType_init(&update);
    update.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    update.trustedCertificates = &certificate;
    update.trustedCertificatesSize = 1;
    ck_assert_uint_eq(writeTrustListFile(&fileId, &update), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(applyCallback.calls, 0);

    UA_fakeSleep(1000);
    ck_assert_uint_eq(callApplyChanges(&app.nodeId), UA_STATUSCODE_GOOD);
    assertAppliedTrustList(&app, &groupName, &certificate);
    ck_assert_int_gt(readLastUpdateTime(&fileId), lastUpdateTime);

    /* The transaction has ended */
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* The certificates of a TrustList are verified only for the Purpose
 * ApplicationCertificateType: the DefaultApplicationGroup and the additional
 * CertificateGroup (Part 12, 7.8.2.5). The issuer of the certificate is not
 * in the TrustList. */
START_TEST(managedApplicationTrustListVerification) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName((size_t)_i);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_ByteString certificate = {APPLICATION_CERT_DER_LENGTH,
                                 APPLICATION_CERT_DER_DATA};
    UA_TrustListDataType update;
    UA_TrustListDataType_init(&update);
    update.specifiedLists = UA_TRUSTLISTMASKS_TRUSTEDCERTIFICATES;
    update.trustedCertificates = &certificate;
    update.trustedCertificatesSize = 1;
    UA_Boolean verified = (_i == 0 || _i == 3);
    UA_StatusCode res = writeTrustListFile(&fileId, &update);
    if(verified) {
        ck_assert_uint_eq(res, UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
        /* Closing the TrustList ended the transaction without changes */
        ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                          UA_STATUSCODE_BADNOTHINGTODO);
        ck_assert_uint_eq(applyCallback.calls, 0);
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(callApplyChanges(&app.nodeId), UA_STATUSCODE_GOOD);
        assertAppliedTrustList(&app, &groupName, &certificate);
    }
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* A failed applyChanges callback ends the transaction without changes */
START_TEST(managedApplicationApplyChangesFails) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    applyCallback.result = UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName(1);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_UtcTime lastUpdateTime = readLastUpdateTime(&fileId);
    ck_assert_uint_eq(writeTrustListFile(&fileId, &emptyTrustList),
                      UA_STATUSCODE_GOOD);
    UA_fakeSleep(1000);
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    ck_assert_uint_eq(applyCallback.calls, 1);
    ck_assert_int_eq(readLastUpdateTime(&fileId), lastUpdateTime);
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* The transaction belongs to the Object of its first change. Changes to
 * other Objects wait until it ends. Removing the application ends it. */
START_TEST(managedApplicationTransactionOwner) {
    UA_ManagedApplication app, other;
    initWritableApplication(&app, "App");
    initWritableApplication(&other, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &other,
                                                           &other.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName defaultGroup = testGroupName(0);
    UA_QualifiedName httpsGroup = testGroupName(1);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &defaultGroup);
    UA_NodeId httpsFileId = findManagedTrustList(&app.nodeId, &httpsGroup);
    UA_NodeId otherFileId = findManagedTrustList(&other.nodeId, &defaultGroup);
    ck_assert_uint_eq(writeTrustListFile(&fileId, &emptyTrustList),
                      UA_STATUSCODE_GOOD);

    /* Other Objects have nothing to apply */
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                      UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(callApplyChanges(&other.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);

    /* Other Objects cannot be changed */
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(&otherFileId, UA_OPENFILEMODE_WRITE |
                               UA_OPENFILEMODE_ERASEEXISTING, &handle),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);
    ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                            &rsaSha256CertificateType),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);

    /* Another TrustList of the Object continues the transaction */
    ck_assert_uint_eq(writeTrustListFile(&httpsFileId, &emptyTrustList),
                      UA_STATUSCODE_GOOD);

    /* Removing the application discards its transaction */
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(writeTrustListFile(&otherFileId, &emptyTrustList),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callApplyChanges(&other.nodeId), UA_STATUSCODE_GOOD);
    assertAppliedTrustList(&other, &defaultGroup, NULL);

    UA_NodeId_clear(&fileId);
    UA_NodeId_clear(&httpsFileId);
    UA_NodeId_clear(&otherFileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* Only the TrustLists that are part of the transaction cannot be read (Part
 * 12, 7.8.2.2 and 7.8.2.3). The other TrustLists of the application, of
 * another application and of the ServerConfiguration stay readable. */
START_TEST(managedApplicationTrustListReadDuringTransaction) {
    UA_ManagedApplication app, other;
    initWritableApplication(&app, "App");
    initWritableApplication(&other, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &other,
                                                           &other.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName defaultGroup = testGroupName(0);
    UA_QualifiedName httpsGroup = testGroupName(1);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &defaultGroup);
    UA_NodeId httpsFileId = findManagedTrustList(&app.nodeId, &httpsGroup);
    UA_NodeId otherFileId = findManagedTrustList(&other.nodeId, &defaultGroup);
    UA_NodeId serverFileId = UA_NS0ID(
        SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);

    /* Staged */
    ck_assert_uint_eq(writeTrustListFile(&fileId, &emptyTrustList),
                      UA_STATUSCODE_GOOD);
    assertTrustListReadable(&fileId, UA_STATUSCODE_BADTRANSACTIONPENDING);
    assertTrustListReadable(&httpsFileId, UA_STATUSCODE_GOOD);
    assertTrustListReadable(&otherFileId, UA_STATUSCODE_GOOD);
    assertTrustListReadable(&serverFileId, UA_STATUSCODE_GOOD);

    /* Open for writing. The file locking of Part 20 refuses Open first. */
    UA_UInt32 handle = 0;
    ck_assert_uint_eq(openFile(&httpsFileId, UA_OPENFILEMODE_WRITE |
                               UA_OPENFILEMODE_ERASEEXISTING, &handle),
                      UA_STATUSCODE_GOOD);
    UA_UInt32 readHandle = 0;
    ck_assert_uint_eq(openFile(&httpsFileId, UA_OPENFILEMODE_READ, &readHandle),
                      UA_STATUSCODE_BADNOTREADABLE);
    ck_assert_uint_eq(openTrustListWithMasks(&httpsFileId, UA_TRUSTLISTMASKS_ALL,
                                             &readHandle),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);

    /* Close without CloseAndUpdate takes the TrustList out of the
     * transaction */
    UA_Variant input;
    UA_Variant_setScalar(&input, &handle, &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_uint_eq(callObjectMethod(&httpsFileId, "Close", 1, &input, NULL),
                      UA_STATUSCODE_GOOD);
    assertTrustListReadable(&httpsFileId, UA_STATUSCODE_GOOD);
    assertTrustListReadable(&fileId, UA_STATUSCODE_BADTRANSACTIONPENDING);

    /* The transaction ends with the staged TrustList applied */
    ck_assert_uint_eq(callApplyChanges(&app.nodeId), UA_STATUSCODE_GOOD);
    assertAppliedTrustList(&app, &defaultGroup, NULL);
    assertTrustListReadable(&fileId, UA_STATUSCODE_GOOD);

    UA_NodeId_clear(&fileId);
    UA_NodeId_clear(&httpsFileId);
    UA_NodeId_clear(&otherFileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

static UA_StatusCode
callAddCertificate(const UA_NodeId *fileId, UA_ByteString *certificate) {
    UA_Boolean isTrusted = true;
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[1], &isTrusted, &UA_TYPES[UA_TYPES_BOOLEAN]);
    return callObjectMethod(fileId, "AddCertificate", 2, input, NULL);
}

static UA_StatusCode
callRemoveCertificate(const UA_NodeId *fileId, UA_ByteString *certificate) {
    UA_Byte buf[40];
    UA_String thumbprint = {sizeof(buf), buf};
    ck_assert_uint_eq(UA_CertificateUtils_getThumbprint(certificate,
                                                        &thumbprint),
                      UA_STATUSCODE_GOOD);
    UA_Boolean isTrusted = true;
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &thumbprint, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[1], &isTrusted, &UA_TYPES[UA_TYPES_BOOLEAN]);
    return callObjectMethod(fileId, "RemoveCertificate", 2, input, NULL);
}

/* AddCertificate applies the TrustList with the certificate right away. The
 * issuers of the certificate must be in the TrustList (Part 12, 7.8.2.6). */
START_TEST(managedApplicationAddCertificate) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName(_i == 1 ? 1 : 0);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_UtcTime lastUpdateTime = readLastUpdateTime(&fileId);
    UA_fakeSleep(1000);
    if(_i < 2) {
        UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
        ck_assert_uint_eq(callAddCertificate(&fileId, &certificate),
                          UA_STATUSCODE_GOOD);
        assertAppliedTrustList(&app, &groupName, &certificate);
        ck_assert_int_gt(readLastUpdateTime(&fileId), lastUpdateTime);
    } else {
        UA_ByteString certificate = {APPLICATION_CERT_DER_LENGTH,
                                     APPLICATION_CERT_DER_DATA};
        ck_assert_uint_eq(callAddCertificate(&fileId, &certificate),
                          UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
        ck_assert_uint_eq(applyCallback.calls, 0);
    }
    /* No transaction is left */
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* RemoveCertificate applies the TrustList without the certificate right
 * away */
START_TEST(managedApplicationRemoveCertificate) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_TrustListDataType trustList = emptyTrustList;
    trustList.trustedCertificates = &certificate;
    trustList.trustedCertificatesSize = 1;
    trustListCallback.trustList = &trustList;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName((size_t)_i);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    ck_assert_uint_eq(callRemoveCertificate(&fileId, &certificate),
                      UA_STATUSCODE_GOOD);
    assertAppliedTrustList(&app, &groupName, NULL);
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* Without the applyChanges callback, the TrustLists are read-only (Part 12,
 * 7.8.2.6 and 7.8.2.7) */
START_TEST(managedApplicationTrustListReadOnly) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    app.applyChanges = NULL;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName(1);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    ck_assert_uint_eq(writeTrustListFile(&fileId, &emptyTrustList),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(callAddCertificate(&fileId, &certificate),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(callRemoveCertificate(&fileId, &certificate),
                      UA_STATUSCODE_BADNOTWRITABLE);
    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
} END_TEST

static UA_String privateKeyFormats[2] = {
    UA_STRING_STATIC("PEM"), UA_STRING_STATIC("PKCS8")
};

/* The UpdateCertificate Method of a managed application */
static UA_StatusCode
callManagedUpdateCertificate(const UA_NodeId *applicationId,
                             UA_NodeId *certificateGroupId,
                             UA_NodeId *certificateTypeId,
                             UA_ByteString *certificate,
                             UA_ByteString *issuers, size_t issuersSize,
                             UA_String *privateKeyFormat,
                             UA_ByteString *privateKey) {
    UA_String noFormat = UA_STRING_NULL;
    UA_ByteString noKey = UA_BYTESTRING_NULL;
    UA_Variant input[6], output;
    UA_Variant_setScalar(&input[0], certificateGroupId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], certificateTypeId,
                         &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], certificate, &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setArray(&input[3], issuers, issuersSize,
                        &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_setScalar(&input[4], privateKeyFormat ? privateKeyFormat :
                         &noFormat, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[5], privateKey ? privateKey : &noKey,
                         &UA_TYPES[UA_TYPES_BYTESTRING]);
    UA_Variant_init(&output);
    UA_StatusCode res = callObjectMethod(applicationId, "UpdateCertificate", 6,
                                         input, &output);
    if(res == UA_STATUSCODE_GOOD) {
        /* ApplyChanges is required */
        ck_assert(UA_Variant_hasScalarType(&output,
                                           &UA_TYPES[UA_TYPES_BOOLEAN]));
        ck_assert(*(UA_Boolean*)output.data);
        UA_Variant_clear(&output);
    }
    return res;
}

/* The NodeId of the CertificateGroup at the index (see testGroupName) */
static UA_NodeId
findTestGroup(const UA_NodeId *applicationId, size_t index) {
    UA_QualifiedName path[2] = {
        UA_QUALIFIEDNAME(0, "CertificateGroups"), testGroupName(index)
    };
    return findChildNodeId(applicationId, 2, path);
}

static void
assertAppliedCertificate(const UA_ManagedApplicationCertificate *c,
                         const UA_QualifiedName *groupName,
                         const UA_NodeId *certificateTypeId,
                         const UA_ByteString *certificate,
                         const UA_ByteString *issuer,
                         const UA_String *privateKeyFormat,
                         const UA_ByteString *privateKey) {
    ck_assert(UA_QualifiedName_equal(&c->certificateGroup, groupName));
    ck_assert(UA_NodeId_equal(&c->certificateTypeId, certificateTypeId));
    ck_assert(UA_ByteString_equal(&c->certificate, certificate));
    ck_assert_uint_eq(c->issuerCertificatesSize, issuer ? 1 : 0);
    if(issuer)
        ck_assert(UA_ByteString_equal(&c->issuerCertificates[0], issuer));
    UA_String noFormat = UA_STRING_NULL;
    UA_ByteString noKey = UA_BYTESTRING_NULL;
    ck_assert(UA_String_equal(&c->privateKeyFormat,
                              privateKeyFormat ? privateKeyFormat : &noFormat));
    ck_assert(UA_ByteString_equal(&c->privateKey,
                                  privateKey ? privateKey : &noKey));
}

/* UpdateCertificate stages the certificate of a CertificateGroup until
 * ApplyChanges. The certificate is verified with the TrustList of the
 * CertificateGroup for the Purpose ApplicationCertificateType. */
START_TEST(managedApplicationUpdateCertificate) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    app.supportedPrivateKeyFormats = privateKeyFormats;
    app.supportedPrivateKeyFormatsSize = 2;
    if(_i == 2) /* The type must fit the RSA key of the certificate */
        testGroups[2].certificateTypes = &rsaSha256CertificateType;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_ByteString applicationCertificate = {APPLICATION_CERT_DER_LENGTH,
                                            APPLICATION_CERT_DER_DATA};
    UA_ByteString rootCertificate = {ROOT_CERT_DER_LENGTH, ROOT_CERT_DER_DATA};
    UA_String pkcs8 = UA_STRING("PKCS8");
    UA_QualifiedName defaultGroup = testGroupName(0);
    UA_NodeId nullGroupId = UA_NODEID_NULL;
    switch(_i) {
    case 0: {
        /* The null CertificateGroupId selects the DefaultApplicationGroup.
         * The new private key matches the certificate. */
        ck_assert_uint_eq(callManagedUpdateCertificate(
                              &app.nodeId, &nullGroupId,
                              &rsaSha256CertificateType, &certificate,
                              &rootCertificate, 1, &pkcs8, &privateKey),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(applyCallback.calls, 0);
        ck_assert_uint_eq(callApplyChanges(&app.nodeId), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(applyCallback.calls, 1);
        ck_assert_uint_eq(applyCallback.trustListsSize, 0);
        ck_assert_uint_eq(applyCallback.certificatesSize, 1);
        assertAppliedCertificate(&applyCallback.certificates[0], &defaultGroup,
                                 &rsaSha256CertificateType, &certificate,
                                 &rootCertificate, &pkcs8, &privateKey);
        break;
    }
    case 1: {
        /* The application keeps the private key. The DefaultHttpsGroup has
         * no validation rules, so the issuer need not be in the
         * TrustList. */
        UA_NodeId groupId = findTestGroup(&app.nodeId, 1);
        ck_assert_uint_eq(callManagedUpdateCertificate(
                              &app.nodeId, &groupId, &httpsCertificateType,
                              &applicationCertificate, NULL, 0, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(callApplyChanges(&app.nodeId), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(applyCallback.certificatesSize, 1);
        UA_QualifiedName httpsGroup = testGroupName(1);
        assertAppliedCertificate(&applyCallback.certificates[0], &httpsGroup,
                                 &httpsCertificateType, &applicationCertificate,
                                 NULL, NULL, NULL);
        UA_NodeId_clear(&groupId);
        break;
    }
    case 2: {
        /* The issuer is not in the TrustList of the additional
         * CertificateGroup */
        UA_NodeId groupId = findTestGroup(&app.nodeId, 3);
        ck_assert_uint_eq(callManagedUpdateCertificate(
                              &app.nodeId, &groupId, &rsaSha256CertificateType,
                              &applicationCertificate, NULL, 0, NULL, NULL),
                          UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
        ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                          UA_STATUSCODE_BADNOTHINGTODO);
        UA_NodeId_clear(&groupId);
        break;
    }
    default: {
        /* The certificate is verified with the staged TrustList. Both
         * changes are applied together. */
        UA_ByteString issuers[2] = {
            rootCertificate,
            {INTERMEDIATE_CERT_DER_LENGTH, INTERMEDIATE_CERT_DER_DATA}
        };
        UA_ByteString crls[2] = {
            {ROOT_EMPTY_CRL_PEM_LENGTH, ROOT_EMPTY_CRL_PEM_DATA},
            {INTERMEDIATE_EMPTY_CRL_PEM_LENGTH, INTERMEDIATE_EMPTY_CRL_PEM_DATA}
        };
        UA_TrustListDataType update;
        UA_TrustListDataType_init(&update);
        update.specifiedLists = UA_TRUSTLISTMASKS_ISSUERCERTIFICATES |
            UA_TRUSTLISTMASKS_ISSUERCRLS;
        update.issuerCertificates = issuers;
        update.issuerCertificatesSize = 2;
        update.issuerCrls = crls;
        update.issuerCrlsSize = 2;
        ck_assert_uint_eq(callManagedUpdateCertificate(
                              &app.nodeId, &nullGroupId,
                              &rsaSha256CertificateType,
                              &applicationCertificate, NULL, 0, NULL, NULL),
                          UA_STATUSCODE_BADCERTIFICATECHAININCOMPLETE);
        UA_NodeId fileId = findManagedTrustList(&app.nodeId, &defaultGroup);
        ck_assert_uint_eq(writeTrustListFile(&fileId, &update),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(callManagedUpdateCertificate(
                              &app.nodeId, &nullGroupId,
                              &rsaSha256CertificateType,
                              &applicationCertificate, NULL, 0, NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(callApplyChanges(&app.nodeId), UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(applyCallback.trustListsSize, 1);
        ck_assert_uint_eq(applyCallback.trustLists[0].issuerCertificatesSize, 2);
        ck_assert_uint_eq(applyCallback.certificatesSize, 1);
        assertAppliedCertificate(&applyCallback.certificates[0], &defaultGroup,
                                 &rsaSha256CertificateType,
                                 &applicationCertificate, NULL, NULL, NULL);
        UA_NodeId_clear(&fileId);
        break;
    }
    }
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* UpdateCertificate fails without staging the certificate */
START_TEST(managedApplicationUpdateCertificateFails) {
    UA_ManagedApplication app, other;
    initWritableApplication(&app, "App");
    app.supportedPrivateKeyFormats = privateKeyFormats;
    app.supportedPrivateKeyFormatsSize = 2;
    if(_i == 6)
        app.applyChanges = NULL;
    initWritableApplication(&other, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &other,
                                                           &other.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_ByteString otherKey = {APPLICATION_KEY_DER_LENGTH,
                              APPLICATION_KEY_DER_DATA};
    UA_String pkcs8 = UA_STRING("PKCS8");
    UA_String pfx = UA_STRING("PFX");
    UA_NodeId groupId = UA_NODEID_NULL;
    UA_NodeId typeId = rsaSha256CertificateType;
    UA_String *format = NULL;
    UA_ByteString *key = NULL;
    UA_StatusCode expected = UA_STATUSCODE_BADINVALIDARGUMENT;
    switch(_i) {
    case 0: /* A CertificateGroup of another application */
        groupId = findTestGroup(&other.nodeId, 0);
        break;
    case 1: /* A CertificateType of another CertificateGroup */
        typeId = eccNistP256CertificateType;
        break;
    case 2: /* A CertificateGroup without CertificateTypes */
        groupId = findTestGroup(&app.nodeId, 2);
        break;
    case 3: /* A certificate that does not parse */
        certificate = testTrustListEntries[0];
        expected = UA_STATUSCODE_BADCERTIFICATEINVALID;
        break;
    case 4: /* A PrivateKeyFormat that is not supported */
        format = &pfx;
        key = &privateKey;
        expected = UA_STATUSCODE_BADNOTSUPPORTED;
        break;
    case 5: /* A private key of another certificate */
        format = &privateKeyFormats[0]; /* APPLICATION_KEY_DER_DATA is PEM */
        key = &otherKey;
        expected = UA_STATUSCODE_BADCERTIFICATEINVALID;
        break;
    default: /* Without the applyChanges callback */
        expected = UA_STATUSCODE_BADNOTSUPPORTED;
        break;
    }
    ck_assert_uint_eq(callManagedUpdateCertificate(&app.nodeId, &groupId,
                                                   &typeId, &certificate,
                                                   NULL, 0, format, key),
                      expected);
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(applyCallback.calls, 0);
    UA_NodeId_clear(&groupId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* UpdateCertificate of a managed application waits for the transaction of
 * the ServerConfiguration */
START_TEST(managedApplicationUpdateCertificateTransaction) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                            &rsaSha256CertificateType),
                      UA_STATUSCODE_GOOD);
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_NodeId nullGroupId = UA_NODEID_NULL;
    ck_assert_uint_eq(callManagedUpdateCertificate(
                          &app.nodeId, &nullGroupId, &rsaSha256CertificateType,
                          &certificate, NULL, 0, NULL, NULL),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);
    ck_assert_uint_eq(callApplyChanges(&app.nodeId),
                      UA_STATUSCODE_BADNOTHINGTODO);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* A transaction with only a staged certificate has no TrustList. All
 * TrustLists stay readable. Variant 0 stages the certificate of the
 * ServerConfiguration, variant 1 the certificate of the managed
 * application. */
START_TEST(trustListsReadableWithStagedCertificate) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    if(_i == 0) {
        ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                                &rsaSha256CertificateType),
                          UA_STATUSCODE_GOOD);
    } else {
        UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
        UA_ByteString rootCertificate = {ROOT_CERT_DER_LENGTH,
                                         ROOT_CERT_DER_DATA};
        UA_NodeId nullGroupId = UA_NODEID_NULL;
        ck_assert_uint_eq(callManagedUpdateCertificate(
                              &app.nodeId, &nullGroupId,
                              &rsaSha256CertificateType, &certificate,
                              &rootCertificate, 1, NULL, NULL),
                          UA_STATUSCODE_GOOD);
    }

    UA_QualifiedName defaultGroup = testGroupName(0);
    UA_QualifiedName httpsGroup = testGroupName(1);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &defaultGroup);
    UA_NodeId httpsFileId = findManagedTrustList(&app.nodeId, &httpsGroup);
    UA_NodeId serverFileId = UA_NS0ID(
        SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST);
    assertTrustListReadable(&fileId, UA_STATUSCODE_GOOD);
    assertTrustListReadable(&httpsFileId, UA_STATUSCODE_GOOD);
    assertTrustListReadable(&serverFileId, UA_STATUSCODE_GOOD);

    UA_NodeId_clear(&fileId);
    UA_NodeId_clear(&httpsFileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* The arguments of the last getCertificates or getRejectedList callback */
static struct {
    size_t calls;
    UA_StatusCode result; /* Returned by the callback */
    UA_QualifiedName certificateGroup;
} certificatesCallback;

static void
clearCertificatesCallback(void) {
    UA_QualifiedName_clear(&certificatesCallback.certificateGroup);
    memset(&certificatesCallback, 0, sizeof(certificatesCallback));
}

static UA_ByteString testCertificates[2] = {
    {CERT_DER_LENGTH, CERT_DER_DATA},
    {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA}
};

/* A certificate of the RsaSha256ApplicationCertificateType and one of the
 * HttpsCertificateType, regardless of the CertificateGroup */
static UA_StatusCode
getCertificatesCallback(UA_Server *s, const UA_NodeId *applicationId,
                        void *applicationContext,
                        const UA_QualifiedName *certificateGroup,
                        size_t *certificatesSize,
                        UA_NodeId **certificateTypeIds,
                        UA_ByteString **certificates) {
    certificatesCallback.calls++;
    UA_QualifiedName_clear(&certificatesCallback.certificateGroup);
    ck_assert_uint_eq(UA_QualifiedName_copy(certificateGroup,
                                            &certificatesCallback.certificateGroup),
                      UA_STATUSCODE_GOOD);
    if(certificatesCallback.result != UA_STATUSCODE_GOOD)
        return certificatesCallback.result;
    UA_NodeId typeIds[2] = {rsaSha256CertificateType, httpsCertificateType};
    ck_assert_uint_eq(UA_Array_copy(typeIds, 2, (void**)certificateTypeIds,
                                    &UA_TYPES[UA_TYPES_NODEID]),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Array_copy(testCertificates, 2, (void**)certificates,
                                    &UA_TYPES[UA_TYPES_BYTESTRING]),
                      UA_STATUSCODE_GOOD);
    *certificatesSize = 2;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
getRejectedListCallback(UA_Server *s, const UA_NodeId *applicationId,
                        void *applicationContext, size_t *rejectedListSize,
                        UA_ByteString **rejectedList) {
    certificatesCallback.calls++;
    if(certificatesCallback.result != UA_STATUSCODE_GOOD)
        return certificatesCallback.result;
    ck_assert_uint_eq(UA_Array_copy(testCertificates, 2, (void**)rejectedList,
                                    &UA_TYPES[UA_TYPES_BYTESTRING]),
                      UA_STATUSCODE_GOOD);
    *rejectedListSize = 2;
    return UA_STATUSCODE_GOOD;
}

/* Call a Method of the Object with the outputs */
static UA_StatusCode
callObjectMethodOutputs(const UA_NodeId *objectId, char *method,
                        size_t inputSize, UA_Variant *input,
                        size_t outputSize, UA_Variant *output) {
    UA_QualifiedName methodName = UA_QUALIFIEDNAME(0, method);
    UA_NodeId methodId = findChildNodeId(objectId, 1, &methodName);
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = *objectId;
    request.methodId = methodId;
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode res = result.statusCode;
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert_uint_eq(result.outputArgumentsSize, outputSize);
        for(size_t i = 0; i < outputSize; i++)
            ck_assert_uint_eq(UA_Variant_copy(&result.outputArguments[i],
                                              &output[i]),
                              UA_STATUSCODE_GOOD);
    }
    UA_CallMethodResult_clear(&result);
    UA_NodeId_clear(&methodId);
    return res;
}

/* GetCertificates returns the certificates of the CertificateTypes of the
 * CertificateGroup. GetCertificates is optional in the
 * ServerConfigurationType, so the Object references the Method of the type.
 * Variant 7 copies the other Methods into the Objects. */
START_TEST(managedApplicationGetCertificates) {
    UA_Server_getConfig(server)->copyMethodsOnInstances = (_i == 7);
    UA_ManagedApplication app, other;
    initWritableApplication(&app, "App");
    app.getCertificates = getCertificatesCallback;
    if(_i == 5)
        app.getCertificates = NULL;
    if(_i == 6)
        certificatesCallback.result = UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    initWritableApplication(&other, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &other,
                                                           &other.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_NodeId groupId = UA_NODEID_NULL;
    size_t groupIndex = 0;
    size_t expectedIndex = 0; /* In testCertificates */
    size_t expectedSize = 1;
    size_t expectedCalls = 1;
    UA_StatusCode expected = UA_STATUSCODE_GOOD;
    switch(_i) {
    case 1: /* The DefaultHttpsGroup */
        groupIndex = 1;
        groupId = findTestGroup(&app.nodeId, 1);
        expectedIndex = 1;
        break;
    case 2: /* No certificate of the CertificateTypes of the group */
        groupIndex = 3;
        groupId = findTestGroup(&app.nodeId, 3);
        expectedSize = 0;
        break;
    case 3: /* A CertificateGroup without CertificateTypes */
        groupId = findTestGroup(&app.nodeId, 2);
        expectedSize = 0;
        expectedCalls = 0;
        break;
    case 4: /* A CertificateGroup of another application */
        groupId = findTestGroup(&other.nodeId, 0);
        expected = UA_STATUSCODE_BADINVALIDARGUMENT;
        expectedCalls = 0;
        break;
    case 5: /* Without the callback */
        expected = UA_STATUSCODE_BADNOTSUPPORTED;
        expectedCalls = 0;
        break;
    case 6: /* The callback fails */
        expected = UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
        break;
    default: /* The null CertificateGroupId selects the
              * DefaultApplicationGroup */
        break;
    }

    UA_Variant input, output[2];
    UA_Variant_setScalar(&input, &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    memset(output, 0, sizeof(output));
    ck_assert_uint_eq(callObjectMethodOutputs(&app.nodeId, "GetCertificates",
                                              1, &input, 2, output),
                      expected);
    ck_assert_uint_eq(certificatesCallback.calls, expectedCalls);
    if(expectedCalls > 0) {
        UA_QualifiedName groupName = testGroupName(groupIndex);
        ck_assert(UA_QualifiedName_equal(&certificatesCallback.certificateGroup,
                                         &groupName));
    }
    if(expected == UA_STATUSCODE_GOOD) {
        ck_assert(UA_Variant_hasArrayType(&output[0], &UA_TYPES[UA_TYPES_NODEID]));
        ck_assert(UA_Variant_hasArrayType(&output[1],
                                          &UA_TYPES[UA_TYPES_BYTESTRING]));
        ck_assert(!UA_Variant_isScalar(&output[0]));
        ck_assert(!UA_Variant_isScalar(&output[1]));
        ck_assert_uint_eq(output[0].arrayLength, expectedSize);
        ck_assert_uint_eq(output[1].arrayLength, expectedSize);
        if(expectedSize > 0) {
            UA_NodeId expectedType = (expectedIndex == 0) ?
                rsaSha256CertificateType : httpsCertificateType;
            ck_assert(UA_NodeId_equal((UA_NodeId*)output[0].data,
                                      &expectedType));
            ck_assert(UA_ByteString_equal((UA_ByteString*)output[1].data,
                                          &testCertificates[expectedIndex]));
        }
    }
    UA_Variant_clear(&output[0]);
    UA_Variant_clear(&output[1]);

    /* The Method of the type stays without the callback */
    if(_i == 0 || _i == 7) {
        UA_NodeId methodId = UA_NS0ID(SERVERCONFIGURATIONTYPE_GETCERTIFICATES);
        ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
        serverStarted = false;
        ck_assert(nodeExists(methodId));
        UA_MethodCallback callback = NULL;
        ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, methodId,
                                                          &callback),
                          UA_STATUSCODE_GOOD);
        ck_assert(callback == NULL);
    }
    UA_NodeId_clear(&groupId);
    clearTrustListCallback();
    clearCertificatesCallback();
} END_TEST

/* GetRejectedList returns the list of the callback. It is empty without the
 * callback. */
START_TEST(managedApplicationGetRejectedList) {
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    app.getRejectedList = (_i == 1) ? NULL : getRejectedListCallback;
    if(_i == 2)
        certificatesCallback.result = UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_Variant output;
    UA_Variant_init(&output);
    UA_StatusCode res = callObjectMethodOutputs(&app.nodeId, "GetRejectedList",
                                                0, NULL, 1, &output);
    if(_i == 2) {
        ck_assert_uint_eq(res, UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    } else {
        ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
        ck_assert(UA_Variant_hasArrayType(&output,
                                          &UA_TYPES[UA_TYPES_BYTESTRING]));
        ck_assert(!UA_Variant_isScalar(&output));
        size_t expectedSize = (_i == 0) ? 2 : 0;
        ck_assert_uint_eq(output.arrayLength, expectedSize);
        for(size_t i = 0; i < expectedSize; i++)
            ck_assert(UA_ByteString_equal(&((UA_ByteString*)output.data)[i],
                                          &testCertificates[i]));
    }
    ck_assert_uint_eq(certificatesCallback.calls, (_i == 1) ? 0 : 1);
    UA_Variant_clear(&output);
    clearTrustListCallback();
    clearCertificatesCallback();
} END_TEST

/* Another Object of the type has the NodeId of an application, so the start
 * leaves out the Object of the application. The Methods of the type that the
 * other Object references do not call the application. */
START_TEST(managedApplicationNodeIdConflictMethods) {
    const UA_NodeId objectId = UA_NODEID_STRING(1, "managed-app");
    ck_assert_uint_eq(UA_Server_addObjectNode(
                          server, objectId, UA_NS0ID(OBJECTSFOLDER),
                          UA_NS0ID(ORGANIZES), UA_QUALIFIEDNAME(1, "Unmanaged"),
                          UA_NS0ID(APPLICATIONCONFIGURATIONTYPE),
                          UA_ObjectAttributes_default, NULL, NULL),
                      UA_STATUSCODE_GOOD);
    UA_ManagedApplication conflicting;
    initManagedApplication(&conflicting);
    conflicting.nodeId = objectId;
    conflicting.createSigningRequest = createSigningRequestCallback;
    conflicting.getRejectedList = getRejectedListCallback;
    conflicting.applyChanges = applyChangesCallback;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver,
                                                           &conflicting, NULL),
                      UA_STATUSCODE_GOOD);

    /* The Object of another application sets the callbacks of the Methods of
     * the type */
    UA_ManagedApplication app;
    initManagedApplication(&app);
    app.browseName = UA_QUALIFIEDNAME(1, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();
    assertManagedApplicationNode(&app);

    CsrArguments args;
    initCsrArguments(&args);
    UA_ByteString csr = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(callCreateSigningRequest(
                          objectId,
                          UA_NS0ID(SERVERCONFIGURATIONTYPE_CREATESIGNINGREQUEST),
                          &args, &csr),
                      UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_uint_eq(csr.length, 0);
    UA_Variant output;
    UA_Variant_init(&output);
    ck_assert_uint_eq(callObjectMethodOutputs(&objectId, "GetRejectedList",
                                              0, NULL, 1, &output),
                      UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_uint_eq(callObjectMethodOutputs(&objectId, "ApplyChanges",
                                              0, NULL, 0, NULL),
                      UA_STATUSCODE_BADNOTIMPLEMENTED);
    ck_assert_uint_eq(csrCallback.calls, 0);
    ck_assert_uint_eq(certificatesCallback.calls, 0);
    ck_assert_uint_eq(applyCallback.calls, 0);
    clearCsrCallback();
    clearCertificatesCallback();
    clearApplyCallback();
} END_TEST

/* A managed application that removes itself in one of its callbacks */
static struct {
    UA_Boolean armed; /* Remove at the next callback */
    size_t calls;
    UA_StatusCode result; /* Of UA_GDSReceiver_removeManagedApplication */
} selfRemoval;

static void
removeSelf(const UA_NodeId *applicationId) {
    if(!selfRemoval.armed)
        return;
    selfRemoval.armed = false;
    selfRemoval.calls++;
    /* The removal can free the memory of applicationId */
    UA_NodeId id;
    ck_assert_uint_eq(UA_NodeId_copy(applicationId, &id), UA_STATUSCODE_GOOD);
    selfRemoval.result = UA_GDSReceiver_removeManagedApplication(receiver, id);
    UA_NodeId_clear(&id);
}

static UA_StatusCode
applyChangesRemovesSelf(UA_Server *s, const UA_NodeId *applicationId,
                        void *applicationContext,
                        const UA_ManagedApplicationChanges *changes) {
    removeSelf(applicationId);
    return UA_STATUSCODE_GOOD;
}

/* Returns the test certificate as the certificate of the
 * RsaSha256ApplicationCertificateType */
static UA_StatusCode
getCertificatesRemovesSelf(UA_Server *s, const UA_NodeId *applicationId,
                           void *applicationContext,
                           const UA_QualifiedName *certificateGroup,
                           size_t *certificatesSize,
                           UA_NodeId **certificateTypeIds,
                           UA_ByteString **certificates) {
    removeSelf(applicationId);
    ck_assert_uint_eq(UA_Array_copy(&rsaSha256CertificateType, 1,
                                    (void**)certificateTypeIds,
                                    &UA_TYPES[UA_TYPES_NODEID]),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Array_copy(&testCertificates[0], 1,
                                    (void**)certificates,
                                    &UA_TYPES[UA_TYPES_BYTESTRING]),
                      UA_STATUSCODE_GOOD);
    *certificatesSize = 1;
    return UA_STATUSCODE_GOOD;
}

/* Returns the empty TrustList */
static UA_StatusCode
getTrustListRemovesSelf(UA_Server *s, const UA_NodeId *applicationId,
                        void *applicationContext,
                        const UA_QualifiedName *certificateGroup,
                        UA_TrustListDataType *trustList) {
    removeSelf(applicationId);
    return UA_TrustListDataType_copy(&emptyTrustList, trustList);
}

/* A managed application removes itself in a callback. The Method that called
 * the callback must not use the freed application: the receiver refuses the
 * removal or finishes it after the callback. The Method can fail. The
 * variants remove the application in the callback of:
 * 0: ApplyChanges (applyChanges)
 * 1: AddCertificate (applyChanges)
 * 2: GetCertificates (getCertificates)
 * 3: Open for reading (getTrustList)
 * 4: CloseAndUpdate of the DefaultApplicationGroup (getTrustList to verify
 *    the update)
 * 5: CloseAndUpdate of the DefaultHttpsGroup (getTrustList to stage the
 *    TrustList) */
START_TEST(managedApplicationRemovedInCallback) {
    memset(&selfRemoval, 0, sizeof(selfRemoval));
    UA_ManagedApplication app;
    initWritableApplication(&app, "App");
    if(_i <= 1)
        app.applyChanges = applyChangesRemovesSelf;
    else if(_i == 2)
        app.getCertificates = getCertificatesRemovesSelf;
    else
        app.getTrustList = getTrustListRemovesSelf;
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();

    UA_QualifiedName groupName = testGroupName(_i == 5 ? 1 : 0);
    UA_NodeId fileId = findManagedTrustList(&app.nodeId, &groupName);
    if(_i == 0)
        ck_assert_uint_eq(writeTrustListFile(&fileId, &emptyTrustList),
                          UA_STATUSCODE_GOOD);

    /* CloseAndUpdate is called without writeTrustListFile. Its Close after a
     * failure would not find the TrustList of the removed application. */
    UA_UInt32 handle = 0;
    if(_i >= 4) {
        ck_assert_uint_eq(openFile(&fileId, UA_OPENFILEMODE_WRITE |
                                   UA_OPENFILEMODE_ERASEEXISTING, &handle),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(writeOpenTrustListFile(&fileId, handle,
                                                 &emptyTrustList),
                          UA_STATUSCODE_GOOD);
    }

    selfRemoval.armed = true;
    switch(_i) {
    case 0:
        callApplyChanges(&app.nodeId);
        break;
    case 1: {
        UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
        callAddCertificate(&fileId, &certificate);
        break;
    }
    case 2: {
        /* The null CertificateGroupId selects the DefaultApplicationGroup */
        UA_NodeId groupId = UA_NODEID_NULL;
        UA_Variant input, output[2];
        UA_Variant_setScalar(&input, &groupId, &UA_TYPES[UA_TYPES_NODEID]);
        memset(output, 0, sizeof(output));
        callObjectMethodOutputs(&app.nodeId, "GetCertificates", 1, &input,
                                2, output);
        UA_Variant_clear(&output[0]);
        UA_Variant_clear(&output[1]);
        break;
    }
    case 3:
        openFile(&fileId, UA_OPENFILEMODE_READ, &handle);
        break;
    default: {
        UA_Variant input;
        UA_Variant_setScalar(&input, &handle, &UA_TYPES[UA_TYPES_UINT32]);
        callObjectMethod(&fileId, "CloseAndUpdate", 1, &input, NULL);
        break;
    }
    }
    ck_assert_uint_eq(selfRemoval.calls, 1);

    /* Run the EventLoop for a removal after the callback */
    UA_Server_run_iterate(server, false);

    /* The application is removed once: in the callback, or now if the
     * receiver refused the removal in the callback */
    UA_StatusCode expected = (selfRemoval.result == UA_STATUSCODE_GOOD) ?
        UA_STATUSCODE_BADNODEIDUNKNOWN : UA_STATUSCODE_GOOD;
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      expected);
    ck_assert(!nodeExists(app.nodeId));
    ck_assert(!nodeExists(fileId));

    UA_NodeId_clear(&fileId);
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

/* Without an RSA endpoint, no certificate type can be updated. The
 * CertificateTypes are an empty array, and the methods are still bound. */
START_TEST(noUpdatableCertificateType) {
    UA_Server *plainServer = UA_Server_newForUnitTest();
    ck_assert_ptr_nonnull(plainServer);
    UA_GDSReceiver *plainReceiver = UA_GDSReceiver_new();
    ck_assert_ptr_nonnull(plainReceiver);
    ck_assert_uint_eq(UA_Server_addDriver(plainServer, &plainReceiver->drv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(plainServer), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(plainReceiver->drv.state, UA_LIFECYCLESTATE_STARTED);

    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(plainServer, UA_NODEID_NUMERIC(0,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_CERTIFICATETYPES),
        &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_NODEID]));
    ck_assert_uint_eq(value.arrayLength, 0);
    UA_Variant_clear(&value);

    void *methodContext = NULL;
    ck_assert_uint_eq(UA_Server_getNodeContext(
                          plainServer,
                          UA_NODEID_NUMERIC(
                              0, UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES),
                          &methodContext),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(methodContext, plainReceiver);

    ck_assert_uint_eq(UA_Server_run_shutdown(plainServer), UA_STATUSCODE_GOOD);
    UA_Server_delete(plainServer);
} END_TEST

#ifdef UA_ENABLE_RBAC
/* Only the role setup needs the CertificateGroups folder. Without it, the role
 * setup fails. This is only logged, as the AccessControl can restrict the
 * methods as well. The receiver starts with its push methods. */
START_TEST(failedRoleSetupKeepsMethods) {
    const UA_NodeId folder = UA_NODEID_NUMERIC(
        0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS);
    const UA_UInt32 groups[] = {
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP
    };
    /* Detach the groups so that they are not deleted with the folder */
    for(size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        ck_assert_uint_eq(UA_Server_deleteReference(
                              server, folder, UA_NS0ID(HASCOMPONENT), true,
                              UA_EXPANDEDNODEID_NUMERIC(0, groups[i]), true),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_deleteNode(server, folder, true),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    serverStarted = true;
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);

    void *methodContext = NULL;
    ck_assert_uint_eq(UA_Server_getNodeContext(
                          server,
                          UA_NODEID_NUMERIC(
                              0, UA_NS0ID_SERVERCONFIGURATION_UPDATECERTIFICATE),
                          &methodContext),
                      UA_STATUSCODE_GOOD);
    ck_assert_ptr_eq(methodContext, receiver);
    ck_assert_uint_eq(stageAndApplyCertificateUpdate(), UA_STATUSCODE_GOOD);
} END_TEST
#endif

static void
setupLocalMethods(void) {
    setup();
    ck_assert_uint_eq(receiver->drv.start(&receiver->drv), UA_STATUSCODE_GOOD);
}

static void
teardownLocalMethods(void) {
    receiver->drv.stop(&receiver->drv);
    teardown();
}

static unsigned rejectedGroups;
static int rejectedFailureGroup;
static unsigned rejectedCalls[2];

static UA_StatusCode
getRejectedListFixture(UA_CertificateGroup *group, UA_ByteString **list, size_t *size) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    size_t index = group == &config->secureChannelPKI ? 0 : 1;
    rejectedCalls[index]++;
    UA_ByteString certificates[2] = {
        {CERT_DER_LENGTH, CERT_DER_DATA},
        {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA}
    };
    *size = (rejectedGroups & (1u << index)) ? (2 - index) : 0;
    UA_StatusCode res = UA_Array_copy(certificates, *size, (void **)list,
                                      &UA_TYPES[UA_TYPES_BYTESTRING]);
    if(res != UA_STATUSCODE_GOOD)
        return res;
    /* A failing backend can still return owned partial results. */
    if((int)index == rejectedFailureGroup)
        return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    return UA_STATUSCODE_GOOD;
}

START_TEST(rejectedListsCombineCertificateGroups) {
    rejectedGroups = _i < 4 ? (unsigned)_i : 3;
    rejectedFailureGroup = _i < 4 ? -1 : _i - 4;
    memset(rejectedCalls, 0, sizeof(rejectedCalls));
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->secureChannelPKI.getRejectedList = getRejectedListFixture;
    config->sessionPKI.getRejectedList = getRejectedListFixture;

    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    request.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_GETREJECTEDLIST);
    UA_CallMethodResult result = UA_Server_call(server, &request);
    ck_assert_uint_eq(rejectedCalls[0], 1);
    ck_assert_uint_eq(rejectedCalls[1], rejectedFailureGroup == 0 ? 0 : 1);
    if(rejectedFailureGroup >= 0) {
        ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
        for(size_t i = 0; i < result.outputArgumentsSize; i++)
            ck_assert(UA_Variant_isEmpty(&result.outputArguments[i]));
    } else {
        ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(result.outputArgumentsSize, 1);
        UA_Variant *output = &result.outputArguments[0];
        ck_assert(UA_Variant_hasArrayType(output, &UA_TYPES[UA_TYPES_BYTESTRING]));
        size_t count = (rejectedGroups & 1u ? 2 : 0) + (rejectedGroups & 2u ? 1 : 0);
        ck_assert_uint_eq(output->arrayLength, count);
        UA_ByteString *certificates = (UA_ByteString *)output->data;
        UA_ByteString expected[2] = {
            {CERT_DER_LENGTH, CERT_DER_DATA},
            {APPLICATION_CERT_DER_LENGTH, APPLICATION_CERT_DER_DATA}
        };
        size_t offset = 0;
        if(rejectedGroups & 1u) {
            ck_assert(UA_ByteString_equal(&certificates[0], &expected[0]));
            ck_assert(UA_ByteString_equal(&certificates[1], &expected[1]));
            offset = 2;
        }
        if(rejectedGroups & 2u)
            ck_assert(UA_ByteString_equal(&certificates[offset], &expected[0]));
    }
    UA_CallMethodResult_clear(&result);
} END_TEST

#define APP_TRUSTLIST_ID(SUFFIX) \
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_##SUFFIX

static void
setupLocalTrustLists(void) {
    setup();
    /* The lifecycle fixture accepts all certificates. File operations need
     * certificate groups that actually store and update trust lists. */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup *groups[2] = {&config->secureChannelPKI, &config->sessionPKI};
    UA_NodeId ids[2] = {
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP),
        UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP)
    };
    UA_TrustListDataType list;
    UA_TrustListDataType_init(&list);
    list.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    for(size_t i = 0; i < 2; i++) {
        groups[i]->clear(groups[i]);
        ck_assert_uint_eq(UA_CertificateGroup_Memorystore(groups[i], &ids[i], &list,
            config->logging, NULL), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(receiver->drv.start(&receiver->drv), UA_STATUSCODE_GOOD);
}

static UA_StatusCode
callTrustList(UA_UInt32 objectId, UA_UInt32 methodId, size_t inputSize,
               UA_Variant *input, UA_Variant *output) {
    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, objectId);
    request.methodId = UA_NODEID_NUMERIC(0, methodId);
    request.inputArgumentsSize = inputSize;
    request.inputArguments = input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    UA_StatusCode res = result.statusCode;
    if(res == UA_STATUSCODE_GOOD && output) {
        ck_assert_uint_eq(result.outputArgumentsSize, 1);
        res = UA_Variant_copy(&result.outputArguments[0], output);
    }
    UA_CallMethodResult_clear(&result);
    return res;
}

static UA_StatusCode
callLocalTrustList(UA_UInt32 methodId, size_t inputSize, UA_Variant *input,
                   UA_Variant *output) {
    return callTrustList(
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
        methodId, inputSize, input, output);
}

static UA_UInt32
openLocalTrustList(UA_Byte mode) {
    UA_Variant input, output;
    UA_Variant_setScalar(&input, &mode, &UA_TYPES[UA_TYPES_BYTE]);
    UA_Variant_init(&output);
    ck_assert_uint_eq(callLocalTrustList(APP_TRUSTLIST_ID(OPEN), 1, &input, &output),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT32]));
    UA_UInt32 handle = *(UA_UInt32 *)output.data;
    UA_Variant_clear(&output);
    return handle;
}

static UA_StatusCode
localFileOperation(UA_UInt32 methodId, UA_UInt32 handle, void *argument,
                    const UA_DataType *argumentType, UA_Variant *output) {
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    if(argument)
        UA_Variant_setScalar(&input[1], argument, argumentType);
    return callLocalTrustList(methodId, argument ? 2 : 1, input, output);
}

static void
assertTrustListOpenCount(UA_UInt16 count) {
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server,
        UA_NODEID_NUMERIC(0, APP_TRUSTLIST_ID(OPENCOUNT)), &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_UINT16]));
    ck_assert_uint_eq(*(UA_UInt16 *)value.data, count);
    UA_Variant_clear(&value);
}

static void
assertTrustListPosition(UA_UInt32 handle, UA_UInt64 position) {
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(GETPOSITION), handle,
        NULL, NULL, &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_UINT64]));
    ck_assert_uint_eq(*(UA_UInt64 *)value.data, position);
    UA_Variant_clear(&value);
}

START_TEST(trustListReadPositions) {
    UA_UInt32 handle = openLocalTrustList(UA_OPENFILEMODE_READ);
    assertTrustListOpenCount(1);
    UA_Int32 length = 512;
    UA_Variant original;
    UA_Variant_init(&original);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(READ), handle, &length,
        &UA_TYPES[UA_TYPES_INT32], &original), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&original, &UA_TYPES[UA_TYPES_BYTESTRING]));
    UA_ByteString *bytes = (UA_ByteString *)original.data;
    ck_assert_uint_ge(bytes->length, 7);
    assertTrustListPosition(handle, bytes->length);

    UA_UInt64 position = 2;
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(SETPOSITION), handle, &position,
        &UA_TYPES[UA_TYPES_UINT64], NULL), UA_STATUSCODE_GOOD);
    assertTrustListPosition(handle, 2);
    length = 5;
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(READ), handle, &length,
        &UA_TYPES[UA_TYPES_INT32], &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_BYTESTRING]));
    UA_ByteString expected = {5, bytes->data + 2};
    ck_assert(UA_ByteString_equal((UA_ByteString *)value.data, &expected));
    UA_Variant_clear(&value);
    assertTrustListPosition(handle, 7);

    position = UA_UINT64_MAX;
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(SETPOSITION), handle, &position,
        &UA_TYPES[UA_TYPES_UINT64], NULL), UA_STATUSCODE_GOOD);
    assertTrustListPosition(handle, bytes->length);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(READ), handle, &length,
        &UA_TYPES[UA_TYPES_INT32], &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&value, &UA_TYPES[UA_TYPES_BYTESTRING]));
    ck_assert_uint_eq(((UA_ByteString *)value.data)->length, 0);
    UA_Variant_clear(&value);
    assertTrustListPosition(handle, bytes->length);
    UA_Variant_clear(&original);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSE), handle,
        NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    assertTrustListOpenCount(0);
} END_TEST

START_TEST(trustListInvalidHandlePreservesOpenFile) {
    UA_UInt32 handle = openLocalTrustList(UA_OPENFILEMODE_READ);
    const UA_UInt32 methods[] = {
        APP_TRUSTLIST_ID(GETPOSITION), APP_TRUSTLIST_ID(SETPOSITION),
        APP_TRUSTLIST_ID(READ), APP_TRUSTLIST_ID(WRITE),
        APP_TRUSTLIST_ID(CLOSE), APP_TRUSTLIST_ID(CLOSEANDUPDATE)
    };
    UA_UInt64 position = 1;
    UA_Int32 length = 1;
    UA_ByteString bytes = UA_BYTESTRING("x");
    void *argument = NULL;
    const UA_DataType *type = NULL;
    if(_i == 1) {
        argument = &position;
        type = &UA_TYPES[UA_TYPES_UINT64];
    } else if(_i == 2) {
        argument = &length;
        type = &UA_TYPES[UA_TYPES_INT32];
    } else if(_i == 3) {
        argument = &bytes;
        type = &UA_TYPES[UA_TYPES_BYTESTRING];
    }
    ck_assert_uint_eq(localFileOperation(methods[_i], handle + 1, argument, type, NULL),
                      UA_STATUSCODE_BADINVALIDARGUMENT);
    assertTrustListOpenCount(1);
    assertTrustListPosition(handle, 0);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSE), handle,
        NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    assertTrustListOpenCount(0);
} END_TEST

START_TEST(trustListRejectsInvalidOpenMode) {
    UA_Byte modes[] = {0, UA_OPENFILEMODE_WRITE, UA_OPENFILEMODE_APPEND,
                      UA_OPENFILEMODE_READ | UA_OPENFILEMODE_WRITE,
                      UA_OPENFILEMODE_READ | UA_OPENFILEMODE_ERASEEXISTING};
    UA_Variant input;
    UA_Variant_setScalar(&input, &modes[_i], &UA_TYPES[UA_TYPES_BYTE]);
    /* Invalid FileType modes are rejected before the TrustList (Part 20,
     * 4.2.2). Valid modes other than Read and Write + EraseExisting are not
     * supported by the TrustList (Part 12, 7.8.2.2). */
    UA_StatusCode expected =
        (modes[_i] == UA_OPENFILEMODE_WRITE ||
         modes[_i] == (UA_OPENFILEMODE_READ | UA_OPENFILEMODE_WRITE)) ?
        UA_STATUSCODE_BADNOTSUPPORTED : UA_STATUSCODE_BADINVALIDARGUMENT;
    ck_assert_uint_eq(callLocalTrustList(APP_TRUSTLIST_ID(OPEN), 1, &input, NULL),
                      expected);
    assertTrustListOpenCount(0);
} END_TEST

START_TEST(trustListRejectsWrongAccessMode) {
    UA_Byte mode = _i == 0 ? UA_OPENFILEMODE_READ :
        (UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING);
    UA_UInt32 handle = openLocalTrustList(mode);
    if(_i == 0) {
        UA_ByteString data = UA_BYTESTRING("x");
        ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(WRITE), handle, &data,
            &UA_TYPES[UA_TYPES_BYTESTRING], NULL), UA_STATUSCODE_BADINVALIDSTATE);
        ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSEANDUPDATE), handle,
            NULL, NULL, NULL), UA_STATUSCODE_BADINVALIDSTATE);
    } else {
        UA_Int32 length = 1;
        ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(READ), handle, &length,
            &UA_TYPES[UA_TYPES_INT32], NULL), UA_STATUSCODE_BADINVALIDSTATE);
    }
    assertTrustListOpenCount(1);
    assertTrustListPosition(handle, 0);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSE), handle,
        NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    assertTrustListOpenCount(0);
} END_TEST

START_TEST(trustListRejectedWritePreservesData) {
    UA_TrustListDataType list;
    UA_TrustListDataType_init(&list);
    list.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&list, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
        &encoded, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(encoded.length, 4);
    UA_Server_getConfig(server)->maxTrustListSize = (UA_UInt32)encoded.length;
    UA_UInt32 handle = openLocalTrustList(UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING);
    UA_ByteString prefix = {4, encoded.data};
    UA_ByteString suffix = {encoded.length - 4, encoded.data + 4};
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(WRITE), handle, &prefix,
        &UA_TYPES[UA_TYPES_BYTESTRING], NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(WRITE), handle, &encoded,
        &UA_TYPES[UA_TYPES_BYTESTRING], NULL), UA_STATUSCODE_BADREQUESTTOOLARGE);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(WRITE), handle, &suffix,
        &UA_TYPES[UA_TYPES_BYTESTRING], NULL), UA_STATUSCODE_GOOD);
    UA_Variant output;
    UA_Variant_init(&output);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSEANDUPDATE), handle,
        NULL, NULL, &output), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_BOOLEAN]));
    ck_assert(*(UA_Boolean *)output.data);
    UA_Variant_clear(&output);
    assertTrustListOpenCount(0);
    UA_ByteString_clear(&encoded);
} END_TEST

START_TEST(trustListMalformedUpdateKeepsHandle) {
    UA_TrustListDataType list;
    UA_TrustListDataType_init(&list);
    list.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&list, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
        &encoded, NULL), UA_STATUSCODE_GOOD);
    UA_UInt32 handle = openLocalTrustList(UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING);
    UA_ByteString truncated = {3, encoded.data};
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(WRITE), handle, &truncated,
        &UA_TYPES[UA_TYPES_BYTESTRING], NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSEANDUPDATE), handle,
        NULL, NULL, NULL), UA_STATUSCODE_BADDECODINGERROR);
    assertTrustListOpenCount(1);
    /* The failed update keeps the handle and its data available for a retry. */
    UA_ByteString suffix = {encoded.length - 3, encoded.data + 3};
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(WRITE), handle, &suffix,
        &UA_TYPES[UA_TYPES_BYTESTRING], NULL), UA_STATUSCODE_GOOD);
    UA_Variant output;
    UA_Variant_init(&output);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSEANDUPDATE), handle,
        NULL, NULL, &output), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_BOOLEAN]));
    ck_assert(*(UA_Boolean *)output.data);
    UA_Variant_clear(&output);
    assertTrustListOpenCount(0);
    UA_ByteString_clear(&encoded);
} END_TEST

START_TEST(trustListReadersHaveIndependentHandles) {
    UA_UInt32 first = openLocalTrustList(UA_OPENFILEMODE_READ);
    UA_UInt32 second = openLocalTrustList(UA_OPENFILEMODE_READ);
    ck_assert_uint_ne(first, second);
    assertTrustListOpenCount(2);
    UA_Byte writeMode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    UA_Variant input;
    UA_Variant_setScalar(&input, &writeMode, &UA_TYPES[UA_TYPES_BYTE]);
    ck_assert_uint_eq(callLocalTrustList(APP_TRUSTLIST_ID(OPEN), 1, &input, NULL),
                      UA_STATUSCODE_BADNOTWRITABLE);
    UA_UInt64 position = 2;
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(SETPOSITION), first, &position,
        &UA_TYPES[UA_TYPES_UINT64], NULL), UA_STATUSCODE_GOOD);
    assertTrustListPosition(first, 2);
    assertTrustListPosition(second, 0);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSE), first,
        NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    assertTrustListOpenCount(1);
    assertTrustListPosition(second, 0);
    ck_assert_uint_eq(localFileOperation(APP_TRUSTLIST_ID(CLOSE), second,
        NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    assertTrustListOpenCount(0);
} END_TEST

/* The PushManagement Methods require an encrypted SecureChannel (Part 12,
 * 7.4). The local Sessions are on this SecureChannel. */
static UA_SecureChannel localChannel;

static void
initLocalChannel(void) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_SecureChannel_init(&localChannel);
    localChannel.state = UA_SECURECHANNELSTATE_OPEN;
    localChannel.securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
    for(size_t i = 0; i < config->securityPoliciesSize; i++) {
        if(config->securityPolicies[i].policyType != UA_SECURITYPOLICYTYPE_NONE) {
            localChannel.securityPolicy = &config->securityPolicies[i];
            break;
        }
    }
    ck_assert_ptr_nonnull(localChannel.securityPolicy);
}

static void
setupSessionCleanup(void) {
    setupLocalTrustLists();
    /* Real Sessions require a running server, even for local file methods. */
    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->tcpEnabled = false;
    startup();
    initLocalChannel();
}

static UA_Session *
newLocalSession(void) {
    UA_CreateSessionRequest request;
    UA_CreateSessionRequest_init(&request);
    request.requestedSessionTimeout = 120000;
    UA_Session *session = NULL;
    lockServer(server);
    UA_StatusCode res = UA_Session_create(server, &localChannel, &request, &session);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    ck_assert_ptr_ne(session, NULL);
    return session;
}

static void
closeLocalSession(UA_Session *session) {
    lockServer(server);
    UA_Session_remove(server, session, UA_SHUTDOWNREASON_CLOSE);
    unlockServer(server);
}

static UA_StatusCode
callMethodForSession(const UA_NodeId *sessionId, UA_UInt32 objectNumericId,
                      UA_UInt32 methodNumericId, size_t inputSize,
                      UA_Variant *input, size_t outputSize, UA_Variant *output) {
    /* UA_Server_call uses the administrator Session. Invoke the registered
     * handler with an explicit Session to check file ownership and cleanup. */
    UA_NodeId objectId = UA_NODEID_NUMERIC(0, objectNumericId);
    UA_NodeId methodId = UA_NODEID_NUMERIC(0, methodNumericId);
    UA_MethodCallback method = NULL;
    void *context = NULL;
    void *objectContext = NULL;
    ck_assert_uint_eq(UA_Server_getMethodNodeCallback(server, methodId, &method),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_getNodeContext(server, methodId, &context),
                      UA_STATUSCODE_GOOD);
    /* The file transfer driver finds the file by the Object context */
    ck_assert_uint_eq(UA_Server_getNodeContext(server, objectId, &objectContext),
                      UA_STATUSCODE_GOOD);
    ck_assert(method != NULL);
    return method(server, sessionId, NULL, &methodId, context, &objectId,
                  objectContext, inputSize, input, outputSize, output);
}

static UA_StatusCode
openTrustListForSession(const UA_NodeId *sessionId, UA_Byte mode, UA_UInt32 *handle) {
    UA_Variant input, output;
    UA_Variant_setScalar(&input, &mode, &UA_TYPES[UA_TYPES_BYTE]);
    UA_Variant_init(&output);
    UA_StatusCode res = callMethodForSession(sessionId,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
        APP_TRUSTLIST_ID(OPEN), 1, &input, 1, &output);
    if(res == UA_STATUSCODE_GOOD) {
        ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT32]));
        *handle = *(UA_UInt32 *)output.data;
    } else {
        ck_assert(UA_Variant_isEmpty(&output));
    }
    UA_Variant_clear(&output);
    return res;
}

static UA_StatusCode
fileMethodForSession(const UA_NodeId *sessionId, UA_UInt32 method,
                      UA_UInt32 handle, UA_Variant *output) {
    UA_Variant input;
    UA_Variant_setScalar(&input, &handle, &UA_TYPES[UA_TYPES_UINT32]);
    return callMethodForSession(sessionId,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
        method, 1, &input, output ? 1 : 0, output);
}

static void
runSessionCleanupTimer(void) {
    /* The receiver checks its owning Sessions every ten seconds. */
    UA_fakeSleep(10001);
    UA_EventLoop *el = UA_Server_getConfig(server)->eventLoop;
    ck_assert_uint_eq(el->run(el, 0), UA_STATUSCODE_GOOD);
}

START_TEST(trustListSessionClosurePreservesOtherReaders) {
    UA_Session *first = newLocalSession();
    UA_Session *second = newLocalSession();
    UA_NodeId firstId = UA_NODEID_NULL;
    ck_assert_uint_eq(UA_NodeId_copy(&first->sessionId, &firstId), UA_STATUSCODE_GOOD);
    UA_UInt32 firstHandle = 0, secondHandle = 0;
    ck_assert_uint_eq(openTrustListForSession(&firstId, UA_OPENFILEMODE_READ, &firstHandle),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(openTrustListForSession(&second->sessionId, UA_OPENFILEMODE_READ,
                                             &secondHandle), UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(firstHandle, secondHandle);
    assertTrustListOpenCount(2);
    UA_Variant output;
    UA_Variant_init(&output);
    ck_assert_uint_eq(fileMethodForSession(&firstId, APP_TRUSTLIST_ID(GETPOSITION),
        secondHandle, &output), UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert(UA_Variant_isEmpty(&output));
    runSessionCleanupTimer();
    assertTrustListOpenCount(2);

    closeLocalSession(first);
    runSessionCleanupTimer();
    assertTrustListOpenCount(1);
    ck_assert_uint_eq(fileMethodForSession(&firstId, APP_TRUSTLIST_ID(GETPOSITION),
        firstHandle, &output), UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert(UA_Variant_isEmpty(&output));
    ck_assert_uint_eq(fileMethodForSession(&second->sessionId, APP_TRUSTLIST_ID(GETPOSITION),
        secondHandle, &output), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT64]));
    ck_assert_uint_eq(*(UA_UInt64 *)output.data, 0);
    UA_Variant_clear(&output);
    ck_assert_uint_eq(fileMethodForSession(&second->sessionId, APP_TRUSTLIST_ID(CLOSE),
        secondHandle, NULL), UA_STATUSCODE_GOOD);
    assertTrustListOpenCount(0);
    runSessionCleanupTimer();
    closeLocalSession(second);
    UA_NodeId_clear(&firstId);
} END_TEST

START_TEST(trustListSessionClosureDiscardsTransaction) {
    UA_Session *owner = newLocalSession();
    UA_Session *other = newLocalSession();
    UA_UInt32 handle = 0;
    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    ck_assert_uint_eq(openTrustListForSession(&owner->sessionId, mode, &handle),
                      UA_STATUSCODE_GOOD);
    UA_ByteString pending = UA_BYTESTRING("unfinished write");
    UA_Variant input[2];
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], &pending, &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(callMethodForSession(&owner->sessionId,
        UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
        APP_TRUSTLIST_ID(WRITE), 2, input, 0, NULL), UA_STATUSCODE_GOOD);
    /* The open write handle locks the file before the transaction is checked
     * (Part 20, 4.2.2) */
    UA_UInt32 otherHandle = 12345;
    ck_assert_uint_eq(openTrustListForSession(&other->sessionId, mode, &otherHandle),
                      UA_STATUSCODE_BADNOTWRITABLE);
    ck_assert_uint_eq(otherHandle, 12345);
    ck_assert_uint_eq(callMethodForSession(&other->sessionId,
        UA_NS0ID_SERVERCONFIGURATION, UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES,
        0, NULL, 0, NULL), UA_STATUSCODE_BADUSERACCESSDENIED);
    runSessionCleanupTimer();
    assertTrustListOpenCount(1);

    closeLocalSession(owner);
    runSessionCleanupTimer();
    assertTrustListOpenCount(0);
    ck_assert_uint_eq(callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL), UA_STATUSCODE_BADNOTHINGTODO);
    ck_assert_uint_eq(openTrustListForSession(&other->sessionId, UA_OPENFILEMODE_READ,
                                             &otherHandle), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(fileMethodForSession(&other->sessionId, APP_TRUSTLIST_ID(CLOSE),
        otherHandle, NULL), UA_STATUSCODE_GOOD);
    runSessionCleanupTimer();
    closeLocalSession(other);
} END_TEST

#define USER_TRUSTLIST_ID(SUFFIX) \
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST_##SUFFIX

static const UA_UInt32 trustListObjects[2] = {
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST,
    UA_NS0ID_SERVERCONFIGURATION_CERTIFICATEGROUPS_DEFAULTUSERTOKENGROUP_TRUSTLIST
};

static UA_ByteString rollbackCertificates[2] = {
    {CERT_DER_LENGTH, CERT_DER_DATA},
    {CERT_P256_DER_LENGTH, CERT_P256_DER_DATA}
};

static void
stageTrustList(size_t index, UA_ByteString *certificate) {
    UA_TrustListDataType list;
    UA_TrustListDataType_init(&list);
    list.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    list.trustedCertificatesSize = 1;
    list.trustedCertificates = certificate;
    UA_ByteString encoded = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_encodeBinary(&list, &UA_TYPES[UA_TYPES_TRUSTLISTDATATYPE],
                                      &encoded, NULL), UA_STATUSCODE_GOOD);
    UA_Byte mode = UA_OPENFILEMODE_WRITE | UA_OPENFILEMODE_ERASEEXISTING;
    UA_Variant input[2], output;
    UA_Variant_setScalar(&input[0], &mode, &UA_TYPES[UA_TYPES_BYTE]);
    UA_Variant_init(&output);
    ck_assert_uint_eq(callTrustList(trustListObjects[index],
        index ? USER_TRUSTLIST_ID(OPEN) : APP_TRUSTLIST_ID(OPEN),
        1, input, &output), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UINT32]));
    UA_UInt32 handle = *(UA_UInt32 *)output.data;
    UA_Variant_clear(&output);
    UA_Variant_setScalar(&input[0], &handle, &UA_TYPES[UA_TYPES_UINT32]);
    UA_Variant_setScalar(&input[1], &encoded, &UA_TYPES[UA_TYPES_BYTESTRING]);
    ck_assert_uint_eq(callTrustList(trustListObjects[index],
        index ? USER_TRUSTLIST_ID(WRITE) : APP_TRUSTLIST_ID(WRITE),
        2, input, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callTrustList(trustListObjects[index],
        index ? USER_TRUSTLIST_ID(CLOSEANDUPDATE) : APP_TRUSTLIST_ID(CLOSEANDUPDATE),
        1, input, &output), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_BOOLEAN]));
    ck_assert(*(UA_Boolean *)output.data);
    UA_Variant_clear(&output);
    UA_ByteString_clear(&encoded);
}

static UA_DateTime
trustListLastUpdate(size_t index) {
    UA_Variant output;
    UA_Variant_init(&output);
    ck_assert_uint_eq(UA_Server_readValue(server, UA_NODEID_NUMERIC(0,
        index ? USER_TRUSTLIST_ID(LASTUPDATETIME) : APP_TRUSTLIST_ID(LASTUPDATETIME)),
        &output), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasScalarType(&output, &UA_TYPES[UA_TYPES_UTCTIME]));
    UA_DateTime result = *(UA_DateTime *)output.data;
    UA_Variant_clear(&output);
    return result;
}

static UA_StatusCode (*realGetTrustList[2])(UA_CertificateGroup *, UA_TrustListDataType *);
static UA_StatusCode (*realSetTrustList[2])(UA_CertificateGroup *, const UA_TrustListDataType *);
static size_t failureGroup;
static UA_Boolean failAfterMutation;
static unsigned setTrustListCalls[2];

static size_t
liveGroupIndex(UA_CertificateGroup *group) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    if(group == &config->secureChannelPKI)
        return 0;
    ck_assert_ptr_eq(group, &config->sessionPKI);
    return 1;
}

static UA_StatusCode
failingSetTrustList(UA_CertificateGroup *group, const UA_TrustListDataType *list) {
    size_t index = liveGroupIndex(group);
    setTrustListCalls[index]++;
    UA_Boolean fail = index == failureGroup && setTrustListCalls[index] == 1;
    if(fail && !failAfterMutation)
        return UA_STATUSCODE_BADRESOURCEUNAVAILABLE;
    UA_StatusCode res = realSetTrustList[index](group, list);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* A plugin may fail after changing its store. That group needs rollback too. */
    return fail ? UA_STATUSCODE_BADRESOURCEUNAVAILABLE : res;
}

static UA_StatusCode
failingSnapshotTrustList(UA_CertificateGroup *group, UA_TrustListDataType *list) {
    size_t index = liveGroupIndex(group);
    UA_StatusCode res = realGetTrustList[index](group, list);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    /* Return owned data with the error to verify snapshot cleanup. */
    return index == failureGroup ? UA_STATUSCODE_BADRESOURCEUNAVAILABLE : res;
}

static void
assertStoredCertificate(UA_CertificateGroup *group, UA_ByteString *certificate) {
    UA_TrustListDataType list;
    UA_TrustListDataType_init(&list);
    list.specifiedLists = UA_TRUSTLISTMASKS_ALL;
    ck_assert_uint_eq(group->getTrustList(group, &list), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(list.trustedCertificatesSize, 1);
    ck_assert(UA_ByteString_equal(&list.trustedCertificates[0], certificate));
    ck_assert_uint_eq(list.issuerCertificatesSize, 0);
    ck_assert_uint_eq(list.trustedCrlsSize, 0);
    ck_assert_uint_eq(list.issuerCrlsSize, 0);
    UA_TrustListDataType_clear(&list);
}

/* Fail the first or second group, before or after its data changes, and fail
 * either snapshot. No failed transaction may publish data or update metadata. */
START_TEST(trustListTransactionFailureIsAtomic) {
    failureGroup = (size_t)_i % 2;
    failAfterMutation = _i >= 2;
    UA_Boolean snapshotFailure = _i >= 4;
    memset(setTrustListCalls, 0, sizeof(setTrustListCalls));
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup *groups[2] = {&config->secureChannelPKI, &config->sessionPKI};
    UA_DateTime lastUpdate[2];
    for(size_t i = 0; i < 2; i++) {
        realGetTrustList[i] = groups[i]->getTrustList;
        realSetTrustList[i] = groups[i]->setTrustList;
        UA_TrustListDataType initial;
        UA_TrustListDataType_init(&initial);
        initial.specifiedLists = UA_TRUSTLISTMASKS_ALL;
        initial.trustedCertificatesSize = 1;
        initial.trustedCertificates = &rollbackCertificates[i];
        ck_assert_uint_eq(groups[i]->setTrustList(groups[i], &initial), UA_STATUSCODE_GOOD);
        lastUpdate[i] = trustListLastUpdate(i);
        stageTrustList(i, &rollbackCertificates[1 - i]);
        assertStoredCertificate(groups[i], &rollbackCertificates[i]);
    }
    for(size_t i = 0; i < 2; i++) {
        if(snapshotFailure)
            groups[i]->getTrustList = failingSnapshotTrustList;
        groups[i]->setTrustList = failingSetTrustList;
    }
    UA_fakeSleep(1);
    UA_StatusCode res = callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL);
    for(size_t i = 0; i < 2; i++) {
        groups[i]->getTrustList = realGetTrustList[i];
        groups[i]->setTrustList = realSetTrustList[i];
    }
    ck_assert_uint_eq(res, UA_STATUSCODE_BADRESOURCEUNAVAILABLE);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(setTrustListCalls[i], snapshotFailure || i > failureGroup ? 0 : 2);
        assertStoredCertificate(groups[i], &rollbackCertificates[i]);
        ck_assert(trustListLastUpdate(i) == lastUpdate[i]);
    }
    ck_assert_uint_eq(callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL), UA_STATUSCODE_BADNOTHINGTODO);

    /* A fresh transaction succeeds after the failed one has been discarded. */
    for(size_t i = 0; i < 2; i++)
        stageTrustList(i, &rollbackCertificates[1 - i]);
    ck_assert_uint_eq(callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        assertStoredCertificate(groups[i], &rollbackCertificates[1 - i]);
        ck_assert(trustListLastUpdate(i) > lastUpdate[i]);
    }
    ck_assert_uint_eq(config->eventLoop->run(config->eventLoop, 0), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL), UA_STATUSCODE_BADNOTHINGTODO);
} END_TEST

/* A restart of the receiver keeps LastUpdateTime of the ServerConfiguration
 * TrustLists: the changed one and the unchanged one */
START_TEST(trustListRestartKeepsLastUpdateTime) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_DateTime lastUpdate[2] = {trustListLastUpdate(0), trustListLastUpdate(1)};
    UA_fakeSleep(1000);
    stageTrustList(0, &rollbackCertificates[0]);
    ck_assert_uint_eq(callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(config->eventLoop->run(config->eventLoop, 0), UA_STATUSCODE_GOOD);
    ck_assert(trustListLastUpdate(0) > lastUpdate[0]);
    lastUpdate[0] = trustListLastUpdate(0);

    UA_fakeSleep(5000);
    lockServer(server);
    receiver->drv.stop(&receiver->drv);
    ck_assert_uint_eq(receiver->drv.state, UA_LIFECYCLESTATE_STOPPED);
    UA_StatusCode res = receiver->drv.start(&receiver->drv);
    unlockServer(server);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++)
        ck_assert(trustListLastUpdate(i) == lastUpdate[i]);
} END_TEST

START_TEST(signingRequestMethodReturnsMatchingPublicKey) {
    UA_NodeId groupId = _i == 0 ? UA_NODEID_NULL : defaultApplicationGroup;
    UA_NodeId typeId = rsaSha256CertificateType;
    if(_i == 2)
        groupId = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);
    if(_i == 3)
        typeId = UA_NODEID_NUMERIC(0, UA_NS0ID_RSAMINAPPLICATIONCERTIFICATETYPE);
    UA_String subject = UA_STRING("CN=GdsRequest");
    UA_Boolean regenerateKey = false;
    UA_ByteString nonce = UA_BYTESTRING("01234567890123456789012345678901");
    UA_Variant input[5];
    UA_Variant_setScalar(&input[0], &groupId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[1], &typeId, &UA_TYPES[UA_TYPES_NODEID]);
    UA_Variant_setScalar(&input[2], &subject, &UA_TYPES[UA_TYPES_STRING]);
    UA_Variant_setScalar(&input[3], &regenerateKey, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_Variant_setScalar(&input[4], &nonce, &UA_TYPES[UA_TYPES_BYTESTRING]);

    UA_CallMethodRequest request;
    UA_CallMethodRequest_init(&request);
    request.objectId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION);
    request.methodId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVERCONFIGURATION_CREATESIGNINGREQUEST);
    request.inputArgumentsSize = 5;
    request.inputArguments = input;
    UA_CallMethodResult result = UA_Server_call(server, &request);
    if(_i >= 2) {
        ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_BADINVALIDARGUMENT);
        for(size_t i = 0; i < result.outputArgumentsSize; i++)
            ck_assert(UA_Variant_isEmpty(&result.outputArguments[i]));
    } else {
        ck_assert_uint_eq(result.statusCode, UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(result.outputArgumentsSize, 1);
        ck_assert(UA_Variant_hasScalarType(&result.outputArguments[0],
                                           &UA_TYPES[UA_TYPES_BYTESTRING]));
        UA_ByteString *csr = (UA_ByteString *)result.outputArguments[0].data;
        UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
        ck_assert_uint_gt(csr->length, 0);
        ck_assert(!UA_ByteString_equal(csr, &certificate));
        ck_assert_uint_eq(UA_CertificateUtils_comparePublicKeys(csr, &certificate),
                          UA_STATUSCODE_GOOD);
        UA_ServerConfig *config = UA_Server_getConfig(server);
        for(size_t i = 0; i < config->securityPoliciesSize; i++) {
            UA_SecurityPolicy *policy = &config->securityPolicies[i];
            if(UA_NodeId_equal(&policy->certificateTypeId, &rsaSha256CertificateType))
                ck_assert(UA_ByteString_equal(&policy->localCertificate, &certificate));
        }
    }
    UA_CallMethodResult_clear(&result);
    /* Creating a request alone must not start an update transaction. */
    ck_assert_uint_eq(callServerConfigurationMethod(
        UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL), UA_STATUSCODE_BADNOTHINGTODO);
} END_TEST

/* The SupportedPrivateKeyFormats of the ServerConfiguration */
static size_t
readSupportedPrivateKeyFormats(UA_String *formats, size_t formatsSize) {
    UA_Variant value;
    UA_Variant_init(&value);
    ck_assert_uint_eq(UA_Server_readValue(server, UA_NODEID_NUMERIC(0,
                          UA_NS0ID_SERVERCONFIGURATION_SUPPORTEDPRIVATEKEYFORMATS),
                          &value), UA_STATUSCODE_GOOD);
    ck_assert(UA_Variant_hasArrayType(&value, &UA_TYPES[UA_TYPES_STRING]));
    size_t size = value.arrayLength;
    ck_assert_uint_le(size, formatsSize);
    for(size_t i = 0; i < size; i++)
        ck_assert_uint_eq(UA_String_copy(&((UA_String*)value.data)[i],
                                         &formats[i]), UA_STATUSCODE_GOOD);
    UA_Variant_clear(&value);
    return size;
}

static void
setPrivateKeyFormats(UA_String *formats, size_t formatsSize) {
    UA_Variant value;
    UA_Variant_setArray(&value, formats, formatsSize, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_uint_eq(UA_KeyValueMap_set(&receiver->drv.params,
                          UA_QUALIFIEDNAME(0, "private-key-formats"), &value),
                      UA_STATUSCODE_GOOD);
}

/* By default, a PrivateKey can be pushed as PEM or PKCS8 */
START_TEST(privateKeyFormatsDefault) {
    startup();
    UA_String pem = UA_STRING_STATIC("PEM");
    UA_String pkcs8 = UA_STRING_STATIC("PKCS8");
    UA_String formats[2];
    ck_assert_uint_eq(readSupportedPrivateKeyFormats(formats, 2), 2);
    ck_assert(UA_String_equal(&formats[0], &pem));
    ck_assert(UA_String_equal(&formats[1], &pkcs8));
    UA_String_clear(&formats[0]);
    UA_String_clear(&formats[1]);
    ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                            &rsaSha256CertificateType),
                      UA_STATUSCODE_GOOD);
} END_TEST

static UA_StatusCode
callUpdateCertificateWithEncoding(UA_String privateKeyFormat, UA_Boolean pem);

/* Without supported formats, a PrivateKey cannot be pushed (Part 12, 7.10.3).
 * A certificate for the key of the Server is still accepted. */
START_TEST(privateKeyFormatsEmpty) {
    setPrivateKeyFormats(NULL, 0);
    startup();
    UA_String formats[2];
    ck_assert_uint_eq(readSupportedPrivateKeyFormats(formats, 2), 0);
    /* The application itself can still set the key */
    ck_assert_uint_eq(updateCertificate(), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callUpdateCertificateWithEncoding(UA_STRING("PKCS8"), false),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(callUpdateCertificateWithEncoding(UA_STRING("PEM"), true),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    ck_assert_uint_eq(callUpdateCertificateWithKey(&defaultApplicationGroup,
                                                   &rsaSha256CertificateType,
                                                   UA_STRING_NULL,
                                                   UA_BYTESTRING_NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                      UA_STATUSCODE_GOOD);
} END_TEST

/* Only the configured formats are accepted and advertised */
START_TEST(privateKeyFormatsSubset) {
    UA_String pem = UA_STRING_STATIC("PEM");
    setPrivateKeyFormats(&pem, 1);
    startup();
    UA_String formats[2];
    ck_assert_uint_eq(readSupportedPrivateKeyFormats(formats, 2), 1);
    ck_assert(UA_String_equal(&formats[0], &pem));
    UA_String_clear(&formats[0]);
    ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                            &rsaSha256CertificateType),
                      UA_STATUSCODE_BADNOTSUPPORTED);
} END_TEST

/* PEM is the Base64 encoding of the DER between a header and a footer line */
static UA_ByteString
derToPem(UA_ByteString der, const char *header, const char *footer) {
    const size_t lineLength = 64;
    UA_String base64 = UA_STRING_NULL;
    ck_assert_uint_eq(UA_ByteString_toBase64(&der, &base64), UA_STATUSCODE_GOOD);

    UA_ByteString pem;
    size_t lines = (base64.length + lineLength - 1) / lineLength;
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&pem, strlen(header) +
                          base64.length + lines + strlen(footer)),
                      UA_STATUSCODE_GOOD);
    UA_Byte *pos = pem.data;
    memcpy(pos, header, strlen(header));
    pos += strlen(header);
    for(size_t i = 0; i < base64.length; i += lineLength) {
        size_t length = base64.length - i;
        if(length > lineLength)
            length = lineLength;
        memcpy(pos, &base64.data[i], length);
        pos += length;
        *pos++ = '\n';
    }
    memcpy(pos, footer, strlen(footer));
    pos += strlen(footer);
    ck_assert_ptr_eq(pos, pem.data + pem.length);
    UA_String_clear(&base64);
    return pem;
}

/* UpdateCertificate with KEY_DER_DATA, a PKCS #8 PrivateKeyInfo, encoded as PEM
 * or as PKCS8. The key always matches the certificate. Only its encoding and
 * the PrivateKeyFormat argument differ. */
static UA_StatusCode
callUpdateCertificateWithEncoding(UA_String privateKeyFormat, UA_Boolean pem) {
    UA_ByteString der = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_ByteString privateKey;
    if(pem)
        privateKey = derToPem(der, "-----BEGIN PRIVATE KEY-----\n",
                              "-----END PRIVATE KEY-----\n");
    else
        ck_assert_uint_eq(UA_ByteString_copy(&der, &privateKey),
                          UA_STATUSCODE_GOOD);
    UA_StatusCode res =
        callUpdateCertificateWithKey(&defaultApplicationGroup,
                                     &rsaSha256CertificateType,
                                     privateKeyFormat, privateKey);
    UA_ByteString_clear(&privateKey);
    return res;
}

/* The combinations of the PrivateKeyFormat argument with the configured
 * formats. The PrivateKeyFormat is supported in all of them. */
static const struct {
    const char *format;
    UA_Boolean onlyFormat; /* The other format is not supported */
} privateKeyFormatCases[4] = {
    {"PEM", false}, {"PKCS8", false}, {"PEM", true}, {"PKCS8", true}
};

static UA_String
startupWithPrivateKeyFormatCase(int i) {
    UA_String format = UA_STRING((char*)(uintptr_t)privateKeyFormatCases[i].format);
    if(privateKeyFormatCases[i].onlyFormat)
        setPrivateKeyFormats(&format, 1);
    startup();
    return format;
}

/* A PrivateKey in the format of the PrivateKeyFormat argument is accepted */
START_TEST(privateKeyFormatMatchesKey) {
    UA_String format = startupWithPrivateKeyFormatCase(_i);
    UA_String pem = UA_STRING_STATIC("PEM");
    ck_assert_uint_eq(callUpdateCertificateWithEncoding(
                          format, UA_String_equal(&format, &pem)),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                      UA_STATUSCODE_GOOD);
} END_TEST

/* The PrivateKey is encoded in the PrivateKeyFormat (Part 12, 7.10.5). A key in
 * the other format is refused, also if the other format is supported as well.
 * Otherwise a key in a format that is not supported is accepted if the Client
 * declares a supported one. */
START_TEST(privateKeyFormatDiffersFromKey) {
    UA_String format = startupWithPrivateKeyFormatCase(_i);
    UA_String pem = UA_STRING_STATIC("PEM");
    ck_assert_uint_eq(callUpdateCertificateWithEncoding(
                          format, !UA_String_equal(&format, &pem)),
                      UA_STATUSCODE_BADNOTSUPPORTED);
    /* No transaction was started */
    ck_assert_uint_eq(callServerConfigurationMethod(
                          UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                      UA_STATUSCODE_BADNOTHINGTODO);
} END_TEST

/* Both formats stand for a PKCS #8 key (Part 12, 7.10.3). The PKCS #1 and SEC 1
 * keys are valid and in the right encoding (DER or PEM), but refused. */
START_TEST(privateKeyFormatRequiresPkcs8) {
    startup();
    /* The PKCS #1 key is the content of the last element of the PKCS #8 key */
    UA_ByteString pkcs1 = {KEY_DER_LENGTH - 26, &KEY_DER_DATA[26]};
    UA_ByteString sec1 = {KEY_P256_DER_LENGTH, KEY_P256_DER_DATA};
    UA_ByteString der = (_i < 2) ? pkcs1 : sec1;
    UA_ByteString pem = (_i < 2) ?
        derToPem(pkcs1, "-----BEGIN RSA PRIVATE KEY-----\n",
                 "-----END RSA PRIVATE KEY-----\n") :
        derToPem(sec1, "-----BEGIN EC PRIVATE KEY-----\n",
                 "-----END EC PRIVATE KEY-----\n");
    UA_Boolean usePem = (_i % 2 == 1);
    UA_ByteString privateKey = usePem ? pem : der;
    ck_assert_uint_eq(UA_CertificateUtils_checkPrivateKey(&privateKey),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(callUpdateCertificateWithKey(&defaultApplicationGroup,
                          &rsaSha256CertificateType,
                          usePem ? UA_STRING("PEM") : UA_STRING("PKCS8"),
                          privateKey), UA_STATUSCODE_BADNOTSUPPORTED);
    UA_ByteString_clear(&pem);
} END_TEST

/* An unknown format or a scalar parameter fails the start of the receiver.
 * The PushManagement is then not available at all. */
START_TEST(privateKeyFormatsInvalid) {
    if(_i == 0) {
        UA_String pfx = UA_STRING_STATIC("PFX");
        setPrivateKeyFormats(&pfx, 1);
    } else {
        UA_String pem = UA_STRING_STATIC("PEM");
        ck_assert_uint_eq(UA_KeyValueMap_setScalar(&receiver->drv.params,
                              UA_QUALIFIEDNAME(0, "private-key-formats"), &pem,
                              &UA_TYPES[UA_TYPES_STRING]), UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    serverStarted = true;
    ck_assert_uint_ne(receiver->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(updateCertificate(), UA_STATUSCODE_BADINVALIDSTATE);
} END_TEST
/* A Session on the encrypted local SecureChannel that may call the
 * PushManagement Methods of a managed application */
static UA_Session *
newSecurityAdminSession(void) {
    UA_Session *session = newLocalSession();
#ifdef UA_ENABLE_RBAC
    UA_NodeId securityAdmin = UA_NS0ID(WELLKNOWNROLE_SECURITYADMIN);
    UA_Variant roles;
    UA_Variant_setArray(&roles, &securityAdmin, 1, &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(
                          server, &session->sessionId,
                          UA_QUALIFIEDNAME(0, "roles"), &roles),
                      UA_STATUSCODE_GOOD);
#endif
    return session;
}

/* CreateSigningRequest of a managed application returns Bad_TransactionPending
 * while a transaction is active for another Session (Part 12, 7.10.10). The
 * callback is not called, so the application keeps its private key. The
 * administrator Session stages the transaction on the application (variant
 * 0), on another managed application (variant 1) or on the
 * ServerConfiguration (variant 2). The Session of the transaction can call
 * CreateSigningRequest. */
START_TEST(managedApplicationCreateSigningRequestTransaction) {
    UA_ManagedApplication app, other;
    initWritableApplication(&app, "App");
    app.createSigningRequest = createSigningRequestCallback;
    initWritableApplication(&other, "Other");
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &other,
                                                           &other.nodeId),
                      UA_STATUSCODE_GOOD);
    startup();
    initLocalChannel();
    UA_Session *session = newSecurityAdminSession();

    /* The transaction of the administrator Session */
    UA_QualifiedName defaultGroup = testGroupName(0);
    const UA_NodeId *owner = (_i == 1) ? &other.nodeId : &app.nodeId;
    UA_NodeId fileId = UA_NODEID_NULL;
    if(_i < 2) {
        fileId = findManagedTrustList(owner, &defaultGroup);
        ck_assert_uint_eq(writeTrustListFile(&fileId, &emptyTrustList),
                          UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(callUpdateCertificate(&defaultApplicationGroup,
                                                &rsaSha256CertificateType),
                          UA_STATUSCODE_GOOD);
    }

    /* A new private key, from the other Session */
    CsrArguments args;
    initCsrArguments(&args);
    UA_Byte nonce[32];
    memset(nonce, 0x2a, sizeof(nonce));
    args.regeneratePrivateKey = true;
    args.nonce.data = nonce;
    args.nonce.length = sizeof(nonce);
    UA_QualifiedName methodName = UA_QUALIFIEDNAME(0, "CreateSigningRequest");
    UA_NodeId methodId = findChildNodeId(&app.nodeId, 1, &methodName);
    UA_ByteString csr = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(callCreateSigningRequestFrom(session, app.nodeId, methodId,
                                                   &args, &csr),
                      UA_STATUSCODE_BADTRANSACTIONPENDING);
    ck_assert_uint_eq(csr.length, 0);
    ck_assert_uint_eq(csrCallback.calls, 0);

    /* The Session of the transaction */
    ck_assert_uint_eq(callCreateSigningRequest(app.nodeId, methodId, &args,
                                               &csr), UA_STATUSCODE_GOOD);
    UA_ByteString_clear(&csr);
    ck_assert_uint_eq(csrCallback.calls, 1);

    /* ApplyChanges ends the transaction. The ServerConfiguration queues
     * ApplyChanges until the next iteration of the EventLoop. The queued
     * transaction is still active. */
    if(_i < 2) {
        ck_assert_uint_eq(callApplyChanges(owner), UA_STATUSCODE_GOOD);
    } else {
        ck_assert_uint_eq(callServerConfigurationMethod(
                              UA_NS0ID_SERVERCONFIGURATION_APPLYCHANGES, 0, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(callCreateSigningRequestFrom(session, app.nodeId,
                                                       methodId, &args, &csr),
                          UA_STATUSCODE_BADTRANSACTIONPENDING);
        ck_assert_uint_eq(csr.length, 0);
        ck_assert_uint_eq(csrCallback.calls, 1);
        UA_Server_run_iterate(server, false);
    }

    /* Without a transaction, the other Session gets the new private key */
    ck_assert_uint_eq(callCreateSigningRequestFrom(session, app.nodeId, methodId,
                                                   &args, &csr),
                      UA_STATUSCODE_GOOD);
    ck_assert(UA_ByteString_equal(&csr, &testCsr));
    UA_ByteString_clear(&csr);
    ck_assert_uint_eq(csrCallback.calls, 2);
    ck_assert(csrCallback.regeneratePrivateKey);

    closeLocalSession(session);
    UA_NodeId_clear(&methodId);
    UA_NodeId_clear(&fileId);
    UA_NodeId_clear(&app.nodeId);
    UA_NodeId_clear(&other.nodeId);
    clearCsrCallback();
    clearTrustListCallback();
    clearApplyCallback();
} END_TEST

#ifdef UA_ENABLE_RBAC
/* The Session of the access checks has only this role */
static void
setAdminSessionRole(UA_UInt32 roleId) {
    UA_NodeId role = UA_NODEID_NUMERIC(0, roleId);
    UA_Variant roles;
    UA_Variant_setArray(&roles, &role, 1, &UA_TYPES[UA_TYPES_NODEID]);
    ck_assert_uint_eq(UA_Server_setSessionAttribute(
                          server, &server->adminSession.sessionId,
                          UA_QUALIFIEDNAME(0, "roles"), &roles),
                      UA_STATUSCODE_GOOD);
}

static UA_Boolean
canCall(const UA_NodeId *objectId, const UA_NodeId *methodId) {
    UA_AccessControl *ac = &UA_Server_getConfig(server)->accessControl;
    return ac->getUserExecutableOnObject(server, ac,
                                         &server->adminSession.sessionId, NULL,
                                         methodId, NULL, objectId, NULL);
}

static UA_Boolean
canBrowse(const UA_NodeId *nodeId) {
    UA_AccessControl *ac = &UA_Server_getConfig(server)->accessControl;
    return ac->allowBrowseNode(server, ac, &server->adminSession.sessionId,
                               NULL, nodeId, NULL);
}

/* The Objects of a managed application get the RolePermissions of the
 * ServerConfiguration. Only the SecurityAdmin calls the Methods of the
 * application and of its TrustLists. Variants 1 and 3 copy the Methods into
 * the Objects. Variants 2 and 3 add the application to the started
 * receiver. */
START_TEST(managedApplicationRolePermissions) {
    UA_Boolean copyMethods = (_i % 2 == 1);
    UA_Boolean atRuntime = (_i >= 2);
    UA_ServerConfig *sc = UA_Server_getConfig(server);
    sc->copyMethodsOnInstances = copyMethods;

    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    if(atRuntime)
        startup();
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    if(!atRuntime)
        startup();
    sc->allPermissionsForAnonymous = false;

    UA_QualifiedName updateName = UA_QUALIFIEDNAME(0, "UpdateCertificate");
    UA_QualifiedName groupsName = UA_QUALIFIEDNAME(0, "CertificateGroups");
    UA_QualifiedName defaultName = testGroupName(0);
    UA_QualifiedName openName = UA_QUALIFIEDNAME(0, "Open");
    UA_QualifiedName closeAndUpdateName = UA_QUALIFIEDNAME(0, "CloseAndUpdate");
    UA_QualifiedName groupPath[2] = {groupsName, defaultName};
    UA_NodeId updateCertificate = findChildNodeId(&app.nodeId, 1, &updateName);
    UA_NodeId certificateGroups = findChildNodeId(&app.nodeId, 1, &groupsName);
    UA_NodeId defaultGroup = findChildNodeId(&app.nodeId, 2, groupPath);

    /* The TrustLists of the DefaultApplicationGroup and of the additional
     * CertificateGroup reference the Methods of different types */
    UA_QualifiedName additionalName = testGroupName(3);
    UA_NodeId defaultTrustList = findManagedTrustList(&app.nodeId, &defaultName);
    UA_NodeId additionalTrustList =
        findManagedTrustList(&app.nodeId, &additionalName);
    UA_NodeId defaultOpen = findChildNodeId(&defaultTrustList, 1, &openName);
    UA_NodeId additionalOpen = findChildNodeId(&additionalTrustList, 1, &openName);
    UA_NodeId additionalCloseAndUpdate =
        findChildNodeId(&additionalTrustList, 1, &closeAndUpdateName);

    /* Without copies, the Objects reference the Methods of the types */
    UA_NodeId typeUpdate = UA_NS0ID(SERVERCONFIGURATIONTYPE_UPDATECERTIFICATE);
    UA_NodeId typeDefaultOpen = UA_NS0ID(
        SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPEN);
    UA_NodeId typeGroupOpen = UA_NS0ID(CERTIFICATEGROUPTYPE_TRUSTLIST_OPEN);
    ck_assert(UA_NodeId_equal(&updateCertificate, &typeUpdate) == !copyMethods);
    ck_assert(UA_NodeId_equal(&defaultOpen, &typeDefaultOpen) == !copyMethods);
    ck_assert(UA_NodeId_equal(&additionalOpen, &typeGroupOpen) == !copyMethods);

    setAdminSessionRole(UA_NS0ID_WELLKNOWNROLE_SECURITYADMIN);
    ck_assert(canCall(&app.nodeId, &updateCertificate));
    ck_assert(canCall(&defaultTrustList, &defaultOpen));
    ck_assert(canCall(&additionalTrustList, &additionalOpen));
    ck_assert(canCall(&additionalTrustList, &additionalCloseAndUpdate));
    ck_assert(canBrowse(&defaultGroup));
    ck_assert(canBrowse(&additionalTrustList));

    UA_UInt32 publicRoles[2] = {UA_NS0ID_WELLKNOWNROLE_ANONYMOUS,
                                UA_NS0ID_WELLKNOWNROLE_AUTHENTICATEDUSER};
    for(size_t i = 0; i < 2; i++) {
        setAdminSessionRole(publicRoles[i]);
        ck_assert(!canCall(&app.nodeId, &updateCertificate));
        ck_assert(!canCall(&defaultTrustList, &defaultOpen));
        ck_assert(!canCall(&additionalTrustList, &additionalOpen));
        ck_assert(!canCall(&additionalTrustList, &additionalCloseAndUpdate));
        /* The Object and its immediate children stay visible */
        ck_assert(canBrowse(&app.nodeId));
        ck_assert(canBrowse(&updateCertificate));
        ck_assert(canBrowse(&certificateGroups));
        ck_assert(!canBrowse(&defaultGroup));
        ck_assert(!canBrowse(&additionalTrustList));
    }

    UA_Server_deleteSessionAttribute(server, &server->adminSession.sessionId,
                                     UA_QUALIFIEDNAME(0, "roles"));
    UA_NodeId_clear(&updateCertificate);
    UA_NodeId_clear(&certificateGroups);
    UA_NodeId_clear(&defaultGroup);
    UA_NodeId_clear(&defaultTrustList);
    UA_NodeId_clear(&additionalTrustList);
    UA_NodeId_clear(&defaultOpen);
    UA_NodeId_clear(&additionalOpen);
    UA_NodeId_clear(&additionalCloseAndUpdate);
} END_TEST

static UA_Boolean
canRead(const UA_NodeId *nodeId) {
    UA_AccessControl *ac = &UA_Server_getConfig(server)->accessControl;
    UA_Byte accessLevel =
        ac->getUserAccessLevel(server, ac, &server->adminSession.sessionId,
                               NULL, nodeId, NULL);
    return (accessLevel & UA_ACCESSLEVELMASK_READ) != 0;
}

static UA_Boolean
containsNodeId(const UA_NodeId *ids, size_t idsSize, const UA_NodeId *id) {
    for(size_t i = 0; i < idsSize; i++) {
        if(UA_NodeId_equal(&ids[i], id))
            return true;
    }
    return false;
}

/* Add the nodes below the node to the array. The References are forward and
 * hierarchical. */
static void
collectHierarchicalChildren(const UA_NodeId *nodeId, UA_NodeId **ids,
                            size_t *idsSize) {
    UA_BrowseDescription bd;
    UA_BrowseDescription_init(&bd);
    bd.nodeId = *nodeId;
    bd.browseDirection = UA_BROWSEDIRECTION_FORWARD;
    bd.referenceTypeId = UA_NS0ID(HIERARCHICALREFERENCES);
    bd.includeSubtypes = true;
    bd.resultMask = UA_BROWSERESULTMASK_NODECLASS;
    UA_BrowseResult br = UA_Server_browse(server, 0, &bd);
    ck_assert_uint_eq(br.statusCode, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(br.continuationPoint.length, 0);
    for(size_t i = 0; i < br.referencesSize; i++) {
        const UA_NodeId *childId = &br.references[i].nodeId.nodeId;
        if(containsNodeId(*ids, *idsSize, childId))
            continue;
        ck_assert_uint_eq(UA_Array_appendCopy((void**)ids, idsSize, childId,
                                              &UA_TYPES[UA_TYPES_NODEID]),
                          UA_STATUSCODE_GOOD);
        collectHierarchicalChildren(childId, ids, idsSize);
    }
    UA_BrowseResult_clear(&br);
}

/* The Anonymous and AuthenticatedUser Roles browse the node. They read the
 * value of a Variable. */
static void
assertPublicNode(const UA_NodeId *nodeId) {
    UA_NodeClass nodeClass = UA_NODECLASS_UNSPECIFIED;
    ck_assert_uint_eq(UA_Server_readNodeClass(server, *nodeId, &nodeClass),
                      UA_STATUSCODE_GOOD);
    UA_String id = UA_STRING_NULL;
    ck_assert_uint_eq(UA_NodeId_print(nodeId, &id), UA_STATUSCODE_GOOD);
    UA_UInt32 publicRoles[2] = {UA_NS0ID_WELLKNOWNROLE_ANONYMOUS,
                                UA_NS0ID_WELLKNOWNROLE_AUTHENTICATEDUSER};
    for(size_t i = 0; i < 2; i++) {
        setAdminSessionRole(publicRoles[i]);
        ck_assert_msg(canBrowse(nodeId),
                      "Role i=%u cannot browse the shared node %.*s",
                      (unsigned)publicRoles[i], (int)id.length,
                      (char*)id.data);
        ck_assert_msg(nodeClass != UA_NODECLASS_VARIABLE || canRead(nodeId),
                      "Role i=%u cannot read the shared node %.*s",
                      (unsigned)publicRoles[i], (int)id.length,
                      (char*)id.data);
    }
    UA_String_clear(&id);
    UA_Server_deleteSessionAttribute(server, &server->adminSession.sessionId,
                                     UA_QUALIFIEDNAME(0, "roles"));
}

/* The Objects of a managed application reference nodes of the types, which
 * every instance of the types shares. Without copyMethodsOnInstances, these
 * are the Methods and their arguments. With copyMethodsOnInstances, the
 * Objects get copies of the Methods and of their arguments. The receiver
 * restricts the CertificateGroups of the application, but not these nodes:
 * Anonymous and AuthenticatedUser still browse the types and read the
 * arguments of their Methods. Variants 1 and 3 copy the Methods into the
 * Objects. Variants 2 and 3 add the application to the started receiver. */
START_TEST(managedApplicationKeepsTypesPublic) {
    UA_Boolean copyMethods = (_i % 2 == 1);
    UA_Boolean atRuntime = (_i >= 2);
    UA_Server_getConfig(server)->copyMethodsOnInstances = copyMethods;

    UA_ManagedApplication app;
    initManagedApplication(&app);
    addAllGroups(&app);
    if(atRuntime)
        startup();
    ck_assert_uint_eq(UA_GDSReceiver_addManagedApplication(receiver, &app,
                                                           &app.nodeId),
                      UA_STATUSCODE_GOOD);
    if(!atRuntime)
        startup();
    ck_assert_uint_ne(app.nodeId.namespaceIndex, 0);

    /* The nodes in namespace 0 below the Object belong to the types */
    UA_NodeId *nodes = NULL;
    size_t nodesSize = 0;
    collectHierarchicalChildren(&app.nodeId, &nodes, &nodesSize);
    UA_NodeId *shared = NULL;
    size_t sharedSize = 0;
    for(size_t i = 0; i < nodesSize; i++) {
        if(nodes[i].namespaceIndex != 0)
            continue;
        ck_assert_uint_eq(UA_Array_appendCopy((void**)&shared, &sharedSize,
                                              &nodes[i],
                                              &UA_TYPES[UA_TYPES_NODEID]),
                          UA_STATUSCODE_GOOD);
    }
    UA_Array_delete(nodes, nodesSize, &UA_TYPES[UA_TYPES_NODEID]);

    /* The DefaultApplicationGroup and the additional CertificateGroups
     * reference the Methods and arguments of different types, unless they
     * are copied */
    const UA_NodeId expected[] = {
        UA_NS0ID(SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS),
        UA_NS0ID(SERVERCONFIGURATIONTYPE_CERTIFICATEGROUPS_DEFAULTAPPLICATIONGROUP_TRUSTLIST_OPENWITHMASKS_INPUTARGUMENTS),
        UA_NS0ID(CERTIFICATEGROUPTYPE_TRUSTLIST_OPENWITHMASKS),
        UA_NS0ID(CERTIFICATEGROUPTYPE_TRUSTLIST_OPENWITHMASKS_INPUTARGUMENTS),
        UA_NS0ID(SERVERCONFIGURATIONTYPE_UPDATECERTIFICATE_INPUTARGUMENTS)
    };
    for(size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        UA_NodeClass nodeClass = UA_NODECLASS_UNSPECIFIED;
        ck_assert_uint_eq(UA_Server_readNodeClass(server, expected[i],
                                                  &nodeClass),
                          UA_STATUSCODE_GOOD);
        ck_assert(containsNodeId(shared, sharedSize, &expected[i]) == !copyMethods);
    }

    for(size_t i = 0; i < sharedSize; i++)
        assertPublicNode(&shared[i]);

    /* The types stay public after the removal */
    ck_assert_uint_eq(UA_GDSReceiver_removeManagedApplication(receiver,
                                                              app.nodeId),
                      UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < sharedSize; i++)
        assertPublicNode(&shared[i]);

    UA_Array_delete(shared, sharedSize, &UA_TYPES[UA_TYPES_NODEID]);
    UA_NodeId_clear(&app.nodeId);
} END_TEST
#endif

int
main(void) {
    Suite *suite = suite_create("GDS Receiver lifecycle");
    TCase *tc = tcase_create("lifecycle");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, shutdownWhileApplyChangesPending);
    tcase_add_test(tc, rejectUpdateWhileApplyChangesQueued);
    tcase_add_test(tc, shutdownWhileCertificateClosurePending);
    tcase_add_test(tc, updateCertificateArguments);
    tcase_add_test(tc, rejectDuplicateReceiver);
    tcase_add_test(tc, helpersBeforeStartupAndDuringShutdown);
    tcase_add_test(tc, partialReceiverVariableTransfer);
    tcase_add_test(tc, lockedMethodRollsBackReceiverStartup);
    tcase_add_test(tc, retryReceiverCleanup);
    tcase_add_test(tc, removeStoppedReceiver);
    tcase_add_test(tc, privateKeyFormatsDefault);
    tcase_add_test(tc, privateKeyFormatsEmpty);
    tcase_add_test(tc, privateKeyFormatsSubset);
    tcase_add_loop_test(tc, privateKeyFormatMatchesKey, 0, 4);
    tcase_add_loop_test(tc, privateKeyFormatDiffersFromKey, 0, 4);
    tcase_add_loop_test(tc, privateKeyFormatRequiresPkcs8, 0, 4);
    tcase_add_loop_test(tc, privateKeyFormatsInvalid, 0, 2);
    tcase_add_test(tc, managedApplicationArguments);
    tcase_add_loop_test(tc, managedApplicationViolatesConditions, 0, 26);
    tcase_add_test(tc, managedApplicationCopiesDescription);
    tcase_add_test(tc, managedApplicationRandomNodeIds);
    tcase_add_test(tc, managedApplicationDetachedReceiver);
    tcase_add_test(tc, managedApplicationNodesOnStart);
    tcase_add_test(tc, managedApplicationNodesAtRuntime);
    tcase_add_test(tc, managedApplicationNumericNodeIdZero);
    tcase_add_loop_test(tc, managedApplicationMeetsConditions, 0, 9);
    tcase_add_loop_test(tc, managedApplicationCertificateGroupNodes, 0, 2);
    tcase_add_loop_test(tc, managedApplicationInvalidCertificateTypes, 0, 11);
    tcase_add_loop_test(tc, managedApplicationInvalidCertificateTypesOnStart, 0, 11);
    tcase_add_test(tc, managedApplicationNodeIdConflict);
    tcase_add_loop_test(tc, managedApplicationCreateSigningRequest, 0, 2);
    tcase_add_loop_test(tc, managedApplicationCreateSigningRequestFails, 0, 6);
    tcase_add_loop_test(tc, managedApplicationCreateSigningRequestGroups, 0, 6);
    tcase_add_loop_test(tc, managedApplicationCreateSigningRequestTransaction, 0, 3);
    tcase_add_loop_test(tc, managedApplicationTrustListRead, 0, 4);
    tcase_add_loop_test(tc, managedApplicationTrustListUnavailable, 0, 2);
    tcase_add_test(tc, managedApplicationTrustListLimits);
    tcase_add_test(tc, managedApplicationRemoveWithOpenTrustList);
#ifdef UA_ENABLE_RBAC
    tcase_add_loop_test(tc, managedApplicationRolePermissions, 0, 4);
    tcase_add_loop_test(tc, managedApplicationKeepsTypesPublic, 0, 4);
#endif
    tcase_add_loop_test(tc, managedApplicationTrustListOpenWithMasks, 0, 8);
    tcase_add_test(tc, managedApplicationTrustListTypeMethod);
    tcase_add_loop_test(tc, managedApplicationTypeMethodsRestored, 0, 2);
    tcase_add_test(tc, managedApplicationTypeMethodLocked);
    tcase_add_loop_test(tc, managedApplicationTrustListUpdate, 0, 4);
    tcase_add_loop_test(tc, managedApplicationTrustListVerification, 0, 4);
    tcase_add_test(tc, managedApplicationApplyChangesFails);
    tcase_add_test(tc, managedApplicationTransactionOwner);
    tcase_add_test(tc, managedApplicationTrustListReadDuringTransaction);
    tcase_add_loop_test(tc, managedApplicationAddCertificate, 0, 3);
    tcase_add_loop_test(tc, managedApplicationRemoveCertificate, 0, 4);
    tcase_add_test(tc, managedApplicationTrustListReadOnly);
    tcase_add_loop_test(tc, managedApplicationUpdateCertificate, 0, 4);
    tcase_add_loop_test(tc, managedApplicationUpdateCertificateFails, 0, 7);
    tcase_add_test(tc, managedApplicationUpdateCertificateTransaction);
    tcase_add_loop_test(tc, trustListsReadableWithStagedCertificate, 0, 2);
    tcase_add_loop_test(tc, managedApplicationGetCertificates, 0, 8);
    tcase_add_loop_test(tc, managedApplicationGetRejectedList, 0, 3);
    tcase_add_test(tc, managedApplicationNodeIdConflictMethods);
    tcase_add_loop_test(tc, managedApplicationRemovedInCallback, 0, 6);
#ifdef UA_ENABLE_RBAC
    tcase_add_test(tc, failedRoleSetupKeepsMethods);
#endif
    suite_add_tcase(suite, tc);

    TCase *tcPlain = tcase_create("no RSA endpoint");
    tcase_add_test(tcPlain, noUpdatableCertificateType);
    suite_add_tcase(suite, tcPlain);

    TCase *tcLocal = tcase_create("local GDS methods");
    tcase_add_checked_fixture(tcLocal, setupLocalMethods, teardownLocalMethods);
    tcase_add_loop_test(tcLocal, rejectedListsCombineCertificateGroups, 0, 6);
    suite_add_tcase(suite, tcLocal);

    TCase *tcFiles = tcase_create("local trust-list files");
    tcase_add_checked_fixture(tcFiles, setupLocalTrustLists, teardownLocalMethods);
    tcase_add_test(tcFiles, trustListReadPositions);
    tcase_add_loop_test(tcFiles, trustListInvalidHandlePreservesOpenFile, 0, 6);
    tcase_add_loop_test(tcFiles, trustListRejectsInvalidOpenMode, 0, 5);
    tcase_add_loop_test(tcFiles, trustListRejectsWrongAccessMode, 0, 2);
    tcase_add_test(tcFiles, trustListRejectedWritePreservesData);
    tcase_add_test(tcFiles, trustListMalformedUpdateKeepsHandle);
    tcase_add_test(tcFiles, trustListReadersHaveIndependentHandles);
    suite_add_tcase(suite, tcFiles);

    TCase *tcSessions = tcase_create("GDS session cleanup");
    tcase_add_checked_fixture(tcSessions, setupSessionCleanup, teardownLocalMethods);
    tcase_add_test(tcSessions, trustListSessionClosurePreservesOtherReaders);
    tcase_add_test(tcSessions, trustListSessionClosureDiscardsTransaction);
    suite_add_tcase(suite, tcSessions);

    TCase *tcRollback = tcase_create("GDS transaction rollback");
    tcase_add_checked_fixture(tcRollback, setupSessionCleanup, teardownLocalMethods);
    tcase_add_loop_test(tcRollback, trustListTransactionFailureIsAtomic, 0, 6);
    suite_add_tcase(suite, tcRollback);

    TCase *tcRestart = tcase_create("GDS receiver restart");
    tcase_add_checked_fixture(tcRestart, setupSessionCleanup, teardownLocalMethods);
    tcase_add_test(tcRestart, trustListRestartKeepsLastUpdateTime);
    suite_add_tcase(suite, tcRestart);

    TCase *tcCsr = tcase_create("GDS signing request method");
    tcase_add_checked_fixture(tcCsr, setupLocalTrustLists, teardownLocalMethods);
    tcase_add_loop_test(tcCsr, signingRequestMethodReturnsMatchingPublicKey, 0, 4);
    suite_add_tcase(suite, tcCsr);

    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return (failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
