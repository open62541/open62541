/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/config.h>
#ifdef UA_ARCHITECTURE_LWIP
#include "../arch/lwip/eventloop_lwip.h"
#define socket lwip_socket
#define setsockopt lwip_setsockopt
#define close lwip_close
#define sendto lwip_sendto
#define bind lwip_bind
#define getsockname lwip_getsockname
#define poll lwip_poll
#define recv lwip_recv
#define setNonBlocking UA_EventLoopLWIP_setNonBlocking
#define newLoop() UA_EventLoop_new_LWIP(NULL, NULL)
#define LOOPBACK_ADDRESS 0xc0a800c8 /* Default lwIP interface, 192.168.0.200 */
#else
#include "../arch/posix/eventloop_posix.h"
#define setNonBlocking UA_EventLoopPOSIX_setNonBlocking
#define newLoop() UA_EventLoop_new_POSIX(NULL)
#define LOOPBACK_ADDRESS INADDR_LOOPBACK
#endif
#include <check.h>

/* Fault injection is confined to this copy of the UDP implementation. Real
 * sockets verify the selected destination and that datagrams are not replayed. */
static struct addrinfo candidates[3];
static struct sockaddr_in destinations[3];
static unsigned attempts, opened, closed, resolutions, released;
static unsigned socketFailures, optionFailures;
static UA_Boolean failSend;

static int
testResolve(const char *host, const char *port, const struct addrinfo *hints,
            struct addrinfo **result) {
    (void)host; (void)port;
    ck_assert_int_eq(hints->ai_socktype, SOCK_DGRAM);
    resolutions++;
    *result = candidates;
    return 0;
}

static void
testRelease(struct addrinfo *info) {
    ck_assert_ptr_eq(info, candidates);
    released++;
}

static int
testSocket(int family, int type, int protocol) {
    attempts++;
    if(socketFailures) {
        socketFailures--;
        errno = EAFNOSUPPORT;
        return -1;
    }
    int fd = socket(family, type, protocol);
    ck_assert_int_ge(fd, 0);
    opened++;
    return fd;
}

static int
testOptions(int fd, int level, int option, const void *value, socklen_t length) {
    if(level == IPPROTO_IP && option == IP_MULTICAST_TTL && optionFailures) {
        optionFailures--;
        errno = ENOPROTOOPT;
        return -1;
    }
    return setsockopt(fd, level, option, value, length);
}

static int
testClose(int fd) {
    closed++;
    return close(fd);
}

static ssize_t
testSend(int fd, const void *buf, size_t length, int flags,
         const struct sockaddr *address, socklen_t addressLength) {
    if(failSend) {
        errno = ENETUNREACH;
        return -1;
    }
    return sendto(fd, buf, length, flags, address, addressLength);
}

#undef UA_getaddrinfo
#undef UA_freeaddrinfo
#undef UA_socket
#undef UA_setsockopt
#undef UA_close
#undef UA_sendto
#define UA_getaddrinfo testResolve
#define UA_freeaddrinfo testRelease
#define UA_socket testSocket
#define UA_setsockopt testOptions
#define UA_close testClose
#define UA_sendto testSend
UA_ConnectionManager *testUDPManager(const UA_String eventSourceName);
#ifdef UA_ARCHITECTURE_LWIP
#define UA_ConnectionManager_new_LWIP_UDP testUDPManager
#include "../arch/lwip/eventloop_lwip_udp.c"
#else
#define UA_ConnectionManager_new_POSIX_UDP testUDPManager
#include "../arch/posix/eventloop_posix_udp.c"
#endif

typedef struct {
    uintptr_t id;
    unsigned established, closing;
} Connection;

static void
callback(UA_ConnectionManager *cm, uintptr_t id, void *application, void **context,
         UA_ConnectionState state, const UA_KeyValueMap *params, UA_ByteString msg) {
    (void)cm; (void)context; (void)params; (void)msg;
    Connection *c = (Connection*)application;
    if(state == UA_CONNECTIONSTATE_ESTABLISHED) {
        c->id = id;
        c->established++;
    } else if(state == UA_CONNECTIONSTATE_CLOSING) {
        ck_assert(c->id == id);
        c->closing++;
    }
}

/* First address, socket failure, option failure, both failures, exhausted
 * sockets, exhausted options, validation after fallback, failed send. */
START_TEST(udpCandidates) {
    attempts = opened = closed = resolutions = released = 0;
    socketFailures = (_i == 1 || _i == 3 || _i == 6) ? 1 : _i == 4 ? 3 : 0;
    optionFailures = (_i == 2 || _i == 3) ? 1 : _i == 5 ? 3 : 0;
    unsigned expectedAttempts = 1 + socketFailures + optionFailures;
    if(expectedAttempts > 3)
        expectedAttempts = 3;
    failSend = (_i == 7);
    UA_Boolean success = (_i != 4 && _i != 5);
    UA_Boolean validate = (_i == 6);
    UA_EventLoop *el = newLoop();
    UA_ConnectionManager *cm = testUDPManager(UA_STRING("udp"));
    ck_assert_ptr_nonnull(el);
    ck_assert_ptr_nonnull(cm);
    ck_assert_uint_eq(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    int receivers[3];
    memset(candidates, 0, sizeof(candidates));
    memset(destinations, 0, sizeof(destinations));
    for(unsigned i = 0; i < 3; i++) {
        receivers[i] = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        ck_assert_int_ge(receivers[i], 0);
        destinations[i].sin_family = AF_INET;
        destinations[i].sin_addr.s_addr = htonl(LOOPBACK_ADDRESS);
        ck_assert_int_eq(bind(receivers[i], (struct sockaddr*)&destinations[i],
                              sizeof(destinations[i])), 0);
        socklen_t length = sizeof(destinations[i]);
        ck_assert_int_eq(getsockname(receivers[i], (struct sockaddr*)&destinations[i], &length), 0);
        ck_assert_uint_eq(setNonBlocking(receivers[i]), UA_STATUSCODE_GOOD);
        candidates[i].ai_family = AF_INET;
        candidates[i].ai_socktype = SOCK_DGRAM;
        candidates[i].ai_protocol = IPPROTO_UDP;
        candidates[i].ai_addr = (struct sockaddr*)&destinations[i];
        candidates[i].ai_addrlen = length;
        candidates[i].ai_next = i < 2 ? &candidates[i + 1] : NULL;
    }
    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_String host = UA_STRING("candidates.test");
    UA_UInt16 port = 12345;
    UA_Boolean reuse = true;
    UA_UInt32 ttl = 1;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "address"), &host, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"), &port, &UA_TYPES[UA_TYPES_UINT16]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "ttl"), &ttl, &UA_TYPES[UA_TYPES_UINT32]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "reuse"), &reuse, &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "validate"), &validate, &UA_TYPES[UA_TYPES_BOOLEAN]);
    Connection c = {0, 0, 0};
    UA_StatusCode result = cm->openConnection(cm, &params, &c, NULL, callback);
    ck_assert((result == UA_STATUSCODE_GOOD) == success);
    ck_assert_uint_eq(attempts, expectedAttempts);
    ck_assert_uint_eq(resolutions, 1);
    ck_assert_uint_eq(released, 1);
    ck_assert_uint_eq(c.established, success && !validate ? 1 : 0);
    if(success && !validate) {
        UA_ByteString message = UA_BYTESTRING_NULL;
        ck_assert_uint_eq(cm->allocNetworkBuffer(cm, c.id, &message, 4), UA_STATUSCODE_GOOD);
        memcpy(message.data, "test", 4);
        result = cm->sendWithConnection(cm, c.id, &UA_KEYVALUEMAP_NULL, &message);
        ck_assert((result == UA_STATUSCODE_GOOD) == !failSend);
        /* A send failure must not reopen the socket or change destinations. */
        ck_assert_uint_eq(attempts, expectedAttempts);
    }
    if(success && !validate && !failSend) {
        struct pollfd ready = {receivers[expectedAttempts - 1], POLLIN, 0};
        ck_assert_int_eq(poll(&ready, 1, 1000), 1);
    }
    for(unsigned i = 0; i < 3; i++) {
        char buf[8];
        ssize_t n = recv(receivers[i], buf, sizeof(buf), 0);
        if(success && !validate && !failSend && i == expectedAttempts - 1) {
            ck_assert_int_eq(n, 4);
            ck_assert_int_eq(memcmp(buf, "test", 4), 0);
            n = recv(receivers[i], buf, sizeof(buf), 0);
        }
        ck_assert_int_eq(n, -1);
        ck_assert(errno == EAGAIN || errno == EWOULDBLOCK);
        close(receivers[i]);
    }
    el->stop(el);
    for(unsigned i = 0; i < 100 && el->state != UA_EVENTLOOPSTATE_STOPPED; i++)
        ck_assert_uint_eq(el->run(el, 1), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->state, UA_EVENTLOOPSTATE_STOPPED);
    ck_assert_uint_eq(c.closing, c.established);
    ck_assert_uint_eq(opened, closed);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
    UA_KeyValueMap_clear(&params);
} END_TEST

int main(void) {
    Suite *suite = suite_create("UDP DNS candidates");
    TCase *tc = tcase_create("local fallback");
    tcase_add_loop_test(tc, udpCandidates, 0, 8);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
