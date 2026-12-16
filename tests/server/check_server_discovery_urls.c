/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2026 (c) o6 Automation GmbH (Author: Bastian Engel)
 */

/* The server publishes discovery URLs for its opc.tcp listen sockets. They are
 * derived from the configured server URLs. Clients use them to connect. So every
 * discovery URL must be valid and reachable and there must be exactly one for
 * every server URL that could be opened. */

#include <open62541/client.h>
#include <open62541/server.h>

#include "server/ua_server_internal.h"
#include "test_helpers.h"
#include "thread_wrapper.h"

#include <check.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

static UA_Server *server;
static UA_atomic(uintptr_t) running;
static THREAD_HANDLE serverThread;
static const char *caseName = "server URLs"; /* Shown in failure messages */

THREAD_CALLBACK(serverloop) {
    while(UA_atomic_load(&running))
        UA_Server_run_iterate(server, true);
    return 0;
}

static void
setup(void) {
    server = UA_Server_newForUnitTest();
    ck_assert_ptr_ne(server, NULL);
}

static void
teardown(void) {
    ck_assert_uint_eq(UA_Server_delete(server), UA_STATUSCODE_GOOD);
}

static void
setServerUrls(const char *const *urls, size_t urlsSize) {
    UA_ServerConfig *config = UA_Server_getConfig(server);
    UA_Array_delete(config->serverUrls, config->serverUrlsSize,
                    &UA_TYPES[UA_TYPES_STRING]);
    config->serverUrls = NULL;
    config->serverUrlsSize = 0;
    for(size_t i = 0; i < urlsSize; i++) {
        UA_String url = UA_STRING((char*)(uintptr_t)urls[i]);
        ck_assert_uint_eq(UA_Array_appendCopy((void**)&config->serverUrls,
                                              &config->serverUrlsSize, &url,
                                              &UA_TYPES[UA_TYPES_STRING]),
                          UA_STATUSCODE_GOOD);
    }
}

static UA_Boolean
hasIPv6Loopback(void) {
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    if(fd < 0)
        return false;
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    address.sin6_addr = in6addr_loopback;
    int res = bind(fd, (struct sockaddr*)&address, sizeof(address));
    close(fd);
    return res == 0;
}

/* Bind a socket to an unused port of the IPv4 loopback address */
static int
bindUnusedPort(UA_UInt16 *port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ge(fd, 0);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t addressSize = sizeof(address);
    ck_assert_int_eq(bind(fd, (struct sockaddr*)&address, addressSize), 0);
    ck_assert_int_eq(getsockname(fd, (struct sockaddr*)&address, &addressSize), 0);
    *port = ntohs(address.sin_port);
    return fd;
}

/* Compare the hostname, port and path. Not how the URL is written. In the
 * expected URL, an empty hostname stands for the local hostname and port 0 for
 * any port that was assigned by the OS. */
static UA_Boolean
matchesUrl(const UA_String *url, const char *expected) {
    UA_String hostname = UA_STRING_NULL, expectedHostname = UA_STRING_NULL;
    UA_String path = UA_STRING_NULL, expectedPath = UA_STRING_NULL;
    UA_UInt16 port = 4840, expectedPort = 4840;
    UA_String expectedUrl = UA_STRING((char*)(uintptr_t)expected);
    ck_assert_uint_eq(UA_parseEndpointUrl(&expectedUrl, &expectedHostname,
                                          &expectedPort, &expectedPath),
                      UA_STATUSCODE_GOOD);
    ck_assert_msg(UA_parseEndpointUrl(url, &hostname, &port, &path) ==
                  UA_STATUSCODE_GOOD, "%s: Invalid discovery URL: %.*s", caseName,
                  (int)url->length, (const char*)url->data);
    ck_assert_msg(port != 0, "%s: Discovery URL with port 0: %.*s", caseName,
                  (int)url->length, (const char*)url->data);

    char localHostname[256];
    if(expectedHostname.length == 0) {
        ck_assert_int_eq(gethostname(localHostname, sizeof(localHostname)), 0);
        expectedHostname = UA_STRING(localHostname);
    }
    return UA_String_equal(&hostname, &expectedHostname) &&
        (expectedPort == 0 || port == expectedPort) &&
        UA_String_equal(&path, &expectedPath);
}

#define MAX_URLS (UA_MAXSERVERCONNECTIONS + 1)

/* Check that the running server publishes exactly the expected discovery URLs
 * and that a client can connect to each of them. */
static void
checkDiscoveryUrls(const char *const *expected, size_t expectedSize,
                   UA_Boolean connect) {
    const UA_ApplicationDescription *ad =
        &UA_Server_getConfig(server)->applicationDescription;
    UA_Boolean found[MAX_URLS] = {false};
    ck_assert_uint_le(expectedSize, MAX_URLS);
    for(size_t i = 0; i < ad->discoveryUrlsSize; i++) {
        const UA_String *url = &ad->discoveryUrls[i];
        size_t j = 0;
        while(j < expectedSize && (found[j] || !matchesUrl(url, expected[j])))
            j++;
        ck_assert_msg(j < expectedSize, "%s: Unexpected discovery URL: %.*s", caseName,
                      (int)url->length, (const char*)url->data);
        found[j] = true;
    }
    for(size_t j = 0; j < expectedSize; j++)
        ck_assert_msg(found[j], "%s: Missing discovery URL: %s", caseName, expected[j]);

    if(!connect)
        return;

    /* The server thread does not change the discovery URLs */
    UA_atomic_store(&running, true);
    THREAD_CREATE(serverThread, serverloop);
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    for(size_t i = 0; i < ad->discoveryUrlsSize && res == UA_STATUSCODE_GOOD; i++) {
        char *url = (char*)UA_calloc(1, ad->discoveryUrls[i].length + 1);
        ck_assert_ptr_ne(url, NULL);
        memcpy(url, ad->discoveryUrls[i].data, ad->discoveryUrls[i].length);
        UA_Client *client = UA_Client_newForUnitTest();
        res = UA_Client_connect(client, url);
        UA_Client_disconnect(client);
        UA_Client_delete(client);
        UA_free(url);
    }
    UA_atomic_store(&running, false);
    THREAD_JOIN(serverThread);
    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
}

typedef struct {
    const char *name;
    const char *serverUrls[3];
    const char *expected[3]; /* Empty -> same as the server URLs */
    UA_Boolean ipv6;         /* Skip if there is no IPv6 */
    UA_Boolean noConnect;    /* Only check the URLs */
} DiscoveryUrlCase;

static const DiscoveryUrlCase cases[] = {
    /* Address and path */
    {"IPv6, dynamic port", {"opc.tcp://[::1]:0"}, {NULL}, true, false},
    {"IPv6, fixed port", {"opc.tcp://[::1]:4840"}, {NULL}, true, false},
    {"IPv6 with path, dynamic port",
     {"opc.tcp://[::1]:0/plant"}, {NULL}, true, false},
    {"IPv6 with path, fixed port",
     {"opc.tcp://[::1]:4840/plant"}, {NULL}, true, false},
    {"path, dynamic port",
     {"opc.tcp://127.0.0.1:0/plant"}, {NULL}, false, false},
    {"path, fixed port",
     {"opc.tcp://127.0.0.1:4840/plant"}, {NULL}, false, false},
    {"path, all interfaces", {"opc.tcp://:4840/plant"}, {NULL}, false, false},
    {"path with several segments",
     {"opc.tcp://127.0.0.1:0/a/b"}, {NULL}, false, false},
    {"path with trailing slash",
     {"opc.tcp://127.0.0.1:0/plant/"}, {NULL}, false, false},
    {"path with percent characters",
     {"opc.tcp://127.0.0.1:0/a%20b%s"}, {NULL}, false, false},

    /* Several server URLs */
    {"same hostname, dynamic ports",
     {"opc.tcp://127.0.0.1:0/a", "opc.tcp://127.0.0.1:0/b"}, {NULL}, false, false},
    {"same hostname, dynamic and fixed port",
     {"opc.tcp://127.0.0.1:0/a", "opc.tcp://127.0.0.1:4840/b"}, {NULL}, false, false},
    {"all interfaces and hostname",
     {"opc.tcp://:4840/a", "opc.tcp://127.0.0.1:0/b"}, {NULL}, false, false},
    {"different hostnames",
     {"opc.tcp://127.0.0.1:0/a", "opc.tcp://[::1]:0/b", "opc.tcp://localhost:4840/c"},
     {NULL}, true, false},
    /* Only one listen socket can be opened. But it serves both URLs. */
    {"same fixed port, different paths",
     {"opc.tcp://127.0.0.1:4840/a", "opc.tcp://127.0.0.1:4840/b"}, {NULL}, false, false},
    /* The hostnames are served by the listen socket on all interfaces. So they
     * are published even if they cannot be opened or resolved locally. */
    {"hostname served by all interfaces",
     {"opc.tcp://:4840/a", "opc.tcp://127.0.0.1:4840/b"}, {NULL}, false, false},
    {"external hostname served by all interfaces",
     {"opc.tcp://no-such-host.invalid:4840", "opc.tcp://:4840"}, {NULL}, false, true},
    {"same URL twice",
     {"opc.tcp://127.0.0.1:4840", "opc.tcp://127.0.0.1:4840"},
     {"opc.tcp://127.0.0.1:4840"}, false, false},
    {"URL without a valid scheme is ignored",
     {"opc.tcp://127.0.0.1:0", "garbage"}, {"opc.tcp://127.0.0.1:0"}, false, false},
    {"URL with an invalid port is ignored",
     {"opc.tcp://127.0.0.1:0", "opc.tcp://127.0.0.1:99999"},
     {"opc.tcp://127.0.0.1:0"}, false, false},

    /* Defaults and equivalent URLs */
    {"no server URL", {NULL}, {"opc.tcp://:4840"}, false, false},
    {"no port", {"opc.tcp://127.0.0.1"}, {NULL}, false, false},
    {"no port, IPv6", {"opc.tcp://[::1]"}, {NULL}, true, false},
    {"trailing slash, fixed port",
     {"opc.tcp://127.0.0.1:4840/"}, {NULL}, false, false},
    {"path with trailing slash, fixed port",
     {"opc.tcp://127.0.0.1:4840/plant/"}, {NULL}, false, false},

    /* Remote clients cannot connect to a wildcard address. The local hostname
     * might resolve only to IPv4. So don't connect for the IPv6 wildcard. */
    {"IPv4 wildcard address",
     {"opc.tcp://0.0.0.0:0"}, {"opc.tcp://:0"}, false, false},
    {"IPv6 wildcard address",
     {"opc.tcp://[::]:0"}, {"opc.tcp://:0"}, true, true},

    /* The listen socket cannot be opened */
    {"unresolvable hostname",
     {"opc.tcp://127.0.0.1:0", "opc.tcp://no-such-host.invalid:4840"},
     {"opc.tcp://127.0.0.1:0"}, false, false}
};

#define CASES_SIZE (sizeof(cases) / sizeof(cases[0]))

static size_t
countUrls(const char *const *urls) {
    size_t count = 0;
    while(count < 3 && urls[count])
        count++;
    return count;
}

START_TEST(discoveryUrls) {
    const DiscoveryUrlCase *c = &cases[_i];
    caseName = c->name;
    if(c->ipv6 && !hasIPv6Loopback()) {
        UA_LOG_WARNING(UA_Server_getConfig(server)->logging,
                       UA_LOGCATEGORY_APPLICATION, "Skipped. No IPv6 available.");
        return;
    }
    const char *const *expected = c->expected[0] ? c->expected : c->serverUrls;
    setServerUrls(c->serverUrls, countUrls(c->serverUrls));
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    checkDiscoveryUrls(expected, countUrls(expected), !c->noConnect);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
} END_TEST

/* The path must not be truncated */
START_TEST(longPath) {
    char url[1600] = "opc.tcp://127.0.0.1:0/";
    size_t length = strlen(url);
    memset(&url[length], 'x', 1500);
    url[length + 1500] = 0;
    const char *urls[1] = {url};
    setServerUrls(urls, 1);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    checkDiscoveryUrls(urls, 1, true);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
} END_TEST

/* The OS assigns a new port after the restart. The URL with the previous port
 * must be gone. */
START_TEST(restartWithDynamicPort) {
    const char *urls[1] = {"opc.tcp://127.0.0.1:0"};
    setServerUrls(urls, 1);
    for(size_t i = 0; i < 2; i++) {
        ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
        checkDiscoveryUrls(urls, 1, true);
        ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    }
} END_TEST

START_TEST(occupiedPort) {
    UA_UInt16 port = 0;
    int fd = bindUnusedPort(&port);
    ck_assert_int_eq(listen(fd, 1), 0);

    char occupiedUrl[64];
    snprintf(occupiedUrl, sizeof(occupiedUrl), "opc.tcp://127.0.0.1:%u",
             (unsigned)port);
    const char *urls[2] = {"opc.tcp://127.0.0.1:0/plant", occupiedUrl};
    setServerUrls(urls, 2);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    checkDiscoveryUrls(urls, 1, true);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
    close(fd);
} END_TEST

/* The last server URL exceeds the maximum number of listen sockets */
START_TEST(tooManyListenSockets) {
    char urlBuffers[MAX_URLS][64];
    const char *urls[MAX_URLS];
    int fds[MAX_URLS];
    for(size_t i = 0; i < MAX_URLS; i++) {
        UA_UInt16 port = 0;
        fds[i] = bindUnusedPort(&port);
        snprintf(urlBuffers[i], sizeof(urlBuffers[i]), "opc.tcp://127.0.0.1:%u",
                 (unsigned)port);
        urls[i] = urlBuffers[i];
    }
    for(size_t i = 0; i < MAX_URLS; i++)
        close(fds[i]);
    setServerUrls(urls, MAX_URLS);
    ck_assert_uint_eq(UA_Server_run_startup(server), UA_STATUSCODE_GOOD);
    checkDiscoveryUrls(urls, UA_MAXSERVERCONNECTIONS, true);
    ck_assert_uint_eq(UA_Server_run_shutdown(server), UA_STATUSCODE_GOOD);
} END_TEST

int main(void) {
    Suite *s = suite_create("Server discovery URLs");
    TCase *tc = tcase_create("discovery URLs");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test(tc, discoveryUrls, 0, (int)CASES_SIZE);
    tcase_add_test(tc, longPath);
    tcase_add_test(tc, restartWithDynamicPort);
    tcase_add_test(tc, occupiedPort);
    tcase_add_test(tc, tooManyListenSockets);
    suite_add_tcase(s, tc);

    SRunner *sr = srunner_create(s);
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int numberFailed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (numberFailed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
