/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>
#include <zephyr/net/socket.h>
#include <open62541/plugin/eventloop.h>
#include <open62541/plugin/log_stdout.h>
#include <string.h>
#include <stdlib.h>

/* Inject only DNS results. Connect, poll, send and receive use Zephyr's real
 * TCP/IP stack over loopback, including asynchronous connection refusal. */
static struct zsock_addrinfo candidates[2];
static struct sockaddr_storage addresses[2];
static unsigned resolved, released;
static int firstFamily;

int __real_zsock_getaddrinfo(const char *, const char *,
                            const struct zsock_addrinfo *, struct zsock_addrinfo **);
void __real_zsock_freeaddrinfo(struct zsock_addrinfo *);

int
__wrap_zsock_getaddrinfo(const char *host, const char *service,
                        const struct zsock_addrinfo *hints,
                        struct zsock_addrinfo **result) {
    if(strcmp(host, "fallback.test") != 0)
        return __real_zsock_getaddrinfo(host, service, hints, result);
    zassert_equal(resolved, released, "previous resolver list leaked");
    memset(candidates, 0, sizeof(candidates));
    memset(addresses, 0, sizeof(addresses));
    for(unsigned i = 0; i < 2; i++) {
        int family = i == 0 ? firstFamily :
            (firstFamily == AF_INET ? AF_INET6 : AF_INET);
        candidates[i].ai_family = family;
        candidates[i].ai_socktype = SOCK_STREAM;
        candidates[i].ai_protocol = IPPROTO_TCP;
        candidates[i].ai_addr = (struct sockaddr*)&addresses[i];
        candidates[i].ai_next = i == 0 ? &candidates[1] : NULL;
        if(family == AF_INET) {
            struct sockaddr_in *a = (struct sockaddr_in*)&addresses[i];
            a->sin_family = AF_INET;
            a->sin_port = htons((uint16_t)atoi(service));
            zsock_inet_pton(AF_INET, "127.0.0.1", &a->sin_addr);
            candidates[i].ai_addrlen = sizeof(*a);
        } else {
            struct sockaddr_in6 *a = (struct sockaddr_in6*)&addresses[i];
            a->sin6_family = AF_INET6;
            a->sin6_port = htons((uint16_t)atoi(service));
            zsock_inet_pton(AF_INET6, "::1", &a->sin6_addr);
            candidates[i].ai_addrlen = sizeof(*a);
        }
    }
    resolved++;
    *result = candidates;
    return 0;
}

void
__wrap_zsock_freeaddrinfo(struct zsock_addrinfo *list) {
    if(list == candidates || list == &candidates[1]) {
        zassert_equal_ptr(list, candidates, "must release the original list head");
        zassert_equal(resolved, released + 1, "resolver list released twice");
        released++;
        return;
    }
    __real_zsock_freeaddrinfo(list);
}

typedef struct {
    uintptr_t id;
    unsigned opening, established, closing, received;
    bool cancel;
} Connection;

static void
connectionCallback(UA_ConnectionManager *cm, uintptr_t id, void *application,
                   void **context, UA_ConnectionState state,
                   const UA_KeyValueMap *params, UA_ByteString message) {
    Connection *c = (Connection*)application;
    zassert_not_equal(id, 0);
    if(c->id)
        zassert_equal(id, c->id, "connection ID changed after fallback");
    c->id = id;
    if(state == UA_CONNECTIONSTATE_OPENING) {
        c->opening++;
        UA_ByteString buf = UA_BYTESTRING_NULL;
        zassert_equal(cm->allocNetworkBuffer(cm, id, &buf, 4), UA_STATUSCODE_GOOD);
        zassert_equal(cm->sendWithConnection(cm, id, &UA_KEYVALUEMAP_NULL, &buf),
                      UA_STATUSCODE_BADCONNECTIONCLOSED);
        zassert_is_null(buf.data);
        if(c->cancel)
            zassert_equal(cm->closeConnection(cm, id), UA_STATUSCODE_GOOD);
    } else if(state == UA_CONNECTIONSTATE_ESTABLISHED) {
        if(message.length) {
            zassert_equal(message.length, 4);
            zassert_mem_equal(message.data, "echo", 4);
            c->received++;
        } else {
            c->established++;
        }
    } else if(state == UA_CONNECTIONSTATE_CLOSING) {
        c->closing++;
    }
}

/* Each wait is bounded even if the transport loses a completion. */
static void
pumpUntil(UA_EventLoop *el, const unsigned *value) {
    int64_t deadline = k_uptime_get() + 3000;
    while(!*value && k_uptime_get() < deadline)
        zassert_equal(el->run(el, 10), UA_STATUSCODE_GOOD);
    zassert_not_equal(*value, 0, "connection completion timed out");
}

static void
runConnection(unsigned mode) {
    bool success = mode < 2 || mode >= 5;
    firstFamily = mode == 1 ? AF_INET : AF_INET6;
    int family = firstFamily == AF_INET ? AF_INET6 : AF_INET;
    int listener = zsock_socket(family, SOCK_STREAM, IPPROTO_TCP);
    zassert_true(listener >= 0);
    struct sockaddr_storage address = {0};
    socklen_t length;
    if(family == AF_INET) {
        struct sockaddr_in *a = (struct sockaddr_in*)&address;
        a->sin_family = AF_INET;
        zsock_inet_pton(AF_INET, "127.0.0.1", &a->sin_addr);
        length = sizeof(*a);
    } else {
        struct sockaddr_in6 *a = (struct sockaddr_in6*)&address;
        a->sin6_family = AF_INET6;
        zsock_inet_pton(AF_INET6, "::1", &a->sin6_addr);
        length = sizeof(*a);
    }
    zassert_equal(zsock_bind(listener, (struct sockaddr*)&address, length), 0);
    zassert_equal(zsock_getsockname(listener, (struct sockaddr*)&address, &length), 0);
    UA_UInt16 port = ntohs(family == AF_INET ?
        ((struct sockaddr_in*)&address)->sin_port :
        ((struct sockaddr_in6*)&address)->sin6_port);
    if(success)
        zassert_equal(zsock_listen(listener, 1), 0);
    else {
        zsock_close(listener);
        listener = -1;
    }

    UA_EventLoop *el = UA_EventLoop_new_Zephyr(UA_Log_Stdout);
    zassert_not_null(el);
    UA_ConnectionManager *cm = UA_ConnectionManager_new_Zephyr_TCP(UA_STRING("tcp"));
    zassert_not_null(cm);
    zassert_equal(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    zassert_equal(el->start(el), UA_STATUSCODE_GOOD);
    UA_String hostname = UA_STRING(mode == 5 ? "127.0.0.1" : "fallback.test");
    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "address"),
                            &hostname, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"),
                            &port, &UA_TYPES[UA_TYPES_UINT16]);
    Connection c = {0};
    c.cancel = mode == 3;
    zassert_equal(cm->openConnection(cm, &params, &c, NULL, connectionCallback),
                  UA_STATUSCODE_GOOD);
    if(mode == 4)
        el->stop(el);
    pumpUntil(el, success ? &c.established : &c.closing);
    zassert_equal(c.opening, 1);
    zassert_equal(c.established, success ? 1 : 0);
    zassert_equal(resolved, released);
    if(success) {
        int peer = zsock_accept(listener, NULL, NULL);
        zassert_true(peer >= 0);
        struct timeval timeout = {1, 0};
        zassert_equal(zsock_setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO,
                                      &timeout, sizeof(timeout)), 0);
        UA_ByteString buf = UA_BYTESTRING_NULL;
        zassert_equal(cm->allocNetworkBuffer(cm, c.id, &buf, 4), UA_STATUSCODE_GOOD);
        memcpy(buf.data, "test", 4);
        zassert_equal(cm->sendWithConnection(cm, c.id, &UA_KEYVALUEMAP_NULL, &buf),
                      UA_STATUSCODE_GOOD);
        char received[4];
        zassert_equal(zsock_recv(peer, received, 4, ZSOCK_MSG_WAITALL), 4);
        zassert_mem_equal(received, "test", 4);
        zassert_equal(zsock_send(peer, "echo", 4, 0), 4);
        pumpUntil(el, &c.received);
        zassert_equal(cm->closeConnection(cm, c.id), UA_STATUSCODE_GOOD);
        pumpUntil(el, &c.closing);
        zsock_close(peer);
    }
    zassert_equal(c.closing, 1);
    zassert_equal(cm->closeConnection(cm, c.id), UA_STATUSCODE_BADNOTFOUND);
    UA_KeyValueMap_clear(&params);
    el->stop(el);
    int64_t deadline = k_uptime_get() + 3000;
    while(el->state != UA_EVENTLOOPSTATE_STOPPED && k_uptime_get() < deadline)
        el->run(el, 10);
    zassert_equal(el->state, UA_EVENTLOOPSTATE_STOPPED);
    zassert_equal(el->free(el), UA_STATUSCODE_GOOD);
    if(listener >= 0)
        zsock_close(listener);
}

ZTEST(eventloop, test_tcp_ipv4_fallback) { runConnection(0); }
ZTEST(eventloop, test_tcp_ipv6_fallback) { runConnection(1); }
ZTEST(eventloop, test_tcp_exhaustion) { runConnection(2); }
ZTEST(eventloop, test_tcp_cancel_opening) { runConnection(3); }
ZTEST(eventloop, test_tcp_stop_pending) { runConnection(4); }
ZTEST(eventloop, test_tcp_literal) { runConnection(5); }
