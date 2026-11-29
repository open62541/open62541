/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "../arch/lwip/eventloop_lwip.h"
#include <open62541/plugin/log_stdout.h>
#include <check.h>
#include <stdlib.h>
#include <string.h>

#if LWIP_DNS
#define realResolve __real_lwip_getaddrinfo
#define wrapResolve __wrap_lwip_getaddrinfo
#define realFree __real_lwip_freeaddrinfo
#define wrapFree __wrap_lwip_freeaddrinfo
#else
#define realResolve __real_getaddrinfo
#define wrapResolve __wrap_getaddrinfo
#define realFree __real_freeaddrinfo
#define wrapFree __wrap_freeaddrinfo
#endif

/* Real lwIP sockets, deterministic resolver results. Reserve a separate local
 * port without listening to force refusal before the reachable candidate. */
static struct addrinfo candidates[2];
static struct sockaddr_in addresses[2];
static unsigned resolved, released;
static UA_UInt16 refusedPort;

int realResolve(const char *, const char *, const struct addrinfo *, struct addrinfo **);
void realFree(struct addrinfo *);
int wrapResolve(const char *, const char *, const struct addrinfo *, struct addrinfo **);
void wrapFree(struct addrinfo *);

int
wrapResolve(const char *host, const char *service, const struct addrinfo *hints,
            struct addrinfo **result) {
    if(strcmp(host, "fallback.test") != 0)
        return realResolve(host, service, hints, result);
    ck_assert_uint_eq(resolved, released);
    memset(candidates, 0, sizeof(candidates));
    memset(addresses, 0, sizeof(addresses));
    for(unsigned i = 0; i < 2; i++) {
        addresses[i].sin_family = AF_INET;
        addresses[i].sin_port = htons(i == 0 ? refusedPort : (UA_UInt16)atoi(service));
        addresses[i].sin_addr.s_addr = htonl(0xc0a800c8);
        candidates[i].ai_family = AF_INET;
        candidates[i].ai_socktype = SOCK_STREAM;
        candidates[i].ai_protocol = IPPROTO_TCP;
        candidates[i].ai_addr = (struct sockaddr*)&addresses[i];
#if LWIP_DNS
        /* Match lwIP's resolver, including its oversized length. */
        candidates[i].ai_addrlen = sizeof(struct sockaddr_storage);
#else
        candidates[i].ai_addrlen = sizeof(addresses[i]);
#endif
        candidates[i].ai_next = i == 0 ? &candidates[1] : NULL;
    }
    *result = candidates;
    resolved++;
    return 0;
}

void
wrapFree(struct addrinfo *list) {
    if(list == candidates || list == &candidates[1]) {
        ck_assert_ptr_eq(list, candidates);
        ck_assert_uint_eq(resolved, released + 1);
        released++;
        return;
    }
    realFree(list);
}

typedef struct {
    uintptr_t id;
    unsigned opening, established, closing, received;
    UA_Boolean cancel;
} Connection;

static void
callback(UA_ConnectionManager *cm, uintptr_t id, void *application, void **context,
         UA_ConnectionState state, const UA_KeyValueMap *params, UA_ByteString msg) {
    Connection *c = (Connection*)application;
    ck_assert(id != 0);
    if(c->id)
        ck_assert(c->id == id);
    c->id = id;
    if(state == UA_CONNECTIONSTATE_OPENING) {
        c->opening++;
        if(c->cancel)
            ck_assert_uint_eq(cm->closeConnection(cm, id), UA_STATUSCODE_GOOD);
    } else if(state == UA_CONNECTIONSTATE_ESTABLISHED) {
        if(msg.length) {
            ck_assert_uint_eq(msg.length, 4);
            ck_assert_int_eq(memcmp(msg.data, "echo", 4), 0);
            c->received++;
        } else {
            c->established++;
        }
    } else if(state == UA_CONNECTIONSTATE_CLOSING) {
        c->closing++;
    }
}

static void
pumpUntil(UA_EventLoop *el, const unsigned *value) {
    UA_DateTime deadline = UA_DateTime_nowMonotonic() + 3 * UA_DATETIME_SEC;
    while(!*value && UA_DateTime_nowMonotonic() < deadline)
        ck_assert_uint_eq(el->run(el, 10), UA_STATUSCODE_GOOD);
    ck_assert_uint_ne(*value, 0);
}

START_TEST(fallback) {
    UA_EventLoop *el = UA_EventLoop_new_LWIP(UA_Log_Stdout, NULL);
    ck_assert_ptr_nonnull(el);
    UA_ConnectionManager *cm = UA_ConnectionManager_new_LWIP_TCP(UA_STRING("tcp"));
    ck_assert_ptr_nonnull(cm);
    ck_assert_uint_eq(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    int listener = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ck_assert_int_ge(listener, 0);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(0xc0a800c8);
    ck_assert_int_eq(lwip_bind(listener, (struct sockaddr*)&address, sizeof(address)), 0);
    socklen_t length = sizeof(address);
    ck_assert_int_eq(lwip_getsockname(listener, (struct sockaddr*)&address, &length), 0);
    int refused = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ck_assert_int_ge(refused, 0);
    struct sockaddr_in closedAddress = address;
    closedAddress.sin_port = 0;
    ck_assert_int_eq(lwip_bind(refused, (struct sockaddr*)&closedAddress, sizeof(closedAddress)), 0);
    ck_assert_int_eq(lwip_getsockname(refused, (struct sockaddr*)&closedAddress, &length), 0);
    refusedPort = ntohs(closedAddress.sin_port);
    if(_i == 0)
        ck_assert_int_eq(lwip_listen(listener, 1), 0);
    UA_UInt16 port = ntohs(address.sin_port);
    UA_String host = UA_STRING("fallback.test");
    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "address"), &host, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"), &port, &UA_TYPES[UA_TYPES_UINT16]);
    Connection c = {0};
    c.cancel = _i == 2;
    ck_assert_uint_eq(cm->openConnection(cm, &params, &c, NULL, callback), UA_STATUSCODE_GOOD);
    if(_i == 3)
        el->stop(el);
    pumpUntil(el, _i == 0 ? &c.established : &c.closing);
    ck_assert_uint_eq(c.opening, 1);
    ck_assert_uint_eq(c.established, _i == 0 ? 1 : 0);
    ck_assert_uint_eq(resolved, released);
    if(_i == 0) {
        int peer = lwip_accept(listener, NULL, NULL);
        ck_assert_int_ge(peer, 0);
        struct timeval timeout = {1, 0};
        ck_assert_int_eq(lwip_setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)), 0);
        UA_ByteString buf = UA_BYTESTRING_NULL;
        ck_assert_uint_eq(cm->allocNetworkBuffer(cm, c.id, &buf, 4), UA_STATUSCODE_GOOD);
        memcpy(buf.data, "test", 4);
        ck_assert_uint_eq(cm->sendWithConnection(cm, c.id, &UA_KEYVALUEMAP_NULL, &buf), UA_STATUSCODE_GOOD);
        char received[4];
        ck_assert_int_eq(lwip_recv(peer, received, 4, 0), 4);
        ck_assert_int_eq(memcmp(received, "test", 4), 0);
        ck_assert_int_eq(lwip_send(peer, "echo", 4, 0), 4);
        pumpUntil(el, &c.received);
        ck_assert_uint_eq(cm->closeConnection(cm, c.id), UA_STATUSCODE_GOOD);
        pumpUntil(el, &c.closing);
        lwip_close(peer);
    }
    ck_assert_uint_eq(c.closing, 1);
    ck_assert_uint_eq(cm->closeConnection(cm, c.id), UA_STATUSCODE_BADNOTFOUND);
    UA_KeyValueMap_clear(&params);
    el->stop(el);
    for(unsigned i = 0; i < 100 && el->state != UA_EVENTLOOPSTATE_STOPPED; i++)
        el->run(el, 10);
    ck_assert_int_eq(el->state, UA_EVENTLOOPSTATE_STOPPED);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
    lwip_close(listener);
    lwip_close(refused);
} END_TEST

int main(void) {
    Suite *suite = suite_create("lwIP TCP DNS fallback");
    TCase *tc = tcase_create("loopback");
    tcase_set_timeout(tc, 20);
    tcase_add_loop_test(tc, fallback, 0, 4);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
