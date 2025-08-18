/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "../arch/posix/eventloop_posix.h"
#include <check.h>

/* Inject immediate failures independently of host DNS ordering and routing. */
static struct addrinfo candidates[3];
static unsigned attempts, released, closed, connects;
static UA_Boolean pending;

static int
candidateSocket(int family, int type, int protocol) {
    attempts++;
    return socket(family, type, protocol);
}

static int
candidateConnect(int fd, const struct sockaddr *address, socklen_t length) {
    (void)fd; (void)address; (void)length;
    connects++;
    errno = pending && attempts == 2 ? EINPROGRESS : ECONNREFUSED;
    return -1;
}

static void
releaseCandidates(struct addrinfo *info) {
    ck_assert_ptr_eq(info, candidates);
    released++;
}

static int
closeCandidate(int fd) {
    closed++;
    return close(fd);
}

static int
failedSocketError(int fd, int level, int name, void *value, socklen_t *length) {
    (void)fd; (void)level; (void)name; (void)value; (void)length;
    errno = EACCES;
    return -1;
}

static UA_RegisteredFD *sendingConnection;
static UA_POSIXConnectionManager *sendingManager;
static UA_Boolean replaceDuringWait;
static unsigned sends, waits;

static ssize_t
blockedSend(int fd, const void *data, size_t length, int flags) {
    (void)fd; (void)data; (void)length; (void)flags;
    sends++;
    errno = EAGAIN;
    return -1;
}

static void
closingCallback(void *application, void *context) {
    (void)application; (void)context;
}

static int
closeWhileWaiting(struct pollfd *fds, nfds_t count, int timeout) {
    (void)fds; (void)count; (void)timeout;
    waits++;
    ck_assert_uint_eq(waits, 1);
    /* Model closure, or descriptor reuse by another logical connection. */
    if(replaceDuringWait) {
        ZIP_REMOVE(UA_FDTree, &sendingManager->fds, sendingConnection);
        sendingConnection->connectionId = 2;
        ZIP_INSERT(UA_FDTree, &sendingManager->fds, sendingConnection);
    } else {
        sendingConnection->dc.callback = closingCallback;
    }
    return 1;
}

#undef UA_send
#undef UA_poll
#define UA_send blockedSend
#define UA_poll closeWhileWaiting
#undef UA_socket
#undef UA_connect
#undef UA_freeaddrinfo
#undef UA_close
#undef UA_getsockopt
#define UA_socket candidateSocket
#define UA_connect candidateConnect
#define UA_freeaddrinfo releaseCandidates
#define UA_close closeCandidate
#define UA_getsockopt failedSocketError
UA_ConnectionManager *testTCPManager(const UA_String eventSourceName);
#define UA_ConnectionManager_new_POSIX_TCP testTCPManager
#include "../arch/posix/eventloop_posix_tcp.c"

/* Immediate exhaustion, pending attempt followed by failure, and validation. */
START_TEST(candidateLifetime) {
    attempts = released = closed = connects = 0;
    pending = (_i == 1);
    UA_Boolean validate = (_i == 2);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(1);
    memset(candidates, 0, sizeof(candidates));
    for(unsigned i = 0; i < 3; i++) {
        candidates[i].ai_family = AF_INET;
        candidates[i].ai_socktype = SOCK_STREAM;
        candidates[i].ai_protocol = IPPROTO_TCP;
        candidates[i].ai_addr = (struct sockaddr*)&address;
        candidates[i].ai_addrlen = sizeof(address);
        candidates[i].ai_next = i < 2 ? &candidates[i + 1] : NULL;
    }
    UA_EventLoop el = {0};
    UA_EventSource es;
    TCP_FD connection;
    memset(&es, 0, sizeof(es));
    memset(&connection, 0, sizeof(connection));
    es.eventLoop = &el;
    connection.rfd.es = &es;
    connection.addresses = candidates;
    UA_FD fd;
    while((fd = TCP_tryNextAddress(&connection, validate)) != UA_INVALID_FD) {
        ck_assert_ptr_nonnull(connection.currentAddress);
        ck_assert_uint_eq(released, 0);
        ck_assert_int_eq(closeCandidate(fd), 0);
    }
    ck_assert_uint_eq(attempts, 3);
    ck_assert_uint_eq(closed, 3);
    ck_assert_uint_eq(connects, validate ? 0 : 3);
    ck_assert_uint_eq(released, 1);
    ck_assert_ptr_null(connection.addresses);
    ck_assert_ptr_null(connection.currentAddress);
    /* Exhaustion must be terminal, not interpreted as an unstarted list. */
    ck_assert_int_eq(TCP_tryNextAddress(&connection, validate), UA_INVALID_FD);
    ck_assert_uint_eq(attempts, 3);
    TCP_clearCandidates(&connection);
    ck_assert_uint_eq(released, 1);
} END_TEST

START_TEST(socketErrorPreserved) {
    TCP_FD connection;
    memset(&connection, 0, sizeof(connection));
    ck_assert_int_eq(getSockError(&connection), EACCES);
} END_TEST

START_TEST(closeDuringSendWait) {
    UA_EventLoopPOSIX el = {0};
    UA_POSIXConnectionManager manager;
    TCP_FD connection;
    memset(&manager, 0, sizeof(manager));
    memset(&connection, 0, sizeof(connection));
    UA_LOCK_INIT(&el.elMutex);
    manager.cm.eventSource.eventLoop = &el.eventLoop;
    connection.rfd.connectionId = 1;
    connection.rfd.listenEvents = UA_FDEVENT_IN;
    connection.rfd.eventSourceCB = TCP_connectionSocketCallback;
    ZIP_INSERT(UA_FDTree, &manager.fds, &connection.rfd);
    sendingConnection = &connection.rfd;
    sendingManager = &manager;
    replaceDuringWait = (_i == 1);
    sends = waits = 0;
    UA_ByteString message = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(UA_ByteString_allocBuffer(&message, 4), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(TCP_sendWithConnection(&manager.cm, 1, NULL, &message),
                      UA_STATUSCODE_BADCONNECTIONCLOSED);
    ck_assert_uint_eq(sends, 1);
    ck_assert_uint_eq(waits, 1);
    ck_assert_ptr_null(message.data);
    UA_LOCK_DESTROY(&el.elMutex);
} END_TEST

int main(void) {
    Suite *suite = suite_create("TCP candidate lifetime");
    TCase *tc = tcase_create("failures");
    tcase_add_loop_test(tc, candidateLifetime, 0, 3);
    tcase_add_test(tc, socketErrorPreserved);
    tcase_add_loop_test(tc, closeDuringSendWait, 0, 2);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
