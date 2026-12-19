/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "../arch/posix/eventloop_posix.h"
#include <check.h>

/* Test how the listen sockets for a dynamic port are opened when the port is in
 * use for the second address. The callbacks bind real sockets to the loopback
 * address, but the collisions are injected. */

#define MAX_ATTEMPTS 5 /* UA_MAXDYNAMICPORTATTEMPTS */
#define MAX_SOCKETS 8  /* More than are open at the same time */

static unsigned collisions;    /* Remaining bind collisions */
static int exhaustionError;    /* Single available port if nonzero */
static unsigned listenCalls, failListenAt;
static UA_UInt16 chosen[MAX_ATTEMPTS + 1]; /* Port chosen in every attempt */
static size_t attempts;
static UA_UInt16 registered[2];
static size_t registeredSize;

/* Returns UA_INVALID_FD if the port is in use */
static UA_FD
bindLoopback(UA_UInt16 port) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    UA_FD fd = socket(AF_INET, SOCK_STREAM, 0);
    ck_assert_int_ne(fd, UA_INVALID_FD);
    if(bind(fd, (struct sockaddr*)&address, sizeof(address)) == 0)
        return fd;
    ck_assert_int_eq(errno, EADDRINUSE);
    ck_assert_int_eq(close(fd), 0);
    return UA_INVALID_FD;
}

static UA_StatusCode
bindSocket(UA_POSIXConnectionManager *pcm, struct addrinfo *ai, UA_UInt16 *port,
           size_t bound, const void *listenArgs, UA_FD *outSocket,
           UA_Boolean *addrInUse) {
    (void)pcm; (void)ai; (void)listenArgs;
    ck_assert_uint_eq(bound, (*port != 0) ? 1 : 0);

    /* Second address. Any socket will do if there is no collision. */
    if(*port != 0) {
        if(collisions > 0) {
            collisions--;
            *addrInUse = true;
            return UA_STATUSCODE_BADCOMMUNICATIONERROR;
        }
        *outSocket = bindLoopback(0);
        return UA_STATUSCODE_GOOD;
    }

    /* First address. The rejected ports must still be in use, so that the OS
     * cannot choose them again. */
    for(size_t i = 0; i < attempts && !exhaustionError; i++)
        ck_assert_int_eq(bindLoopback(chosen[i]), UA_INVALID_FD);

    *outSocket = bindLoopback((exhaustionError && attempts > 0) ? chosen[0] : 0);
    if(*outSocket == UA_INVALID_FD) {
        *addrInUse = (exhaustionError == EADDRINUSE);
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    }
    ck_assert_uint_eq(UA_EventLoopPOSIX_getPort(*outSocket, port), UA_STATUSCODE_GOOD);
    ck_assert_uint_lt(attempts, MAX_ATTEMPTS + 1);
    chosen[attempts++] = *port;
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
startListening(UA_POSIXConnectionManager *pcm, UA_FD fd, UA_Boolean *addrInUse) {
    (void)pcm;
    ck_assert_uint_eq(registeredSize, 0);
    if(++listenCalls == failListenAt) {
        *addrInUse = true;
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    }
    ck_assert_int_eq(listen(fd, 1), 0);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
registerSocket(UA_POSIXConnectionManager *pcm, struct addrinfo *ai, UA_UInt16 port,
               const void *listenArgs, UA_FD listenSocket) {
    (void)pcm; (void)ai; (void)listenArgs;
    ck_assert_uint_lt(registeredSize, 2);
    registered[registeredSize++] = port;
    ck_assert_int_eq(close(listenSocket), 0);
    return UA_STATUSCODE_GOOD;
}

/* New sockets get the lowest unused descriptors. These are different after a
 * socket was leaked. */
static void
getUnusedDescriptors(UA_FD *fds) {
    for(size_t i = 0; i < MAX_SOCKETS; i++) {
        fds[i] = socket(AF_INET, SOCK_STREAM, 0);
        ck_assert_int_ne(fds[i], UA_INVALID_FD);
    }
    for(size_t i = 0; i < MAX_SOCKETS; i++)
        ck_assert_int_eq(close(fds[i]), 0);
}

/* Open listen sockets for two addresses and a dynamic port */
static void
openListenSockets(unsigned injectedCollisions, int bindError, unsigned listenFailure) {
    collisions = injectedCollisions;
    exhaustionError = bindError;
    listenCalls = 0;
    failListenAt = listenFailure;
    attempts = 0;
    registeredSize = 0;

    UA_EventLoopPOSIX el = {0};
    UA_POSIXConnectionManager manager;
    memset(&manager, 0, sizeof(manager));
    UA_LOCK_INIT(&el.elMutex);
    manager.cm.eventSource.eventLoop = &el.eventLoop;

    struct addrinfo addresses[2];
    memset(addresses, 0, sizeof(addresses));
    addresses[0].ai_next = &addresses[1];

    UA_FD before[MAX_SOCKETS], after[MAX_SOCKETS];
    getUnusedDescriptors(before);
    UA_LOCK(&el.elMutex);
    UA_StatusCode res =
        UA_EventLoopPOSIX_openListenSockets(&manager, addresses, 0, bindSocket,
                                            failListenAt ? startListening : NULL,
                                            registerSocket, NULL);
    UA_UNLOCK(&el.elMutex);
    UA_LOCK_DESTROY(&el.elMutex);

    ck_assert_uint_eq(res, UA_STATUSCODE_GOOD);
    getUnusedDescriptors(after);
    for(size_t i = 0; i < MAX_SOCKETS; i++)
        ck_assert_int_eq(after[i], before[i]);
    for(size_t i = 0; i < registeredSize; i++)
        ck_assert_uint_eq(registered[i], chosen[attempts - 1]);
}

/* Every collision leads to an attempt with another port. Both addresses get the
 * port of the last attempt. */
START_TEST(retryWithAnotherPort) {
    openListenSockets((unsigned)_i, 0, 0);
    ck_assert_uint_eq(attempts, (size_t)_i + 1);
    ck_assert_uint_eq(registeredSize, 2);
} END_TEST

/* Either listen() can fail with EADDRINUSE after both binds succeeded.
 * Announce only the sockets from the new attempt. */
START_TEST(retryListenCollision) {
    openListenSockets(0, 0, (unsigned)_i);
    ck_assert_uint_eq(attempts, 2);
    ck_assert_uint_eq(listenCalls, (unsigned)_i + 2);
    ck_assert_uint_eq(registeredSize, 2);
} END_TEST

/* The number of attempts is limited. Then only the first address is opened. */
START_TEST(retryLimit) {
    openListenSockets(MAX_ATTEMPTS, 0, 0);
    ck_assert_uint_eq(attempts, MAX_ATTEMPTS);
    ck_assert_uint_eq(registeredSize, 1);
} END_TEST

/* Keeping the rejected port in use must not prevent that the first address is
 * opened when there is no other port */
START_TEST(retryWithoutAnotherPort) {
    /* Port exhaustion can report EADDRNOTAVAIL on macOS and FreeBSD. */
    openListenSockets(MAX_ATTEMPTS, _i ? EADDRNOTAVAIL : EADDRINUSE, 0);
    ck_assert_uint_eq(attempts, 2);
    ck_assert_uint_eq(registeredSize, 1);
} END_TEST

int main(void) {
    Suite *suite = suite_create("Listen sockets with a dynamic port");
    TCase *tc = tcase_create("port collisions");
    tcase_add_loop_test(tc, retryWithAnotherPort, 0, MAX_ATTEMPTS);
    tcase_add_loop_test(tc, retryListenCollision, 1, 3);
    tcase_add_test(tc, retryLimit);
    tcase_add_loop_test(tc, retryWithoutAnotherPort, 0, 2);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
