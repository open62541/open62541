/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/eventloop.h>
#include <open62541/plugin/log_stdout.h>
#include "open62541/types.h"
#include "open62541/types_generated.h"

#include "testing_clock.h"
#include <time.h>
#include <stdlib.h>
#include <check.h>

#ifdef UA_ARCHITECTURE_WIN32
# define UA_TEST_EVENTLOOP_NEW UA_EventLoop_new_WIN32
# define UA_TEST_UDP_MANAGER_NEW UA_ConnectionManager_new_WIN32_UDP
#else
# define UA_TEST_EVENTLOOP_NEW UA_EventLoop_new_POSIX
# define UA_TEST_UDP_MANAGER_NEW UA_ConnectionManager_new_POSIX_UDP
#endif

#if defined(UA_ARCHITECTURE_LWIP)
#include <lwip/netif.h>
#include <lwip/tcpip.h>
/* The embedded resolver does not read the host's /etc/hosts. DNS candidate
 * behavior is covered separately; these tests exercise UDP sockets. */
#define TEST_HOST "127.0.0.1"
#else
#define TEST_HOST "localhost"
#endif

static UA_EventLoop *el;
static UA_ConnectionManager *cm;
static UA_EventLoop *elListener;
static UA_ConnectionManager *cmListener;
static UA_EventLoop *elTalker;
static UA_ConnectionManager *cmTalker;
static char *testMsg = "open62541";
static uintptr_t clientId;
static UA_Boolean received;

typedef struct TestContext {
    unsigned connCount;
} TestContext;

static void setupEL(void) {
#if defined(UA_ARCHITECTURE_LWIP)
    el = UA_EventLoop_new_LWIP(UA_Log_Stdout, NULL);
    cm = UA_ConnectionManager_new_LWIP_UDP(UA_STRING("udpCM"));
    el->registerEventSource(el, &cm->eventSource);
#elif defined(UA_ARCHITECTURE_POSIX) || defined(UA_ARCHITECTURE_WIN32)
    el = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    cm = UA_TEST_UDP_MANAGER_NEW(UA_STRING("udpCM"));
    el->registerEventSource(el, &cm->eventSource);
#else
#error Add other EventLoop implementations here
#endif
}

static void setupELTalkerAndListener(void) {
#if defined(UA_ARCHITECTURE_LWIP)
    elListener = UA_EventLoop_new_LWIP(UA_Log_Stdout, NULL);
    cmListener = UA_ConnectionManager_new_LWIP_UDP(UA_STRING("udpCM"));
    elListener->registerEventSource(elListener, &cmListener->eventSource);

    elTalker = UA_EventLoop_new_LWIP(UA_Log_Stdout, NULL);
    cmTalker = UA_ConnectionManager_new_LWIP_UDP(UA_STRING("udpCM"));
    elTalker->registerEventSource(elTalker, &cmTalker->eventSource);
#elif defined(UA_ARCHITECTURE_POSIX) || defined(UA_ARCHITECTURE_WIN32)
    elListener = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    cmListener = UA_TEST_UDP_MANAGER_NEW(UA_STRING("udpCM"));
    elListener->registerEventSource(elListener, &cmListener->eventSource);

    elTalker = UA_TEST_EVENTLOOP_NEW(UA_Log_Stdout);
    cmTalker = UA_TEST_UDP_MANAGER_NEW(UA_STRING("udpCM"));
    elTalker->registerEventSource(elTalker, &cmTalker->eventSource);
#else
#error Add other EventLoop implementations here
#endif
}

static void
connectionCallback(UA_ConnectionManager *cm, uintptr_t connectionId,
                   void *application, void **connectionContext,
                   UA_ConnectionState status,
                   const UA_KeyValueMap *params,
                   UA_ByteString msg) {
    TestContext *ctx = (TestContext*) *connectionContext;
    if(status == UA_CONNECTIONSTATE_CLOSING) {
        UA_LOG_DEBUG(UA_Log_Stdout, UA_LOGCATEGORY_APPLICATION,
                     "Closing connection %u", (unsigned)connectionId);
    } else {
        if(msg.length == 0) {
            UA_LOG_DEBUG(UA_Log_Stdout, UA_LOGCATEGORY_APPLICATION,
                         "Opening connection %u", (unsigned)connectionId);
        } else {
            UA_LOG_DEBUG(UA_Log_Stdout, UA_LOGCATEGORY_APPLICATION,
                         "Received a message of length %u", (unsigned)msg.length);
        }
    }

    if(msg.length == 0 && status == UA_CONNECTIONSTATE_ESTABLISHED) {
        ctx->connCount++;
        clientId = connectionId;

        /* The remote-hostname is set during the first callback */
        if(!UA_KeyValueMap_isEmpty(params)) {
            const void *hn =
                UA_KeyValueMap_getScalar(params,
                                         UA_QUALIFIEDNAME(0, "remote-hostname"),
                                         &UA_TYPES[UA_TYPES_STRING]);
            ck_assert(hn != NULL);
        }
    }

    if(status == UA_CONNECTIONSTATE_CLOSING)
        ctx->connCount--;

    if(msg.length > 0) {
        UA_ByteString rcv = UA_BYTESTRING(testMsg);
        ck_assert(UA_String_equal(&msg, &rcv));
        received = true;
    }
}

START_TEST(listenUDP) {
    setupEL();
    el->start(el);

    TestContext testContext = {0};

    UA_Boolean listen = true;
    UA_UInt16 port = 4840;

    UA_KeyValuePair params[2];
    UA_KeyValueMap paramsMap = {2, params};
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);

    cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);

    ck_assert(testContext.connCount > 0);

    for(size_t i = 0; i < 10; i++) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }

    /* Stop the EventLoop */
    int max_stop_iteration_count = 1000;
    int iteration = 0;
    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED &&
          iteration < max_stop_iteration_count) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
        iteration++;
    }
    el->free(el);
    el = NULL;

    ck_assert_uint_eq(testContext.connCount, 0);
} END_TEST

START_TEST(listenUDPAddressArrayUsesPerElementLength) {
    setupEL();
    el->start(el);

    UA_UInt16 port = 0;
    UA_Boolean listen = true;
    UA_Boolean validate = true;
    char tooLong[600];
    char shortAddressBacking[600] = "127.0.0.1";
    memset(tooLong, 'A', sizeof(tooLong));
    UA_String addresses[2] = {
        {sizeof(tooLong), (UA_Byte*)tooLong},
        {strlen(shortAddressBacking), (UA_Byte*)shortAddressBacking}
    };

    UA_KeyValuePair params[4];
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[2].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&params[2].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[3].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setArray(&params[3].value, addresses, 2,
                        &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap paramsMap = {4, params};
    TestContext testContext = {0};

    UA_StatusCode retval =
        cm->openConnection(cm, &paramsMap, NULL, &testContext,
                           connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED)
        el->run(el, 1);
    el->free(el);
    el = NULL;
} END_TEST

/* A configured address array where one entry cannot be resolved must still open
 * a listener on the entries that can, and report success (like the TCP path).
 * Before the fix a failing entry aborted the whole call and the already-opened
 * listener was discarded.
 *
 * The bindable entry is listed first so the check is deterministic on both the
 * host resolver and the lwIP resolver used in CI: lwIP's getaddrinfo fails every
 * lookup that follows a failed one, so a leading unresolvable entry would also
 * break resolution of the valid entry. With the valid entry first, the listener
 * is established on a clean resolver and the trailing unresolvable entry must not
 * veto it. */
START_TEST(listenUDPArraySucceedsIfAnyAddressBinds) {
    setupEL();
    el->start(el);

    UA_UInt16 port = 0;
    UA_Boolean listen = true;
    UA_Boolean validate = true;
    UA_String addresses[2] = {
        UA_STRING_STATIC("127.0.0.1"),       /* binds */
        UA_STRING_STATIC("300.300.300.300")  /* does not resolve */
    };

    UA_KeyValuePair params[4];
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[2].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&params[2].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[3].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setArray(&params[3].value, addresses, 2, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap paramsMap = {4, params};
    TestContext testContext = {0};

    UA_StatusCode retval =
        cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED)
        el->run(el, 1);
    el->free(el);
    el = NULL;
} END_TEST

START_TEST(connectUDPValidationSucceeds) {
    setupEL();
    el->start(el);

    UA_UInt16 port = 30000;
    UA_Boolean validate = true;
    UA_Boolean listen = true;

    UA_KeyValuePair params[4];
    UA_KeyValueMap paramsMap = {4, params};

    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);

    UA_String hostname = UA_STRING("127.0.0.1");
    params[1].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setArray(&params[1].value, &hostname, 1, &UA_TYPES[UA_TYPES_STRING]);

    params[2].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&params[2].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);

    params[3].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[3].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);

    TestContext testContext;
    testContext.connCount = 0;

    UA_StatusCode retval =
        cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* Open a client connection */
    clientId = 0;
    listen = false;
    UA_String targetHost = UA_STRING(TEST_HOST);
    UA_Variant_setScalar(&params[1].value, &targetHost, &UA_TYPES[UA_TYPES_STRING]);

    retval = cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED) {
        el->run(el, 100);
    }
    el->free(el);
    el = NULL;
}
END_TEST

START_TEST(connectUDPValidationFails) {
    setupEL();
    el->start(el);

    UA_UInt16 port = 30000;
    UA_Boolean validate = true;

    UA_KeyValuePair params[3];
    UA_KeyValueMap paramsMap = {3, params};

    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);

    UA_String hostname = UA_STRING("300.300.300.300");
    params[1].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setArray(&params[1].value, &hostname, 1, &UA_TYPES[UA_TYPES_STRING]);

    params[2].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&params[2].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);

    TestContext testContext;
    testContext.connCount = 0;

    UA_StatusCode retval =
        cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCONNECTIONREJECTED);

    /* Open a client connection */
    clientId = 0;
    UA_String targetHost = UA_STRING("localho");
    UA_Variant_setScalar(&params[1].value, &targetHost, &UA_TYPES[UA_TYPES_STRING]);

    retval = cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_BADCONNECTIONREJECTED);

    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED) {
        el->run(el, 100);
    }
    el->free(el);
    el = NULL;
}
END_TEST

#if defined(UA_ARCHITECTURE_LWIP)
static UA_StatusCode
validateMulticastInterfaceWithLength(const char *interfaceName,
                                     size_t interfaceNameLength) {
    UA_UInt16 port = 4840;
    UA_Boolean validate = true;
    UA_String address = UA_STRING("224.0.0.22");
    UA_String networkInterface = {interfaceNameLength,
                                  (UA_Byte*)(uintptr_t)interfaceName};

    UA_KeyValuePair params[4];
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&params[1].value, &address, &UA_TYPES[UA_TYPES_STRING]);
    params[2].key = UA_QUALIFIEDNAME(0, "interface");
    UA_Variant_setScalar(&params[2].value, &networkInterface, &UA_TYPES[UA_TYPES_STRING]);
    params[3].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&params[3].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap paramsMap = {4, params};
    TestContext testContext = {0};

    return cm->openConnection(cm, &paramsMap, NULL, &testContext,
                              connectionCallback);
}

static UA_StatusCode
validateMulticastInterface(const char *interfaceName) {
    return validateMulticastInterfaceWithLength(interfaceName,
                                                strlen(interfaceName));
}

START_TEST(connectUDPMulticastInterfaceName) {
    setupEL();
    ck_assert(el != NULL);
    ck_assert(cm != NULL);
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);

    char interfaceName[NETIF_NAMESIZE];
    char *result = NULL;
    LOCK_TCPIP_CORE();
    if(netif_default)
        result = netif_index_to_name(netif_get_index(netif_default),
                                     interfaceName);
    UNLOCK_TCPIP_CORE();
    ck_assert(result == interfaceName);

    ck_assert_uint_eq(validateMulticastInterface(interfaceName),
                      UA_STATUSCODE_GOOD);

    char incompleteName[3] = {interfaceName[0], interfaceName[1], '\0'};
    ck_assert_uint_eq(validateMulticastInterface(incompleteName),
                      UA_STATUSCODE_BADINTERNALERROR);
    ck_assert_uint_eq(validateMulticastInterface(""),
                      UA_STATUSCODE_BADINTERNALERROR);

    char oversizedInterface[256];
    memset(oversizedInterface, 'A', sizeof(oversizedInterface));
    ck_assert_uint_eq(validateMulticastInterfaceWithLength(
                          oversizedInterface, sizeof(oversizedInterface)),
                      UA_STATUSCODE_BADINTERNALERROR);

    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED)
        el->run(el, 1);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
    el = NULL;
    cm = NULL;
} END_TEST
#endif

START_TEST(connectUDPRejectsOversizedMulticastInterface) {
    setupEL();
    el->start(el);

    UA_UInt16 port = 30000;
    UA_Boolean validate = true;
    UA_String address = UA_STRING("224.0.0.22");
    char interfaceData[256];
    memset(interfaceData, 'A', sizeof(interfaceData));
    UA_String networkInterface = {sizeof(interfaceData), (UA_Byte*)interfaceData};

    UA_KeyValuePair params[4];
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&params[1].value, &address, &UA_TYPES[UA_TYPES_STRING]);
    params[2].key = UA_QUALIFIEDNAME(0, "interface");
    UA_Variant_setScalar(&params[2].value, &networkInterface, &UA_TYPES[UA_TYPES_STRING]);
    params[3].key = UA_QUALIFIEDNAME(0, "validate");
    UA_Variant_setScalar(&params[3].value, &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap paramsMap = {4, params};
    TestContext testContext = {0};

    UA_StatusCode retval =
        cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_ne(retval, UA_STATUSCODE_GOOD);

    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED)
        el->run(el, 100);
    el->free(el);
    el = NULL;
}
END_TEST

START_TEST(connectUDP) {
    setupEL();
    el->start(el);

    UA_UInt16 port = 30000;
    UA_Boolean listen = true;
    UA_String targetHost = UA_STRING(TEST_HOST);

    UA_KeyValuePair params[3];
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    params[2].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&params[2].value, &targetHost, &UA_TYPES[UA_TYPES_STRING]);

    UA_KeyValueMap paramsMap = {2, params}; /* hide the third parameter */
    TestContext testContext;
    testContext.connCount = 0;

    UA_StatusCode retval =
        cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    size_t listenSockets = testContext.connCount;

    /* Open a client connection */
    listen = false;
    paramsMap.mapSize = 3;
    retval = cm->openConnection(cm, &paramsMap, NULL, &testContext, connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert(clientId != 0);
    ck_assert_uint_eq(testContext.connCount, listenSockets + 1);

    /* Send a message from the client */
    received = false;
    UA_ByteString snd;
    retval = cm->allocNetworkBuffer(cm, clientId, &snd, strlen(testMsg));
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    memcpy(snd.data, testMsg, strlen(testMsg));
    retval = cm->sendWithConnection(cm, clientId, &UA_KEYVALUEMAP_NULL, &snd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert(received);

    /* Close the connection */
    retval = cm->closeConnection(cm, clientId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(testContext.connCount, listenSockets + 1);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert_uint_eq(testContext.connCount, listenSockets);

    /* Stop the EventLoop */
    int max_stop_iteration_count = 10;
    int iteration = 0;
    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED &&
          iteration < max_stop_iteration_count) {
        UA_DateTime next = el->run(el, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
        iteration++;
    }
    ck_assert(el->state == UA_EVENTLOOPSTATE_STOPPED);
    el->free(el);
    el = NULL;
} END_TEST

START_TEST(udpTalkerAndListener) {
    /* create listener eventloop */
    setupELTalkerAndListener();
    elListener->start(elListener);
    elTalker->start(elTalker);

    /* Open a listener connection */
    UA_UInt16 port = 30000;
    UA_Boolean listen = true;

    UA_KeyValuePair params[3];
    UA_KeyValueMap paramsMap = {2, params}; /* Hide some parameters */
    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);

    TestContext testContext;
    testContext.connCount = 0;

    UA_StatusCode retval =
        cmListener->openConnection(cmListener, &paramsMap, NULL, &testContext,
                                   connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    size_t listenSockets = testContext.connCount;

    /* Open a talker connection */
    clientId = 0;
    listen = false;

    UA_String targetHost = UA_STRING(TEST_HOST);
    params[2].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&params[2].value, &targetHost, &UA_TYPES[UA_TYPES_STRING]);
    paramsMap.mapSize = 3;

    retval = cmTalker->openConnection(cmTalker, &paramsMap, NULL, &testContext,
                                      connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* The talker el should receive a signal "ready to be written on" */
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = elTalker->run(elTalker, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert_uint_ne(clientId, 0);
    ck_assert_uint_eq(testContext.connCount, listenSockets + 1);

    /* Send a message from the talker */
    received = false;
    UA_ByteString snd;
    retval = cmTalker->allocNetworkBuffer(cmTalker, clientId, &snd, strlen(testMsg));
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    memcpy(snd.data, testMsg, strlen(testMsg));
    retval = cmTalker->sendWithConnection(cmTalker, clientId, &UA_KEYVALUEMAP_NULL, &snd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = elListener->run(elListener, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert(received);

    /* Close the connection */
    retval = cmTalker->closeConnection(cmTalker, clientId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(testContext.connCount, listenSockets + 1);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = elTalker->run(elTalker, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert_uint_eq(testContext.connCount, listenSockets);

    /* Stop the Talker EventLoop */
    int max_stop_iteration_count = 10;
    int iteration = 0;
    elTalker->stop(elTalker);
    while(elTalker->state != UA_EVENTLOOPSTATE_STOPPED &&
          iteration < max_stop_iteration_count) {
        UA_DateTime next = elTalker->run(elTalker, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
        iteration++;
    }
    ck_assert_int_eq(elTalker->state, UA_EVENTLOOPSTATE_STOPPED);
    elTalker->free(elTalker);
    elTalker = NULL;

    /* Stop the Listener EventLoop */
    max_stop_iteration_count = 10;
    iteration = 0;
    elListener->stop(elListener);
    while(elListener->state != UA_EVENTLOOPSTATE_STOPPED &&
          iteration < max_stop_iteration_count) {
        UA_DateTime next = elListener->run(elListener, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
        iteration++;
    }
    ck_assert(elListener->state == UA_EVENTLOOPSTATE_STOPPED);
    elListener->free(elListener);
    elListener = NULL;

    ck_assert_uint_eq(testContext.connCount, 0);
} END_TEST

START_TEST(udpTalkerAndListenerDifferentDestination) {
    /* create listener eventloop */
    setupELTalkerAndListener();
    elListener->start(elListener);
    elTalker->start(elTalker);

    /* Open a listener connection */
    UA_UInt16 port = 30000;
    UA_Boolean listen = true;

    UA_KeyValuePair params[3];
    UA_KeyValueMap paramsMap = {2, params}; /* hide some parameters */

    params[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&params[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen");
    UA_Variant_setScalar(&params[1].value, &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);

    TestContext testContext;
    testContext.connCount = 0;

    UA_StatusCode retval =
        cmListener->openConnection(cmListener, &paramsMap, NULL, &testContext,
                                   connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    size_t listenSockets = testContext.connCount;

    /* Open a talker connection */
    clientId = 0;
    listen = false;

    UA_String connectionTargetHost = UA_STRING(TEST_HOST);
    params[2].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&params[2].value, &connectionTargetHost, &UA_TYPES[UA_TYPES_STRING]);
    paramsMap.mapSize = 3;

    retval = cmTalker->openConnection(cmTalker, &paramsMap, NULL, &testContext,
                                      connectionCallback);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);

    /* The talker el should receive a signal "ready to be written on" */
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = elTalker->run(elTalker, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert_uint_ne(clientId, 0);
    ck_assert_uint_eq(testContext.connCount, listenSockets + 1);

    /* Send a message from the talker */
    received = false;
    UA_ByteString snd;
    retval = cmTalker->allocNetworkBuffer(cmTalker, clientId, &snd, strlen(testMsg));
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    memcpy(snd.data, testMsg, strlen(testMsg));

    UA_KeyValuePair sendParams[2];
    UA_String sendTargetHost = UA_STRING("127.0.0.1");
    sendParams[0].key = UA_QUALIFIEDNAME(0, "port");
    UA_Variant_setScalar(&sendParams[0].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    sendParams[1].key = UA_QUALIFIEDNAME(0, "address");
    UA_Variant_setScalar(&sendParams[1].value, &sendTargetHost, &UA_TYPES[UA_TYPES_STRING]);

    UA_KeyValueMap sendParamsMap;
    sendParamsMap.map = sendParams;
    sendParamsMap.mapSize = 2;

    retval = cmTalker->sendWithConnection(cmTalker, clientId, &sendParamsMap, &snd);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = elListener->run(elListener, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert(received);

    /* Close the connection */
    retval = cmTalker->closeConnection(cmTalker, clientId);
    ck_assert_uint_eq(retval, UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(testContext.connCount, listenSockets + 1);
    for(size_t i = 0; i < 2; i++) {
        UA_DateTime next = elTalker->run(elTalker, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
    }
    ck_assert_uint_eq(testContext.connCount, listenSockets);

    /* Stop the Talker EventLoop */
    int max_stop_iteration_count = 10;
    int iteration = 0;
    elTalker->stop(elTalker);
    while(elTalker->state != UA_EVENTLOOPSTATE_STOPPED &&
          iteration < max_stop_iteration_count) {
        UA_DateTime next = elTalker->run(elTalker, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
        iteration++;
    }
    ck_assert_int_eq(elTalker->state, UA_EVENTLOOPSTATE_STOPPED);
    elTalker->free(elTalker);
    elTalker = NULL;

    /* Stop the Listener EventLoop */
    max_stop_iteration_count = 10;
    iteration = 0;
    elListener->stop(elListener);
    while(elListener->state != UA_EVENTLOOPSTATE_STOPPED &&
          iteration < max_stop_iteration_count) {
        UA_DateTime next = elListener->run(elListener, 1);
        UA_fakeSleep((UA_UInt32)((next - UA_DateTime_now()) / UA_DATETIME_MSEC));
        iteration++;
    }
    ck_assert(elListener->state == UA_EVENTLOOPSTATE_STOPPED);
    elListener->free(elListener);
    elListener = NULL;

    ck_assert_uint_eq(testContext.connCount, 0);
} END_TEST

#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
#include "testing_loopback.h"

START_TEST(validationDoesNotBindOccupiedDestination) {
    int listener = socket(AF_INET, SOCK_DGRAM, 0);
    ck_assert_int_ge(listener, 0);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ck_assert_int_eq(bind(listener, (struct sockaddr*)&address, sizeof(address)), 0);
    socklen_t size = sizeof(address);
    ck_assert_int_eq(getsockname(listener, (struct sockaddr*)&address, &size), 0);
    UA_UInt16 port = ntohs(address.sin_port);
    UA_String host = UA_STRING("127.0.0.1");
    UA_Boolean enabled = true;
    setupEL();
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"), &port, &UA_TYPES[UA_TYPES_UINT16]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "address"), &host, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "listen"), &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "validate"), &enabled, &UA_TYPES[UA_TYPES_BOOLEAN]);
    TestContext context = {0};
    ck_assert_uint_eq(cm->openConnection(cm, &params, NULL, &context, connectionCallback), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(context.connCount, 0);
    UA_KeyValueMap_clear(&params);
    el->stop(el);
    while(el->state != UA_EVENTLOOPSTATE_STOPPED)
        ck_assert_uint_eq(el->run(el, 1), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->state, UA_EVENTLOOPSTATE_STOPPED);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
    el = NULL;
    ck_assert_int_eq(close(listener), 0);
} END_TEST

/* With a dynamic port (port 0), sockets are assigned ports by the kernel. These
 * should be equal for IPv4 and IPv6 sockets of the same hostname, otherwise
 * listen-address/listen-port pairs are ambiguous. Different hostnames get their
 * own port. */

#define MAX_DYNAMIC_LISTENERS 8

typedef struct {
    size_t count;
    uintptr_t ids[MAX_DYNAMIC_LISTENERS];
    UA_Byte received;
} DynamicListeners;

static void
dynamicListenerCallback(UA_ConnectionManager *manager, uintptr_t id,
                        void *application, void **context,
                        UA_ConnectionState state, const UA_KeyValueMap *params,
                        UA_ByteString msg) {
    (void)manager; (void)context; (void)params;
    if(state != UA_CONNECTIONSTATE_ESTABLISHED)
        return;
    DynamicListeners *listeners = (DynamicListeners*)application;
    if(msg.length == 1)
        listeners->received = msg.data[0];
    else if(msg.length == 0 && listeners->count < MAX_DYNAMIC_LISTENERS)
        listeners->ids[listeners->count++] = id;
}

static UA_UInt16
boundPort(uintptr_t fd) {
    struct sockaddr_storage address;
    memset(&address, 0, sizeof(address));
    socklen_t size = sizeof(address);
    ck_assert_int_eq(getsockname((int)fd, (struct sockaddr*)&address, &size), 0);
    if(address.ss_family == AF_INET6)
        return ntohs(((struct sockaddr_in6*)&address)->sin6_port);
    ck_assert_int_eq(address.ss_family, AF_INET);
    return ntohs(((struct sockaddr_in*)&address)->sin_port);
}

/* Open listen sockets with port 0. addresses == NULL listens on all
 * interfaces. */
static void
openDynamicListeners(const UA_String *addresses, size_t addressesSize,
                     DynamicListeners *listeners) {
    setupEL();
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);

    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_UInt16 port = 0;
    UA_Boolean listen = true;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"),
                             &port, &UA_TYPES[UA_TYPES_UINT16]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "listen"),
                             &listen, &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(addresses) {
        UA_Variant addressVariant;
        UA_Variant_setArray(&addressVariant, (void*)(uintptr_t)addresses,
                            addressesSize, &UA_TYPES[UA_TYPES_STRING]);
        UA_KeyValueMap_set(&params, UA_QUALIFIEDNAME(0, "address"),
                           &addressVariant);
    }

    memset(listeners, 0, sizeof(*listeners));
    ck_assert_uint_eq(cm->openConnection(cm, &params, listeners, NULL,
                                         dynamicListenerCallback),
                      UA_STATUSCODE_GOOD);
    UA_KeyValueMap_clear(&params);
    UA_LOG_INFO(UA_Log_Stdout, UA_LOGCATEGORY_APPLICATION,
                "%u listen sockets opened with port 0", (unsigned)listeners->count);
}

static void
closeDynamicListeners(void) {
    el->stop(el);
    for(unsigned i = 0; i < 100 && el->state != UA_EVENTLOOPSTATE_STOPPED; ++i)
        el->run(el, 1);
    ck_assert_uint_eq(el->state, UA_EVENTLOOPSTATE_STOPPED);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
    el = NULL;
}

/* A UDP connect alone does not establish that a receiver exists. */
static void
checkLoopbackDatagram(DynamicListeners *listeners, int family, UA_UInt16 port) {
    int fd = connectLoopback(family, SOCK_DGRAM, port);
    if(fd < 0)
        return;
    UA_Byte marker = (family == AF_INET6) ? 6 : 4;
    ck_assert_int_eq(send(fd, &marker, sizeof(marker), 0), 1);
    ck_assert_int_eq(close(fd), 0);
    for(unsigned i = 0; i < 100 && listeners->received != marker; i++)
        el->run(el, 1);
    ck_assert_msg(listeners->received == marker,
                  "No IPv%u datagram received on port %u", (unsigned)marker,
                  (unsigned)port);
}

START_TEST(listenUDPDynamicPortAllInterfacesSharesPort) {
    DynamicListeners listeners;
    openDynamicListeners(NULL, 0, &listeners);

    ck_assert_uint_ge(listeners.count, 1);
    UA_UInt16 firstPort = boundPort(listeners.ids[0]);
    ck_assert_uint_ne(firstPort, 0);
    for(size_t i = 1; i < listeners.count; i++)
        ck_assert_uint_eq(boundPort(listeners.ids[i]), firstPort);

    checkLoopbackDatagram(&listeners, AF_INET, firstPort);
    checkLoopbackDatagram(&listeners, AF_INET6, firstPort);

    closeDynamicListeners();
} END_TEST

/* Every entry of the address list gets its own port. Use the same address twice:
 * If the port of the first entry was reused, it would be occupied for the second
 * entry and the listen socket would be missing. */
START_TEST(listenUDPDynamicPortAddressListSeparatePorts) {
    UA_String addresses[2] = {UA_STRING_STATIC("127.0.0.1"),
                              UA_STRING_STATIC("127.0.0.1")};
    DynamicListeners listeners;
    openDynamicListeners(addresses, 2, &listeners);

    ck_assert_uint_eq(listeners.count, 2);
    UA_UInt16 firstPort = boundPort(listeners.ids[0]);
    UA_UInt16 secondPort = boundPort(listeners.ids[1]);
    ck_assert_uint_ne(firstPort, 0);
    ck_assert_uint_ne(secondPort, 0);
    ck_assert_uint_ne(firstPort, secondPort);

    closeDynamicListeners();
} END_TEST
#endif

int main(void) {
    Suite *s  = suite_create("Test UDP EventLoop");
    TCase *tc = tcase_create("test cases");
#if defined(UA_ARCHITECTURE_POSIX) && !defined(UA_ARCHITECTURE_LWIP)
    tcase_add_test(tc, validationDoesNotBindOccupiedDestination);
    tcase_add_test(tc, listenUDPDynamicPortAllInterfacesSharesPort);
    tcase_add_test(tc, listenUDPDynamicPortAddressListSeparatePorts);
#endif
    tcase_add_test(tc, listenUDP);
    tcase_add_test(tc, listenUDPAddressArrayUsesPerElementLength);
    tcase_add_test(tc, listenUDPArraySucceedsIfAnyAddressBinds);
    tcase_add_test(tc, connectUDP);
    tcase_add_test(tc, connectUDPValidationFails);
    tcase_add_test(tc, connectUDPRejectsOversizedMulticastInterface);
    tcase_add_test(tc, connectUDPValidationSucceeds);
#if defined(UA_ARCHITECTURE_LWIP)
    tcase_add_test(tc, connectUDPMulticastInterfaceName);
#endif
    tcase_add_test(tc, udpTalkerAndListener);
    tcase_add_test(tc, udpTalkerAndListenerDifferentDestination);
    suite_add_tcase(s, tc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all (sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);

    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
