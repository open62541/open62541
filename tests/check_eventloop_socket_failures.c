/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/eventloop.h>
#include <open62541/plugin/log_stdout.h>
#include <check.h>
#include <stdlib.h>
#include <errno.h>

#ifdef UA_ARCHITECTURE_LWIP
# include <lwip/sockets.h>
# define realGetSockName __real_lwip_getsockname
# define wrapGetSockName __wrap_lwip_getsockname
#else
# include <sys/socket.h>
# define realGetSockName __real_getsockname
# define wrapGetSockName __wrap_getsockname
#endif

/* Keep the actual sockets so we can check their lifetime after an error. */
enum SocketFailure { NONE, LOOKUP, CONNECT, ACCEPT };
static enum SocketFailure failure;
static int listener;

int realGetSockName(int, struct sockaddr *, socklen_t *);
int wrapGetSockName(int, struct sockaddr *, socklen_t *);

int
wrapGetSockName(int fd, struct sockaddr *addr, socklen_t *len) {
    listener = fd;
    if(failure == LOOKUP) {
        errno = EIO;
        return -1;
    }
    return realGetSockName(fd, addr, len);
}

static void
assertClosed(int fd) {
    ck_assert_int_ge(fd, 0);
    struct sockaddr_storage addr;
    socklen_t len = sizeof(addr);
    int result = realGetSockName(fd, (struct sockaddr*)&addr, &len);
    int error = errno;
    ck_assert_int_eq(result, -1);
    ck_assert_int_eq(error, EBADF);
}

#ifdef UA_ARCHITECTURE_LWIP
static int client;

int __real_lwip_connect(int, const struct sockaddr *, socklen_t);
int __wrap_lwip_connect(int, const struct sockaddr *, socklen_t);
int __real_lwip_accept(int, struct sockaddr *, socklen_t *);
int __wrap_lwip_accept(int, struct sockaddr *, socklen_t *);

int
__wrap_lwip_connect(int fd, const struct sockaddr *addr, socklen_t len) {
    client = fd;
    if(failure == CONNECT) {
        errno = ECONNREFUSED;
        return -1;
    }
    return __real_lwip_connect(fd, addr, len);
}

int
__wrap_lwip_accept(int fd, struct sockaddr *addr, socklen_t *len) {
    if(failure == ACCEPT) {
        errno = ECONNABORTED;
        return -1;
    }
    return __real_lwip_accept(fd, addr, len);
}

/* lwIP emulates the wakeup pipe with a loopback TCP connection. */
START_TEST(selfPipeFailure) {
    UA_EventLoop *el = UA_EventLoop_new_LWIP(UA_Log_Stdout, NULL);
    ck_assert_ptr_nonnull(el);
    listener = client = -1;
    failure = (enum SocketFailure)_i;
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_BADINTERNALERROR);
    assertClosed(listener);
    if(failure != LOOKUP)
        assertClosed(client);
    failure = NONE;
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    el->stop(el);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
} END_TEST
#endif

START_TEST(dynamicPortLookupFailure) {
#ifdef UA_ARCHITECTURE_LWIP
    UA_EventLoop *el = UA_EventLoop_new_LWIP(UA_Log_Stdout, NULL);
    UA_ConnectionManager *cm = _i == 0 ?
        UA_ConnectionManager_new_LWIP_TCP(UA_STRING("tcp")) :
        UA_ConnectionManager_new_LWIP_UDP(UA_STRING("udp"));
#else
    UA_EventLoop *el = UA_EventLoop_new_POSIX(UA_Log_Stdout);
    UA_ConnectionManager *cm = _i == 0 ?
        UA_ConnectionManager_new_POSIX_TCP(UA_STRING("tcp")) :
        UA_ConnectionManager_new_POSIX_UDP(UA_STRING("udp"));
#endif
    ck_assert_ptr_nonnull(el);
    ck_assert_ptr_nonnull(cm);
    ck_assert_uint_eq(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);

    UA_UInt16 port = 0;
    UA_Boolean enabled = true;
    UA_String address = UA_STRING("127.0.0.1");
    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "address"), &address,
                             &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"), &port,
                             &UA_TYPES[UA_TYPES_UINT16]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "listen"), &enabled,
                             &UA_TYPES[UA_TYPES_BOOLEAN]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "validate"), &enabled,
                             &UA_TYPES[UA_TYPES_BOOLEAN]);

    listener = -1;
    failure = LOOKUP;
    UA_StatusCode expected = _i == 0 ? UA_STATUSCODE_BADINTERNALERROR :
                                       UA_STATUSCODE_BADCONNECTIONREJECTED;
    ck_assert_uint_eq(cm->openConnection(cm, &params, NULL, NULL, NULL), expected);
    assertClosed(listener);
    failure = NONE;
    ck_assert_uint_eq(cm->openConnection(cm, &params, NULL, NULL, NULL), UA_STATUSCODE_GOOD);
    UA_KeyValueMap_clear(&params);
    el->stop(el);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
} END_TEST

int main(void) {
    Suite *suite = suite_create("Socket failures");
    TCase *tc = tcase_create("cleanup");
    tcase_add_loop_test(tc, dynamicPortLookupFailure, 0, 2);
#ifdef UA_ARCHITECTURE_LWIP
    tcase_add_loop_test(tc, selfPipeFailure, LOOKUP, ACCEPT + 1);
#endif
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
