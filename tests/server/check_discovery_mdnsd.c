/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright 2025 (c) o6 Automation GmbH (Author: Julius Pfrommer)
 */

#include <check.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#ifndef UA_ARCHITECTURE_WIN32
#include <time.h>
#else
#include <windows.h>
#endif

#include <open62541/client_config_default.h>
#include <open62541/client.h>
#include <open62541/driver/mdns.h>
#include <open62541/server_config_default.h>

#include "server/ua_server_internal.h"
#if defined(UA_ENABLE_DRIVER_MDNS_MDNSD)
#include "src_generated/mdnsd/mdnsd.h"
#include "src_generated/mdnsd/sdtxt.h"
#endif
#include "test_helpers.h"
#include "testing_clock.h"
#include "testing_networklayers.h"
#include "thread_wrapper.h"

/* RegisterServer(2) requires an authenticated SecureChannel. The tests that
 * register at the LDS therefore need encryption and a client certificate. */
#if defined(UA_ENABLE_ENCRYPTION_OPENSSL) || defined(UA_ENABLE_ENCRYPTION_MBEDTLS)
#define DISCOVERY_TEST_AUTHENTICATED_REGISTER
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/create_certificate.h>
#include <open62541/plugin/log_stdout.h>
#include "../encryption/certificates.h"
#endif

#if defined(UA_ENABLE_DRIVER_MDNS_MDNSD) || defined(UA_ENABLE_DRIVER_MDNS_AVAHI)

#if defined(UA_ENABLE_DRIVER_MDNS_AVAHI)
# define MDNS_DRIVER_CONSTRUCTOR UA_MdnsDriver_Avahi
# define MDNS_DRIVER_NAME "discovery-mdns-avahi"
# define MDNS_DRIVER_SUITE_NAME "Discovery Avahi"
#else
# define MDNS_DRIVER_CONSTRUCTOR UA_MdnsDriver_Mdnsd
# define MDNS_DRIVER_NAME "discovery-mdns"
# define MDNS_DRIVER_SUITE_NAME "Discovery mDNSd"
#endif

static UA_MdnsDriver *
newDriver(UA_Boolean listen, UA_Boolean announce, UA_Boolean queryPresence,
          UA_Boolean queryDetails, UA_UInt32 queryInterval,
          UA_UInt32 announceTTL) {
    UA_KeyValuePair params[6];
    params[0].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[0].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[1].key = UA_QUALIFIEDNAME(0, "announce");
    UA_Variant_setScalar(&params[1].value, &announce, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[2].key = UA_QUALIFIEDNAME(0, "query-presence");
    UA_Variant_setScalar(&params[2].value, &queryPresence,
                         &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[3].key = UA_QUALIFIEDNAME(0, "query-details");
    UA_Variant_setScalar(&params[3].value, &queryDetails,
                         &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[4].key = UA_QUALIFIEDNAME(0, "query-interval");
    UA_Variant_setScalar(&params[4].value, &queryInterval,
                         &UA_TYPES[UA_TYPES_UINT32]);
    params[5].key = UA_QUALIFIEDNAME(0, "announce-ttl");
    UA_Variant_setScalar(&params[5].value, &announceTTL,
                         &UA_TYPES[UA_TYPES_UINT32]);

    UA_KeyValueMap paramsMap = {6, params};
    UA_MdnsDriver *mdns = MDNS_DRIVER_CONSTRUCTOR(paramsMap);
    ck_assert_ptr_ne(mdns, NULL);
    return mdns;
}

START_TEST(DriverConstructionCopiesConfig) {
    UA_MdnsDriver *mdns = newDriver(true, true, true, true, 30, 4242);
    UA_String expectedName = UA_STRING(MDNS_DRIVER_NAME);
    ck_assert(UA_String_equal(&mdns->drv.name, &expectedName));
    ck_assert(mdns->addARecord != NULL);
    ck_assert(mdns->removeARecord != NULL);
    ck_assert(mdns->addAAAARecord != NULL);
    ck_assert(mdns->removeAAAARecord != NULL);

    const UA_Boolean *queryPresence = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&mdns->drv.params,
                                 UA_QUALIFIEDNAME(0, "query-presence"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_Boolean *queryDetails = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&mdns->drv.params,
                                 UA_QUALIFIEDNAME(0, "query-details"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_UInt32 *queryInterval = (const UA_UInt32*)
        UA_KeyValueMap_getScalar(&mdns->drv.params,
                                 UA_QUALIFIEDNAME(0, "query-interval"),
                                 &UA_TYPES[UA_TYPES_UINT32]);
    const UA_UInt32 *announceTTL = (const UA_UInt32*)
        UA_KeyValueMap_getScalar(&mdns->drv.params,
                                 UA_QUALIFIEDNAME(0, "announce-ttl"),
                                 &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_ptr_ne(queryPresence, NULL);
    ck_assert_ptr_ne(queryDetails, NULL);
    ck_assert_ptr_ne(queryInterval, NULL);
    ck_assert_ptr_ne(announceTTL, NULL);
    ck_assert(*queryPresence);
    ck_assert(*queryDetails);
    ck_assert_uint_eq(*queryInterval, 30);
    ck_assert_uint_eq(*announceTTL, 4242);

    ck_assert_uint_eq(mdns->drv.free(&mdns->drv), UA_STATUSCODE_GOOD);
}
END_TEST

START_TEST(DriverStartsAndStops) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);
    UA_Server_getConfig(localServer)->serversOnNetworkEnabled = true;

    UA_MdnsDriver *mdns = newDriver(false, false, false, false, 0, 0);
    ck_assert_uint_eq(UA_Server_addDriver(localServer, &mdns->drv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
}
END_TEST

START_TEST(QueryConfigWithListenFalseStarts) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);
    UA_Server_getConfig(localServer)->serversOnNetworkEnabled = true;

    UA_MdnsDriver *mdns = newDriver(false, false, true, true, 30, 0);
    ck_assert_uint_eq(UA_Server_addDriver(localServer, &mdns->drv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
}
END_TEST

START_TEST(LocalRegisterDeregisterPath) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);
    UA_Server_getConfig(localServer)->serversOnNetworkEnabled = true;

    UA_MdnsDriver *mdns = newDriver(false, false, false, false, 0, 120);
    ck_assert_uint_eq(UA_Server_addDriver(localServer, &mdns->drv),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);

    UA_ServerOnNetwork son;
    UA_ServerOnNetwork_init(&son);
    son.serverName = UA_STRING("mdns-driver-local-test");
    son.discoveryUrl = UA_STRING("opc.tcp://localhost:4840");
    son.serverCapabilitiesSize = 1;
    UA_String caps = UA_STRING("NA");
    son.serverCapabilities = &caps;

    ck_assert_uint_eq(UA_Server_registerServerOnNetwork(localServer, &son,
                                                        UA_KEYVALUEMAP_NULL),
                      UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 5; i++)
        UA_Server_run_iterate(localServer, false);
    ck_assert_uint_eq(UA_Server_deregisterServerOnNetwork(localServer,
                                                          son.serverName),
                      UA_STATUSCODE_GOOD);

    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
}
END_TEST

static void
addDriverInterfaceTests(Suite *s) {
    TCase *tc_driver = tcase_create("Driver interface");
    tcase_add_test(tc_driver, DriverConstructionCopiesConfig);
    tcase_add_test(tc_driver, DriverStartsAndStops);
    tcase_add_test(tc_driver, QueryConfigWithListenFalseStarts);
    tcase_add_test(tc_driver, LocalRegisterDeregisterPath);
    suite_add_tcase(s, tc_driver);
}

#if defined(UA_ENABLE_DRIVER_MDNS_MDNSD)

#define TEST_UDP_CAPTURED_MESSAGES 64
#define TEST_UDP_MAX_SEND_CONNECTIONS 256
#define TEST_MDNS_RECV_CONNECTION_ID 100

static UA_Server *server;
static UA_ConnectionManager *testUdpCm;
static UA_ConnectionManager *testUdpCmLds;
static UA_ConnectionManager *testUdpCmRegister;

static UA_Server *serverLds;
static UA_Server *serverRegister;
static UA_atomic(uintptr_t) runningLds;
static THREAD_HANDLE serverThreadLds;

typedef struct {
    size_t openedListenConnections;
    size_t openedSendConnections;
    size_t openedSendConnectionsWithInterface;
    size_t openedSendConnectionsWithoutInterface;
    /* Failure injection for send connections */
    UA_Boolean failSendOpenWithInterface;
    UA_Boolean failSendOpenWithoutInterface;
    size_t failedSendOpens;
    uintptr_t sendConnectionIds[TEST_UDP_MAX_SEND_CONNECTIONS];
    size_t sendConnectionIdsSize;
    size_t sentMessages;
    size_t sentNonEmptyMessages;
    UA_ByteString lastMessage;
    UA_ByteString recentMessages[TEST_UDP_CAPTURED_MESSAGES];
    size_t recentMessageSequence[TEST_UDP_CAPTURED_MESSAGES];
    size_t recentMessageCursor;
} TestUdpIntercept;

typedef struct {
    const char *serverName;
    const char *path;
    const char *caps;
    UA_UInt16 port;
    UA_Boolean requireSrv;
    UA_UInt32 ttl;
    UA_Boolean checkTtl;
} MdnsMessageExpectation;

typedef struct {
    UA_UInt32 registerServerAddCalls;
    UA_UInt32 registerServerUpdateCalls;
    UA_UInt32 registerServerRemoveCalls;
    UA_UInt32 serverOnNetworkCalls;
    UA_UInt32 serverOnNetworkAnnounceCalls;
    UA_UInt32 serverOnNetworkRemoveCalls;
    UA_Boolean lastIsServerAnnounce;
    UA_Boolean lastIsTxtReceived;
    char lastServerName[128];
    char lastDiscoveryUrl[256];
    char lastCapabilities[128];
} DiscoveryIntegrationCounters;

static DiscoveryIntegrationCounters discoveryCounters;
static TestUdpIntercept *testUdpIntercept;
static TestUdpIntercept *testUdpInterceptLds;
static TestUdpIntercept *testUdpInterceptRegister;
static UA_atomic(uintptr_t) globalInterceptedMdnsMessages;
static UA_atomic(uintptr_t) workerCallbackStatus = UA_STATUSCODE_GOOD;

static void
recordWorkerCallbackFailure(UA_StatusCode status) {
    uintptr_t expected = UA_STATUSCODE_GOOD;
    UA_atomic_cmpxchg(&workerCallbackStatus, &expected, status);
}

static void
serverDiscoveryNotificationCallback(UA_Server *server,
                                    UA_ApplicationNotificationType type,
                                    const UA_KeyValueMap payload);

static void
iterateDiscoveryServers(size_t iterations);

static UA_Boolean
stringHasPrefix(const char *str, const char *prefix);

static void
resetDiscoveryCounters(void) {
    memset(&discoveryCounters, 0, sizeof(discoveryCounters));
}

static UA_MdnsDriver *
addMdnsDriverWithQueries(UA_Server *s, UA_Boolean listen, UA_Boolean announce,
                         UA_Boolean queryPresence, UA_Boolean queryDetails,
                         UA_UInt32 queryInterval) {
    UA_KeyValuePair params[5];
    params[0].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[0].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[1].key = UA_QUALIFIEDNAME(0, "announce");
    UA_Variant_setScalar(&params[1].value, &announce, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[2].key = UA_QUALIFIEDNAME(0, "query-presence");
    UA_Variant_setScalar(&params[2].value, &queryPresence,
                         &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[3].key = UA_QUALIFIEDNAME(0, "query-details");
    UA_Variant_setScalar(&params[3].value, &queryDetails,
                         &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[4].key = UA_QUALIFIEDNAME(0, "query-interval");
    UA_Variant_setScalar(&params[4].value, &queryInterval,
                         &UA_TYPES[UA_TYPES_UINT32]);

    UA_KeyValueMap paramsMap = {5, params};
    UA_MdnsDriver *mdns = UA_MdnsDriver_Mdnsd(paramsMap);
    ck_assert_ptr_ne(mdns, NULL);
    ck_assert_uint_eq(UA_Server_addDriver(s, &mdns->drv), UA_STATUSCODE_GOOD);
    return mdns;
}

static void
addMdnsDriver(UA_Server *s, UA_Boolean listen, UA_Boolean announce) {
    addMdnsDriverWithQueries(s, listen, announce, false, false, 0);
}

/* Adds a local entry. The mDNS driver announces it if announce is set. */
static void
registerServerOnNetworkAnnounce(UA_Server *s, const char *serverName,
                                const char *discoveryUrl,
                                const char **capabilities,
                                size_t capabilitiesSize, UA_Boolean announce) {
    UA_ServerOnNetwork son;
    UA_ServerOnNetwork_init(&son);
    son.serverName = UA_String_fromChars(serverName);
    son.discoveryUrl = UA_String_fromChars(discoveryUrl);
    son.serverCapabilitiesSize = capabilitiesSize;
    if(capabilitiesSize > 0) {
        son.serverCapabilities =
            (UA_String*)UA_Array_new(capabilitiesSize, &UA_TYPES[UA_TYPES_STRING]);
        ck_assert_ptr_ne(son.serverCapabilities, NULL);
        for(size_t i = 0; i < capabilitiesSize; i++)
            son.serverCapabilities[i] = UA_String_fromChars(capabilities[i]);
    }

    UA_KeyValuePair param;
    param.key = UA_QUALIFIEDNAME(0, "announce");
    UA_Variant_setScalar(&param.value, &announce, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap params = {1, &param};

    ck_assert_uint_eq(UA_Server_registerServerOnNetwork(s, &son, params),
                      UA_STATUSCODE_GOOD);
    UA_ServerOnNetwork_clear(&son);
}

static void
registerServerOnNetwork(UA_Server *s, const char *serverName,
                        const char *discoveryUrl,
                        const char **capabilities, size_t capabilitiesSize) {
    registerServerOnNetworkAnnounce(s, serverName, discoveryUrl,
                                    capabilities, capabilitiesSize, true);
}

static void
deregisterServerOnNetwork(UA_Server *s, const char *serverName,
                          const char *discoveryUrl) {
    UA_String sonServerName = UA_String_fromChars(serverName);
    UA_String sonDiscoveryUrl = UA_String_fromChars(discoveryUrl);
    ck_assert_uint_eq(UA_Server_deregisterServerOnNetwork(s, sonServerName),
                      UA_STATUSCODE_GOOD);
    UA_String_clear(&sonServerName);
    UA_String_clear(&sonDiscoveryUrl);
}

static UA_UInt32
getServerOnNetworkRecordIdCounter(UA_Server *s) {
    return s->serversOnNetworkRecordCounter;
}

static UA_Driver *
getMdnsDriver(UA_Server *s) {
    UA_String mdnsName = UA_STRING("discovery-mdns");
    for(UA_Driver *drv = s->drivers; drv; drv = drv->next) {
        if(UA_String_equal(&drv->name, &mdnsName))
            return drv;
    }
    return NULL;
}

static void
copyUAStringToCString(const UA_String *src, char *dst, size_t dstSize) {
    if(dstSize == 0)
        return;

    dst[0] = '\0';
    if(!src || !src->data || src->length == 0)
        return;

    size_t copyLen = src->length;
    if(copyLen >= dstSize)
        copyLen = dstSize - 1;
    memcpy(dst, src->data, copyLen);
    dst[copyLen] = '\0';
}

static void
joinCapabilities(const UA_ServerOnNetwork *serverOnNetwork,
                 char *dst, size_t dstSize) {
    if(dstSize == 0)
        return;

    dst[0] = '\0';
    if(!serverOnNetwork)
        return;

    size_t offset = 0;
    for(size_t i = 0; i < serverOnNetwork->serverCapabilitiesSize; i++) {
        if(i > 0) {
            if(offset + 1 >= dstSize)
                break;
            dst[offset++] = ',';
        }

        size_t copyLen = serverOnNetwork->serverCapabilities[i].length;
        if(offset + copyLen >= dstSize)
            copyLen = dstSize - offset - 1;
        memcpy(dst + offset, serverOnNetwork->serverCapabilities[i].data, copyLen);
        offset += copyLen;
        if(offset + 1 >= dstSize)
            break;
    }
    dst[offset] = '\0';
}

static UA_Boolean
serverOnNetworkHasTxtData(const UA_ServerOnNetwork *serverOnNetwork) {
    if(!serverOnNetwork)
        return false;

    if(serverOnNetwork->serverCapabilitiesSize > 0)
        return true;

    const UA_String *url = &serverOnNetwork->discoveryUrl;
    if(!url->data || url->length == 0)
        return false;

    const char *urlData = (const char*)url->data;
    size_t pathStart = 0;
    if(stringHasPrefix(urlData, "opc.tcp://")) {
        pathStart = strlen("opc.tcp://");
    } else if(stringHasPrefix(urlData, "opc.wss://")) {
        pathStart = strlen("opc.wss://");
    }

    for(size_t i = pathStart; i < url->length; i++) {
        if(url->data[i] == '/')
            return true;
    }

    return false;
}

static UA_StatusCode
interceptingOpen(UA_ConnectionManager *cm, const UA_KeyValueMap *params,
                 void *application, void *context,
                 UA_ConnectionManager_connectionCallback callback) {
    TestUdpIntercept *intercept =
        (TestUdpIntercept*)TestConnectionManager_getContext(cm);
    const UA_Boolean *listen = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "listen"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(!intercept || !listen)
        return UA_STATUSCODE_BADINTERNALERROR;

    const UA_String *interfaceName = (const UA_String*)
        UA_KeyValueMap_getScalar(params, UA_QUALIFIEDNAME(0, "interface"),
                                 &UA_TYPES[UA_TYPES_STRING]);
    UA_Boolean hasInterface = (interfaceName && interfaceName->length > 0);
    if(!*listen &&
       ((hasInterface && intercept->failSendOpenWithInterface) ||
        (!hasInterface && intercept->failSendOpenWithoutInterface))) {
        intercept->failedSendOpens++;
        return UA_STATUSCODE_BADCONNECTIONREJECTED;
    }

    uintptr_t connectionId;
    UA_StatusCode res =
        TestConnectionManager_createConnection(cm, application, context,
                                               callback, &connectionId);
    if(res != UA_STATUSCODE_GOOD)
        return res;

    if(*listen) {
        intercept->openedListenConnections++;
    } else {
        intercept->openedSendConnections++;
        if(hasInterface)
            intercept->openedSendConnectionsWithInterface++;
        else
            intercept->openedSendConnectionsWithoutInterface++;
        if(intercept->sendConnectionIdsSize < TEST_UDP_MAX_SEND_CONNECTIONS)
            intercept->sendConnectionIds[intercept->sendConnectionIdsSize++] =
                connectionId;
    }

    return TestConnectionManager_inject(cm, connectionId,
                                        UA_CONNECTIONSTATE_ESTABLISHED,
                                        NULL, NULL);
}

static UA_StatusCode
interceptingSend(UA_ConnectionManager *cm, uintptr_t connectionId,
                 const UA_KeyValueMap *params, UA_ByteString *buf) {
    (void)connectionId;
    (void)params;
    TestUdpIntercept *intercept =
        (TestUdpIntercept*)TestConnectionManager_getContext(cm);
    if(!intercept) {
        recordWorkerCallbackFailure(UA_STATUSCODE_BADINTERNALERROR);
        UA_ByteString_clear(buf);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    intercept->sentMessages++;
    if(buf->length > 0) {
        size_t slot = intercept->recentMessageCursor % TEST_UDP_CAPTURED_MESSAGES;
        UA_ByteString_clear(&intercept->lastMessage);
        UA_ByteString_clear(&intercept->recentMessages[slot]);

        UA_StatusCode res = UA_ByteString_copy(buf, &intercept->lastMessage);
        if(res != UA_STATUSCODE_GOOD) {
            recordWorkerCallbackFailure(res);
            UA_ByteString_clear(buf);
            return res;
        }

        res = UA_ByteString_copy(buf, &intercept->recentMessages[slot]);
        if(res != UA_STATUSCODE_GOOD) {
            recordWorkerCallbackFailure(res);
            UA_ByteString_clear(&intercept->lastMessage);
            UA_ByteString_clear(buf);
            return res;
        }

        intercept->sentNonEmptyMessages++;
        uintptr_t sequence = UA_atomic_load(&globalInterceptedMdnsMessages);
        uintptr_t expected;
        do {
            expected = sequence;
            UA_atomic_cmpxchg(&globalInterceptedMdnsMessages, &sequence, expected + 1);
        } while(sequence != expected);
        intercept->recentMessageSequence[slot] = expected + 1;
        intercept->recentMessageCursor++;
    }

    UA_ByteString_clear(buf);
    return UA_STATUSCODE_GOOD;
}

static const TestConnectionManager_CallbackOverloads interceptingUdpOverloads = {
    interceptingOpen, interceptingSend, NULL
};

static void
clearTestUdpIntercept(TestUdpIntercept **intercept) {
    if(!*intercept)
        return;

    UA_ByteString_clear(&(*intercept)->lastMessage);
    for(size_t i = 0; i < TEST_UDP_CAPTURED_MESSAGES; i++)
        UA_ByteString_clear(&(*intercept)->recentMessages[i]);
    UA_free(*intercept);
    *intercept = NULL;
}

static size_t
getInterceptedMdnsSendCountFor(TestUdpIntercept *const *intercepts,
                               size_t interceptsSize) {
    size_t total = 0;
    for(size_t i = 0; i < interceptsSize; i++) {
        if(intercepts[i])
            total += intercepts[i]->sentNonEmptyMessages;
    }

    return total;
}

static size_t
getMaxInterceptedMdnsSequenceFor(TestUdpIntercept *const *intercepts,
                                 size_t interceptsSize) {
    size_t maxSeq = 0;
    for(size_t i = 0; i < interceptsSize; i++) {
        if(!intercepts[i])
            continue;
        for(size_t j = 0; j < TEST_UDP_CAPTURED_MESSAGES; j++)
            if(intercepts[i]->recentMessageSequence[j] > maxSeq)
                maxSeq = intercepts[i]->recentMessageSequence[j];
    }
    return maxSeq;
}

static size_t
getInterceptedMdnsSendCount(void) {
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds, testUdpInterceptRegister};
    return getInterceptedMdnsSendCountFor(intercepts, 2);
}

static size_t
countServersOnNetwork(UA_Server *s) {
    return s->serversOnNetworkSize;
}

static size_t
countServersOnNetworkByName(UA_Server *s, const char *serverName) {
    size_t count = 0;
    lockServer(s);
    for(size_t i = 0; i < s->serversOnNetworkSize; i++) {
        UA_ServerOnNetwork *son = &s->serversOnNetwork[i];
        if(!son->serverName.data || son->serverName.length != strlen(serverName))
            continue;
        if(memcmp(son->serverName.data, serverName, son->serverName.length) == 0)
            count++;
    }
    unlockServer(s);
    return count;
}

static void
assertServerOnNetworkDiscoveryUrl(UA_Server *s, const char *serverName,
                                  const char *expectedUrl) {
    UA_String name = UA_STRING((char*)(uintptr_t)serverName);
    UA_String url = UA_STRING_NULL;
    UA_Boolean found = false;
    lockServer(s);
    for(size_t i = 0; i < s->serversOnNetworkSize; i++) {
        UA_ServerOnNetwork *son = &s->serversOnNetwork[i];
        if(!UA_String_equal(&son->serverName, &name))
            continue;
        found = (UA_String_copy(&son->discoveryUrl, &url) == UA_STATUSCODE_GOOD);
        break;
    }
    unlockServer(s);

    /* Compare the raw bytes. A C string comparison stops at an embedded '\0'
     * and does not see a truncated URL with the old length. */
    UA_String expected = UA_STRING((char*)(uintptr_t)expectedUrl);
    UA_Boolean equal = UA_String_equal(&url, &expected);
    char actual[256];
    copyUAStringToCString(&url, actual, sizeof(actual));
    size_t actualLength = url.length;
    UA_String_clear(&url);

    ck_assert_msg(found, "ServerOnNetwork %s not found", serverName);
    ck_assert_msg(equal, "DiscoveryUrl of %s is \"%s\" (%u bytes), expected \"%s\"",
                  serverName, actual, (unsigned)actualLength, expectedUrl);
}

static void
updateMdnsForDiscoveryUrl(UA_Server *s, const char *serverName,
                          const char *discoveryUrl, UA_Boolean online) {
    UA_ServerConfig *config = UA_Server_getConfig(s);
    UA_ServerNotificationCallback callback = config->discoveryNotificationCallback;
    config->discoveryNotificationCallback = NULL;

    if(online) {
        const char *capabilities[] = {"NA"};
        registerServerOnNetwork(s, serverName, discoveryUrl, capabilities, 1);
    } else {
        deregisterServerOnNetwork(s, serverName, discoveryUrl);
    }

    config->discoveryNotificationCallback = callback;
}

static UA_Boolean
stringHasPrefix(const char *str, const char *prefix) {
    return str && prefix && strncmp(str, prefix, strlen(prefix)) == 0;
}

static UA_Boolean
stringHasSuffix(const char *str, const char *suffix) {
    if(!str || !suffix)
        return false;

    size_t strLen = strlen(str);
    size_t suffixLen = strlen(suffix);
    if(strLen < suffixLen)
        return false;

    return strcmp(str + strLen - suffixLen, suffix) == 0;
}

static void
createInjectedServiceInstanceName(char *out, size_t outSize,
                                  const char *serverName,
                                  const char *hostname) {
    int written = snprintf(out, outSize, "%s-%s._opcua-tcp._tcp.local.",
                           serverName, hostname);
    ck_assert_int_gt(written, 0);
    ck_assert_int_lt(written, (int)outSize);
}

static void
createInjectedServerOnNetworkName(char *out, size_t outSize,
                                  const char *serverName,
                                  const char *hostname) {
    int written = snprintf(out, outSize, "%s-%s", serverName, hostname);
    ck_assert_int_gt(written, 0);
    ck_assert_int_lt(written, (int)outSize);
}

static void
createInjectedTargetName(char *out, size_t outSize, const char *hostname) {
    int written = snprintf(out, outSize, "%s.local.", hostname);
    ck_assert_int_gt(written, 0);
    ck_assert_int_lt(written, (int)outSize);
}

static UA_Boolean
isExpectedServiceInstanceName(const char *name, const MdnsMessageExpectation *expectation) {
    if(!stringHasPrefix(name, expectation->serverName))
        return false;
    char separator = name[strlen(expectation->serverName)];
    return (separator == '.' || separator == '-') &&
           stringHasSuffix(name, "._opcua-tcp._tcp.local.");
}

static const char *
findServiceInstanceNameInSection(const struct resource *records, size_t recordsSize,
                                 const MdnsMessageExpectation *expectation) {
    /* The mDNS announcement from mdnsd places the PTR record (which
     * references the service instance name) in the Authority section and
     * the matching SRV/TXT records in the Answer section. So we look in
     * all sections for any record that carries the instance name, not
     * just TXT/SRV types. */
    for(size_t i = 0; i < recordsSize; i++) {
        if(!isExpectedServiceInstanceName(records[i].name, expectation))
            continue;
        return records[i].name;
    }

    return NULL;
}

static const char *
findMatchingRecordNameInSection(const struct resource *records, size_t recordsSize,
                                const MdnsMessageExpectation *expectation) {
    for(size_t i = 0; i < recordsSize; i++) {
        if(!isExpectedServiceInstanceName(records[i].name, expectation))
            continue;
        return records[i].name;
    }

    return NULL;
}

static const char *
findServiceInstanceName(const struct message *message,
                        const MdnsMessageExpectation *expectation) {
    const char *instanceName =
        findServiceInstanceNameInSection(message->an, message->ancount, expectation);
    if(instanceName)
        return instanceName;

    instanceName =
        findServiceInstanceNameInSection(message->ns, message->nscount, expectation);
    if(instanceName)
        return instanceName;

    return findServiceInstanceNameInSection(message->ar, message->arcount, expectation);
}

static const char *
findMatchingRecordName(const struct message *message,
                       const MdnsMessageExpectation *expectation) {
    const char *instanceName =
        findMatchingRecordNameInSection(message->an, message->ancount, expectation);
    if(instanceName)
        return instanceName;

    instanceName =
        findMatchingRecordNameInSection(message->ns, message->nscount, expectation);
    if(instanceName)
        return instanceName;

    return findMatchingRecordNameInSection(message->ar, message->arcount, expectation);
}

static const struct question *
findNamedQuestionInSection(const struct question *questions, size_t questionsSize,
                           const char *name, unsigned short type) {
    for(size_t i = 0; i < questionsSize; i++) {
        if(questions[i].type == type && strcmp(questions[i].name, name) == 0)
            return &questions[i];
    }

    return NULL;
}

static const struct resource *
findNamedRecordInSection(const struct resource *records, size_t recordsSize,
                         const char *name, unsigned short type) {
    for(size_t i = 0; i < recordsSize; i++) {
        if(records[i].type == type && strcmp(records[i].name, name) == 0)
            return &records[i];
    }

    return NULL;
}

static const struct question *
findNamedQuestion(const struct message *message, const char *name,
                  unsigned short type) {
    const struct question *question =
        findNamedQuestionInSection(message->qd, message->qdcount, name, type);
    if(question)
        return question;

    return NULL;
}

static const struct resource *
findNamedRecord(const struct message *message, const char *name,
                unsigned short type) {
    const struct resource *rr =
        findNamedRecordInSection(message->an, message->ancount, name, type);
    if(rr)
        return rr;

    rr = findNamedRecordInSection(message->ns, message->nscount, name, type);
    if(rr)
        return rr;

    return findNamedRecordInSection(message->ar, message->arcount, name, type);
}

static const struct resource *
findAnyNamedRecordInSection(const struct resource *records, size_t recordsSize,
                            const char *name) {
    for(size_t i = 0; i < recordsSize; i++) {
        if(strcmp(records[i].name, name) == 0)
            return &records[i];
    }

    return NULL;
}

static const struct resource *
findAnyNamedRecord(const struct message *message, const char *name) {
    const struct resource *rr =
        findAnyNamedRecordInSection(message->an, message->ancount, name);
    if(rr)
        return rr;

    rr = findAnyNamedRecordInSection(message->ns, message->nscount, name);
    if(rr)
        return rr;

    return findAnyNamedRecordInSection(message->ar, message->arcount, name);
}

static UA_Boolean
txtRecordMatchesExpectation(const struct resource *txtRecord,
                            const MdnsMessageExpectation *expectation) {
    xht_t *txt = txt2sd(txtRecord->rdata, (int)txtRecord->rdlength);
    if(!txt)
        return false;

    char *path = (char*)xht_get(txt, "path");
    char *caps = (char*)xht_get(txt, "caps");
    UA_Boolean match =
        path && caps &&
        strcmp(path, expectation->path) == 0 &&
        strcmp(caps, expectation->caps) == 0;

    xht_free(txt);
    return match;
}

static UA_Boolean
mdnsPacketMatchesExpectation(const UA_ByteString *packet,
                             const MdnsMessageExpectation *expectation) {
    if(!packet || packet->length == 0 || packet->length >= MAX_PACKET_LEN)
        return false;

    unsigned char packetBuf[MAX_PACKET_LEN];
    memset(packetBuf, 0, sizeof(packetBuf));
    memcpy(packetBuf, packet->data, packet->length);

    struct message message;
    memset(&message, 0, sizeof(message));
    if(message_parse(&message, packetBuf) != 0)
        return false;
    UA_Boolean expectGoodbye = expectation->checkTtl && expectation->ttl == 0;
    const char *instanceName = findServiceInstanceName(&message, expectation);
    if(!instanceName && expectGoodbye)
        instanceName = findMatchingRecordName(&message, expectation);
    if(!instanceName && expectGoodbye) {
        /* Goodbye packet: the only answer is a PTR record (name=service
         * type, rdata=service instance name) with TTL=0. The instance
         * name is in the RDATA, not the record name. */
        for(int di = 0; di < message.ancount; di++) {
            if(message.an[di].type == QTYPE_PTR && message.an[di].ttl == 0 &&
               message.an[di].known.ptr.name &&
               isExpectedServiceInstanceName(message.an[di].known.ptr.name, expectation)) {
                instanceName = message.an[di].known.ptr.name;
                break;
            }
        }
    }
    if(!instanceName)
        return false;
    if(!expectGoodbye && (message.header.qr != 1 || message.qdcount != 0))
        return false;

    const struct question *txtQuestion =
        findNamedQuestion(&message, instanceName, QTYPE_TXT);
    const struct question *srvQuestion =
        findNamedQuestion(&message, instanceName, QTYPE_SRV);
    const struct resource *txtRecord = expectGoodbye ?
        findNamedRecord(&message, instanceName, QTYPE_TXT) :
        findNamedRecordInSection(message.an, message.ancount,
                                 instanceName, QTYPE_TXT);
    const struct resource *srvRecord = NULL;
    if(expectation->requireSrv)
        srvRecord = expectGoodbye ?
            findNamedRecord(&message, instanceName, QTYPE_SRV) :
            findNamedRecordInSection(message.an, message.ancount,
                                     instanceName, QTYPE_SRV);
    if(!txtRecord) {
        if(expectGoodbye) {
            /* Goodbye packet: accept a PTR record whose RDATA points to
             * the expected instance name and whose TTL is 0. */
            for(int di = 0; di < message.ancount; di++) {
                if(message.an[di].type == QTYPE_PTR && message.an[di].ttl == 0 &&
                   message.an[di].known.ptr.name &&
                   strcmp(message.an[di].known.ptr.name, instanceName) == 0)
                    return true;
            }
            const struct resource *goodbyeRecord =
                findAnyNamedRecord(&message, instanceName);
            if(!goodbyeRecord)
                return false;
            return ((goodbyeRecord->clazz & 0x7FFF) == QCLASS_IN &&
                    goodbyeRecord->ttl == 0);
        }
        return false;
    }
    if(expectation->requireSrv && !srvRecord)
        return false;

    if((txtRecord->clazz & 0x7FFF) != QCLASS_IN) {
        return false;
    }
    if(txtQuestion)
        if((txtQuestion->clazz & 0x7FFF) != QCLASS_IN) {
            return false;
        }
    if(expectation->checkTtl) {
        if(txtRecord->ttl != expectation->ttl)
            return false;
    } else {
        if(txtRecord->ttl == 0)
            return false;
    }

    if(expectation->requireSrv) {
        if((srvRecord->clazz & 0x7FFF) != QCLASS_IN)
            return false;
        if(srvQuestion)
            if((srvQuestion->clazz & 0x7FFF) != QCLASS_IN)
                return false;
        if(expectation->checkTtl) {
            if(srvRecord->ttl != expectation->ttl)
                return false;
        } else {
            if(srvRecord->ttl == 0)
                return false;
        }
        if(srvRecord->known.srv.priority != 0 ||
           srvRecord->known.srv.weight != 0 ||
           srvRecord->known.srv.port != expectation->port ||
           !srvRecord->known.srv.name ||
           !stringHasSuffix(srvRecord->known.srv.name, ".local."))
            return false;
    }

    return txtRecordMatchesExpectation(txtRecord, expectation);
}

/* Checks the SRV target of an intercepted announcement of the expected
 * service instance */
static void
assertInterceptedSrvTarget(const TestUdpIntercept *intercept,
                           const MdnsMessageExpectation *expectation,
                           const char *srvTarget) {
    for(size_t i = 0; i < TEST_UDP_CAPTURED_MESSAGES; i++) {
        const UA_ByteString *packet = &intercept->recentMessages[i];
        if(packet->length == 0 || packet->length >= MAX_PACKET_LEN)
            continue;
        unsigned char packetBuf[MAX_PACKET_LEN];
        memset(packetBuf, 0, sizeof(packetBuf));
        memcpy(packetBuf, packet->data, packet->length);
        struct message message;
        memset(&message, 0, sizeof(message));
        if(message_parse(&message, packetBuf) != 0)
            continue;

        const struct resource *sections[3] = {message.an, message.ns, message.ar};
        const int sectionSizes[3] = {message.ancount, message.nscount, message.arcount};
        for(size_t j = 0; j < 3; j++) {
            for(int k = 0; k < sectionSizes[j]; k++) {
                const struct resource *r = &sections[j][k];
                if(r->type == QTYPE_SRV && r->ttl > 0 && r->name &&
                   isExpectedServiceInstanceName(r->name, expectation) &&
                   r->known.srv.name && strcmp(r->known.srv.name, srvTarget) == 0)
                    return;
            }
        }
    }
    ck_abort_msg("No intercepted SRV record of %s targets %s",
                 expectation->serverName, srvTarget);
}

static void
copyBuiltPacket(struct message *msg, UA_ByteString *outPacket) {
    int packetLen = message_packet_len(msg);
    unsigned char *packet = message_packet(msg);
    ck_assert_int_gt(packetLen, 0);
    ck_assert_ptr_ne(packet, NULL);
    ck_assert_uint_eq(UA_ByteString_allocBuffer(outPacket, (size_t)MAX_PACKET_LEN),
                      UA_STATUSCODE_GOOD);
    memcpy(outPacket->data, packet, (size_t)packetLen);
    outPacket->length = (size_t)packetLen;
}

static UA_Boolean
copyServiceInstanceNameFromPacket(const UA_ByteString *packet,
                                  const MdnsMessageExpectation *expectation,
                                  char *out, size_t outSize) {
    if(!packet || packet->length == 0 || packet->length >= MAX_PACKET_LEN)
        return false;

    unsigned char packetBuf[MAX_PACKET_LEN];
    memset(packetBuf, 0, sizeof(packetBuf));
    memcpy(packetBuf, packet->data, packet->length);

    struct message message;
    memset(&message, 0, sizeof(message));
    ck_assert_int_eq(message_parse(&message, packetBuf), 0);

    const char *instanceName = findServiceInstanceName(&message, expectation);
    if(!instanceName)
        return false;

    int written = snprintf(out, outSize, "%s", instanceName);
    ck_assert_int_gt(written, 0);
    ck_assert_int_lt(written, (int)outSize);
    return true;
}

static void
waitForMdnsServiceInstanceName(TestUdpIntercept *const *intercepts,
                               size_t interceptsSize, size_t previousSendCount,
                               const MdnsMessageExpectation *expectation,
                               char *out, size_t outSize) {
    for(;;) {
        iterateDiscoveryServers(2);
        if(getMaxInterceptedMdnsSequenceFor(intercepts, interceptsSize) <= previousSendCount)
            continue;

        for(size_t j = 0; j < interceptsSize; j++) {
            if(!intercepts[j] || intercepts[j]->sentNonEmptyMessages == 0)
                continue;
            for(size_t k = 0; k < TEST_UDP_CAPTURED_MESSAGES; k++) {
                if(intercepts[j]->recentMessageSequence[k] <= previousSendCount)
                    continue;
                if(copyServiceInstanceNameFromPacket(&intercepts[j]->recentMessages[k],
                                                    expectation, out, outSize))
                    return;
            }
        }
    }

}

static UA_Boolean
mdnsPacketContainsQuestions(const UA_ByteString *packet, const char *name,
                            unsigned short firstType, unsigned short secondType) {
    if(!packet || packet->length == 0 || packet->length >= MAX_PACKET_LEN)
        return false;

    unsigned char packetBuf[MAX_PACKET_LEN];
    memset(packetBuf, 0, sizeof(packetBuf));
    memcpy(packetBuf, packet->data, packet->length);

    struct message message;
    memset(&message, 0, sizeof(message));
    ck_assert_int_eq(message_parse(&message, packetBuf), 0);

    if(message.header.qr != 0)
        return false;

    const struct question *first = findNamedQuestion(&message, name, firstType);
    const struct question *second = findNamedQuestion(&message, name, secondType);
    if(!first || !second)
        return false;

    ck_assert_uint_eq(first->clazz & 0x7FFF, QCLASS_IN);
    ck_assert_uint_eq(second->clazz & 0x7FFF, QCLASS_IN);
    return true;
}

static UA_Boolean
mdnsPacketQueriesName(const UA_ByteString *packet, const char *name) {
    if(!packet || packet->length == 0 || packet->length >= MAX_PACKET_LEN)
        return false;

    unsigned char packetBuf[MAX_PACKET_LEN];
    memset(packetBuf, 0, sizeof(packetBuf));
    memcpy(packetBuf, packet->data, packet->length);

    struct message message;
    memset(&message, 0, sizeof(message));
    ck_assert_int_eq(message_parse(&message, packetBuf), 0);

    if(message.header.qr != 0)
        return false;

    for(size_t i = 0; i < message.qdcount; i++) {
        if(strcmp(message.qd[i].name, name) == 0)
            return true;
    }

    return false;
}

static void
waitForMdnsQueryQuestions(TestUdpIntercept *const *intercepts, size_t interceptsSize,
                          size_t previousSendCount, const char *name,
                          unsigned short firstType, unsigned short secondType) {
    for(;;) {
        iterateDiscoveryServers(1);
        if(getMaxInterceptedMdnsSequenceFor(intercepts, interceptsSize) <= previousSendCount)
            continue;

        for(size_t j = 0; j < interceptsSize; j++) {
            if(!intercepts[j] || intercepts[j]->sentNonEmptyMessages == 0)
                continue;
            for(size_t k = 0; k < TEST_UDP_CAPTURED_MESSAGES; k++) {
                if(intercepts[j]->recentMessageSequence[k] <= previousSendCount)
                    continue;
                if(mdnsPacketContainsQuestions(&intercepts[j]->recentMessages[k], name,
                                              firstType, secondType))
                    return;
            }
        }
    }

}

static void
waitForMdnsQueryQuestionsOnServer(UA_Server *s,
                                  TestUdpIntercept *const *intercepts,
                                  size_t interceptsSize,
                                  size_t previousSendCount, const char *name,
                                  unsigned short firstType,
                                  unsigned short secondType) {
    for(;;) {
        UA_fakeSleep(1);
        UA_Server_run_iterate(s, false);
        if(getMaxInterceptedMdnsSequenceFor(intercepts, interceptsSize) <= previousSendCount)
            continue;

        for(size_t j = 0; j < interceptsSize; j++) {
            if(!intercepts[j] || intercepts[j]->sentNonEmptyMessages == 0)
                continue;
            for(size_t k = 0; k < TEST_UDP_CAPTURED_MESSAGES; k++) {
                if(intercepts[j]->recentMessageSequence[k] <= previousSendCount)
                    continue;
                if(mdnsPacketContainsQuestions(&intercepts[j]->recentMessages[k], name,
                                               firstType, secondType))
                    return;
            }
        }
    }

}

static void
buildInjectedMdnsPacket(const char *serviceInstance, const char *targetHost,
                        UA_UInt16 port, const char *path, const char *caps,
                        UA_Boolean includeTxt, UA_UInt32 txtTtl,
                        UA_Boolean includeSrv, UA_UInt32 srvTtl,
                        UA_ByteString *outPacket) {
    xht_t *txt = NULL;
    unsigned char *txtRaw = NULL;
    int txtRawLen = 0;
    struct message msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.qr = 1;
    msg.header.aa = 1;

    if(includeTxt) {
        txt = xht_new(11);
        ck_assert_ptr_ne(txt, NULL);
        xht_store(txt, "path", 4, (void*)(uintptr_t)path, (int)strlen(path));
        xht_store(txt, "caps", 4, (void*)(uintptr_t)caps, (int)strlen(caps));
        txtRaw = sd2txt(txt, &txtRawLen);
        ck_assert_ptr_ne(txtRaw, NULL);
    }

    if(includeTxt) {
        message_an(&msg, (char*)(uintptr_t)serviceInstance, QTYPE_TXT, QCLASS_IN, txtTtl);
        message_rdata_raw(&msg, txtRaw, (unsigned short)txtRawLen);
    }

    if(includeSrv) {
        message_an(&msg, (char*)(uintptr_t)serviceInstance, QTYPE_SRV, QCLASS_IN, srvTtl);
        message_rdata_srv(&msg, 0, 0, port, (char*)(uintptr_t)targetHost);
    }

    copyBuiltPacket(&msg, outPacket);

    if(txtRaw)
        free(txtRaw);
    if(txt)
        xht_free(txt);
}

static void
buildInjectedPtrPacket(const char *serviceInstance, UA_UInt32 ttl,
                       UA_ByteString *outPacket) {
    struct message msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.qr = 1;
    msg.header.aa = 1;

    message_an(&msg, "_opcua-tcp._tcp.local.", QTYPE_PTR, QCLASS_IN, ttl);
    message_rdata_name(&msg, (char*)(uintptr_t)serviceInstance);
    copyBuiltPacket(&msg, outPacket);
}

static void
buildInjectedTxtPacketWithClass(const char *serviceInstance, const char *path,
                                const char *caps, unsigned short clazz,
                                UA_UInt32 ttl, UA_ByteString *outPacket) {
    xht_t *txt = xht_new(11);
    ck_assert_ptr_ne(txt, NULL);
    xht_store(txt, "path", 4, (void*)(uintptr_t)path, (int)strlen(path));
    xht_store(txt, "caps", 4, (void*)(uintptr_t)caps, (int)strlen(caps));

    int txtRawLen = 0;
    unsigned char *txtRaw = sd2txt(txt, &txtRawLen);
    ck_assert_ptr_ne(txtRaw, NULL);

    struct message msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.qr = 1;
    msg.header.aa = 1;
    message_an(&msg, (char*)(uintptr_t)serviceInstance, QTYPE_TXT, clazz, ttl);
    message_rdata_raw(&msg, txtRaw, (unsigned short)txtRawLen);
    copyBuiltPacket(&msg, outPacket);

    free(txtRaw);
    xht_free(txt);
}

static void
buildInjectedARecordPacket(const char *name, unsigned short clazz,
                           UA_UInt32 ttl, UA_ByteString *outPacket) {
    static const unsigned char ipv4Raw[4] = {198, 51, 100, 7};
    struct message msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.qr = 1;
    msg.header.aa = 1;
    message_an(&msg, (char*)(uintptr_t)name, QTYPE_A, clazz, ttl);
    message_rdata_raw(&msg, (unsigned char*)(uintptr_t)ipv4Raw, 4);
    copyBuiltPacket(&msg, outPacket);
}

static void
writeUint16(unsigned char **pos, unsigned value) {
    *(*pos)++ = (unsigned char)(value >> 8);
    *(*pos)++ = (unsigned char)value;
}

/* Place an AAAA record at the end of a 511-byte datagram and claim 16 bytes of
 * resource data although only eight bytes remain. The mdnsd parser may inspect
 * the claimed bytes while validating the record. */
static UA_ByteString
buildTruncatedAaaaPacket(void) {
    UA_ByteString packet;
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&packet, 511),
                      UA_STATUSCODE_GOOD);
    memset(packet.data, 0, packet.length);
    unsigned char *pos = packet.data;
    writeUint16(&pos, 0);  /* Id */
    writeUint16(&pos, 0);  /* Flags */
    writeUint16(&pos, 96); /* Questions */
    writeUint16(&pos, 1);  /* Answers */
    writeUint16(&pos, 0);  /* Authority */
    writeUint16(&pos, 0);  /* Additional */
    for(size_t i = 0; i < 96; i++) {
        *pos++ = 0;         /* Root name */
        writeUint16(&pos, QTYPE_A);
        writeUint16(&pos, QCLASS_IN);
    }
    *pos++ = 0;             /* Root name */
    writeUint16(&pos, QTYPE_AAAA);
    writeUint16(&pos, QCLASS_IN);
    pos += 4;               /* TTL */
    writeUint16(&pos, 16);  /* Resource-data length */
    pos += 8;
    ck_assert_ptr_eq(pos, packet.data + packet.length);
    return packet;
}

static void
injectMdnsPacket(UA_ConnectionManager *cm, const UA_ByteString *packet) {
    UA_KeyValuePair params[2];
    UA_KeyValueMap paramsMap = {2, params};
    UA_String remoteAddress = UA_STRING("192.0.2.1");
    UA_UInt16 remotePort = 5353;

    params[0].key = UA_QUALIFIEDNAME(0, "remote-address");
    UA_Variant_setScalar(&params[0].value, &remoteAddress,
                         &UA_TYPES[UA_TYPES_STRING]);
    params[1].key = UA_QUALIFIEDNAME(0, "remote-port");
    UA_Variant_setScalar(&params[1].value, &remotePort,
                         &UA_TYPES[UA_TYPES_UINT16]);

    ck_assert_uint_eq(TestConnectionManager_inject(cm, TEST_MDNS_RECV_CONNECTION_ID,
                                                   UA_CONNECTIONSTATE_ESTABLISHED,
                                                   &paramsMap, packet),
                      UA_STATUSCODE_GOOD);
}

static void
waitForMdnsMessageAndAssert(TestUdpIntercept *const *intercepts,
                            size_t interceptsSize, size_t previousSendCount,
                            const MdnsMessageExpectation *expectation) {
    for(;;) {
        iterateDiscoveryServers(1);
        if(getMaxInterceptedMdnsSequenceFor(intercepts, interceptsSize) <= previousSendCount)
            continue;

        for(size_t j = 0; j < interceptsSize; j++) {
            if(!intercepts[j] || intercepts[j]->sentNonEmptyMessages == 0)
                continue;
            for(size_t k = 0; k < TEST_UDP_CAPTURED_MESSAGES; k++) {
                if(intercepts[j]->recentMessageSequence[k] <= previousSendCount)
                    continue;
                if(mdnsPacketMatchesExpectation(&intercepts[j]->recentMessages[k],
                                               expectation))
                    return;
            }
        }
    }

}

static UA_Boolean
hasMdnsMessageMatching(TestUdpIntercept *const *intercepts,
                       size_t interceptsSize, size_t previousSendCount,
                       const MdnsMessageExpectation *expectation) {
    for(size_t j = 0; j < interceptsSize; j++) {
        if(!intercepts[j] || intercepts[j]->sentNonEmptyMessages == 0)
            continue;
        for(size_t k = 0; k < TEST_UDP_CAPTURED_MESSAGES; k++) {
            if(intercepts[j]->recentMessageSequence[k] <= previousSendCount)
                continue;
            if(mdnsPacketMatchesExpectation(&intercepts[j]->recentMessages[k],
                                            expectation))
                return true;
        }
    }
    return false;
}

/* mdnsd schedules the probes and publish retries for the records of the
 * fixture servers with the real clock. They can go out at any iteration, so a
 * test cannot expect that the servers send no messages at all. */
static UA_Boolean
hasMdnsQueryFor(TestUdpIntercept *const *intercepts, size_t interceptsSize,
                size_t previousSendCount, const char *name) {
    for(size_t j = 0; j < interceptsSize; j++) {
        if(!intercepts[j] || intercepts[j]->sentNonEmptyMessages == 0)
            continue;
        for(size_t k = 0; k < TEST_UDP_CAPTURED_MESSAGES; k++) {
            if(intercepts[j]->recentMessageSequence[k] <= previousSendCount)
                continue;
            if(mdnsPacketQueriesName(&intercepts[j]->recentMessages[k], name))
                return true;
        }
    }
    return false;
}

static void
replaceUdpConnectionManager(UA_Server *s) {
    UA_EventLoop *el = UA_Server_getConfig(s)->eventLoop;
    UA_String udpName = UA_STRING("udp");
    UA_String udpOriginalName = UA_STRING("udp-original");

    for(UA_EventSource *es = el->eventSources; es; es = es->next) {
        if(es->eventSourceType != UA_EVENTSOURCETYPE_CONNECTIONMANAGER)
            continue;

        UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
        if(!UA_String_equal(&cm->protocol, &udpName))
            continue;
        /* Keep the default UDP manager intact to avoid lifecycle warnings in
         * the event loop. Renaming its protocol ensures discovery selects the
         * test connection manager below for "udp". */
        cm->protocol = udpOriginalName;
        break;
    }

    testUdpCm = TestConnectionManager_new("udp", &interceptingUdpOverloads);
    ck_assert_ptr_ne(testUdpCm, NULL);
    testUdpIntercept = (TestUdpIntercept*)UA_calloc(1, sizeof(TestUdpIntercept));
    ck_assert_ptr_ne(testUdpIntercept, NULL);
    TestConnectionManager_setContext(testUdpCm, testUdpIntercept);

    UA_Boolean logEvents = true;
    UA_StatusCode retval =
        UA_KeyValueMap_setScalar(&testUdpCm->eventSource.params,
                                 UA_QUALIFIEDNAME(0, "log-events"),
                                 &logEvents,
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    el->registerEventSource(el, &testUdpCm->eventSource);
}

static void
replaceUdpConnectionManagerFor(UA_Server *s, UA_ConnectionManager **outTestCm,
                               TestUdpIntercept **outIntercept) {
    UA_EventLoop *el = UA_Server_getConfig(s)->eventLoop;
    UA_String udpName = UA_STRING("udp");
    UA_String udpOriginalName = UA_STRING("udp-original");

    for(UA_EventSource *es = el->eventSources; es; es = es->next) {
        if(es->eventSourceType != UA_EVENTSOURCETYPE_CONNECTIONMANAGER)
            continue;

        UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
        if(!UA_String_equal(&cm->protocol, &udpName))
            continue;
        cm->protocol = udpOriginalName;
        break;
    }

    UA_ConnectionManager *newTestCm =
        TestConnectionManager_new("udp", &interceptingUdpOverloads);
    ck_assert_ptr_ne(newTestCm, NULL);
    TestUdpIntercept *newIntercept =
        (TestUdpIntercept*)UA_calloc(1, sizeof(TestUdpIntercept));
    ck_assert_ptr_ne(newIntercept, NULL);
    TestConnectionManager_setContext(newTestCm, newIntercept);

    UA_Boolean logEvents = true;
    UA_StatusCode retval =
        UA_KeyValueMap_setScalar(&newTestCm->eventSource.params,
                                 UA_QUALIFIEDNAME(0, "log-events"),
                                 &logEvents,
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    el->registerEventSource(el, &newTestCm->eventSource);
    *outTestCm = newTestCm;
    *outIntercept = newIntercept;
}

static void
setup_server(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(server, NULL);

    UA_ServerConfig *config = UA_Server_getConfig(server);
    config->serversOnNetworkEnabled = true;
    config->discoveryNotificationCallback = serverDiscoveryNotificationCallback;
    UA_atomic_store(&globalInterceptedMdnsMessages, 0);
    resetDiscoveryCounters();

    replaceUdpConnectionManager(server);
    addMdnsDriver(server, true, true);

    UA_StatusCode retval = UA_Server_run_startup(server);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    const char *capabilities[] = {"NA"};
    registerServerOnNetwork(server, "LDS_mdnsd_test", "opc.tcp://localhost:4840",
                            capabilities, 1);
}

static void
teardown_server(void) {
    if(!server)
        return;

    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
    server = NULL;
    testUdpCm = NULL;
    clearTestUdpIntercept(&testUdpIntercept);
}

static void
serverDiscoveryNotificationCallback(UA_Server *server,
                                    UA_ApplicationNotificationType type,
                                    const UA_KeyValueMap payload) {
    (void)server;
    if(type != UA_APPLICATIONNOTIFICATIONTYPE_DISCOVERY_SERVERONNETWORK)
        return;

    const UA_ServerOnNetwork *serverOnNetwork = (const UA_ServerOnNetwork*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-on-network"),
                                 &UA_TYPES[UA_TYPES_SERVERONNETWORK]);
    const UA_Boolean *serverAdded = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-added"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_Boolean *serverRemoved = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-removed"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_Boolean *serverUpdated = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-updated"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);

    /* This callback runs in a server worker thread. Do not use Check assertion
     * macros here: they write to per-test state owned by the test thread. */
    if(!serverOnNetwork || !serverAdded || !serverRemoved || !serverUpdated) {
        recordWorkerCallbackFailure(UA_STATUSCODE_BADINTERNALERROR);
        return;
    }

    DiscoveryIntegrationCounters *counters = &discoveryCounters;
    UA_Boolean isServerAnnounce = (*serverAdded || *serverUpdated);
    UA_Boolean isTxtReceived = serverOnNetworkHasTxtData(serverOnNetwork);

    counters->serverOnNetworkCalls++;
    counters->lastIsServerAnnounce = isServerAnnounce;
    counters->lastIsTxtReceived = isTxtReceived;
    if(isServerAnnounce)
        counters->serverOnNetworkAnnounceCalls++;
    if(*serverRemoved)
        counters->serverOnNetworkRemoveCalls++;

    copyUAStringToCString(&serverOnNetwork->serverName,
                          counters->lastServerName,
                          sizeof(counters->lastServerName));
    copyUAStringToCString(&serverOnNetwork->discoveryUrl,
                          counters->lastDiscoveryUrl,
                          sizeof(counters->lastDiscoveryUrl));
    joinCapabilities(serverOnNetwork, counters->lastCapabilities,
                     sizeof(counters->lastCapabilities));
}

/* Count the RegisterServer(2) requests that the LDS accepts */
static void
ldsGlobalNotificationCallback(UA_Server *server,
                              UA_ApplicationNotificationType type,
                              const UA_KeyValueMap payload) {
    (void)server;
    if(type != UA_APPLICATIONNOTIFICATIONTYPE_DISCOVERY_REGISTERSERVER)
        return;

    const UA_Boolean *serverAdded = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-added"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_Boolean *serverUpdated = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-updated"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_Boolean *serverRemoved = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&payload, UA_QUALIFIEDNAME(0, "server-removed"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(!serverAdded || !serverUpdated || !serverRemoved) {
        recordWorkerCallbackFailure(UA_STATUSCODE_BADINTERNALERROR);
        return;
    }

    if(*serverAdded)
        discoveryCounters.registerServerAddCalls++;
    if(*serverUpdated)
        discoveryCounters.registerServerUpdateCalls++;
    if(*serverRemoved)
        discoveryCounters.registerServerRemoveCalls++;
}

static void
sleepRealMs(unsigned ms) {
#ifndef UA_ARCHITECTURE_WIN32
    struct timespec ts = {0, (long)ms * 1000000};
    nanosleep(&ts, NULL);
#else
    Sleep(ms);
#endif
}

THREAD_CALLBACK(serverloop_lds_public) {
    while(UA_atomic_load(&runningLds)) {
        UA_Server_run_iterate(serverLds, false);
        sleepRealMs(1);
    }
    return 0;
}

static void
startLdsThread(void) {
    UA_atomic_store(&runningLds, true);
    THREAD_CREATE(serverThreadLds, serverloop_lds_public);
}

static void
stopLdsThread(void) {
    if(!UA_atomic_load(&runningLds))
        return;
    UA_atomic_store(&runningLds, false);
    THREAD_JOIN(serverThreadLds);
}

static void
iterateDiscoveryServers(size_t iterations) {
    for(size_t i = 0; i < iterations; i++) {
        UA_fakeSleep(1000);
        if(serverLds && !UA_atomic_load(&runningLds))
            UA_Server_run_iterate(serverLds, false);
        if(serverRegister)
            UA_Server_run_iterate(serverRegister, false);
        sleepRealMs(1); /* Give the kernel time to deliver loopback data */
    }
}

static void
waitForServerOnNetworkCalls(UA_UInt32 expectedCalls, UA_UInt32 timeoutMs) {
    for(UA_UInt32 i = 0;
        i < timeoutMs && discoveryCounters.serverOnNetworkCalls < expectedCalls;
        i++) {
        UA_fakeSleep(1);
        UA_Server_run_iterate(serverLds, false);
        sleepRealMs(1);
    }
}

#ifdef DISCOVERY_TEST_AUTHENTICATED_REGISTER
/* Certificate for the client that registers serverRegister at the LDS. Its
 * ApplicationUri must match serverRegister's own applicationUri, since that is
 * the serverUri the LDS checks the certificate against. */
static UA_ByteString registerCert;
static UA_ByteString registerKey;

static void
createRegisterCertificate(void) {
    UA_String subject[3] = {UA_STRING_STATIC("C=DE"),
                            UA_STRING_STATIC("O=SampleOrganization"),
                            UA_STRING_STATIC("CN=Open62541Server@localhost")};
    UA_String subjectAltName[2] = {
        UA_STRING_STATIC("DNS:localhost"),
        UA_STRING_STATIC("URI:urn:open62541.test.server_register_public_api")
    };
    UA_KeyValueMap *kvm = UA_KeyValueMap_new();
    UA_UInt16 expiresIn = 14;
    UA_KeyValueMap_setScalar(kvm, UA_QUALIFIEDNAME(0, "expires-in-days"),
                             (void *)&expiresIn, &UA_TYPES[UA_TYPES_UINT16]);
    UA_UInt16 keyLength = 2048;
    UA_KeyValueMap_setScalar(kvm, UA_QUALIFIEDNAME(0, "key-size-bits"),
                             (void *)&keyLength, &UA_TYPES[UA_TYPES_UINT16]);
    UA_StatusCode status = UA_CreateCertificate(
        UA_Log_Stdout, subject, 3, subjectAltName, 2,
        UA_CERTIFICATEFORMAT_DER, kvm, &registerKey, &registerCert);
    UA_KeyValueMap_delete(kvm);
    ck_assert_uint_eq(status, UA_STATUSCODE_GOOD);
}
#endif

/* We don't include an explicit MdnsDiscoveryConfiguration. In this case the
 * mDNS name will be taken from the ApplicationName set here. */
#define REGISTERED_SERVER_NAME "RegisterServer2_public_api"

static void
setup_public_api_servers(void) {
    memset(&discoveryCounters, 0, sizeof(discoveryCounters));
    testUdpCmLds = NULL;
    testUdpCmRegister = NULL;
    testUdpInterceptLds = NULL;
    testUdpInterceptRegister = NULL;
    UA_atomic_store(&globalInterceptedMdnsMessages, 0);

    UA_ServerConfig ldsConfig;
    memset(&ldsConfig, 0, sizeof(ldsConfig));
#ifdef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    createRegisterCertificate();

    /* The LDS needs SecurityPolicies so that the registering client can open
     * an authenticated SecureChannel */
    UA_ByteString ldsCertificate;
    ldsCertificate.length = CERT_DER_LENGTH;
    ldsCertificate.data = CERT_DER_DATA;
    UA_ByteString ldsPrivateKey;
    ldsPrivateKey.length = KEY_DER_LENGTH;
    ldsPrivateKey.data = KEY_DER_DATA;
    ck_assert_uint_eq(UA_ServerConfig_setDefaultWithSecurityPolicies(
                          &ldsConfig, 4840, &ldsCertificate, &ldsPrivateKey,
                          NULL, 0, NULL, 0, NULL, 0),
                      UA_STATUSCODE_GOOD);
    UA_CertificateGroup_AcceptAll(&ldsConfig.secureChannelPKI);
    UA_CertificateGroup_AcceptAll(&ldsConfig.sessionPKI);
#else
    ck_assert_uint_eq(UA_ServerConfig_setMinimal(&ldsConfig, 4840, NULL),
                      UA_STATUSCODE_GOOD);
#endif
    serverLds = UA_Server_newWithConfig(&ldsConfig);
    ck_assert_ptr_ne(serverLds, NULL);

    UA_ServerConfig *ldsServerConfig = UA_Server_getConfig(serverLds);
    ldsServerConfig->eventLoop->dateTime_now = UA_DateTime_now_fake;
    ldsServerConfig->eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    ldsServerConfig->tcpReuseAddr = true;
    ldsServerConfig->serversOnNetworkEnabled = true;
    ldsServerConfig->registeredServersEnabled = true;
    ldsServerConfig->announceRegisteredServers = true;
    ldsServerConfig->applicationDescription.applicationType =
        UA_APPLICATIONTYPE_DISCOVERYSERVER;
    ldsServerConfig->discoveryNotificationCallback =
        serverDiscoveryNotificationCallback;
    ldsServerConfig->globalNotificationCallback = ldsGlobalNotificationCallback;

    replaceUdpConnectionManagerFor(serverLds, &testUdpCmLds, &testUdpInterceptLds);
    addMdnsDriver(serverLds, true, true);

    ck_assert_uint_eq(UA_Server_run_startup(serverLds), UA_STATUSCODE_GOOD);

    const char *ldsCaps[] = {"LDS", "MyFancyCap"};
    registerServerOnNetwork(serverLds, "LDS_public_api", "opc.tcp://localhost:4840",
                            ldsCaps, 2);
    UA_ServerConfig registerConfig;
    memset(&registerConfig, 0, sizeof(registerConfig));
    ck_assert_uint_eq(UA_ServerConfig_setMinimal(&registerConfig, 16664, NULL),
                      UA_STATUSCODE_GOOD);
    serverRegister = UA_Server_newWithConfig(&registerConfig);
    ck_assert_ptr_ne(serverRegister, NULL);

    UA_ServerConfig *registerServerConfig = UA_Server_getConfig(serverRegister);
    registerServerConfig->eventLoop->dateTime_now = UA_DateTime_now_fake;
    registerServerConfig->eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    registerServerConfig->tcpReuseAddr = true;
    registerServerConfig->serversOnNetworkEnabled = true;
    UA_String_clear(&registerServerConfig->applicationDescription.applicationUri);
    registerServerConfig->applicationDescription.applicationUri =
        UA_String_fromChars("urn:open62541.test.server_register_public_api");
    UA_LocalizedText_clear(&registerServerConfig->applicationDescription.applicationName);
    registerServerConfig->applicationDescription.applicationName =
        UA_LOCALIZEDTEXT_ALLOC("en", REGISTERED_SERVER_NAME);

    replaceUdpConnectionManagerFor(serverRegister, &testUdpCmRegister,
                                   &testUdpInterceptRegister);
    addMdnsDriver(serverRegister, true, true);

    ck_assert_uint_eq(UA_Server_run_startup(serverRegister), UA_STATUSCODE_GOOD);

    const char *registerCaps[] = {"NA"};
    registerServerOnNetwork(serverRegister, "Register_public_api",
                            "opc.tcp://localhost:16664", registerCaps, 1);
}

static void
teardown_public_api_servers(void) {
    stopLdsThread();

    /* The mdnsd backend shares its multicast sockets globally. Shut down the
     * LDS server first because it owns the sockets, otherwise the register
     * server waits forever for the shared mDNS connections to disappear. */
    if(serverRegister && serverLds) {
        UA_Server_run_shutdown(serverLds);
        UA_Server_run_shutdown(serverRegister);
    } else if(serverRegister) {
        UA_Server_run_shutdown(serverRegister);
    } else if(serverLds) {
        UA_Server_run_shutdown(serverLds);
    }

    if(serverRegister) {
        UA_Server_delete(serverRegister);
        serverRegister = NULL;
    }

    if(serverLds) {
        UA_Server_delete(serverLds);
        serverLds = NULL;
    }

    memset(&discoveryCounters, 0, sizeof(discoveryCounters));
    testUdpCmLds = NULL;
    testUdpCmRegister = NULL;
    clearTestUdpIntercept(&testUdpInterceptLds);
    clearTestUdpIntercept(&testUdpInterceptRegister);
#ifdef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    UA_ByteString_clear(&registerCert);
    UA_ByteString_clear(&registerKey);
#endif
}

static void
setDiscoveryTestClientDefaults(UA_ClientConfig *cc) {
    UA_ClientConfig_setDefault(cc);
    cc->securityMode = UA_MESSAGESECURITYMODE_NONE;
}

/* RegisterServer(2) requires the SecureChannel to authenticate the caller with
 * a certificate */
static void
setDiscoveryRegisterClientDefaults(UA_ClientConfig *cc) {
#ifdef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    UA_ClientConfig_setDefaultEncryption(cc, registerCert, registerKey,
                                         NULL, 0, NULL, 0);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityMode = UA_MESSAGESECURITYMODE_SIGNANDENCRYPT;
#else
    setDiscoveryTestClientDefaults(cc);
#endif
}

static UA_Boolean
finishDiscoveryRequest(void) {
    UA_DateTime deadline = UA_DateTime_nowMonotonic() + 60 * UA_DATETIME_SEC;
    UA_Boolean inTime = true;

    startLdsThread();
    while(inTime && UA_DiscoveryManager_getPendingRegistration(serverRegister, NULL)) {
        UA_Server_run_iterate(serverRegister, true);
        inTime = (UA_DateTime_nowMonotonic() < deadline);
    }
    stopLdsThread();

    while(inTime && UA_Server_getStatistics(serverLds).scs.currentChannelCount > 0) {
        UA_Server_run_iterate(serverRegister, false);
        UA_Server_run_iterate(serverLds, false);
        sleepRealMs(1);
        inTime = (UA_DateTime_nowMonotonic() < deadline);
    }
    return inTime;
}

static void
registerWithLdsPublicApi(void) {
    UA_ClientConfig cc;
    memset(&cc, 0, sizeof(cc));
    setDiscoveryRegisterClientDefaults(&cc);

    UA_StatusCode retval =
        UA_Server_registerDiscovery(serverRegister, &cc,
                                    UA_STRING("opc.tcp://localhost:4840"),
                                    UA_STRING_NULL);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_msg(finishDiscoveryRequest(),
                  "Timed out waiting for the discovery request to finish");
}

static void
deregisterFromLdsPublicApi(void) {
    UA_ClientConfig cc;
    memset(&cc, 0, sizeof(cc));
    setDiscoveryRegisterClientDefaults(&cc);

    UA_StatusCode retval =
        UA_Server_deregisterDiscovery(serverRegister, &cc,
                                      UA_STRING("opc.tcp://localhost:4840"));
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_msg(finishDiscoveryRequest(),
                  "Timed out waiting for the discovery request to finish");
}

static UA_Boolean
isServerRegisteredAtLds(void) {
    UA_Client *client = UA_Client_new();
    ck_assert_ptr_nonnull(client);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    setDiscoveryTestClientDefaults(cc);
    UA_ApplicationDescription *servers = NULL;
    size_t serversSize = 0;

    /* The LDS thread answers while the client call blocks */
    startLdsThread();
    UA_StatusCode retval =
        UA_Client_findServers(client, "opc.tcp://localhost:4840",
                              0, NULL, 0, NULL,
                              &serversSize, &servers);
    UA_Client_delete(client);
    stopLdsThread();
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_String uri = UA_STRING("urn:open62541.test.server_register_public_api");
    UA_Boolean found = false;
    for(size_t i = 0; i < serversSize; i++) {
        if(UA_String_equal(&servers[i].applicationUri, &uri)) {
            found = true;
            break;
        }
    }

    UA_Array_delete(servers, serversSize, &UA_TYPES[UA_TYPES_APPLICATIONDESCRIPTION]);
    return found;
}

static UA_Boolean
serverNameHasPrefix(const UA_String *serverName, const char *prefix) {
    size_t prefixLen = strlen(prefix);
    return serverName && serverName->data &&
           serverName->length >= prefixLen &&
           memcmp(serverName->data, prefix, prefixLen) == 0;
}

static void
findServersOnNetworkAndCheck(const char *endpointUrl,
                             const char *expectedServerNamePrefixes[],
                             size_t expectedServerNamesSize,
                             const char **filterCapabilities,
                             size_t filterCapabilitiesSize) {
    UA_Client *client = UA_Client_new();
    ck_assert_ptr_ne(client, NULL);
    setDiscoveryTestClientDefaults(UA_Client_getConfig(client));

    UA_ServerOnNetwork *serverOnNetwork = NULL;
    size_t serverOnNetworkSize = 0;
    UA_String *serverCapabilityFilter = NULL;

    if(filterCapabilitiesSize > 0) {
        serverCapabilityFilter =
            (UA_String*)UA_Array_new(filterCapabilitiesSize, &UA_TYPES[UA_TYPES_STRING]);
        ck_assert_ptr_ne(serverCapabilityFilter, NULL);
        for(size_t i = 0; i < filterCapabilitiesSize; i++)
            serverCapabilityFilter[i] = UA_String_fromChars(filterCapabilities[i]);
    }

    /* The LDS thread answers while the client call blocks */
    startLdsThread();
    UA_StatusCode retval =
        UA_Client_findServersOnNetwork(client, endpointUrl, 0, 0,
                                       filterCapabilitiesSize, serverCapabilityFilter,
                                       &serverOnNetworkSize, &serverOnNetwork);
    UA_Client_delete(client);
    stopLdsThread();
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(serverOnNetworkSize, expectedServerNamesSize);

    for(size_t i = 0; i < expectedServerNamesSize; i++) {
        UA_Boolean found = false;
        for(size_t j = 0; j < serverOnNetworkSize; j++) {
            if(serverNameHasPrefix(&serverOnNetwork[j].serverName,
                                   expectedServerNamePrefixes[i])) {
                found = true;
                break;
            }
        }
        ck_assert_msg(found, "Expected %s in serverOnNetwork list, but not found",
                      expectedServerNamePrefixes[i]);
    }

    UA_Array_delete(serverCapabilityFilter, filterCapabilitiesSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    UA_Array_delete(serverOnNetwork, serverOnNetworkSize,
                    &UA_TYPES[UA_TYPES_SERVERONNETWORK]);
}

/* The fixture registers LDS_mdnsd_test after the startup. The record is
 * announced with the default TTL of the driver. */
START_TEST(MdnsAnnouncesRegisteredRecordWithDefaultTtl) {
    ck_assert_ptr_ne(server->discoveryDriver, NULL);
    ck_assert_uint_eq(TestConnectionManager_getCounters(testUdpCm,
                                                        TEST_MDNS_RECV_CONNECTION_ID,
                                                        NULL, NULL),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(TestConnectionManager_getCounters(testUdpCm,
                                                        TEST_MDNS_RECV_CONNECTION_ID + 1,
                                                        NULL, NULL),
                      UA_STATUSCODE_GOOD);

    TestUdpIntercept *intercepts[] = {testUdpIntercept};
    MdnsMessageExpectation expectation =
        {"LDS_mdnsd_test", "/", "NA", 4840, true, 600, true};

    for(size_t i = 0; i < 3; i++) {
        UA_fakeSleep(1000);
        UA_Server_run_iterate(server, false);
    }

    waitForMdnsMessageAndAssert(intercepts, 1, 0, &expectation);
}
END_TEST

/* The SRV target appends the .local domain to the hostname of the
 * DiscoveryUrl. A hostname qualified with .local keeps the domain once. */
START_TEST(MdnsSrvTargetContainsLocalDomainOnce) {
    const struct {
        const char *serverName;
        const char *discoveryUrl;
        const char *srvTarget;
    } cases[] = {
        {"SrvTargetQualifiedRoot", "opc.tcp://Workshop.LOCAL.:4840", "Workshop.local."},
        {"SrvTargetQualified", "opc.tcp://workshop.local:4840", "workshop.local."},
        {"SrvTargetBare", "opc.tcp://plain:4840", "plain.local."},
    };
    const char *capabilities[] = {"NA"};
    TestUdpIntercept *intercepts[] = {testUdpIntercept};

    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t previousSends = UA_atomic_load(&globalInterceptedMdnsMessages);
        registerServerOnNetwork(server, cases[i].serverName, cases[i].discoveryUrl,
                                capabilities, 1);
        MdnsMessageExpectation expectation =
            {cases[i].serverName, "/", "NA", 4840, true, 0, false};
        waitForMdnsMessageAndAssert(intercepts, 1, previousSends, &expectation);
        assertInterceptedSrvTarget(testUdpIntercept, &expectation, cases[i].srvTarget);
        deregisterServerOnNetwork(server, cases[i].serverName, cases[i].discoveryUrl);
    }
}
END_TEST

START_TEST(MdnsStartupOpensAndUsesSendConnections) {
    ck_assert_uint_eq(testUdpIntercept->openedListenConnections, 1);
    ck_assert_uint_gt(testUdpIntercept->openedSendConnections, 0);
    ck_assert_uint_eq(testUdpIntercept->openedSendConnections,
                      testUdpIntercept->openedSendConnectionsWithInterface +
                      testUdpIntercept->openedSendConnectionsWithoutInterface);

    /* Use interface-specific connections when enumeration succeeds. If it is
     * unavailable or yields no usable address, retain one default connection. */
    if(testUdpIntercept->openedSendConnectionsWithInterface > 0) {
        ck_assert_uint_eq(
            testUdpIntercept->openedSendConnectionsWithoutInterface, 0);
    } else {
        ck_assert_uint_eq(
            testUdpIntercept->openedSendConnectionsWithoutInterface, 1);
    }

    /* The receive connection is opened first. Every subsequent connection is
     * a send connection and must have transmitted the startup announcement. */
    for(size_t i = 0; i < testUdpIntercept->openedSendConnections; i++) {
        size_t txCount = 0;
        ck_assert_uint_eq(TestConnectionManager_getCounters(
                              testUdpCm, TEST_MDNS_RECV_CONNECTION_ID + 1 + i,
                              NULL, &txCount),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_gt(txCount, 0);
    }
}
END_TEST

START_TEST(MdnsShortDatagramUsesParserSizedBuffer) {
    UA_ByteString packet = buildTruncatedAaaaPacket();
    injectMdnsPacket(testUdpCm, &packet);
    UA_ByteString_clear(&packet);
}
END_TEST

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)

static UA_Server *realUdpReceiver, *realUdpSender;

static void
useLoopbackInterface(UA_MdnsDriver *mdns) {
#if defined(__APPLE__) || defined(__QNX__)
    UA_String interface = UA_STRING("lo0");
#else
    UA_String interface = UA_STRING("lo");
#endif
    ck_assert_uint_eq(UA_KeyValueMap_setScalar(
                          &mdns->drv.params, UA_QUALIFIEDNAME(0, "interface"),
                          &interface, &UA_TYPES[UA_TYPES_STRING]),
                      UA_STATUSCODE_GOOD);
}

static UA_Server *
newRealUdpMdnsServer(UA_UInt16 port) {
    UA_ServerConfig config;
    memset(&config, 0, sizeof(config));
    ck_assert_uint_eq(UA_ServerConfig_setMinimal(&config, port, NULL), UA_STATUSCODE_GOOD);
    config.tcpReuseAddr = true;
    config.serversOnNetworkEnabled = true;
    return UA_Server_newWithConfig(&config);
}

static void
setupRealUdpMdnsServers(void) {
    realUdpReceiver = newRealUdpMdnsServer(4840);
    ck_assert_ptr_ne(realUdpReceiver, NULL);
    UA_MdnsDriver *receiverMdns =
        addMdnsDriverWithQueries(realUdpReceiver, true, false, true, false, 0);
    useLoopbackInterface(receiverMdns);
    ck_assert_uint_eq(UA_Server_run_startup(realUdpReceiver), UA_STATUSCODE_GOOD);

    realUdpSender = newRealUdpMdnsServer(16664);
    ck_assert_ptr_ne(realUdpSender, NULL);
    UA_MdnsDriver *senderMdns =
        addMdnsDriverWithQueries(realUdpSender, false, true, false, false, 0);
    useLoopbackInterface(senderMdns);
    ck_assert_uint_eq(UA_Server_run_startup(realUdpSender), UA_STATUSCODE_GOOD);

    const char *capabilities[] = {"E2E"};
    registerServerOnNetwork(realUdpSender, "mdns-real-udp-e2e",
                            "opc.tcp://mdns-e2e-host:16664/e2e", capabilities, 1);
}

static void
teardownRealUdpMdnsServers(void) {
    if(realUdpSender) {
        UA_Server_run_shutdown(realUdpSender);
        UA_Server_delete(realUdpSender);
    }
    if(realUdpReceiver) {
        UA_Server_run_shutdown(realUdpReceiver);
        UA_Server_delete(realUdpReceiver);
    }
}

START_TEST(MdnsAnnouncementTraversesRealUdpMulticastLoopback) {
    const char *expectedName = "mdns-real-udp-e2e";
    for(size_t i = 0;
        i < 2000 && countServersOnNetworkByName(realUdpReceiver, expectedName) == 0;
        i++) {
        UA_Server_run_iterate(realUdpSender, false);
        UA_Server_run_iterate(realUdpReceiver, false);
        struct timespec ts = {0, 1000000}; /* Let the kernel deliver multicast. */
        nanosleep(&ts, NULL);
    }

    ck_assert_uint_eq(countServersOnNetworkByName(realUdpReceiver, expectedName), 1);
}
END_TEST

#endif

static UA_Server *
createMdnsQueryTestServer(UA_ConnectionManager **outCm,
                          TestUdpIntercept **outIntercept,
                          UA_Boolean queryPresence,
                          UA_Boolean queryDetails,
                          UA_UInt32 queryInterval) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);

    UA_ServerConfig *config = UA_Server_getConfig(localServer);
    config->serversOnNetworkEnabled = true;
    config->discoveryNotificationCallback = serverDiscoveryNotificationCallback;

    replaceUdpConnectionManagerFor(localServer, outCm, outIntercept);
    addMdnsDriverWithQueries(localServer, true, false, queryPresence,
                             queryDetails, queryInterval);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    return localServer;
}

START_TEST(MdnsQueryPresenceSendsStartupPtrQuery) {
    UA_ConnectionManager *localCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    size_t initialSends = UA_atomic_load(&globalInterceptedMdnsMessages);
    UA_Server *localServer =
        createMdnsQueryTestServer(&localCm, &localIntercept, true, false, 0);
    (void)localCm;

    TestUdpIntercept *intercepts[] = {localIntercept};
    waitForMdnsQueryQuestionsOnServer(localServer, intercepts, 1, initialSends,
                                      "_opcua-tcp._tcp.local.",
                                      QTYPE_PTR, QTYPE_PTR);

    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

START_TEST(MdnsQueryDetailsSendsSrvTxtQueriesForPtr) {
    UA_ConnectionManager *localCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    UA_Server *localServer =
        createMdnsQueryTestServer(&localCm, &localIntercept, false, true, 0);
    const char *serviceInstance =
        "QueryDetailsPtr-query-host._opcua-tcp._tcp.local.";
    UA_ByteString ptrPacket = UA_BYTESTRING_NULL;

    buildInjectedPtrPacket(serviceInstance, 600, &ptrPacket);
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    injectMdnsPacket(localCm, &ptrPacket);

    TestUdpIntercept *intercepts[] = {localIntercept};
    waitForMdnsQueryQuestionsOnServer(localServer, intercepts, 1,
                                      previousSendCount, serviceInstance,
                                      QTYPE_SRV, QTYPE_TXT);

    UA_ByteString_clear(&ptrPacket);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

START_TEST(MdnsQueryDetailsSendsTxtQueryForSrvOnly) {
    UA_ConnectionManager *localCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    UA_Server *localServer =
        createMdnsQueryTestServer(&localCm, &localIntercept, false, true, 0);
    const char *serviceInstance =
        "QueryDetailsSrv-query-host._opcua-tcp._tcp.local.";
    UA_ByteString srvPacket = UA_BYTESTRING_NULL;

    buildInjectedMdnsPacket(serviceInstance, "query-host.local.", 4840,
                            NULL, NULL, false, 0, true, 600, &srvPacket);
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    injectMdnsPacket(localCm, &srvPacket);

    TestUdpIntercept *intercepts[] = {localIntercept};
    waitForMdnsQueryQuestionsOnServer(localServer, intercepts, 1,
                                      previousSendCount, serviceInstance,
                                      QTYPE_TXT, QTYPE_TXT);

    UA_ByteString_clear(&srvPacket);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

START_TEST(MdnsQueryDetailsSendsSrvQueryForTxtOnly) {
    UA_ConnectionManager *localCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    UA_Server *localServer =
        createMdnsQueryTestServer(&localCm, &localIntercept, false, true, 0);
    const char *serviceInstance =
        "QueryDetailsTxt-query-host._opcua-tcp._tcp.local.";
    UA_ByteString txtPacket = UA_BYTESTRING_NULL;

    buildInjectedMdnsPacket(serviceInstance, "query-host.local.", 4840,
                            "/query", "DA", true, 600, false, 0, &txtPacket);
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    injectMdnsPacket(localCm, &txtPacket);

    TestUdpIntercept *intercepts[] = {localIntercept};
    waitForMdnsQueryQuestionsOnServer(localServer, intercepts, 1,
                                      previousSendCount, serviceInstance,
                                      QTYPE_SRV, QTYPE_SRV);

    UA_ByteString_clear(&txtPacket);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

/* A driver that only listens has nothing to send. It starts without a send
 * connection and registers the servers it receives. */
START_TEST(MdnsListenOnlyStartsWithoutSendConnection) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);
    UA_ServerConfig *config = UA_Server_getConfig(localServer);
    config->serversOnNetworkEnabled = true;
    config->discoveryNotificationCallback = serverDiscoveryNotificationCallback;

    UA_ConnectionManager *localCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    replaceUdpConnectionManagerFor(localServer, &localCm, &localIntercept);
    UA_MdnsDriver *mdns =
        addMdnsDriverWithQueries(localServer, true, false, false, false, 0);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);

    /* The server does not report driver startup failures */
    ck_assert_int_eq(mdns->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(localIntercept->openedListenConnections, 1);
    ck_assert_uint_eq(localIntercept->openedSendConnections, 0);

    char serviceInstance[128];
    char expectedServerName[128];
    char targetHost[64];
    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      "ListenOnly", "remote-host");
    createInjectedServerOnNetworkName(expectedServerName, sizeof(expectedServerName),
                                      "ListenOnly", "remote-host");
    createInjectedTargetName(targetHost, sizeof(targetHost), "remote-host");
    UA_ByteString packet = UA_BYTESTRING_NULL;
    buildInjectedMdnsPacket(serviceInstance, targetHost, 4840, "/", "NA",
                            true, 600, true, 600, &packet);

    resetDiscoveryCounters();
    injectMdnsPacket(localCm, &packet);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);
    ck_assert_str_eq(discoveryCounters.lastServerName, expectedServerName);
    ck_assert_str_eq(discoveryCounters.lastDiscoveryUrl,
                     "opc.tcp://remote-host.local:4840");
    ck_assert_uint_eq(localIntercept->sentMessages, 0);

    UA_ByteString_clear(&packet);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

typedef struct {
    UA_Server *server;
    UA_ConnectionManager *cm;
    TestUdpIntercept *intercept;
    UA_MdnsDriver *mdns;
} LocalMdnsServer;

/* Start a server with an announcing mDNS driver on the intercepting UDP
 * ConnectionManager. The failure flags apply to the send connections opened
 * during the startup. An empty interfaceName leaves 0:interface unset. */
static void
startLocalMdnsServer(LocalMdnsServer *ls, char *interfaceName,
                     UA_Boolean failSendOpenWithInterface,
                     UA_Boolean failSendOpenWithoutInterface) {
    memset(ls, 0, sizeof(LocalMdnsServer));
    ls->server = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(ls->server, NULL);
    UA_ServerConfig *config = UA_Server_getConfig(ls->server);
    config->serversOnNetworkEnabled = true;
    config->discoveryNotificationCallback = serverDiscoveryNotificationCallback;

    replaceUdpConnectionManagerFor(ls->server, &ls->cm, &ls->intercept);
    ls->intercept->failSendOpenWithInterface = failSendOpenWithInterface;
    ls->intercept->failSendOpenWithoutInterface = failSendOpenWithoutInterface;

    UA_Boolean listen = true;
    UA_Boolean announce = true;
    UA_String iface = UA_STRING(interfaceName);
    UA_KeyValuePair params[3];
    size_t paramsSize = 2;
    params[0].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[0].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[1].key = UA_QUALIFIEDNAME(0, "announce");
    UA_Variant_setScalar(&params[1].value, &announce, &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(iface.length > 0) {
        params[2].key = UA_QUALIFIEDNAME(0, "interface");
        UA_Variant_setScalar(&params[2].value, &iface, &UA_TYPES[UA_TYPES_STRING]);
        paramsSize++;
    }
    UA_KeyValueMap paramsMap = {paramsSize, params};
    ls->mdns = UA_MdnsDriver_Mdnsd(paramsMap);
    ck_assert_ptr_ne(ls->mdns, NULL);
    ck_assert_uint_eq(UA_Server_addDriver(ls->server, &ls->mdns->drv),
                      UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_run_startup(ls->server), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(ls->intercept->openedListenConnections, 1);
}

/* Shut down and check that every tracked connection was closed. The driver
 * only reaches STOPPED once its send and receive lists are empty. */
static void
stopLocalMdnsServer(LocalMdnsServer *ls) {
    UA_Server_run_shutdown(ls->server);
    ck_assert_int_eq(ls->mdns->drv.state, UA_LIFECYCLESTATE_STOPPED);
    for(size_t i = 0; i < ls->intercept->sendConnectionIdsSize; i++) {
        ck_assert_uint_eq(TestConnectionManager_getCounters(
                              ls->cm, ls->intercept->sendConnectionIds[i],
                              NULL, NULL),
                          UA_STATUSCODE_BADNOTFOUND);
    }
    UA_Server_delete(ls->server);
    clearTestUdpIntercept(&ls->intercept);
}

START_TEST(MdnsConfiguredInterfaceOpensSingleSendConnection) {
    LocalMdnsServer ls;
    startLocalMdnsServer(&ls, "127.0.0.1", false, false);
    ck_assert_int_eq(ls.mdns->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(ls.intercept->openedSendConnections, 1);
    ck_assert_uint_eq(ls.intercept->openedSendConnectionsWithInterface, 1);
    ck_assert_uint_eq(ls.intercept->openedSendConnectionsWithoutInterface, 0);
    stopLocalMdnsServer(&ls);
}
END_TEST

/* Per-interface opens fail. The driver falls back to one send connection
 * on the default interface of the ConnectionManager. */
START_TEST(MdnsInterfaceSendOpenFailureFallsBackToDefault) {
    LocalMdnsServer ls;
    startLocalMdnsServer(&ls, "", true, false);
    ck_assert_int_eq(ls.mdns->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(ls.intercept->openedSendConnectionsWithInterface, 0);
    ck_assert_uint_eq(ls.intercept->openedSendConnectionsWithoutInterface, 1);
    ck_assert_uint_eq(ls.intercept->openedSendConnections, 1);

    const char *capabilities[] = {"NA"};
    registerServerOnNetwork(ls.server, "Fallback_test", "opc.tcp://localhost:4840",
                            capabilities, 1);
    size_t txCount = 0;
    ck_assert_uint_eq(TestConnectionManager_getCounters(
                          ls.cm, ls.intercept->sendConnectionIds[0],
                          NULL, &txCount),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_gt(txCount, 0);
    stopLocalMdnsServer(&ls);
}
END_TEST

/* No send connection can be opened at all. The driver closes its listen
 * connection again and does not start. */
START_TEST(MdnsSendOpenFailureStopsDriver) {
    LocalMdnsServer ls;
    startLocalMdnsServer(&ls, "", true, true);
    ck_assert_int_eq(ls.mdns->drv.state, UA_LIFECYCLESTATE_STOPPED);
    ck_assert_uint_eq(ls.intercept->openedSendConnections, 0);
    ck_assert_uint_gt(ls.intercept->failedSendOpens, 0);
    ck_assert_uint_eq(ls.intercept->sentMessages, 0);
    ck_assert_uint_eq(TestConnectionManager_getCounters(
                          ls.cm, TEST_MDNS_RECV_CONNECTION_ID, NULL, NULL),
                      UA_STATUSCODE_BADNOTFOUND);
    stopLocalMdnsServer(&ls);
}
END_TEST

/* A repeated ESTABLISHED event must not track a send connection twice.
 * Otherwise the driver would never reach STOPPED during the shutdown. */
START_TEST(MdnsRepeatedEstablishedDoesNotDuplicateSendConnection) {
    LocalMdnsServer ls;
    startLocalMdnsServer(&ls, "", false, false);
    ck_assert_int_eq(ls.mdns->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_gt(ls.intercept->sendConnectionIdsSize, 0);
    for(size_t i = 0; i < ls.intercept->sendConnectionIdsSize; i++) {
        ck_assert_uint_eq(TestConnectionManager_inject(
                              ls.cm, ls.intercept->sendConnectionIds[i],
                              UA_CONNECTIONSTATE_ESTABLISHED, NULL, NULL),
                          UA_STATUSCODE_GOOD);
    }
    ck_assert_uint_eq(ls.intercept->openedSendConnections,
                      ls.intercept->sendConnectionIdsSize);
    stopLocalMdnsServer(&ls);
}
END_TEST

/* Closing all send connections while the driver runs removes them from the
 * tracking list and opens a new set of send connections. */
START_TEST(MdnsClosedSendConnectionsAreReopened) {
    LocalMdnsServer ls;
    startLocalMdnsServer(&ls, "", false, false);
    size_t initialSendConnections = ls.intercept->openedSendConnections;
    ck_assert_uint_gt(initialSendConnections, 0);
    ck_assert_uint_eq(ls.intercept->sendConnectionIdsSize, initialSendConnections);

    for(size_t i = 0; i < initialSendConnections; i++) {
        uintptr_t connectionId = ls.intercept->sendConnectionIds[i];
        ck_assert_uint_eq(TestConnectionManager_inject(
                              ls.cm, connectionId, UA_CONNECTIONSTATE_CLOSING,
                              NULL, NULL),
                          UA_STATUSCODE_GOOD);
        ck_assert_uint_eq(TestConnectionManager_getCounters(ls.cm, connectionId,
                                                            NULL, NULL),
                          UA_STATUSCODE_BADNOTFOUND);
    }

    /* The send connections are reopened once the last one was closed */
    ck_assert_int_eq(ls.mdns->drv.state, UA_LIFECYCLESTATE_STARTED);
    ck_assert_uint_eq(ls.intercept->openedListenConnections, 1);
    ck_assert_uint_eq(ls.intercept->openedSendConnections,
                      2 * initialSendConnections);
    stopLocalMdnsServer(&ls);
}
END_TEST

START_TEST(PublicApiFindServersOnNetworkListsRegisteredServers) {
#ifndef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    return; /* RegisterServer(2) needs an authenticated SecureChannel */
#endif
    const char *expectedServerNames[2];
    const char *capsLds[] = {"LDS"};
    const char *capsNa[] = {"NA"};
    const char *capsMultipleNone[] = {"LDS", "NA"};
    const char *capsMultipleCustom[] = {"LDS", "MyFancyCap"};
    const char *capsMultipleCustomIgnoreCase[] = {"LDS", "myfancycap"};

    expectedServerNames[0] = "LDS_public_api";
    expectedServerNames[1] = REGISTERED_SERVER_NAME;

    registerWithLdsPublicApi();
    ck_assert(isServerRegisteredAtLds());

    /* The LDS itself and the server registered at the LDS */
    findServersOnNetworkAndCheck("opc.tcp://localhost:4840",
                                 expectedServerNames, 2, NULL, 0);
    /* Only the LDS */
    findServersOnNetworkAndCheck("opc.tcp://localhost:4840",
                                 &expectedServerNames[0], 1, capsLds, 1);
    /* Only the registered server. It registers without capabilities. */
    findServersOnNetworkAndCheck("opc.tcp://localhost:4840",
                                 &expectedServerNames[1], 1, capsNa, 1);
    /* No server */
    findServersOnNetworkAndCheck("opc.tcp://localhost:4840",
                                 NULL, 0, capsMultipleNone, 2);
    findServersOnNetworkAndCheck("opc.tcp://localhost:4840",
                                 &expectedServerNames[0], 1, capsMultipleCustom, 2);
    findServersOnNetworkAndCheck("opc.tcp://localhost:4840",
                                 &expectedServerNames[0], 1,
                                 capsMultipleCustomIgnoreCase, 2);
}
END_TEST

START_TEST(PublicApiFindServersOnNetworkAppliesLimitAfterCapabilityFilter) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);

    UA_ServerConfig *localConfig = UA_Server_getConfig(localServer);
    localConfig->serversOnNetworkEnabled = true;
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);

    const char *capsDa[] = {"DA"};
    const char *capsLds[] = {"LDS"};
    registerServerOnNetwork(localServer, "candidate-da",
                            "opc.tcp://localhost:4841", capsDa, 1);
    registerServerOnNetwork(localServer, "candidate-lds",
                            "opc.tcp://localhost:4842", capsLds, 1);

    UA_String filter = UA_STRING("LDS");
    UA_DateTime lastCounterResetTime = 0;
    size_t serverOnNetworkSize = 0;
    UA_ServerOnNetwork *serverOnNetwork = NULL;
    UA_StatusCode retval =
        UA_Server_findServersOnNetwork(localServer, UA_STRING_NULL, 0, 1, 1,
                                       &filter, &lastCounterResetTime,
                                       &serverOnNetworkSize, &serverOnNetwork);

    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(serverOnNetworkSize, 1);
    UA_String expectedName = UA_STRING("candidate-lds");
    ck_assert(UA_String_equal(&serverOnNetwork[0].serverName, &expectedName));

    UA_Array_delete(serverOnNetwork, serverOnNetworkSize,
                    &UA_TYPES[UA_TYPES_SERVERONNETWORK]);
    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
}
END_TEST

START_TEST(MdnsDriverParamCopiessettingsOnStartup) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);

    replaceUdpConnectionManager(localServer);

    /* Add a driver with the listening disabled and the announcement enabled
     * with a custom TTL. The driver must keep the parameters after startup. */
    UA_KeyValuePair params[2];
    UA_Boolean listen = false;
    UA_Boolean announce = true;
    UA_UInt32 announceTTL = 4242;
    params[0].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[0].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[1].key = UA_QUALIFIEDNAME(0, "announce-ttl");
    UA_Variant_setScalar(&params[1].value, &announceTTL, &UA_TYPES[UA_TYPES_UINT32]);
    UA_KeyValueMap paramsMap = {2, params};
    UA_MdnsDriver *mdns = UA_MdnsDriver_Mdnsd(paramsMap);
    ck_assert_ptr_ne(mdns, NULL);
    ck_assert_uint_eq(UA_Server_addDriver(localServer, &mdns->drv), UA_STATUSCODE_GOOD);

    UA_StatusCode retval = UA_Server_run_startup(localServer);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    UA_Driver *runningDrv = getMdnsDriver(localServer);
    ck_assert_ptr_ne(runningDrv, NULL);
    ck_assert_ptr_eq(runningDrv, &mdns->drv);
    const UA_Boolean *listenParam = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(&runningDrv->params,
                                 UA_QUALIFIEDNAME(0, "listen"),
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    const UA_UInt32 *ttlParam = (const UA_UInt32*)
        UA_KeyValueMap_getScalar(&runningDrv->params,
                                 UA_QUALIFIEDNAME(0, "announce-ttl"),
                                 &UA_TYPES[UA_TYPES_UINT32]);
    ck_assert_ptr_ne(listenParam, NULL);
    ck_assert_ptr_ne(ttlParam, NULL);
    ck_assert(!*listenParam);
    ck_assert_uint_eq(*ttlParam, 4242);

    UA_Server_run_shutdown(localServer);
    UA_Server_delete(localServer);
}
END_TEST

START_TEST(MdnsShutdownSendsSelfGoodbyeAndDrainsQueue) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);

    /* Enable the ServerOnNetwork table so UA_Server_registerServerOnNetwork
     * does not return BadNotImplemented. */
    UA_ServerConfig *localConfig = UA_Server_getConfig(localServer);
    localConfig->serversOnNetworkEnabled = true;
    /* The suite fixture already listens on 4840. lwIP cannot share that
     * listener with this second server, even when SO_REUSEADDR is enabled. */
    UA_String_clear(&localConfig->serverUrls[0]);
    localConfig->serverUrls[0] = UA_STRING_ALLOC("opc.tcp://:4841");
    ck_assert_ptr_ne(localConfig->serverUrls[0].data, NULL);

    UA_ConnectionManager *localTestCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    replaceUdpConnectionManagerFor(localServer, &localTestCm, &localIntercept);
    addMdnsDriver(localServer, true, true);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);

    /* Register a local server so the driver will announce and later retract
     * it. The capability "NA" matches the default that the driver encodes
     * when no capabilities are provided. */
    const char *caps[] = {"NA"};
    registerServerOnNetwork(localServer, "LDS_mdnsd_shutdown",
                            "opc.tcp://localhost:4840", caps, 1);

    /* Let the startup announce fully settle before tearing the server down. */
    UA_fakeSleep(1000);
    UA_Server_run_iterate(localServer, false);

    TestUdpIntercept *intercepts[] = {localIntercept};
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    MdnsMessageExpectation expectation =
        {"LDS_mdnsd_shutdown", "/", "NA", 4840, false, 0, true};

    UA_Server_run_shutdown(localServer);
    waitForMdnsMessageAndAssert(intercepts, 1, previousSendCount, &expectation);

    size_t sendsAfterShutdown = getInterceptedMdnsSendCountFor(intercepts, 1);
    for(size_t i = 0; i < 5; i++)
        UA_fakeSleep(1000);
    ck_assert_uint_eq(getInterceptedMdnsSendCountFor(intercepts, 1),
                      sendsAfterShutdown);

    UA_Server_delete(localServer);
    localTestCm = NULL;
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

/* A second server with an intercepted UDP connection manager and an mDNS
 * driver. The suite fixture already listens on 4840; lwIP cannot share that
 * listener with this server, even with SO_REUSEADDR. Each test uses its own
 * port, so a failed test that keeps listening does not fail the next one. */
static UA_Server *
newLocalMdnsServer(const char *url, UA_Boolean announce,
                   UA_ConnectionManager **outCm, TestUdpIntercept **outIntercept) {
    UA_Server *localServer = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(localServer, NULL);
    UA_ServerConfig *localConfig = UA_Server_getConfig(localServer);
    localConfig->serversOnNetworkEnabled = true;
    UA_String_clear(&localConfig->serverUrls[0]);
    localConfig->serverUrls[0] = UA_STRING_ALLOC(url);
    ck_assert_ptr_ne(localConfig->serverUrls[0].data, NULL);
    replaceUdpConnectionManagerFor(localServer, outCm, outIntercept);
    /* Without a send connection the driver does not start */
    addMdnsDriverWithQueries(localServer, true, announce, !announce, false, 0);
    return localServer;
}

/* The driver keeps its entries across a restart. It announces the local
 * entries again, follows the changes made while it was stopped and does not
 * announce removed entries. */
START_TEST(MdnsRestartAnnouncesLocalEntriesAgain) {
    UA_ConnectionManager *localTestCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    UA_Server *localServer =
        newLocalMdnsServer("opc.tcp://:4842", true, &localTestCm, &localIntercept);
    TestUdpIntercept *intercepts[] = {localIntercept};
    const char *caps[] = {"NA"};
    const char *url = "opc.tcp://localhost:4840";
    MdnsMessageExpectation kept = {"Restart_kept", "/", "NA", 4840, true, 600, true};
    MdnsMessageExpectation added = {"Restart_added", "/", "NA", 4840, true, 600, true};
    MdnsMessageExpectation removed = {"Restart_removed", "/", "NA", 4840, true, 600, true};

    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    registerServerOnNetwork(localServer, "Restart_kept", url, caps, 1);
    registerServerOnNetwork(localServer, "Restart_removed", url, caps, 1);
    UA_fakeSleep(1000);
    UA_Server_run_iterate(localServer, false);
    ck_assert_uint_eq(UA_Server_run_shutdown(localServer), UA_STATUSCODE_GOOD);

    /* Changes while the driver is stopped */
    deregisterServerOnNetwork(localServer, "Restart_removed", url);
    registerServerOnNetwork(localServer, "Restart_added", url, caps, 1);

    size_t beforeRestart = getMaxInterceptedMdnsSequenceFor(intercepts, 1);
    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    waitForMdnsMessageAndAssert(intercepts, 1, beforeRestart, &kept);
    waitForMdnsMessageAndAssert(intercepts, 1, beforeRestart, &added);
    for(size_t i = 0; i < 5; i++) {
        UA_fakeSleep(1000);
        UA_Server_run_iterate(localServer, false);
    }
    ck_assert(!hasMdnsMessageMatching(intercepts, 1, beforeRestart, &removed));

    ck_assert_uint_eq(UA_Server_run_shutdown(localServer), UA_STATUSCODE_GOOD);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
}
END_TEST

/* A received entry expires after a restart if it is not announced again. The
 * driver cannot receive while it is stopped, so the TTL starts over. */
START_TEST(MdnsRestartExpiresReceivedEntries) {
    UA_ConnectionManager *localTestCm = NULL;
    TestUdpIntercept *localIntercept = NULL;
    UA_Server *localServer =
        newLocalMdnsServer("opc.tcp://:4843", false, &localTestCm, &localIntercept);
    char serviceInstance[128];
    char serverName[128];
    char targetHost[64];
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      "RestartRemote", "restart-host");
    createInjectedServerOnNetworkName(serverName, sizeof(serverName),
                                      "RestartRemote", "restart-host");
    createInjectedTargetName(targetHost, sizeof(targetHost), "restart-host");
    buildInjectedMdnsPacket(serviceInstance, targetHost, 4840, "/", "NA",
                            true, 10, true, 10, &announcePacket);

    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    injectMdnsPacket(localTestCm, &announcePacket);
    ck_assert_uint_eq(countServersOnNetworkByName(localServer, serverName), 1);
    ck_assert_uint_eq(UA_Server_run_shutdown(localServer), UA_STATUSCODE_GOOD);

    ck_assert_uint_eq(UA_Server_run_startup(localServer), UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 5; i++) {
        UA_fakeSleep(1000);
        UA_Server_run_iterate(localServer, false);
    }
    /* Not before the TTL has passed since the start */
    ck_assert_uint_eq(countServersOnNetworkByName(localServer, serverName), 1);
    for(size_t i = 0; i < 7; i++) {
        UA_fakeSleep(1000);
        UA_Server_run_iterate(localServer, false);
    }
    ck_assert_uint_eq(countServersOnNetworkByName(localServer, serverName), 0);

    ck_assert_uint_eq(UA_Server_run_shutdown(localServer), UA_STATUSCODE_GOOD);
    UA_Server_delete(localServer);
    clearTestUdpIntercept(&localIntercept);
    UA_ByteString_clear(&announcePacket);
}
END_TEST

START_TEST(MdnsUpdateOnlineOfflineTriggersSendPath) {
    ck_assert_ptr_ne(server->discoveryDriver, NULL);
    TestUdpIntercept *intercepts[] = {testUdpIntercept};
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    MdnsMessageExpectation onlineExpectation =
        {"RemoteTestServer", "/", "NA", 16664, true, 0, false};
    MdnsMessageExpectation offlineExpectation =
        {"RemoteTestServer", "/", "NA", 16664, false, 0, true};

    updateMdnsForDiscoveryUrl(server, "RemoteTestServer",
                             "opc.tcp://localhost:16664", true);
    waitForMdnsMessageAndAssert(intercepts, 1, previousSendCount,
                                &onlineExpectation);

    size_t sendsAfterOnline = UA_atomic_load(&globalInterceptedMdnsMessages);
    updateMdnsForDiscoveryUrl(server, "RemoteTestServer",
                             "opc.tcp://localhost:16664", false);
    waitForMdnsMessageAndAssert(intercepts, 1, sendsAfterOnline,
                                &offlineExpectation);
}
END_TEST

START_TEST(PublicApiRegisterDeregisterCallback) {
#ifndef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    return; /* RegisterServer(2) needs an authenticated SecureChannel */
#endif
    /* Count only the notifications of the registration. The setup notified
     * the ServerOnNetwork entry of the LDS itself. */
    resetDiscoveryCounters();

    /* One registration adds one RegisteredServer and one ServerOnNetwork */
    registerWithLdsPublicApi();
    ck_assert(isServerRegisteredAtLds());
    ck_assert_uint_eq(discoveryCounters.registerServerAddCalls, 1);
    ck_assert_uint_eq(discoveryCounters.registerServerUpdateCalls, 0);
    ck_assert_uint_eq(discoveryCounters.registerServerRemoveCalls, 0);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);
    ck_assert(discoveryCounters.lastIsServerAnnounce);
    ck_assert_str_eq(discoveryCounters.lastServerName, REGISTERED_SERVER_NAME);
    ck_assert_uint_eq(countServersOnNetworkByName(serverLds, REGISTERED_SERVER_NAME), 1);

    /* One deregistration removes both again */
    deregisterFromLdsPublicApi();
    ck_assert(!isServerRegisteredAtLds());
    ck_assert_uint_eq(discoveryCounters.registerServerAddCalls, 1);
    ck_assert_uint_eq(discoveryCounters.registerServerUpdateCalls, 0);
    ck_assert_uint_eq(discoveryCounters.registerServerRemoveCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 2);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkRemoveCalls, 1);
    ck_assert(!discoveryCounters.lastIsServerAnnounce);
    ck_assert_str_eq(discoveryCounters.lastServerName, REGISTERED_SERVER_NAME);
    ck_assert_uint_eq(countServersOnNetworkByName(serverLds, REGISTERED_SERVER_NAME), 0);
}
END_TEST

START_TEST(PublicApiDeregisterDiscoveryKeepsLocalMdnsRecord) {
#ifndef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    return; /* RegisterServer(2) needs an authenticated SecureChannel */
#endif
    TestUdpIntercept *intercepts[] = {testUdpInterceptRegister};
    MdnsMessageExpectation localGoodbyeExpectation =
        {"Register_public_api", "/", "NA", 16664, false, 0, true};

    registerWithLdsPublicApi();
    ck_assert(isServerRegisteredAtLds());
    ck_assert_uint_eq(countServersOnNetworkByName(serverRegister,
                                                  "Register_public_api"), 1);

    /* The deregistration at the LDS must not retract the record that the
     * registering server announces itself. Neither the entry nor the mDNS
     * record goes away. */
    size_t sendsBeforeDeregister = UA_atomic_load(&globalInterceptedMdnsMessages);
    deregisterFromLdsPublicApi();
    ck_assert(!isServerRegisteredAtLds());
    ck_assert_uint_eq(countServersOnNetworkByName(serverRegister,
                                                  "Register_public_api"), 1);
    ck_assert(!hasMdnsMessageMatching(intercepts, 1, sendsBeforeDeregister,
                                      &localGoodbyeExpectation));
}
END_TEST

START_TEST(PublicApiRegisterDeregisterTriggersLdsMdnsSendPath) {
#ifndef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    return; /* RegisterServer(2) needs an authenticated SecureChannel */
#endif
    /* Watch only the LDS. The announcement must come from the LDS, not from
     * the registering server. */
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds};
    size_t initialSends = UA_atomic_load(&globalInterceptedMdnsMessages);
    MdnsMessageExpectation registerExpectation =
        {REGISTERED_SERVER_NAME, "/", "NA", 16664, true, 0, false};
    MdnsMessageExpectation deregisterExpectation =
        {REGISTERED_SERVER_NAME, "/", "NA", 16664, false, 0, true};

    registerWithLdsPublicApi();
    waitForMdnsMessageAndAssert(intercepts, 1, initialSends, &registerExpectation);

    size_t sendsAfterRegister = UA_atomic_load(&globalInterceptedMdnsMessages);
    deregisterFromLdsPublicApi();
    waitForMdnsMessageAndAssert(intercepts, 1, sendsAfterRegister,
                                &deregisterExpectation);
}
END_TEST

START_TEST(PublicApiRegisterWithoutAnnounceIsNotAnnounced) {
#ifndef DISCOVERY_TEST_AUTHENTICATED_REGISTER
    return; /* RegisterServer(2) needs an authenticated SecureChannel */
#endif
    UA_Server_getConfig(serverLds)->announceRegisteredServers = false;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds};
    size_t initialSends = UA_atomic_load(&globalInterceptedMdnsMessages);
    MdnsMessageExpectation registerExpectation =
        {REGISTERED_SERVER_NAME, "/", "NA", 16664, false, 0, false};

    /* The registration has an entry for FindServersOnNetwork. But the LDS does
     * not announce it. */
    registerWithLdsPublicApi();
    ck_assert_uint_eq(countServersOnNetworkByName(serverLds,
                                                  REGISTERED_SERVER_NAME), 1);
    ck_assert(!hasMdnsMessageMatching(intercepts, 1, initialSends,
                                      &registerExpectation));
}
END_TEST

START_TEST(PublicApiInjectedTxtThenSrvTriggersAnnounceCallback) {
    const char *serverName = "InjectedTxtFirst";
    const char *hostname = "remote-host";
    char serviceInstance[128];
    char expectedServerName[128];
    char targetHost[64];
    UA_ByteString txtPacket = UA_BYTESTRING_NULL;
    UA_ByteString srvPacket = UA_BYTESTRING_NULL;

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedServerOnNetworkName(expectedServerName, sizeof(expectedServerName),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7777, "/custom",
                            "DA,LDS", true, 600, false, 0, &txtPacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7777, "/custom",
                            "DA,LDS", false, 0, true, 600, &srvPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &txtPacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);

    injectMdnsPacket(testUdpCmLds, &srvPacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkRemoveCalls, 0);
    ck_assert(discoveryCounters.lastIsServerAnnounce);
    ck_assert(discoveryCounters.lastIsTxtReceived);
    ck_assert_str_eq(discoveryCounters.lastServerName, expectedServerName);
    ck_assert_str_eq(discoveryCounters.lastDiscoveryUrl,
                     "opc.tcp://remote-host.local:7777/custom");
    ck_assert_str_eq(discoveryCounters.lastCapabilities, "DA,LDS");

    UA_ByteString_clear(&txtPacket);
    UA_ByteString_clear(&srvPacket);
}
END_TEST

START_TEST(PublicApiInjectedSrvThenTxtUpdatesCallbackState) {
    const char *serverName = "InjectedSrvFirst";
    const char *hostname = "late-txt-host";
    char serviceInstance[128];
    char expectedServerName[128];
    char targetHost[64];
    UA_ByteString srvPacket = UA_BYTESTRING_NULL;
    UA_ByteString txtPacket = UA_BYTESTRING_NULL;

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedServerOnNetworkName(expectedServerName, sizeof(expectedServerName),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 8888, "/late",
                            "SV", false, 0, true, 600, &srvPacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 8888, "/late",
                            "SV", true, 600, false, 0, &txtPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &srvPacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);

    injectMdnsPacket(testUdpCmLds, &txtPacket);
    waitForServerOnNetworkCalls(1, 1500);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);
    ck_assert(discoveryCounters.lastIsTxtReceived);
    ck_assert_str_eq(discoveryCounters.lastServerName, expectedServerName);
    ck_assert_str_eq(discoveryCounters.lastDiscoveryUrl,
                     "opc.tcp://late-txt-host.local:8888/late");
    ck_assert_str_eq(discoveryCounters.lastCapabilities, "SV");

    UA_ByteString_clear(&srvPacket);
    UA_ByteString_clear(&txtPacket);
}
END_TEST

START_TEST(PublicApiInjectedTtlZeroRemovesRemoteServer) {
    const char *serverName = "InjectedRemove";
    const char *hostname = "remove-host";
    char serviceInstance[128];
    char expectedServerName[128];
    char targetHost[64];
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;
    UA_ByteString goodbyePacket = UA_BYTESTRING_NULL;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds};
    MdnsMessageExpectation remoteGoodbyeExpectation =
        {serverName, "/gone", "RM", 9999, true, 0, true};

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedServerOnNetworkName(expectedServerName, sizeof(expectedServerName),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 9999, "/gone",
                            "RM", true, 600, true, 600, &announcePacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 9999, "/gone",
                            "RM", true, 0, false, 0, &goodbyePacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &announcePacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);

    size_t sendsAfterAnnounce =
        getMaxInterceptedMdnsSequenceFor(intercepts, 1);

    injectMdnsPacket(testUdpCmLds, &goodbyePacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 2);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkRemoveCalls, 1);
    ck_assert(!discoveryCounters.lastIsServerAnnounce);
    ck_assert(discoveryCounters.lastIsTxtReceived);
    ck_assert_str_eq(discoveryCounters.lastServerName, expectedServerName);
    ck_assert_str_eq(discoveryCounters.lastDiscoveryUrl,
                     "opc.tcp://remove-host.local:9999/gone");
    ck_assert(!hasMdnsMessageMatching(intercepts, 1, sendsAfterAnnounce,
                                      &remoteGoodbyeExpectation));

    UA_ByteString_clear(&announcePacket);
    UA_ByteString_clear(&goodbyePacket);
}
END_TEST

START_TEST(PublicApiInjectedRemoteServerIsNotMirroredBackOut) {
    const char *serverName = "InjectedNoMirror";
    const char *hostname = "remote-no-mirror-host";
    char serviceInstance[128];
    char targetHost[64];
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7776, "/mirror", "DA",
                            true, 600, true, 600, &announcePacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &announcePacket);
    waitForServerOnNetworkCalls(1, 1500);

    ck_assert_uint_eq(UA_atomic_load(&globalInterceptedMdnsMessages), previousSendCount);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);

    UA_ByteString_clear(&announcePacket);
}
END_TEST

/* The application announces an entry that was received before. The announced
 * entry is identical to the received one. That must not suppress the
 * announcement. */
START_TEST(PublicApiAnnounceTakesOverReceivedEntry) {
    const char *serverName = "InjectedTakeover";
    const char *hostname = "takeover-host";
    const char *discoveryUrl = "opc.tcp://takeover-host.local:7779/takeover";
    const char *caps[] = {"DA"};
    char serviceInstance[128];
    char sonName[128];
    char targetHost[64];
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds};

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedServerOnNetworkName(sonName, sizeof(sonName),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7779, "/takeover", "DA",
                            true, 600, true, 600, &announcePacket);
    MdnsMessageExpectation announceExpectation =
        {sonName, "/takeover", "DA", 7779, true, 0, false};

    /* The received entry is not announced */
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &announcePacket);
    waitForServerOnNetworkCalls(1, 1500);
    ck_assert_uint_eq(countServersOnNetworkByName(serverLds, sonName), 1);
    ck_assert_str_eq(discoveryCounters.lastDiscoveryUrl, discoveryUrl);
    ck_assert_str_eq(discoveryCounters.lastCapabilities, "DA");
    ck_assert(!hasMdnsMessageMatching(intercepts, 1, previousSendCount,
                                      &announceExpectation));

    /* Announce the identical entry */
    previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    registerServerOnNetwork(serverLds, sonName, discoveryUrl, caps, 1);
    waitForMdnsMessageAndAssert(intercepts, 1, previousSendCount,
                                &announceExpectation);

    deregisterServerOnNetwork(serverLds, sonName, discoveryUrl);
    UA_ByteString_clear(&announcePacket);
}
END_TEST

START_TEST(PublicApiInjectedPtrIsIgnoredWithoutDetails) {
    const char *serverName = "InjectedPtr";
    const char *hostname = "ptr-host";
    char serviceInstance[128];
    UA_ByteString ptrPacket = UA_BYTESTRING_NULL;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds, testUdpInterceptRegister};
    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    buildInjectedPtrPacket(serviceInstance, 600, &ptrPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &ptrPacket);
    /* The mdnsd driver does not implement SRV/TXT queries for incomplete
     * entries (no detail querying), so the PTR record alone should not
     * trigger a callback. */
    iterateDiscoveryServers(2);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);
    ck_assert(!hasMdnsQueryFor(intercepts, 2, previousSendCount, serviceInstance));

    UA_ByteString_clear(&ptrPacket);
}
END_TEST

START_TEST(PublicApiInjectedPtrDoesNotEmitQueryWhenDetailsArrive) {
    const char *serverName = "InjectedPtrNoQuery";
    const char *hostname = "ptr-no-query-host";
    char serviceInstance[128];
    char targetHost[64];
    UA_ByteString ptrPacket = UA_BYTESTRING_NULL;
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds, testUdpInterceptRegister};

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedPtrPacket(serviceInstance, 600, &ptrPacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7777, "/timely", "DA",
                            true, 600, true, 600, &announcePacket);

    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &ptrPacket);
    injectMdnsPacket(testUdpCmLds, &announcePacket);
    iterateDiscoveryServers(2);

    /* The mdnsd driver is purely passive: it should never issue a query
     * in response to a PTR record. The callback is fired once the SRV and
     * TXT details arrive. */
    ck_assert(!hasMdnsQueryFor(intercepts, 2, previousSendCount, serviceInstance));
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);

    UA_ByteString_clear(&ptrPacket);
    UA_ByteString_clear(&announcePacket);
}
END_TEST

START_TEST(PublicApiInjectedPtrIgnoredWhenFollowedByGoodbye) {
    const char *serverName = "InjectedPtrRemoved";
    const char *hostname = "ptr-removed-host";
    char serviceInstance[128];
    char targetHost[64];
    UA_ByteString ptrPacket = UA_BYTESTRING_NULL;
    UA_ByteString srvPacket = UA_BYTESTRING_NULL;
    UA_ByteString goodbyePacket = UA_BYTESTRING_NULL;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds, testUdpInterceptRegister};

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedPtrPacket(serviceInstance, 600, &ptrPacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7778, NULL, NULL,
                            false, 0, true, 600, &srvPacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7778, NULL, NULL,
                            false, 0, true, 0, &goodbyePacket);

    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &ptrPacket);
    injectMdnsPacket(testUdpCmLds, &srvPacket);
    injectMdnsPacket(testUdpCmLds, &goodbyePacket);
    iterateDiscoveryServers(2);

    /* The mdnsd driver is passive: it never issues a query in response to
     * an incoming PTR. The SRV record alone (without matching TXT) is not
     * sufficient to register the server, and the goodbye packet does not
     * remove anything because no entry was ever registered. */
    ck_assert(!hasMdnsQueryFor(intercepts, 2, previousSendCount, serviceInstance));
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkRemoveCalls, 0);

    UA_ByteString_clear(&ptrPacket);
    UA_ByteString_clear(&srvPacket);
    UA_ByteString_clear(&goodbyePacket);
}
END_TEST

START_TEST(PublicApiSelfAnnounceIsIgnored) {
    char selfServiceInstance[128];
    UA_ByteString selfPacket = UA_BYTESTRING_NULL;
    TestUdpIntercept *intercepts[] = {testUdpInterceptLds, testUdpInterceptRegister};
    MdnsMessageExpectation selfExpectation =
        {"LDS_public_api", "/", "NA", 4840, true, 0, false};
    size_t initialEntryCount = countServersOnNetwork(serverLds);

    waitForMdnsServiceInstanceName(intercepts, 2, 0, &selfExpectation,
                                   selfServiceInstance, sizeof(selfServiceInstance));

    buildInjectedMdnsPacket(selfServiceInstance, "self-loop.local.", 4840, "/", "NA",
                            true, 600, true, 600, &selfPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &selfPacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);
    ck_assert_uint_eq(countServersOnNetwork(serverLds), initialEntryCount);

    UA_ByteString_clear(&selfPacket);
}
END_TEST

START_TEST(PublicApiRepeatedAnnounceTriggersCallbackAgain) {
    const char *serverName = "InjectedRepeat";
    const char *hostname = "repeat-host";
    char serviceInstance[128];
    char expectedServerName[128];
    char targetHost[64];
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;
    UA_ByteString repeatPacket = UA_BYTESTRING_NULL;

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedServerOnNetworkName(expectedServerName, sizeof(expectedServerName),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7778, "/repeat",
                            "SV", true, 600, true, 600, &announcePacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, 7778, "/updated",
                            "DA", true, 600, false, 0, &repeatPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &announcePacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 1);
    ck_assert(discoveryCounters.lastIsTxtReceived);
    ck_assert(discoveryCounters.lastIsServerAnnounce);

    injectMdnsPacket(testUdpCmLds, &repeatPacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 2);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkAnnounceCalls, 2);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkRemoveCalls, 0);
    ck_assert(discoveryCounters.lastIsServerAnnounce);
    ck_assert(discoveryCounters.lastIsTxtReceived);
    ck_assert_str_eq(discoveryCounters.lastServerName, expectedServerName);
    /* The new TXT record replaces the previous one. The path is not appended
     * to the previous path. */
    ck_assert_str_eq(discoveryCounters.lastDiscoveryUrl,
                     "opc.tcp://repeat-host.local:7778/updated");
    ck_assert_str_eq(discoveryCounters.lastCapabilities, "DA");

    UA_ByteString_clear(&announcePacket);
    UA_ByteString_clear(&repeatPacket);
}
END_TEST

/* Announce a remote server with TXT and SRV records. Then inject a second
 * message with the TXT and/or SRV record again, as an mDNS responder does to
 * refresh the caches. Check the DiscoveryUrl after both messages. */
static void
injectAnnounceThenRefresh(const char *serverName, const char *hostname,
                          const char *path, UA_UInt16 port,
                          UA_Boolean refreshTxt, UA_Boolean refreshSrv,
                          UA_UInt16 refreshPort, const char *expectedUrl,
                          const char *expectedRefreshedUrl) {
    char serviceInstance[128];
    char expectedServerName[128];
    char targetHost[64];
    UA_ByteString announcePacket = UA_BYTESTRING_NULL;
    UA_ByteString refreshPacket = UA_BYTESTRING_NULL;

    createInjectedServiceInstanceName(serviceInstance, sizeof(serviceInstance),
                                      serverName, hostname);
    createInjectedServerOnNetworkName(expectedServerName, sizeof(expectedServerName),
                                      serverName, hostname);
    createInjectedTargetName(targetHost, sizeof(targetHost), hostname);
    buildInjectedMdnsPacket(serviceInstance, targetHost, port, path,
                            "SV", true, 600, true, 600, &announcePacket);
    buildInjectedMdnsPacket(serviceInstance, targetHost, refreshPort, path,
                            "SV", refreshTxt, 600, refreshSrv, 600,
                            &refreshPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &announcePacket);
    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 1);
    assertServerOnNetworkDiscoveryUrl(serverLds, expectedServerName, expectedUrl);

    /* Every received record of a complete entry updates the server. A refresh
     * with TXT and SRV records gives two updates. */
    injectMdnsPacket(testUdpCmLds, &refreshPacket);
    ck_assert_uint_gt(discoveryCounters.serverOnNetworkCalls, 1);
    assertServerOnNetworkDiscoveryUrl(serverLds, expectedServerName,
                                      expectedRefreshedUrl);

    UA_ByteString_clear(&announcePacket);
    UA_ByteString_clear(&refreshPacket);
}

/* The same SRV record again must not change the DiscoveryUrl. The new URL has
 * the same length as the previous one. */
START_TEST(PublicApiInjectedRepeatedSrvKeepsDiscoveryUrl) {
    injectAnnounceThenRefresh("InjectedSrvRefresh", "srv-refresh-host", "",
                              4840, false, true, 4840,
                              "opc.tcp://srv-refresh-host.local:4840",
                              "opc.tcp://srv-refresh-host.local:4840");
}
END_TEST

/* The path comes from the TXT record. An SRV record without a new TXT record
 * must keep the path. */
START_TEST(PublicApiInjectedRepeatedSrvKeepsPath) {
    injectAnnounceThenRefresh("InjectedSrvPathRefresh", "srv-path-host",
                              "/refresh", 4840, false, true, 4840,
                              "opc.tcp://srv-path-host.local:4840/refresh",
                              "opc.tcp://srv-path-host.local:4840/refresh");
}
END_TEST

/* The same TXT record again must not append the path a second time */
START_TEST(PublicApiInjectedRepeatedTxtKeepsPath) {
    injectAnnounceThenRefresh("InjectedTxtPathRefresh", "txt-path-host",
                              "/once", 4840, true, false, 4840,
                              "opc.tcp://txt-path-host.local:4840/once",
                              "opc.tcp://txt-path-host.local:4840/once");
}
END_TEST

/* The same TXT and SRV records again must not change the DiscoveryUrl */
START_TEST(PublicApiInjectedRepeatedAnnounceKeepsDiscoveryUrl) {
    injectAnnounceThenRefresh("InjectedFullRefresh", "full-refresh-host",
                              "/full", 4840, true, true, 4840,
                              "opc.tcp://full-refresh-host.local:4840/full",
                              "opc.tcp://full-refresh-host.local:4840/full");
}
END_TEST

/* A server that restarts on another port sends a new SRV record. The longer
 * DiscoveryUrl must replace the previous one completely. */
START_TEST(PublicApiInjectedSrvPortChangeReplacesDiscoveryUrl) {
    injectAnnounceThenRefresh("InjectedSrvPortChange", "port-change-host", "",
                              484, false, true, 4840,
                              "opc.tcp://port-change-host.local:484",
                              "opc.tcp://port-change-host.local:4840");
}
END_TEST

START_TEST(PublicApiRegisterDeregisterServerOnNetworkTriggersMdnsSendPath) {
    TestUdpIntercept *intercepts[] = {testUdpIntercept};
    size_t initialSends = UA_atomic_load(&globalInterceptedMdnsMessages);
    MdnsMessageExpectation registerExpectation =
        {"Register_public_api", "/", "NA", 16664, true, 0, false};
    MdnsMessageExpectation deregisterExpectation =
        {"Register_public_api", "/", "NA", 16664, false, 0, true};
    UA_ServerOnNetwork son;
    UA_ServerOnNetwork_init(&son);

    son.serverName = UA_String_fromChars("Register_public_api");
    son.discoveryUrl = UA_String_fromChars("opc.tcp://localhost:16664");
    son.serverCapabilitiesSize = 1;
    son.serverCapabilities =
        (UA_String*)UA_Array_new(1, &UA_TYPES[UA_TYPES_STRING]);
    ck_assert_ptr_ne(son.serverCapabilities, NULL);
    son.serverCapabilities[0] = UA_String_fromChars("NA");

    UA_Boolean announce = true;
    UA_KeyValuePair param;
    param.key = UA_QUALIFIEDNAME(0, "announce");
    UA_Variant_setScalar(&param.value, &announce, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap params = {1, &param};

    ck_assert_uint_eq(UA_Server_registerServerOnNetwork(server, &son, params),
                      UA_STATUSCODE_GOOD);
    waitForMdnsMessageAndAssert(intercepts, 1, initialSends, &registerExpectation);

    size_t sendsAfterRegister = UA_atomic_load(&globalInterceptedMdnsMessages);
    ck_assert_uint_gt(sendsAfterRegister, initialSends);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "Register_public_api"), 1);

    ck_assert_uint_eq(UA_Server_deregisterServerOnNetwork(server, son.serverName),
                      UA_STATUSCODE_GOOD);
    waitForMdnsMessageAndAssert(intercepts, 1, sendsAfterRegister,
                                &deregisterExpectation);

    ck_assert_uint_gt(getMaxInterceptedMdnsSequenceFor(intercepts, 1),
                      sendsAfterRegister);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "Register_public_api"), 0);

    UA_ServerOnNetwork_clear(&son);
}
END_TEST

/* An entry that is no longer announced gets retracted. It stays in the
 * ServerOnNetwork entries. */
START_TEST(MdnsUpdateWithoutAnnounceRetractsRecord) {
    TestUdpIntercept *intercepts[] = {testUdpIntercept};
    const char *caps[] = {"NA"};
    const char *discoveryUrl = "opc.tcp://localhost:16665";
    MdnsMessageExpectation announceExpectation =
        {"Retract_test", "/", "NA", 16665, true, 0, false};
    MdnsMessageExpectation goodbyeExpectation =
        {"Retract_test", "/", "NA", 16665, false, 0, true};

    size_t previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    registerServerOnNetworkAnnounce(server, "Retract_test", discoveryUrl,
                                    caps, 1, true);
    waitForMdnsMessageAndAssert(intercepts, 1, previousSendCount,
                                &announceExpectation);

    previousSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    registerServerOnNetworkAnnounce(server, "Retract_test", discoveryUrl,
                                    caps, 1, false);
    waitForMdnsMessageAndAssert(intercepts, 1, previousSendCount,
                                &goodbyeExpectation);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "Retract_test"), 1);

    deregisterServerOnNetwork(server, "Retract_test", discoveryUrl);
}
END_TEST

START_TEST(MdnsUpdateOnlineOfflineIsIdempotent) {
    ck_assert_ptr_ne(server->discoveryDriver, NULL);
    TestUdpIntercept *intercepts[] = {testUdpIntercept};
    size_t initialSendCount = UA_atomic_load(&globalInterceptedMdnsMessages);
    size_t initialEntries = countServersOnNetwork(server);
    MdnsMessageExpectation expectation =
        {"RemoteStableServer", "/", "NA", 16665, true, 0, false};

    updateMdnsForDiscoveryUrl(server, "RemoteStableServer",
                             "opc.tcp://localhost:16665", true);
    waitForMdnsMessageAndAssert(intercepts, 1, initialSendCount, &expectation);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "RemoteStableServer"), 1);
    ck_assert_uint_eq(countServersOnNetwork(server), initialEntries + 1);

    size_t sendsAfterFirstAdd = UA_atomic_load(&globalInterceptedMdnsMessages);
    updateMdnsForDiscoveryUrl(server, "RemoteStableServer",
                             "opc.tcp://localhost:16665", true);
    ck_assert_uint_eq(UA_atomic_load(&globalInterceptedMdnsMessages), sendsAfterFirstAdd);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "RemoteStableServer"), 1);
    ck_assert_uint_eq(countServersOnNetwork(server), initialEntries + 1);

    updateMdnsForDiscoveryUrl(server, "RemoteStableServer",
                             "opc.tcp://localhost:16665", false);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "RemoteStableServer"), 0);
    ck_assert_uint_eq(countServersOnNetwork(server), initialEntries);

    size_t sendsAfterFirstRemove = UA_atomic_load(&globalInterceptedMdnsMessages);
    updateMdnsForDiscoveryUrl(server, "RemoteStableServer",
                             "opc.tcp://localhost:16665", false);
    ck_assert_uint_eq(UA_atomic_load(&globalInterceptedMdnsMessages), sendsAfterFirstRemove);
    ck_assert_uint_eq(countServersOnNetworkByName(server, "RemoteStableServer"), 0);
    ck_assert_uint_eq(countServersOnNetwork(server), initialEntries);
}
END_TEST

START_TEST(PublicApiIgnoresInvalidReceiveRecords) {
    size_t initialEntries = countServersOnNetwork(serverLds);
    UA_ByteString wrongDomainPacket = UA_BYTESTRING_NULL;
    UA_ByteString wrongTypePacket = UA_BYTESTRING_NULL;
    UA_ByteString wrongClassPacket = UA_BYTESTRING_NULL;

    buildInjectedTxtPacketWithClass("ignored._http._tcp.local.", "/", "NA",
                                    QCLASS_IN, 600, &wrongDomainPacket);
    buildInjectedARecordPacket("IgnoredType-remote._opcua-tcp._tcp.local.", QCLASS_IN,
                               600, &wrongTypePacket);
    buildInjectedTxtPacketWithClass("IgnoredClass-remote._opcua-tcp._tcp.local.", "/",
                                    "NA", 3, 600, &wrongClassPacket);

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &wrongDomainPacket);
    injectMdnsPacket(testUdpCmLds, &wrongTypePacket);
    injectMdnsPacket(testUdpCmLds, &wrongClassPacket);

    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);
    ck_assert_uint_eq(countServersOnNetwork(serverLds), initialEntries);

    UA_ByteString_clear(&wrongDomainPacket);
    UA_ByteString_clear(&wrongTypePacket);
    UA_ByteString_clear(&wrongClassPacket);
}
END_TEST

START_TEST(DisabledNetworkRemovalReleasesLock) {
    UA_Server *local = UA_Server_newForUnitTest();
    UA_Server_getConfig(local)->serversOnNetworkEnabled = false;
    ck_assert_uint_eq(UA_Server_deregisterServerOnNetwork(local, UA_STRING("missing")),
                      UA_STATUSCODE_BADNOTIMPLEMENTED);
#if UA_MULTITHREADING >= 100
    unsigned count = local->serviceMutex.count;
    /* Release a leaked recursive lock so the regression itself can clean up. */
    if(count)
        unlockServer(local);
    UA_Server_delete(local);
    ck_assert_uint_eq(count, 0);
#else
    UA_Server_delete(local);
#endif
}
END_TEST

/* Two PTR questions (261 and 217 bytes) followed by an AAAA answer whose
 * name and rdlength are both empty, so the record's fixed 16-byte address
 * field begins at offset 501 of this 511-byte datagram -- past the end of
 * any buffer sized to exactly the received length. */
static const unsigned char truncatedAaaaRecordPacket[] = {
    0x12, 0x34, 0x84, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x3f, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x3f, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x3f, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x3f, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41, 0x41,
    0x41, 0x41, 0x41, 0x41, 0x00, 0x00, 0x0c, 0x00, 0x01, 0x34, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x34, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x34, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x34, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42,
    0x42, 0x42, 0x42, 0x42, 0x42, 0x00, 0x00, 0x0c, 0x00, 0x01, 0x00, 0x00,
    0x1c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xcc, 0xcc, 0xcc,
    0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc
};

START_TEST(PublicApiIgnoresRecordWithTruncatedAddressField) {
    size_t initialEntries = countServersOnNetwork(serverLds);
    UA_ByteString packet;
    packet.length = sizeof(truncatedAaaaRecordPacket);
    packet.data = (UA_Byte*)(uintptr_t)truncatedAaaaRecordPacket;

    resetDiscoveryCounters();
    injectMdnsPacket(testUdpCmLds, &packet);

    ck_assert_uint_eq(discoveryCounters.serverOnNetworkCalls, 0);
    ck_assert_uint_eq(countServersOnNetwork(serverLds), initialEntries);

    /* The server must keep processing subsequent (well-formed) records
     * normally afterwards. */
    UA_ByteString followupPacket = UA_BYTESTRING_NULL;
    buildInjectedARecordPacket("AfterTruncated-remote._opcua-tcp._tcp.local.",
                               QCLASS_IN, 600, &followupPacket);
    injectMdnsPacket(testUdpCmLds, &followupPacket);
    ck_assert_uint_eq(countServersOnNetwork(serverLds), initialEntries);
    UA_ByteString_clear(&followupPacket);
}
END_TEST

#endif /* UA_ENABLE_DRIVER_MDNS_MDNSD */

static Suite *
testSuite_DiscoveryMdnsd(void) {
    Suite *s = suite_create(MDNS_DRIVER_SUITE_NAME);

    addDriverInterfaceTests(s);

#if defined(UA_ENABLE_DRIVER_MDNS_MDNSD)
    TCase *regressions = tcase_create("Discovery lock regression");
    tcase_add_test(regressions, DisabledNetworkRemovalReleasesLock);
    suite_add_tcase(s, regressions);
    TCase *tc = tcase_create("Send path scaffolding");
    tcase_add_unchecked_fixture(tc, setup_server, teardown_server);
    tcase_add_test(tc, MdnsStartupOpensAndUsesSendConnections);
    tcase_add_test(tc, MdnsShortDatagramUsesParserSizedBuffer);
    tcase_add_test(tc, MdnsAnnouncesRegisteredRecordWithDefaultTtl);
    tcase_add_test(tc, MdnsSrvTargetContainsLocalDomainOnce);
    tcase_add_test(tc, MdnsShutdownSendsSelfGoodbyeAndDrainsQueue);
    tcase_add_test(tc, MdnsRestartAnnouncesLocalEntriesAgain);
    tcase_add_test(tc, MdnsRestartExpiresReceivedEntries);
    tcase_add_test(tc, MdnsUpdateOnlineOfflineTriggersSendPath);
    tcase_add_test(tc, MdnsUpdateOnlineOfflineIsIdempotent);
    tcase_add_test(tc, PublicApiRegisterDeregisterServerOnNetworkTriggersMdnsSendPath);
    tcase_add_test(tc, MdnsUpdateWithoutAnnounceRetractsRecord);
    suite_add_tcase(s, tc);

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
    TCase *tc_real_udp = tcase_create("Real UDP integration");
    tcase_add_checked_fixture(tc_real_udp, setupRealUdpMdnsServers,
                             teardownRealUdpMdnsServers);
    tcase_add_test(tc_real_udp, MdnsAnnouncementTraversesRealUdpMulticastLoopback);
    suite_add_tcase(s, tc_real_udp);
#endif

    TCase *tc_query = tcase_create("Query behavior");
    tcase_add_test(tc_query, MdnsQueryPresenceSendsStartupPtrQuery);
    tcase_add_test(tc_query, MdnsQueryDetailsSendsSrvTxtQueriesForPtr);
    tcase_add_test(tc_query, MdnsQueryDetailsSendsTxtQueryForSrvOnly);
    tcase_add_test(tc_query, MdnsQueryDetailsSendsSrvQueryForTxtOnly);
    tcase_add_test(tc_query, MdnsListenOnlyStartsWithoutSendConnection);
    suite_add_tcase(s, tc_query);

    TCase *tc_send_conns = tcase_create("Send connection management");
    tcase_add_test(tc_send_conns, MdnsConfiguredInterfaceOpensSingleSendConnection);
    tcase_add_test(tc_send_conns, MdnsInterfaceSendOpenFailureFallsBackToDefault);
    tcase_add_test(tc_send_conns, MdnsSendOpenFailureStopsDriver);
    tcase_add_test(tc_send_conns,
                   MdnsRepeatedEstablishedDoesNotDuplicateSendConnection);
    tcase_add_test(tc_send_conns, MdnsClosedSendConnectionsAreReopened);
    suite_add_tcase(s, tc_send_conns);

    TCase *tc_config = tcase_create("Driver config mirroring");
    /* DISABLED: hangs after returning. See git log.
    tcase_add_test(tc_config, MdnsDriverParamCopiessettingsOnStartup);
    */
    (void)tc_config;
    suite_add_tcase(s, tc_config);

    TCase *tc_public_api_core = tcase_create("Public discovery API core");
    tcase_add_test(tc_public_api_core,
                   PublicApiFindServersOnNetworkAppliesLimitAfterCapabilityFilter);
    suite_add_tcase(s, tc_public_api_core);

    /* Fresh servers for every test. A registration that a failed test leaves
     * at the LDS must not satisfy the next test. */
    TCase *tc_integration = tcase_create("Public discovery API integration");
    tcase_add_checked_fixture(tc_integration,
                              setup_public_api_servers,
                              teardown_public_api_servers);
    tcase_add_test(tc_integration, PublicApiRegisterDeregisterCallback);
    tcase_add_test(tc_integration, PublicApiDeregisterDiscoveryKeepsLocalMdnsRecord);
    tcase_add_test(tc_integration, PublicApiRegisterDeregisterTriggersLdsMdnsSendPath);
    tcase_add_test(tc_integration, PublicApiRegisterWithoutAnnounceIsNotAnnounced);
    tcase_add_test(tc_integration, PublicApiFindServersOnNetworkListsRegisteredServers);
    suite_add_tcase(s, tc_integration);

    tc_integration = tcase_create("Injected discovery messages");
    tcase_add_unchecked_fixture(tc_integration, setup_public_api_servers,
                                teardown_public_api_servers);
    tcase_add_test(tc_integration, PublicApiInjectedPtrIsIgnoredWithoutDetails);
    tcase_add_test(tc_integration,
                   PublicApiInjectedPtrDoesNotEmitQueryWhenDetailsArrive);
    tcase_add_test(tc_integration,
                   PublicApiInjectedPtrIgnoredWhenFollowedByGoodbye);
    tcase_add_test(tc_integration, PublicApiSelfAnnounceIsIgnored);
    tcase_add_test(tc_integration, PublicApiRepeatedAnnounceTriggersCallbackAgain);
    tcase_add_test(tc_integration, PublicApiInjectedRepeatedSrvKeepsDiscoveryUrl);
    tcase_add_test(tc_integration, PublicApiInjectedRepeatedSrvKeepsPath);
    tcase_add_test(tc_integration, PublicApiInjectedRepeatedTxtKeepsPath);
    tcase_add_test(tc_integration,
                   PublicApiInjectedRepeatedAnnounceKeepsDiscoveryUrl);
    tcase_add_test(tc_integration,
                   PublicApiInjectedSrvPortChangeReplacesDiscoveryUrl);
    tcase_add_test(tc_integration,
                   PublicApiInjectedTxtThenSrvTriggersAnnounceCallback);
    tcase_add_test(tc_integration,
                   PublicApiInjectedSrvThenTxtUpdatesCallbackState);
    tcase_add_test(tc_integration, PublicApiInjectedTtlZeroRemovesRemoteServer);
    tcase_add_test(tc_integration, PublicApiInjectedRemoteServerIsNotMirroredBackOut);
    tcase_add_test(tc_integration, PublicApiAnnounceTakesOverReceivedEntry);
    tcase_add_test(tc_integration, PublicApiIgnoresInvalidReceiveRecords);
    tcase_add_test(tc_integration, PublicApiIgnoresRecordWithTruncatedAddressField);
    suite_add_tcase(s, tc_integration);
#endif

    return s;
}

int
main(void) {
    Suite *s = testSuite_DiscoveryMdnsd();
    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
#if defined(UA_ENABLE_DRIVER_MDNS_MDNSD)
    UA_StatusCode callbackStatus =
        (UA_StatusCode)UA_atomic_load(&workerCallbackStatus);
    if(callbackStatus != UA_STATUSCODE_GOOD) {
        fprintf(stderr, "mDNS worker callback failed with status 0x%08x\n",
                (unsigned)callbackStatus);
        number_failed++;
    }
#endif
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}

#else

int
main(void) {
    return EXIT_SUCCESS;
}

#endif
