/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "test_helpers.h"
#include <open62541/client_config_default.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/log.h>
#include <open62541/plugin/log_stdout.h>
#include <open62541/server_config_default.h>

#define TESTING_LOGLEVEL UA_LOGLEVEL_INFO

static void
testServerNotificationCallback(UA_Server *server,
                               UA_ApplicationNotificationType type,
                               const UA_KeyValueMap payload) {
}

UA_Server * UA_Server_newForUnitTest(void) {
    UA_ServerConfig sc;
    memset(&sc, 0, sizeof(UA_ServerConfig));
    sc.logging = UA_Log_Stdout_new(TESTING_LOGLEVEL);
    UA_ServerConfig_setMinimal(&sc, 4840, NULL);
    UA_Server *server = UA_Server_newWithConfig(&sc);
    if(!server)
        return NULL;
    UA_ServerConfig *config = UA_Server_getConfig(server);
    /* Manually set the eventloop clock to the fake clock */
    config->eventLoop->dateTime_now = UA_DateTime_now_fake;
    config->eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    config->tcpReuseAddr = true;
    return server;
}

UA_Server *
UA_Server_newForUnitTestWithSecurityPolicies(UA_UInt16 portNumber,
                                             const UA_ByteString *certificate,
                                             const UA_ByteString *privateKey,
                                             const UA_ByteString *trustList,
                                             size_t trustListSize,
                                             const UA_ByteString *issuerList,
                                             size_t issuerListSize,
                                             const UA_ByteString *revocationList,
                                             size_t revocationListSize) {
    UA_ServerConfig config;
    memset(&config, 0, sizeof(UA_ServerConfig));
    config.logging = UA_Log_Stdout_new(TESTING_LOGLEVEL);
#ifdef UA_ENABLE_ENCRYPTION
    UA_ServerConfig_setDefaultWithSecurityPolicies(&config, portNumber,
                                                   certificate, privateKey,
                                                   trustList, trustListSize,
                                                   issuerList, issuerListSize,
                                                   revocationList, revocationListSize);
#endif
    config.eventLoop->dateTime_now = UA_DateTime_now_fake;
    config.eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    config.tcpReuseAddr = true;
    config.globalNotificationCallback = testServerNotificationCallback;
    return UA_Server_newWithConfig(&config);
}

#if defined(__linux__) || defined(UA_ARCHITECTURE_WIN32)
UA_Server *
UA_Server_newForUnitTestWithSecurityPolicies_Filestore(UA_UInt16 portNumber,
                                                       const UA_ByteString *certificate,
                                                       const UA_ByteString *privateKey,
                                                       const UA_String storePath) {
    UA_ServerConfig config;
    memset(&config, 0, sizeof(UA_ServerConfig));
    config.logging = UA_Log_Stdout_new(TESTING_LOGLEVEL);
#ifdef UA_ENABLE_ENCRYPTION
    UA_ServerConfig_setDefaultWithFilestore(&config, portNumber,
                                            certificate, privateKey, storePath);
#endif
    config.eventLoop->dateTime_now = UA_DateTime_now_fake;
    config.eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    config.tcpReuseAddr = true;
    config.globalNotificationCallback = testServerNotificationCallback;
    return UA_Server_newWithConfig(&config);
}
#endif /* defined(__linux__) || defined(UA_ARCHITECTURE_WIN32) */

static void
testClientNotificationCallback(UA_Client *client,
                               UA_ApplicationNotificationType type,
                               const UA_KeyValueMap payload) {
}

static UA_Client *
newClientForUnitTest(UA_EventLoop *externalEventLoop) {
    UA_ClientConfig cc;
    memset(&cc, 0, sizeof(UA_ClientConfig));
    cc.logging = UA_Log_Stdout_new(TESTING_LOGLEVEL);
    cc.eventLoop = externalEventLoop;
    cc.externalEventLoop = (externalEventLoop != NULL);
    UA_ClientConfig_setDefault(&cc);
    UA_Client *client = UA_Client_newWithConfig(&cc);
    if(!client)
        return NULL;
    UA_ClientConfig *config = UA_Client_getConfig(client);
    if(!externalEventLoop) {
        config->eventLoop->dateTime_now = UA_DateTime_now_fake;
        config->eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    }
    config->tcpReuseAddr = true;

    /* Allow username/pw w/o encryption */
    config->allowNonePolicyPassword = true;

    /* Increase the timeouts (needed for valgrind CI tests) */
    config->timeout = 10 * 60 * 1000;

    config->globalNotificationCallback = testClientNotificationCallback;

    return client;
}

UA_Client *
UA_Client_newForUnitTest(void) {
    return newClientForUnitTest(NULL);
}

UA_Client *
UA_Client_newForUnitTestWithServer(UA_Server *server) {
    return newClientForUnitTest(UA_Server_getConfig(server)->eventLoop);
}

UA_StatusCode
UA_ClientConfig_newForUnitTestWithEncryption(UA_ClientConfig *config,
                                             const UA_ByteString certificate,
                                             const UA_ByteString privateKey) {
    memset(config, 0, sizeof(UA_ClientConfig));
    config->logging = UA_Log_Stdout_new(TESTING_LOGLEVEL);
#ifdef UA_ENABLE_ENCRYPTION
    UA_ClientConfig_setDefaultEncryption(config, certificate, privateKey,
                                         NULL, 0, NULL, 0);
#endif
    UA_CertificateGroup_AcceptAll(&config->certificateVerification);
    config->eventLoop->dateTime_now = UA_DateTime_now_fake;
    config->eventLoop->dateTime_nowMonotonic = UA_DateTime_now_fake;
    config->tcpReuseAddr = true;
    config->allowNonePolicyPassword = true;
    config->timeout = 10 * 60 * 1000; /* increased for valgrind CI */
    config->globalNotificationCallback = testClientNotificationCallback;
    return UA_STATUSCODE_GOOD;
}

#ifdef UA_ENABLE_MALLOC_SINGLETON
static UA_TEST_THREAD_LOCAL long liveAllocations;
static UA_TEST_THREAD_LOCAL void *(*savedMalloc)(size_t);
static UA_TEST_THREAD_LOCAL void *(*savedCalloc)(size_t, size_t);
static UA_TEST_THREAD_LOCAL void *(*savedRealloc)(void *, size_t);
static UA_TEST_THREAD_LOCAL void (*savedFree)(void *);

static void *
countMalloc(size_t size) {
    void *p = savedMalloc(size);
    if(p)
        liveAllocations++;
    return p;
}

static void *
countCalloc(size_t nelem, size_t elsize) {
    void *p = savedCalloc(nelem, elsize);
    if(p)
        liveAllocations++;
    return p;
}

static void *
countRealloc(void *ptr, size_t size) {
    UA_Boolean isNew = (ptr == NULL);
    void *p = savedRealloc(ptr, size);
    if(p && isNew)
        liveAllocations++;
    return p;
}

static void
countFree(void *ptr) {
    if(ptr)
        liveAllocations--;
    savedFree(ptr);
}

void
startCountingAllocations(void) {
    liveAllocations = 0;
    savedMalloc = UA_mallocSingleton;
    savedCalloc = UA_callocSingleton;
    savedRealloc = UA_reallocSingleton;
    savedFree = UA_freeSingleton;
    UA_mallocSingleton = countMalloc;
    UA_callocSingleton = countCalloc;
    UA_reallocSingleton = countRealloc;
    UA_freeSingleton = countFree;
}

long
stopCountingAllocations(void) {
    UA_mallocSingleton = savedMalloc;
    UA_callocSingleton = savedCalloc;
    UA_reallocSingleton = savedRealloc;
    UA_freeSingleton = savedFree;
    return liveAllocations;
}

#define MAX_TRACKED_BLOCKS 512
#define MAX_TRACKED_SECRETS 32
#define TRACKED_SECRET_LENGTH 12 /* The leading bytes identify a secret */

static UA_TEST_THREAD_LOCAL struct {
    UA_Byte *data;
    size_t size;
} trackedBlocks[MAX_TRACKED_BLOCKS];
static UA_TEST_THREAD_LOCAL UA_Byte
    trackedSecrets[MAX_TRACKED_SECRETS][TRACKED_SECRET_LENGTH];
static UA_TEST_THREAD_LOCAL size_t trackedSecretsSize;
static UA_TEST_THREAD_LOCAL size_t releasedSecrets;

static void
trackBlock(void *ptr, size_t size) {
    if(!ptr)
        return;
    for(size_t i = 0; i < MAX_TRACKED_BLOCKS; i++) {
        if(trackedBlocks[i].data)
            continue;
        trackedBlocks[i].data = (UA_Byte*)ptr;
        trackedBlocks[i].size = size;
        return;
    }
    releasedSecrets++; /* Too many blocks. Don't let the test pass. */
}

static UA_Boolean
containsSecret(const UA_Byte *data, size_t size) {
    for(size_t pos = 0; pos + TRACKED_SECRET_LENGTH <= size; pos++) {
        for(size_t i = 0; i < trackedSecretsSize; i++) {
            if(memcmp(&data[pos], trackedSecrets[i], TRACKED_SECRET_LENGTH) == 0)
                return true;
        }
    }
    return false;
}

static void
untrackBlock(void *ptr) {
    for(size_t i = 0; ptr && i < MAX_TRACKED_BLOCKS; i++) {
        if(trackedBlocks[i].data != ptr)
            continue;
        if(containsSecret(trackedBlocks[i].data, trackedBlocks[i].size))
            releasedSecrets++;
        trackedBlocks[i].data = NULL;
        return;
    }
}

static void *
trackMalloc(size_t size) {
    void *p = savedMalloc(size);
    trackBlock(p, size);
    return p;
}

static void *
trackCalloc(size_t nelem, size_t elsize) {
    void *p = savedCalloc(nelem, elsize);
    trackBlock(p, nelem * elsize);
    return p;
}

static void *
trackRealloc(void *ptr, size_t size) {
    untrackBlock(ptr);
    void *p = savedRealloc(ptr, size);
    trackBlock(p, size);
    return p;
}

static void
trackFree(void *ptr) {
    untrackBlock(ptr);
    savedFree(ptr);
}

void
startTrackingSecrets(void) {
    memset(trackedBlocks, 0, sizeof(trackedBlocks));
    trackedSecretsSize = 0;
    releasedSecrets = 0;
    savedMalloc = UA_mallocSingleton;
    savedCalloc = UA_callocSingleton;
    savedRealloc = UA_reallocSingleton;
    savedFree = UA_freeSingleton;
    UA_mallocSingleton = trackMalloc;
    UA_callocSingleton = trackCalloc;
    UA_reallocSingleton = trackRealloc;
    UA_freeSingleton = trackFree;
}

void
addTrackedSecret(const UA_Byte *secret, size_t length) {
    if(length < TRACKED_SECRET_LENGTH || trackedSecretsSize >= MAX_TRACKED_SECRETS) {
        releasedSecrets++; /* Cannot be tracked. Don't let the test pass. */
        return;
    }
    memcpy(trackedSecrets[trackedSecretsSize++], secret, TRACKED_SECRET_LENGTH);
}

size_t
stopTrackingSecrets(void) {
    UA_mallocSingleton = savedMalloc;
    UA_callocSingleton = savedCalloc;
    UA_reallocSingleton = savedRealloc;
    UA_freeSingleton = savedFree;
    return releasedSecrets;
}
#endif
