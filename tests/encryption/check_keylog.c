/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

#include <open62541/client_config_default.h>
#include <open62541/client_highlevel.h>
#include <open62541/plugin/certificategroup_default.h>
#include <open62541/plugin/keylog_file.h>
#include <open62541/server_config_default.h>

#include "client/ua_client_internal.h"

#include "certificates.h"
#include "test_helpers.h"
#include "thread_wrapper.h"

#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef UA_ARCHITECTURE_POSIX
# include <sys/stat.h>
#endif

#define KEYLOG_PATH "check_keylog.txt"
#define MAX_ENTRIES 16

typedef struct {
    UA_KeyLogEntry entries[MAX_ENTRIES];
    size_t size;
    UA_Boolean cleared;
} KeyRecord;

static UA_Server *server;
static UA_atomic(uintptr_t) running;
static THREAD_HANDLE server_thread;
static KeyRecord serverKeys;
static KeyRecord clientKeys;

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static void
recordKeys(void *context, const UA_KeyLogEntry *entry) {
    KeyRecord *record = (KeyRecord*)context;
    ck_assert_uint_lt(record->size, MAX_ENTRIES);
    UA_KeyLogEntry *copy = &record->entries[record->size++];
    *copy = *entry;
    ck_assert_uint_eq(UA_String_copy(&entry->securityPolicyUri,
                                     &copy->securityPolicyUri), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_ByteString_copy(&entry->encryptingKey, &copy->encryptingKey),
                      UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(UA_ByteString_copy(&entry->iv, &copy->iv), UA_STATUSCODE_GOOD);
}

static void
clearKeys(void *context) {
    KeyRecord *record = (KeyRecord*)context;
    ck_assert(!record->cleared); /* Exactly once */
    record->cleared = true;
}

static void
deleteRecord(KeyRecord *record) {
    for(size_t i = 0; i < record->size; i++) {
        UA_String_clear(&record->entries[i].securityPolicyUri);
        UA_ByteString_clear(&record->entries[i].encryptingKey);
        UA_ByteString_clear(&record->entries[i].iv);
    }
    memset(record, 0, sizeof(KeyRecord));
}

static void setup(void) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    server = UA_Server_newForUnitTestWithSecurityPolicies(4840, &certificate, &privateKey,
                                                          NULL, 0, NULL, 0, NULL, 0);
    ck_assert(server != NULL);
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_CertificateGroup_AcceptAll(&config->secureChannelPKI);
    UA_CertificateGroup_AcceptAll(&config->sessionPKI);
    UA_String_clear(&config->applicationDescription.applicationUri);
    config->applicationDescription.applicationUri =
        UA_STRING_ALLOC("urn:open62541.unconfigured.application");
    config->keyLog.context = &serverKeys;
    config->keyLog.log = recordKeys;
    config->keyLog.clear = clearKeys;

    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    UA_atomic_store(&running, true);
    THREAD_CREATE(server_thread, serverloop);
}

static void stopServer(void) {
    UA_atomic_store(&running, false);
    THREAD_JOIN(server_thread);
    UA_Server_run_shutdown(server);
    UA_Server_delete(server);
    server = NULL;
}

static void teardown(void) {
    if(server)
        stopServer();
    deleteRecord(&serverKeys);
    deleteRecord(&clientKeys);
}

static UA_Client *
connectClient(const char *policyUri, UA_MessageSecurityMode mode) {
    UA_ByteString certificate = {CERT_DER_LENGTH, CERT_DER_DATA};
    UA_ByteString privateKey = {KEY_DER_LENGTH, KEY_DER_DATA};
    UA_Client *client = UA_Client_newForUnitTest();
    ck_assert(client != NULL);
    UA_ClientConfig *cc = UA_Client_getConfig(client);
    ck_assert_uint_eq(UA_ClientConfig_setDefaultEncryption(cc, certificate, privateKey,
                                                           NULL, 0, NULL, 0),
                      UA_STATUSCODE_GOOD);
    UA_CertificateGroup_AcceptAll(&cc->certificateVerification);
    cc->securityMode = mode;
    cc->securityPolicyUri = UA_STRING_ALLOC(policyUri);
    cc->keyLog.context = &clientKeys;
    cc->keyLog.log = recordKeys;
    cc->keyLog.clear = clearKeys;
    ck_assert_uint_eq(UA_Client_connect(client, "opc.tcp://localhost:4840"),
                      UA_STATUSCODE_GOOD);
    return client;
}

static void
readState(UA_Client *client) {
    UA_Variant val;
    UA_Variant_init(&val);
    UA_NodeId nodeId = UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERSTATUS_STATE);
    ck_assert_uint_eq(UA_Client_readValueAttribute(client, nodeId, &val),
                      UA_STATUSCODE_GOOD);
    UA_Variant_clear(&val);
}

static const UA_KeyLogEntry *
findEntry(const KeyRecord *record, const UA_KeyLogEntry *entry) {
    for(size_t i = 0; i < record->size; i++) {
        const UA_KeyLogEntry *e = &record->entries[i];
        if(e->channelId == entry->channelId && e->tokenId == entry->tokenId &&
           e->fromClient == entry->fromClient)
            return e;
    }
    return NULL;
}

static const struct {
    const char *policyUri;
    size_t keyLength;
    size_t signatureSize;
} policies[] = {
    {UA_SECURITYPOLICY_URI_BASIC256SHA256, 32, 32},
    {UA_SECURITYPOLICY_URI_AES128_SHA256_RSAOAEP, 16, 32},
    {UA_SECURITYPOLICY_URI_AES256_SHA256_RSAPSS, 32, 32}
};

/* Both sides derive the keys independently. They have to agree on the key
 * material and on the direction for every SecurityToken. */
START_TEST(keylog_clientServerAgree) {
    UA_Client *client = connectClient(policies[_i].policyUri,
                                      UA_MESSAGESECURITYMODE_SIGNANDENCRYPT);
    readState(client);
    UA_UInt32 firstToken = client->channel.securityToken.tokenId;

    UA_fakeSleep((UA_UInt32)(client->channel.securityToken.revisedLifetime * 0.8));
    ck_assert_uint_eq(UA_Client_renewSecureChannel(client), UA_STATUSCODE_GOOD);
    while(client->channel.renewState == UA_SECURECHANNELRENEWSTATE_SENT)
        UA_Client_run_iterate(client, 1);
    readState(client);
    UA_UInt32 channelId = client->channel.securityToken.channelId;
    UA_UInt32 secondToken = client->channel.securityToken.tokenId;
    ck_assert_uint_ne(firstToken, secondToken);

    UA_Client_disconnect(client);
    UA_Client_delete(client);
    stopServer();
    ck_assert(clientKeys.cleared);
    ck_assert(serverKeys.cleared);

    /* Two tokens with two directions each */
    ck_assert_uint_eq(clientKeys.size, 4);
    ck_assert_uint_eq(serverKeys.size, 4);
    UA_String uri = UA_STRING((char*)(uintptr_t)policies[_i].policyUri);
    for(size_t i = 0; i < clientKeys.size; i++) {
        const UA_KeyLogEntry *ce = &clientKeys.entries[i];
        ck_assert_uint_eq(ce->channelId, channelId);
        ck_assert(ce->tokenId == firstToken || ce->tokenId == secondToken);
        ck_assert(UA_String_equal(&ce->securityPolicyUri, &uri));
        ck_assert_uint_eq(ce->encryptingKey.length, policies[_i].keyLength);
        ck_assert_uint_eq(ce->iv.length, 16);
        ck_assert_uint_eq(ce->signatureSize, policies[_i].signatureSize);

        const UA_KeyLogEntry *se = findEntry(&serverKeys, ce);
        ck_assert_ptr_ne(se, NULL);
        ck_assert(UA_ByteString_equal(&ce->encryptingKey, &se->encryptingKey));
        ck_assert(UA_ByteString_equal(&ce->iv, &se->iv));
        ck_assert_uint_eq(ce->signatureSize, se->signatureSize);

        /* No key is used twice */
        for(size_t j = 0; j < i; j++)
            ck_assert(!UA_ByteString_equal(&ce->encryptingKey,
                                           &clientKeys.entries[j].encryptingKey));
    }
} END_TEST

START_TEST(keylog_signOnly) {
    UA_Client *client = connectClient(UA_SECURITYPOLICY_URI_BASIC256SHA256,
                                      UA_MESSAGESECURITYMODE_SIGN);
    readState(client);
    UA_Client_disconnect(client);
    UA_Client_delete(client);
    stopServer();
    ck_assert_uint_eq(clientKeys.size, 0);
    ck_assert_uint_eq(serverKeys.size, 0);
} END_TEST

static void
assertFileContent(const char *expected) {
    char buf[2048];
    FILE *fp = fopen(KEYLOG_PATH, "rb");
    ck_assert_ptr_ne(fp, NULL);
    size_t len = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[len] = 0;
    ck_assert_str_eq(buf, expected);
}

START_TEST(keylog_fileFormat) {
    remove(KEYLOG_PATH);

    UA_Byte key[16] = {0x00, 0x01, 0x0a, 0xa0, 0xff, 0x7f, 0x80, 0x10,
                       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x42};
    UA_Byte iv[4] = {0xde, 0xad, 0xbe, 0xef};
    UA_KeyLogEntry entry;
    memset(&entry, 0, sizeof(entry));
    entry.channelId = 1;
    entry.tokenId = 4294967295;
    entry.fromClient = true;
    entry.encryptingKey.data = key;
    entry.encryptingKey.length = sizeof(key);
    entry.iv.data = iv;
    entry.iv.length = sizeof(iv);
    entry.signatureSize = 20;

    UA_KeyLog kl;
    memset(&kl, 0, sizeof(kl));
    ck_assert_uint_eq(UA_KeyLog_file(&kl, KEYLOG_PATH), UA_STATUSCODE_GOOD);
#ifdef UA_ARCHITECTURE_POSIX
    struct stat st;
    ck_assert_int_eq(stat(KEYLOG_PATH, &st), 0);
    ck_assert_uint_eq(st.st_mode & 0077, 0);
#endif

    /* Every entry is in the file before the callback returns */
#define CLIENT_LINES \
    "client_iv_1_4294967295: deadbeef\n" \
    "client_key_1_4294967295: 00010aa0ff7f80100000000000000042\n" \
    "client_siglen_1_4294967295: 20\n"
    kl.log(kl.context, &entry);
    assertFileContent(CLIENT_LINES);
    kl.clear(kl.context);

    /* An existing file is appended to */
    memset(&kl, 0, sizeof(kl));
    ck_assert_uint_eq(UA_KeyLog_file(&kl, KEYLOG_PATH), UA_STATUSCODE_GOOD);
    entry.fromClient = false;
    entry.tokenId = 2;
    kl.log(kl.context, &entry);
#define SERVER_LINES \
    "server_iv_1_2: deadbeef\n" \
    "server_key_1_2: 00010aa0ff7f80100000000000000042\n" \
    "server_siglen_1_2: 20\n"
    assertFileContent(CLIENT_LINES SERVER_LINES);

    /* Too long to be a key. Not written instead of truncated. */
    UA_Byte longKey[65] = {0};
    entry.encryptingKey.data = longKey;
    entry.encryptingKey.length = sizeof(longKey);
    kl.log(kl.context, &entry);
    assertFileContent(CLIENT_LINES SERVER_LINES);
    kl.clear(kl.context);

    remove(KEYLOG_PATH);
} END_TEST

START_TEST(keylog_fileErrors) {
    UA_KeyLog kl;
    memset(&kl, 0, sizeof(kl));
    ck_assert_uint_eq(UA_KeyLog_file(NULL, KEYLOG_PATH), UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_KeyLog_file(&kl, NULL), UA_STATUSCODE_BADINVALIDARGUMENT);
    ck_assert_uint_eq(UA_KeyLog_file(&kl, "does-not-exist/keys.txt"),
                      UA_STATUSCODE_BADINTERNALERROR);
    ck_assert(kl.log == NULL);
} END_TEST

#ifdef UA_ARCHITECTURE_POSIX
START_TEST(keylog_environment) {
    remove(KEYLOG_PATH);
    UA_ClientConfig cc;

    /* Not set */
    unsetenv("UA_KEYLOG_FILE");
    memset(&cc, 0, sizeof(cc));
    ck_assert_uint_eq(UA_ClientConfig_setDefault(&cc), UA_STATUSCODE_GOOD);
    ck_assert(cc.keyLog.log == NULL);
    UA_ClientConfig_clear(&cc);

    /* Client and server */
    setenv("UA_KEYLOG_FILE", KEYLOG_PATH, 1);
    memset(&cc, 0, sizeof(cc));
    ck_assert_uint_eq(UA_ClientConfig_setDefault(&cc), UA_STATUSCODE_GOOD);
    ck_assert(cc.keyLog.log != NULL);
    UA_ClientConfig_clear(&cc);
    ck_assert(cc.keyLog.log == NULL);

    UA_ServerConfig sc;
    memset(&sc, 0, sizeof(sc));
    ck_assert_uint_eq(UA_ServerConfig_setDefault(&sc), UA_STATUSCODE_GOOD);
    ck_assert(sc.keyLog.log != NULL);
    UA_ServerConfig_clear(&sc);
    ck_assert(sc.keyLog.log == NULL);

    /* A configured KeyLog is retained */
    memset(&cc, 0, sizeof(cc));
    cc.keyLog.context = &clientKeys;
    cc.keyLog.log = recordKeys;
    ck_assert_uint_eq(UA_ClientConfig_setDefault(&cc), UA_STATUSCODE_GOOD);
    ck_assert(cc.keyLog.log == recordKeys);
    UA_ClientConfig_clear(&cc);

    /* The client remains usable if the file cannot be opened */
    setenv("UA_KEYLOG_FILE", "does-not-exist/keys.txt", 1);
    memset(&cc, 0, sizeof(cc));
    ck_assert_uint_eq(UA_ClientConfig_setDefault(&cc), UA_STATUSCODE_GOOD);
    ck_assert(cc.keyLog.log == NULL);
    UA_ClientConfig_clear(&cc);

    unsetenv("UA_KEYLOG_FILE");
    remove(KEYLOG_PATH);
} END_TEST
#endif

static Suite *testSuite_keylog(void) {
    Suite *s = suite_create("KeyLog");
    TCase *tc_connect = tcase_create("Client and server");
    tcase_add_checked_fixture(tc_connect, setup, teardown);
    tcase_add_loop_test(tc_connect, keylog_clientServerAgree, 0,
                        sizeof(policies) / sizeof(policies[0]));
    tcase_add_test(tc_connect, keylog_signOnly);
    suite_add_tcase(s, tc_connect);

    TCase *tc_file = tcase_create("File");
    tcase_add_test(tc_file, keylog_fileFormat);
    tcase_add_test(tc_file, keylog_fileErrors);
#ifdef UA_ARCHITECTURE_POSIX
    tcase_add_test(tc_file, keylog_environment);
#endif
    suite_add_tcase(s, tc_file);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(testSuite_keylog());
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
