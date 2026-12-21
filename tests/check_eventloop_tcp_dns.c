/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <open62541/plugin/eventloop.h>
#include <check.h>
#include <stdlib.h>
#include <string.h>

#ifdef UA_ARCHITECTURE_WIN32
#include "../arch/win32/eventloop_iocp.h"
#define TestManager UA_ConnectionManagerIOCP
#include <winsock2.h>
#include <ws2tcpip.h>
#define newLoop UA_EventLoop_new_WIN32
#define newTCP UA_ConnectionManager_new_WIN32_TCP
#define closeSocket closesocket
typedef SOCKET TestSocket;
#define INVALID_TEST_SOCKET INVALID_SOCKET
#else
#include "../arch/posix/eventloop_posix.h"
#define TestManager UA_POSIXConnectionManager
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#define newLoop UA_EventLoop_new_POSIX
#define newTCP UA_ConnectionManager_new_POSIX_TCP
#define closeSocket close
typedef int TestSocket;
#define INVALID_TEST_SOCKET -1
#endif

typedef struct {
    uintptr_t id;
    unsigned connecting, connected, failed, cancelled;
    unsigned attempts;
} LogCapture;

static void
captureLog(void *context, UA_LogLevel level, UA_LogCategory category,
           const char *format, va_list args) {
    (void)category;
    if(level == UA_LOGLEVEL_TRACE)
        return;
    LogCapture *capture = (LogCapture*)context;
    UA_String text = UA_STRING_NULL;
    ck_assert_uint_eq(UA_String_vformat(&text, format, args), UA_STATUSCODE_GOOD);
    char line[1024];
    size_t length = text.length < sizeof(line) - 1 ? text.length : sizeof(line) - 1;
    memcpy(line, text.data, length);
    line[length] = 0;
    UA_String_clear(&text);
    if(strncmp(line, "TCP ", 4) != 0)
        return;
    char *end;
    uintptr_t id = (uintptr_t)strtoumax(line + 4, &end, 10);
    if(end == line + 4 || strncmp(end, " | ", 3) != 0)
        return;
    if(strstr(end, "Connecting to ")) {
        if(!capture->id)
            capture->id = id;
        if(id == capture->id) {
            ck_assert_int_eq(level, UA_LOGLEVEL_INFO);
            capture->connecting++;
        }
    }
    if(id != capture->id)
        return;
    if(strstr(end, "Trying ")) {
        ck_assert_int_eq(level, UA_LOGLEVEL_DEBUG);
        capture->attempts++;
    }
    if(strstr(end, "Connected to ")) {
        ck_assert_int_eq(level, UA_LOGLEVEL_INFO);
        capture->connected++;
    }
    if(strstr(end, "Could not connect:")) {
        ck_assert_int_eq(level, UA_LOGLEVEL_WARNING);
        capture->failed++;
    }
    if(strstr(end, "Connection attempt cancelled")) {
        ck_assert_int_eq(level, UA_LOGLEVEL_INFO);
        capture->cancelled++;
    }
    if(strstr(end, " failed:") && !strstr(end, "Could not connect:"))
        ck_assert_int_eq(level, UA_LOGLEVEL_DEBUG);
}

typedef struct {
    uintptr_t id;
    unsigned opening, established, closing, received;
    UA_Boolean cancel;
    UA_Boolean checkSend;
} Connection;

static void
callback(UA_ConnectionManager *cm, uintptr_t id, void *application, void **context,
         UA_ConnectionState state, const UA_KeyValueMap *params, UA_ByteString msg) {
    (void)context; (void)params; (void)msg;
    Connection *c = (Connection*)application;
    ck_assert(id != 0);
    if(c->id)
        ck_assert(c->id == id);
    c->id = id;
    if(state == UA_CONNECTIONSTATE_OPENING) {
        c->opening++;
        if(c->checkSend) {
            UA_ByteString message = UA_BYTESTRING_NULL;
            ck_assert_uint_eq(cm->allocNetworkBuffer(cm, id, &message, 4), UA_STATUSCODE_GOOD);
            memcpy(message.data, "test", 4);
            ck_assert_uint_eq(cm->sendWithConnection(cm, id, &UA_KEYVALUEMAP_NULL, &message),
                              UA_STATUSCODE_BADCONNECTIONCLOSED);
            ck_assert_ptr_null(message.data);
        }
        if(c->cancel)
            ck_assert_uint_eq(cm->closeConnection(cm, id), UA_STATUSCODE_GOOD);
    } else if(state == UA_CONNECTIONSTATE_ESTABLISHED) {
        if(msg.length) c->received += (unsigned)msg.length;
        else c->established++;
    } else if(state == UA_CONNECTIONSTATE_CLOSING) {
        c->closing++;
    }
}

static void
pump(UA_EventLoop *el, unsigned iterations) {
    for(unsigned i = 0; i < iterations; ++i) {
        el->run(el, 1);
    }
}

/* Test both resolver orders without assuming localhost prefers either family.
 * Modes: IPv4, IPv6, refusal, immediate cancellation, pending cancellation,
 * shutdown while pending, literal IPv4/IPv6, concurrent fallback, counter wraparound, and send-state checks. */
START_TEST(dnsFallback) {
    LogCapture capture = {0};
    UA_Logger logger = {captureLog, &capture, NULL};
    UA_EventLoop *el = newLoop(&logger);
    ck_assert_ptr_nonnull(el);
    UA_ConnectionManager *cm = newTCP(UA_STRING("tcp"));
    ck_assert_ptr_nonnull(cm);
    ck_assert_uint_eq(el->registerEventSource(el, &cm->eventSource), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->start(el), UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(cm->closeConnection(cm, 1), UA_STATUSCODE_BADNOTFOUND);

    TestSocket v4 = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    TestSocket v6 = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    ck_assert(v4 != INVALID_TEST_SOCKET);
    ck_assert(v6 != INVALID_TEST_SOCKET);
    int onlyV6 = 1;
    ck_assert_int_eq(setsockopt(v6, IPPROTO_IPV6, IPV6_V6ONLY,
                               (const char*)&onlyV6, sizeof(onlyV6)), 0);
    struct sockaddr_in a4;
    memset(&a4, 0, sizeof(a4));
    a4.sin_family = AF_INET;
    a4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ck_assert_int_eq(bind(v4, (struct sockaddr*)&a4, sizeof(a4)), 0);

#if defined(_WIN32)
    int size = sizeof(a4);
#else
    socklen_t size = sizeof(a4);
#endif
    ck_assert_int_eq(getsockname(v4, (struct sockaddr*)&a4, &size), 0);
    struct sockaddr_in6 a6;
    memset(&a6, 0, sizeof(a6));
    a6.sin6_family = AF_INET6;
    a6.sin6_addr = in6addr_loopback;
    a6.sin6_port = a4.sin_port;
    ck_assert_int_eq(bind(v6, (struct sockaddr*)&a6, sizeof(a6)), 0);
    int family = (_i == 1 || _i == 7) ? AF_INET6 : AF_INET;
    if(_i == 8 || _i == 9) {
        struct addrinfo hints, *addresses = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        ck_assert_int_eq(getaddrinfo("localhost", "1", &hints, &addresses), 0);
        ck_assert_ptr_nonnull(addresses);
        family = addresses->ai_family == AF_INET ? AF_INET6 : AF_INET;
        freeaddrinfo(addresses);
    }
    UA_Boolean success = (_i < 2 || _i >= 6);
    if(success)
        ck_assert_int_eq(listen(family == AF_INET ? v4 : v6, 32), 0);
    /* A bound non-listening socket keeps the refusal case's port reserved. */
    if((_i < 4 || _i >= 6) && _i != 2) {
        if(!success || family != AF_INET) {
            closeSocket(v4);
            v4 = INVALID_TEST_SOCKET;
        }
        if(!success || family != AF_INET6) {
            closeSocket(v6);
            v6 = INVALID_TEST_SOCKET;
        }
    }

    UA_UInt16 port = ntohs(a4.sin_port);
    UA_String hostname = UA_STRING(_i == 6 ? "127.0.0.1" : _i == 7 ? "::1" : "localhost");
    UA_KeyValueMap params = UA_KEYVALUEMAP_NULL;
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "address"), &hostname, &UA_TYPES[UA_TYPES_STRING]);
    UA_KeyValueMap_setScalar(&params, UA_QUALIFIEDNAME(0, "port"), &port, &UA_TYPES[UA_TYPES_UINT16]);
    if(_i == 9)
        ((TestManager*)cm)->connectionIdCounter = UINTPTR_MAX - 1;
    Connection c = {0};
    c.cancel = (_i == 3);
    c.checkSend = (_i == 10);
    ck_assert_uint_eq(cm->openConnection(cm, &params, &c, NULL, callback), UA_STATUSCODE_GOOD);
    if(_i == 4 || _i == 5) {
        /* Cancel after openConnection has returned but before dispatching
         * completions. Refusal can exhaust both addresses in one Linux poll,
         * so pumping first would race cancellation against terminal failure. */
        ck_assert_uint_eq(c.opening, 1);
        ck_assert_uint_eq(c.established, 0);
        ck_assert_uint_eq(c.closing, 0);
        if(_i == 5)
            el->stop(el);
        else
            ck_assert_uint_eq(cm->closeConnection(cm, c.id), UA_STATUSCODE_GOOD);
    }
    UA_DateTime deadline = el->dateTime_nowMonotonic(el) + 30 * UA_DATETIME_SEC;
    while(!c.established && !c.closing && el->dateTime_nowMonotonic(el) < deadline)
        pump(el, 1);
    ck_assert_uint_eq(c.opening, 1);
    ck_assert_uint_eq(c.established, success ? 1 : 0);
    if(_i == 2)
        ck_assert_uint_eq(c.closing, 1);
    if(success) {
        ck_assert_uint_eq(c.closing, 0);
        /* Send through the ID originally returned by OPENING, after fallback. */
        TestSocket accepted = accept(family == AF_INET ? v4 : v6, NULL, NULL);
        ck_assert(accepted != INVALID_TEST_SOCKET);
        if(_i == 8 || _i == 9) {
            /* Multiple records change sockets, then leave the tree in an order
             * unrelated to either their addresses or descriptor numbers. */
            Connection others[15];
            memset(others, 0, sizeof(others));
            for(unsigned j = 0; j < 15; ++j) {
                /* Force another wrap with ID 1 still live: allocation must skip
                 * both zero and the existing record. */
                if(_i == 9 && j == 1)
                    ((TestManager*)cm)->connectionIdCounter = UINTPTR_MAX;
                ck_assert_uint_eq(cm->openConnection(cm, &params, &others[j], NULL,
                                                     callback), UA_STATUSCODE_GOOD);
            }
            for(unsigned j = 0; j < 15; ++j) {
                for(unsigned n = 0; n < 1000 && !others[j].established && !others[j].closing; ++n)
                    pump(el, 1);
                ck_assert_uint_eq(others[j].opening, 1);
                ck_assert_uint_eq(others[j].established, 1);
                ck_assert_uint_eq(others[j].closing, 0);
                if(_i == 9) {
                    ck_assert(c.id == UINTPTR_MAX);
                    ck_assert(others[j].id == j + 1);
                } else {
                    ck_assert(others[j].id > (j ? others[j - 1].id : c.id));
                }
                for(unsigned k = 0; k < j; ++k)
                    ck_assert(others[j].id != others[k].id);
            }
            for(unsigned j = 0; j < 15; ++j)
                ck_assert_uint_eq(cm->closeConnection(cm, others[(j * 7) % 15].id),
                                  UA_STATUSCODE_GOOD);
            for(unsigned j = 0; j < 15; ++j) {
                for(unsigned n = 0; n < 1000 && !others[j].closing; ++n)
                    pump(el, 1);
                ck_assert_uint_eq(others[j].closing, 1);
                ck_assert_uint_eq(cm->closeConnection(cm, others[j].id), UA_STATUSCODE_BADNOTFOUND);
            }
            /* A newly allocated connection must not revive a closed ID. */
            Connection replacement = {0};
            ck_assert_uint_eq(cm->openConnection(cm, &params, &replacement, NULL,
                                                 callback), UA_STATUSCODE_GOOD);
            for(unsigned n = 0; n < 1000 && !replacement.established && !replacement.closing; ++n)
                pump(el, 1);
            ck_assert_uint_eq(replacement.established, 1);
            ck_assert(replacement.id > others[14].id);
            for(unsigned j = 0; j < 15; ++j)
                ck_assert_uint_eq(cm->closeConnection(cm, others[j].id), UA_STATUSCODE_BADNOTFOUND);
            ck_assert_uint_eq(replacement.closing, 0);
            ck_assert_uint_eq(cm->closeConnection(cm, replacement.id), UA_STATUSCODE_GOOD);
            for(unsigned n = 0; n < 1000 && !replacement.closing; ++n)
                pump(el, 1);
            ck_assert_uint_eq(replacement.closing, 1);
        }
        UA_ByteString message = UA_BYTESTRING_NULL;
        ck_assert_uint_eq(cm->allocNetworkBuffer(cm, c.id, &message, 4), UA_STATUSCODE_GOOD);
        memcpy(message.data, "test", 4);
        ck_assert_uint_eq(cm->sendWithConnection(cm, c.id, &UA_KEYVALUEMAP_NULL, &message), UA_STATUSCODE_GOOD);
        pump(el, 5);
#ifdef UA_ARCHITECTURE_WIN32
        DWORD timeout = 1000;
#else
        struct timeval timeout = {1, 0};
#endif
        ck_assert_int_eq(setsockopt(accepted, SOL_SOCKET, SO_RCVTIMEO,
                                   (const char*)&timeout, sizeof(timeout)), 0);
        char received[4];
        ck_assert_int_eq(recv(accepted, received, 4, MSG_WAITALL), 4);
        ck_assert_int_eq(memcmp(received, "test", 4), 0);
        ck_assert_int_eq(send(accepted, "echo", 4, 0), 4);
        for(unsigned i = 0; i < 100 && c.received != 4; ++i)
            pump(el, 1);
        ck_assert_uint_eq(c.received, 4);
        ck_assert_uint_eq(c.closing, 0);
        ck_assert_uint_eq(cm->closeConnection(cm, c.id), UA_STATUSCODE_GOOD);
        if(c.checkSend) {
            UA_ByteString closedMessage = UA_BYTESTRING_NULL;
            ck_assert_uint_eq(cm->allocNetworkBuffer(cm, c.id, &closedMessage, 4), UA_STATUSCODE_GOOD);
            memcpy(closedMessage.data, "test", 4);
            ck_assert_uint_eq(cm->sendWithConnection(cm, c.id, &UA_KEYVALUEMAP_NULL, &closedMessage),
                              UA_STATUSCODE_BADCONNECTIONCLOSED);
            ck_assert_ptr_null(closedMessage.data);
        }
        closeSocket(accepted);
    }
    UA_KeyValueMap_clear(&params);
    el->stop(el);
    for(unsigned i = 0; i < 1000 && el->state != UA_EVENTLOOPSTATE_STOPPED; ++i)
        pump(el, 1);
    ck_assert_uint_eq(c.closing, 1);
    ck_assert(capture.id == c.id);
    ck_assert_uint_eq(capture.connecting, 1);
    ck_assert_uint_eq(capture.connected, success ? 1 : 0);
    ck_assert_uint_eq(capture.failed, _i == 2 ? 1 : 0);
    ck_assert_uint_eq(capture.cancelled, (_i >= 3 && _i <= 5) ? 1 : 0);
#if UA_LOGLEVEL <= 200
    if(success || _i == 2)
        ck_assert(capture.attempts > 0);
#endif
    ck_assert_uint_eq(cm->closeConnection(cm, c.id), UA_STATUSCODE_BADNOTFOUND);
    UA_ByteString stale = UA_BYTESTRING_NULL;
    ck_assert_uint_eq(cm->allocNetworkBuffer(cm, c.id, &stale, 4), UA_STATUSCODE_GOOD);
    ck_assert(cm->sendWithConnection(cm, c.id, &UA_KEYVALUEMAP_NULL, &stale) != UA_STATUSCODE_GOOD);
    ck_assert_uint_eq(el->state, UA_EVENTLOOPSTATE_STOPPED);
    ck_assert_uint_eq(el->free(el), UA_STATUSCODE_GOOD);
    if(v4 != INVALID_TEST_SOCKET)
        closeSocket(v4);
    if(v6 != INVALID_TEST_SOCKET)
        closeSocket(v6);
} END_TEST

int main(void) {
    Suite *suite = suite_create("TCP DNS fallback");
    TCase *tc = tcase_create("dual stack");
    tcase_set_timeout(tc, 40);
    tcase_add_loop_test(tc, dnsFallback, 0, 11);
    suite_add_tcase(suite, tc);
    SRunner *runner = srunner_create(suite);
    srunner_set_fork_status(runner, CK_NOFORK);
    srunner_run_all(runner, CK_NORMAL);
    int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
