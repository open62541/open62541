/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 *    Copyright 2025 (c) Fraunhofer IOSB (Author: Noel Graf)
 */

#include "open62541/types.h"

#include "eventloop_lwip.h"
#include "../common/eventloop_common.h"

#if defined(UA_ARCHITECTURE_LWIP)

/* Configuration parameters */
#define TCP_MANAGERPARAMS 2

static UA_KeyValueRestriction tcpManagerParams[TCP_MANAGERPARAMS] = {
    {{0, UA_STRING_STATIC("recv-bufsize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false},
    {{0, UA_STRING_STATIC("send-bufsize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false}
};

#define TCP_PARAMETERSSIZE 7
#define TCP_PARAMINDEX_RECVBUF 0
#define TCP_PARAMINDEX_ADDR 1
#define TCP_PARAMINDEX_PORT 2
#define TCP_PARAMINDEX_LISTEN 3
#define TCP_PARAMINDEX_VALIDATE 4
#define TCP_PARAMINDEX_REUSE 5
#define TCP_PARAMINDEX_INIT_INTERFACE 6

static UA_KeyValueRestriction TCPConfigParameters[TCP_PARAMETERSSIZE] = {
    {{0, UA_STRING_STATIC("recv-bufsize")}, &UA_TYPES[UA_TYPES_UINT32], false, true, false},
    {{0, UA_STRING_STATIC("address")}, &UA_TYPES[UA_TYPES_STRING], false, true, true},
    {{0, UA_STRING_STATIC("port")}, &UA_TYPES[UA_TYPES_UINT16], true, true, false},
    {{0, UA_STRING_STATIC("listen")}, &UA_TYPES[UA_TYPES_BOOLEAN], false, true, false},
    {{0, UA_STRING_STATIC("validate")}, &UA_TYPES[UA_TYPES_BOOLEAN], false, true, false},
    {{0, UA_STRING_STATIC("reuse")}, &UA_TYPES[UA_TYPES_BOOLEAN], false, true, false},
    {{0, UA_STRING_STATIC("init-interface")}, &UA_TYPES[UA_TYPES_BOOLEAN], false, true, false}
};

typedef struct {
    UA_RegisteredFD rfd;
#if UA_HAS_GETADDRINFO
    struct addrinfo *addresses;
    struct addrinfo *currentAddress; /* Retained until this attempt completes. */
#endif

    UA_ConnectionManager_connectionCallback applicationCB;
    void *application;
    void *context;
} TCP_FD;

static void
TCP_shutdown(UA_ConnectionManager *cm, TCP_FD *conn);

/* Do not merge packets on the socket (disable Nagle's algorithm) */
static UA_StatusCode
TCP_setNoNagle(UA_FD sockfd) {
    int val = 1;
    int res = UA_setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &val, sizeof(val));
    if(res < 0)
        return UA_STATUSCODE_BADINTERNALERROR;
    return UA_STATUSCODE_GOOD;
}

/* Candidate ownership belongs to the logical connection, not a socket. */
static void
TCP_clearCandidates(TCP_FD *conn) {
#if UA_HAS_GETADDRINFO
    if(conn->addresses)
        UA_freeaddrinfo(conn->addresses);
    conn->addresses = conn->currentAddress = NULL;
#else
    (void)conn;
#endif
}

static void
TCP_logCandidate(TCP_FD *conn, UA_LogLevel level, const char *action, int error) {
    UA_EventLoop *el = conn->rfd.es->eventLoop;
#if UA_HAS_GETADDRINFO
    struct addrinfo *ai = conn->currentAddress;
    if(ai) {
        UA_TCP_logAddress(el->logger, conn->rfd.connectionId,
                          level, action, ai->ai_addr, ai->ai_addrlen,
                          (uintptr_t)conn->rfd.fd, error);
        return;
    }
#endif
    if(error)
        UA_LOG_DEBUG(el->logger, UA_LOGCATEGORY_NETWORK,
                     "TCP %" PRIuPTR " | Connection attempt failed: %s (%d)",
                     conn->rfd.connectionId, strerror(error), error);
    else {
        struct sockaddr_storage peer;
        socklen_t length = sizeof(peer);
        if(lwip_getpeername(conn->rfd.fd, (struct sockaddr*)&peer, &length) == 0)
            UA_TCP_logAddress(el->logger, conn->rfd.connectionId,
                              level, action, (struct sockaddr*)&peer, length,
                              (uintptr_t)conn->rfd.fd, 0);
    }
}

#if UA_HAS_GETADDRINFO
static UA_FD
TCP_tryNextAddress(TCP_FD *conn, UA_Boolean validate) {
    UA_EventLoop *el = conn->rfd.es->eventLoop;
    /* A retained candidate is the previous attempt; NULL starts the list. */
    for(conn->currentAddress = conn->currentAddress ?
            conn->currentAddress->ai_next : conn->addresses;
        conn->currentAddress; conn->currentAddress = conn->currentAddress->ai_next) {
        struct addrinfo *ai = conn->currentAddress;
        UA_FD fd = UA_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if(fd == UA_INVALID_FD) {
            int error = UA_ERRNO;
            UA_TCP_logAddress(el->logger, conn->rfd.connectionId,
                              UA_LOGLEVEL_DEBUG, "", ai->ai_addr, ai->ai_addrlen, 0, error);
            continue;
        }
        UA_StatusCode res = UA_EventLoopLWIP_setNonBlocking(fd);
        res |= UA_EventLoopLWIP_setNoSigPipe(fd);
        res |= TCP_setNoNagle(fd);
        if(res == UA_STATUSCODE_GOOD) {
            if(validate)
                return fd;
            UA_TCP_logAddress(el->logger, conn->rfd.connectionId,
                              UA_LOGLEVEL_DEBUG, "Trying", ai->ai_addr, ai->ai_addrlen,
                              (uintptr_t)fd, 0);
            int error = UA_connect(fd, ai->ai_addr, (int)ai->ai_addrlen);
            if(error == 0 || UA_ERRNO == UA_INPROGRESS || UA_ERRNO == UA_WOULDBLOCK)
                return fd;
        }
        int error = UA_ERRNO;
        UA_TCP_logAddress(el->logger, conn->rfd.connectionId,
                          UA_LOGLEVEL_DEBUG, "", ai->ai_addr, ai->ai_addrlen,
                          (uintptr_t)fd, error);
        UA_close(fd);
    }
    if(!validate)
        UA_LOG_WARNING(el->logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Could not connect: all resolved addresses failed",
                       conn->rfd.connectionId);
    TCP_clearCandidates(conn);
    return UA_INVALID_FD;
}
#endif

/* Deferred so events already collected for the old socket cannot be mistaken
 * for activity on its replacement. The application sees the same connection ID. */
static void
TCP_retry(void *application, void *context) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)application;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)pcm->cm.eventSource.eventLoop;
    TCP_FD *conn = (TCP_FD*)context;
    UA_LOCK(&el->elMutex);
    conn->rfd.dc.callback = NULL;
#if UA_HAS_GETADDRINFO
    UA_FD fd = TCP_tryNextAddress(conn, false);
    if(fd != UA_INVALID_FD) {
        UA_EventLoopLWIP_deregisterFD(el, &conn->rfd);
        UA_close(conn->rfd.fd);
        conn->rfd.fd = fd;
        if(UA_EventLoopLWIP_registerFD(el, &conn->rfd) == UA_STATUSCODE_GOOD) {
            UA_UNLOCK(&el->elMutex);
            return;
        }
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Could not connect: socket registration failed",
                       conn->rfd.connectionId);
    }
#endif
    TCP_shutdown(&pcm->cm, conn);
    UA_UNLOCK(&el->elMutex);
}

static void
TCP_connectionError(UA_ConnectionManager *cm, TCP_FD *conn, int error) {
    UA_EventLoop *el = cm->eventSource.eventLoop;
    if(conn->rfd.listenEvents & UA_FDEVENT_OUT) {
        TCP_logCandidate(conn, UA_LOGLEVEL_DEBUG, "", error);
#if UA_HAS_GETADDRINFO
        if(conn->currentAddress->ai_next) {
            conn->rfd.dc.callback = TCP_retry;
            conn->rfd.dc.application = cm;
            conn->rfd.dc.context = conn;
            el->addDelayedCallback(el, &conn->rfd.dc);
            return;
        }
#endif
        UA_LOG_WARNING(el->logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Could not connect: all resolved addresses failed",
                       conn->rfd.connectionId);
    } else {
        UA_LOG_WARNING(el->logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Connection lost: %s (%d)",
                       conn->rfd.connectionId, strerror(error), error);
    }
    TCP_shutdown(cm, conn);
}

/* Test if the ConnectionManager can be stopped */
static void
TCP_checkStopped(UA_LWIPConnectionManager *pcm) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)pcm->cm.eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

    if(pcm->fdsSize == 0 &&
       pcm->cm.eventSource.state == UA_EVENTSOURCESTATE_STOPPING) {
        UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "TCP\t| All sockets closed, the EventLoop has stopped");
        pcm->cm.eventSource.state = UA_EVENTSOURCESTATE_STOPPED;
    }
}

static void
TCP_delayedClose(void *application, void *context) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)application;
    UA_ConnectionManager *cm = &pcm->cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    TCP_FD *conn = (TCP_FD*)context;

    UA_LOCK(&el->elMutex);

    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                 "TCP %" PRIuPTR " | Delayed closing of the connection",
                 conn->rfd.connectionId);

    /* Ensure reuse is possible right away. Port-stealing is no longer an issue
     * as the socket gets closed anyway. And we do not want to wait for the
     * timeout to open a new socket for the same address and port. */
    UA_EventLoopLWIP_setReusable(conn->rfd.fd);

    /* Deregister from the EventLoop */
    UA_EventLoopLWIP_deregisterFD(el, &conn->rfd);

    /* Deregister internally */
    ZIP_REMOVE(UA_FDTree, &pcm->fds, &conn->rfd);
    UA_assert(pcm->fdsSize > 0);
    pcm->fdsSize--;

    /* Signal closing to the application */
    UA_UNLOCK(&el->elMutex);
    conn->applicationCB(cm, conn->rfd.connectionId,
                        conn->application, &conn->context,
                        UA_CONNECTIONSTATE_CLOSING,
                        &UA_KEYVALUEMAP_NULL, UA_BYTESTRING_NULL);
    UA_LOCK(&el->elMutex);

    /* Close the socket */
    int ret = UA_close(conn->rfd.fd);
    if(ret == 0) {
        UA_LOG_INFO(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                    "TCP %" PRIuPTR " | Connection closed", conn->rfd.connectionId);
    } else {
        UA_LOG_SOCKET_ERRNO_WRAP(
           UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                          "TCP %" PRIuPTR " | Could not close the socket (%s)",
                          conn->rfd.connectionId, errno_str));
    }

    UA_free(conn);

    /* Check if this was the last connection for a closing ConnectionManager */
    TCP_checkStopped(pcm);

    UA_UNLOCK(&el->elMutex);
}

static int
getSockError(TCP_FD *conn) {
    int error = 0;
    socklen_t errlen = sizeof(int);
    int err = UA_getsockopt(conn->rfd.fd, SOL_SOCKET, SO_ERROR, &error, &errlen);
    return (err == 0) ? error : UA_ERRNO;
}

/* Gets called when a connection socket opens, receives data or closes */
static void
TCP_connectionSocketCallback(UA_EventSource *es, UA_RegisteredFD *rfd,
                             short event) {
    UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
    TCP_FD *conn = (TCP_FD*)rfd;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);
    if(conn->rfd.dc.callback)
        return;

    UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                 "TCP %" PRIuPTR " | Activity on the socket",
                 conn->rfd.connectionId);

    /* Error. The connection has closed. */
    if(event == UA_FDEVENT_ERR) {
        TCP_connectionError(cm, conn, getSockError(conn));
        return;
    }

    /* Write-Event, a new connection has opened. But some errors come as an
     * out-event. For example if the remote side could not be reached to
     * initiate the connection. So we check manually for error conditions on
     * the socket. */
    if(event == UA_FDEVENT_OUT) {
        int error = getSockError(conn);
        if(error != 0) {
            TCP_connectionError(cm, conn, error);
            return;
        }

        TCP_logCandidate(conn, UA_LOGLEVEL_INFO, "Connected to", 0);

        TCP_clearCandidates(conn);

        /* Now we are interested in read-events. */
        conn->rfd.listenEvents = UA_FDEVENT_IN;
        UA_EventLoopLWIP_modifyFD(el, &conn->rfd);

        /* A new socket has opened. Signal it to the application. */
        UA_UNLOCK(&el->elMutex);
        conn->applicationCB(cm, conn->rfd.connectionId,
                            conn->application, &conn->context,
                            UA_CONNECTIONSTATE_ESTABLISHED,
                            &UA_KEYVALUEMAP_NULL, UA_BYTESTRING_NULL);
        UA_LOCK(&el->elMutex);
        return;
    }

    UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                 "TCP %" PRIuPTR " | Allocate receive buffer",
                 conn->rfd.connectionId);

    /* Use the already allocated receive-buffer */
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_ByteString response = pcm->rxBuffer;

    /* Receive */
    ssize_t ret = UA_recv(conn->rfd.fd, (char*)response.data,
                          response.length, MSG_DONTWAIT);

    /* Receive has failed */
    if(ret <= 0) {
        if(UA_ERRNO == UA_INTERRUPTED ||
           UA_ERRNO == UA_WOULDBLOCK ||
           UA_ERRNO == UA_AGAIN)
            return; /* Temporary error on an non-blocking socket */

        if(ret < 0)
            UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                           "TCP %" PRIuPTR " | Receive failed: %s (%d)",
                           conn->rfd.connectionId, strerror(UA_ERRNO), UA_ERRNO);
        TCP_shutdown(cm, conn);
        return;
    }

    UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                 "TCP %" PRIuPTR " | Received message of size %u",
                 conn->rfd.connectionId, (unsigned)ret);

    /* Callback to the application layer */
    response.length = (size_t)ret; /* Set the length of the received buffer */
    UA_UNLOCK(&el->elMutex);
    conn->applicationCB(cm, conn->rfd.connectionId,
                        conn->application, &conn->context,
                        UA_CONNECTIONSTATE_ESTABLISHED,
                        &UA_KEYVALUEMAP_NULL, response);
    UA_LOCK(&el->elMutex);
}

/* Gets called when a new connection opens or if the listenSocket is closed */
static void
TCP_listenSocketCallback(UA_EventSource *es, UA_RegisteredFD *rfd, short event) {
    UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
    TCP_FD *conn = (TCP_FD*)rfd;
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                 "TCP %" PRIuPTR " | Callback on server socket",
                 conn->rfd.connectionId);

    /* Try to accept a new connection */
    struct sockaddr_storage remote;
    socklen_t remote_size = sizeof(remote);
    UA_FD newsockfd = lwip_accept(conn->rfd.fd, (struct sockaddr*)&remote, &remote_size);
    if(newsockfd == UA_INVALID_FD) {
        /* Temporary error -- retry */
        if(UA_ERRNO == UA_INTERRUPTED)
            return;

        /* Close the listen socket */
        if(cm->eventSource.state != UA_EVENTSOURCESTATE_STOPPING) {
            UA_LOG_SOCKET_ERRNO_WRAP(
                UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                               "TCP %" PRIuPTR " | Error %s, closing the server socket",
                               conn->rfd.connectionId, errno_str));
        }

        TCP_shutdown(cm, conn);
        return;
    }

    /* Log the name of the remote host */
    char hoststr[UA_MAXHOSTNAME_LENGTH];
    int get_res = UA_getnameinfo((struct sockaddr *)&remote, sizeof(remote),
                                 hoststr, sizeof(hoststr),
                                 NULL, 0, NI_NUMERICHOST);
    if(get_res != 0) {
        UA_LOG_SOCKET_ERRNO_WRAP(
           UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                          "TCP %" PRIuPTR " | getnameinfo(...) could not resolve the "
                          "hostname (%s)", conn->rfd.connectionId, errno_str));
    }

    /* Configure the new socket */
    UA_StatusCode res = UA_STATUSCODE_GOOD;
    /* res |= UA_EventLoopLWIP_setNonBlocking(newsockfd); Inherited from the listen-socket */
    res |= UA_EventLoopLWIP_setNoSigPipe(newsockfd); /* Suppress interrupts from the socket */
    res |= TCP_setNoNagle(newsockfd);     /* Disable Nagle's algorithm */
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_SOCKET_ERRNO_WRAP(
            UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                           "TCP | Error setting the TCP options (%s)", errno_str));
        /* Close the new socket */
        UA_close(newsockfd);
        return;
    }

    /* Allocate the UA_RegisteredFD */
    TCP_FD *newConn = (TCP_FD*)UA_calloc(1, sizeof(TCP_FD));
    if(!newConn) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Error allocating memory for the socket");
        UA_close(newsockfd);
        return;
    }

    newConn->rfd.fd = newsockfd;
    newConn->rfd.listenEvents = UA_FDEVENT_IN;
    newConn->rfd.es = &cm->eventSource;
    newConn->rfd.eventSourceCB = TCP_connectionSocketCallback;
    newConn->applicationCB = conn->applicationCB;
    newConn->application = conn->application;
    newConn->context = conn->context;

    /* Register in the EventLoop. Signal to the user if registering failed. */
    res = UA_EventLoopLWIP_registerFD(el, &newConn->rfd);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Error registering the socket");
        UA_free(newConn);
        UA_close(newsockfd);
        return;
    }

    /* Register internally in the EventSource */
    /* Zero is reserved; skip live IDs if the counter wraps. */
    do {
        newConn->rfd.connectionId = ++pcm->connectionIdCounter;
    } while(!newConn->rfd.connectionId ||
            ZIP_FIND(UA_FDTree, &pcm->fds, &newConn->rfd.connectionId));
    ZIP_INSERT(UA_FDTree, &pcm->fds, &newConn->rfd);
    pcm->fdsSize++;
    UA_TCP_logAddress(el->eventLoop.logger, newConn->rfd.connectionId,
                      UA_LOGLEVEL_INFO, "Accepted connection from",
                      (struct sockaddr*)&remote, sizeof(remote), (uintptr_t)newsockfd, 0);

    /* Forward the remote hostname to the application */
    UA_KeyValuePair kvp;
    kvp.key = UA_QUALIFIEDNAME(0, "remote-address");
    UA_String hostName = UA_STRING(hoststr);
    UA_Variant_setScalar(&kvp.value, &hostName, &UA_TYPES[UA_TYPES_STRING]);

    UA_KeyValueMap kvm;
    kvm.mapSize = 1;
    kvm.map = &kvp;

    /* The socket has opened. Signal it to the application. */
    UA_UNLOCK(&el->elMutex);
    newConn->applicationCB(cm, newConn->rfd.connectionId,
                           newConn->application, &newConn->context,
                           UA_CONNECTIONSTATE_ESTABLISHED,
                           &kvm, UA_BYTESTRING_NULL);
    UA_LOCK(&el->elMutex);
}

static UA_StatusCode
TCP_registerListenSocket(UA_LWIPConnectionManager *pcm, struct addrinfo *ai,
                         const char *hostname, UA_UInt16 port,
                         void *application, void *context,
                         UA_ConnectionManager_connectionCallback connectionCallback,
                         UA_Boolean validate, UA_Boolean reuseaddr) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)pcm->cm.eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

    /* Translate INADDR_ANY to IPv4/IPv6 address */
    char addrstr[UA_MAXHOSTNAME_LENGTH];
    int get_res = UA_getnameinfo(ai->ai_addr, ai->ai_addrlen,
                                 addrstr, sizeof(addrstr), NULL, 0, 0);
    if(get_res != 0) {
        get_res = UA_getnameinfo(ai->ai_addr, ai->ai_addrlen,
                                 addrstr, sizeof(addrstr),
                                 NULL, 0, NI_NUMERICHOST);
        if(get_res != 0) {
            addrstr[0] = 0;
            UA_LOG_SOCKET_ERRNO_WRAP(
                UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                               "TCP\t| getnameinfo(...) could not resolve the "
                               "hostname (%s)", errno_str));
        }
    }

    /* Create the server socket */
    UA_FD listenSocket = UA_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if(listenSocket == UA_INVALID_FD) {
        UA_LOG_SOCKET_ERRNO_WRAP(
           UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                          "TCP | Error opening the listen socket for "
                          "\"%s\" on port %u (%s)", addrstr, port, errno_str));
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Some Linux distributions have net.ipv6.bindv6only not activated. So
     * sockets can double-bind to IPv4 and IPv6. This leads to problems. Use
     * AF_INET6 sockets only for IPv6. */
#if UA_IPV6
    int optval = 1;
    if(ai->ai_family == AF_INET6 &&
       UA_setsockopt(listenSocket, IPPROTO_IPV6, IPV6_V6ONLY,
                     (const char*)&optval, sizeof(optval)) == -1) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Could not set an IPv6 socket to IPv6 only");
        UA_close(listenSocket);
        return UA_STATUSCODE_BADINTERNALERROR;
    }
#endif

    /* Allow rebinding to the IP/port combination. Eg. to restart the server. */
    if(reuseaddr &&
       UA_EventLoopLWIP_setReusable(listenSocket) != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Could not make the socket addr reusable");
        UA_close(listenSocket);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Set the socket non-blocking */
    if(UA_EventLoopLWIP_setNonBlocking(listenSocket) != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Could not set the socket non-blocking");
        UA_close(listenSocket);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Suppress interrupts from the socket */
    if(UA_EventLoopLWIP_setNoSigPipe(listenSocket) != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Could not disable SIGPIPE");
        UA_close(listenSocket);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Bind socket to address */
    int ret = UA_bind(listenSocket, ai->ai_addr, (socklen_t)ai->ai_addrlen);

    /* Query the assigned port only after a successful bind. */
    if(port == 0 && ret == 0) {
        struct sockaddr_storage local;
        memset(&local, 0, sizeof(local));
        socklen_t len = sizeof(local);
        if(UA_getsockname(listenSocket, (struct sockaddr*)&local, &len) != 0) {
            UA_LOG_SOCKET_ERRNO_WRAP(
                UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                               "TCP %u\t| getsockname failed (%s)",
                               (unsigned)listenSocket, errno_str));
            UA_close(listenSocket);
            return UA_STATUSCODE_BADINTERNALERROR;
        }
#if UA_IPV6
        if(local.ss_family == AF_INET6)
            port = ntohs(((struct sockaddr_in6*)&local)->sin6_port);
        else
#endif
            port = ntohs(((struct sockaddr_in*)&local)->sin_port);
    }

    /* If the INADDR_ANY is used, use the local hostname */
    char hoststr[UA_MAXHOSTNAME_LENGTH];
    if(hostname) {
        UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                    "TCP | Creating listen socket for \"%s\" on port %u", hostname, port);
    } else {
        UA_gethostname(hoststr, UA_MAXHOSTNAME_LENGTH);
        hostname = hoststr;
        UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                    "TCP | Creating listen socket for \"%s\" "
                    "(with local hostname \"%s\") on port %u", addrstr, hostname, port);
    }

    if(ret < 0) {
        UA_LOG_SOCKET_ERRNO_WRAP(
           UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                          "TCP | Error binding the socket to the address %s (%s)", hostname, errno_str));
        UA_close(listenSocket);
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    }

    /* Only validate, don't actually start listening */
    if(validate) {
        UA_EventLoopLWIP_setReusable(listenSocket); /* Ensure reuse is possible */
        UA_close(listenSocket);
        return UA_STATUSCODE_GOOD;
    }

    /* Start listening */
    if(UA_listen(listenSocket, UA_MAXBACKLOG) < 0) {
        UA_LOG_SOCKET_ERRNO_WRAP(
           UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                          "TCP | Error listening on the socket (%s)", errno_str));
        UA_EventLoopLWIP_setReusable(listenSocket); /* Ensure reuse is possible */
        UA_close(listenSocket);
        return UA_STATUSCODE_BADCOMMUNICATIONERROR;
    }

    /* Allocate the connection */
    TCP_FD *newConn = (TCP_FD*)UA_calloc(1, sizeof(TCP_FD));
    if(!newConn) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Error allocating memory for the socket");
        UA_EventLoopLWIP_setReusable(listenSocket); /* Ensure reuse is possible */
        UA_close(listenSocket);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    newConn->rfd.fd = listenSocket;
    newConn->rfd.listenEvents = UA_FDEVENT_IN;
    newConn->rfd.es = &pcm->cm.eventSource;
    newConn->rfd.eventSourceCB = TCP_listenSocketCallback;
    newConn->applicationCB = connectionCallback;
    newConn->application = application;
    newConn->context = context;

    /* Register in the EventLoop */
    UA_StatusCode res = UA_EventLoopLWIP_registerFD(el, &newConn->rfd);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP | Error registering the socket");
        UA_free(newConn);
        UA_EventLoopLWIP_setReusable(listenSocket); /* Ensure reuse is possible */
        UA_close(listenSocket);
        return res;
    }

    /* Register internally */
    /* Zero is reserved; skip live IDs if the counter wraps. */
    do {
        newConn->rfd.connectionId = ++pcm->connectionIdCounter;
    } while(!newConn->rfd.connectionId ||
            ZIP_FIND(UA_FDTree, &pcm->fds, &newConn->rfd.connectionId));
    ZIP_INSERT(UA_FDTree, &pcm->fds, &newConn->rfd);
    pcm->fdsSize++;
    UA_TCP_logAddress(el->eventLoop.logger, newConn->rfd.connectionId,
                      UA_LOGLEVEL_INFO, "Listening on", ai->ai_addr, ai->ai_addrlen,
                      (uintptr_t)listenSocket, 0);

    /* Set up the callback parameters */
    UA_String listenAddress = UA_STRING((char*)(uintptr_t)hostname);
    UA_KeyValuePair params[2];
    params[0].key = UA_QUALIFIEDNAME(0, "listen-address");
    UA_Variant_setScalar(&params[0].value, &listenAddress, &UA_TYPES[UA_TYPES_STRING]);
    params[1].key = UA_QUALIFIEDNAME(0, "listen-port");
    UA_Variant_setScalar(&params[1].value, &port, &UA_TYPES[UA_TYPES_UINT16]);
    UA_KeyValueMap paramMap = {2, params};

    /* Announce the listen-socket in the application */
    UA_UNLOCK(&el->elMutex);
    connectionCallback(&pcm->cm, newConn->rfd.connectionId,
                       application, &newConn->context,
                       UA_CONNECTIONSTATE_ESTABLISHED,
                       &paramMap, UA_BYTESTRING_NULL);
    UA_LOCK(&el->elMutex);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
TCP_registerListenSockets(UA_LWIPConnectionManager *pcm, const char *hostname,
                          UA_UInt16 port, void *application, void *context,
                          UA_ConnectionManager_connectionCallback connectionCallback,
                          UA_Boolean validate, UA_Boolean reuseaddr) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)pcm->cm.eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

#if UA_HAS_GETADDRINFO
    /* Create a string for the port */
    char portstr[6];
    mp_snprintf(portstr, sizeof(portstr), "%d", port);

    /* Get all the interface and IPv4/6 combinations for the configured hostname */
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof hints);
#if UA_IPV6
    hints.ai_family = AF_UNSPEC; /* Allow IPv4 and IPv6 */
#else
    hints.ai_family = AF_INET;   /* IPv4 only */
#endif
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;

    int retcode = UA_getaddrinfo(hostname, portstr, &hints, &res);
    if(retcode != 0) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP\t| Lookup for \"%s\" on port %u failed (%s)",
                       hostname, port, strerror(retcode));
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Add listen sockets. Report success if at least one listen socket was
     * established; otherwise report the first failure so the caller sees the real
     * status code (e.g. a bind failure on an occupied port) instead of a value
     * merged bit-by-bit across the addresses. */
    UA_Boolean anyListenSocket = false;
    UA_StatusCode firstError = UA_STATUSCODE_GOOD;
    struct addrinfo *ai = res;
    while(ai) {
        UA_StatusCode rv = TCP_registerListenSocket(pcm, ai, hostname, port, application, context,
                                                    connectionCallback, validate, reuseaddr);
        if(rv == UA_STATUSCODE_GOOD)
            anyListenSocket = true;
        else if(firstError == UA_STATUSCODE_GOOD)
            firstError = rv;
        ai = ai->ai_next;
    }
    UA_freeaddrinfo(res);

    return anyListenSocket ? UA_STATUSCODE_GOOD : firstError;
#else
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
#if UA_IPV6
    hints.ai_family = AF_UNSPEC; /* Allow IPv4 and IPv6 */
#else
    hints.ai_family = AF_INET;   /* IPv4 only */
#endif
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;

    /* TODO: What happens with IPv6 and specific ip? */
    /*Set up the sockaddr_in structure for IPv4 */
    struct sockaddr_in addr4;
    memset(&addr4, 0, sizeof addr4);
    addr4.sin_family = AF_INET;
    addr4.sin_port = htons(port);
    addr4.sin_addr.s_addr = htonl(INADDR_ANY);

    /* Manually set ai_addr and ai_addrlen */
    hints.ai_addr = (struct sockaddr *)&addr4;
    hints.ai_addrlen = sizeof(addr4);

    return TCP_registerListenSocket(pcm, &hints, hostname, port, application, context,
                                    connectionCallback, validate, reuseaddr);
#endif
}

/* Close the connection via a delayed callback */
static void
TCP_shutdown(UA_ConnectionManager *cm, TCP_FD *conn) {
    /* Already closing - nothing to do */
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

    TCP_clearCandidates(conn);
    if(conn->rfd.dc.callback == TCP_retry) {
        conn->rfd.dc.callback = TCP_delayedClose;
        return;
    }

    if(conn->rfd.dc.callback) {
        UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "TCP %" PRIuPTR " | Cannot shutdown - already triggered",
                     conn->rfd.connectionId);
        return;
    }

    /* Shutdown the socket to cancel the current select/epoll */
    UA_shutdown(conn->rfd.fd, UA_SHUT_RDWR);

    UA_LOG_DEBUG(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                 "TCP %" PRIuPTR " | Shutdown triggered",
                 conn->rfd.connectionId);

    /* Add to the delayed callback list. Will be cleaned up in the next
     * iteration. */
    UA_DelayedCallback *dc = &conn->rfd.dc;
    dc->callback = TCP_delayedClose;
    dc->application = cm;
    dc->context = conn;

    /* Adding a delayed callback does not take a lock */
    UA_EventLoopLWIP_addDelayedCallback((UA_EventLoop*)el, dc);
}

static UA_StatusCode
TCP_shutdownConnection(UA_ConnectionManager *cm, uintptr_t connectionId) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP *)cm->eventSource.eventLoop;
    UA_LOCK(&el->elMutex);

    TCP_FD *conn = (TCP_FD*)ZIP_FIND(UA_FDTree, &pcm->fds, &connectionId);
    if(!conn) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Cannot close: connection not found",
                       connectionId);
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADNOTFOUND;
    }

    if((conn->rfd.listenEvents & UA_FDEVENT_OUT) &&
       (!conn->rfd.dc.callback || conn->rfd.dc.callback == TCP_retry))
        UA_LOG_INFO(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                    "TCP %" PRIuPTR " | Connection attempt cancelled", conn->rfd.connectionId);
    TCP_shutdown(cm, conn);

    UA_UNLOCK(&el->elMutex);
    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
TCP_sendWithConnection(UA_ConnectionManager *cm, uintptr_t connectionId,
                       const UA_KeyValueMap *params, UA_ByteString *buf) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    int error = 0;
    struct pollfd pollFd = {0};
    pollFd.events = UA_POLLOUT;
    size_t nWritten = 0;
    do {
        /* Keep lookup and the non-blocking send together. A concurrent close
         * must not redirect this send to a reused descriptor. Recheck after
         * every wait; never hold the event-loop lock while waiting. */
        UA_LOCK(&el->elMutex);
        TCP_FD *conn = (TCP_FD*)ZIP_FIND(UA_FDTree, &pcm->fds, &connectionId);
        if(!conn || conn->rfd.dc.callback ||
           conn->rfd.eventSourceCB != TCP_connectionSocketCallback ||
           conn->rfd.listenEvents != UA_FDEVENT_IN) {
            UA_UNLOCK(&el->elMutex);
            UA_EventLoopLWIP_freeNetworkBuffer(cm, connectionId, buf);
            return UA_STATUSCODE_BADCONNECTIONCLOSED;
        }
        pollFd.fd = conn->rfd.fd;
        UA_LOG_TRACE(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "TCP %" PRIuPTR " | Attempting to send", connectionId);
        ssize_t n = UA_send(pollFd.fd, (const char*)buf->data + nWritten,
                            (buf->length - nWritten), MSG_NOSIGNAL);
        error = UA_ERRNO;
        UA_UNLOCK(&el->elMutex);
        if(n < 0) {
            if(error == UA_INTERRUPTED)
                continue;
            if(error != UA_WOULDBLOCK && error != UA_AGAIN && error != UA_INPROGRESS)
                goto shutdown;
            /* Wait for send capacity, then revalidate the connection. */
            int ready = UA_poll(&pollFd, 1, 100);
            if(ready < 0 && UA_ERRNO != UA_INTERRUPTED) {
                error = UA_ERRNO;
                goto shutdown;
            }
            continue;
        }
        if(n == 0 && nWritten < buf->length) {
            error = EPIPE;
            goto shutdown;
        }
        nWritten += (size_t)n;
    } while(nWritten < buf->length);

    UA_EventLoopLWIP_freeNetworkBuffer(cm, connectionId, buf);
    return UA_STATUSCODE_GOOD;

 shutdown:
    UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                   "TCP %" PRIuPTR " | Send failed: %s (%d)",
                   connectionId, strerror(error), error);
    TCP_shutdownConnection(cm, connectionId);
    UA_EventLoopLWIP_freeNetworkBuffer(cm, connectionId, buf);
    return UA_STATUSCODE_BADCONNECTIONCLOSED;
}

/* Create a listen-socket that waits for incoming connections */
static UA_StatusCode
TCP_openPassiveConnection(UA_LWIPConnectionManager *pcm, const UA_KeyValueMap *params,
                          void *application, void *context,
                          UA_ConnectionManager_connectionCallback connectionCallback,
                          UA_Boolean validate) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)pcm->cm.eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

    /* Get the port parameter */
    const UA_UInt16 *port = (const UA_UInt16*)
        UA_KeyValueMap_getScalar(params, TCPConfigParameters[TCP_PARAMINDEX_PORT].name,
                                 &UA_TYPES[UA_TYPES_UINT16]);
    UA_assert(port); /* existence is checked before */

    /* Get the address parameter */
    const UA_Variant *addrs =
        UA_KeyValueMap_get(params, TCPConfigParameters[TCP_PARAMINDEX_ADDR].name);
    size_t addrsSize = 0;
    if(addrs) {
        UA_assert(addrs->type == &UA_TYPES[UA_TYPES_STRING]);
        if(UA_Variant_isScalar(addrs))
            addrsSize = 1;
        else
            addrsSize = addrs->arrayLength;
    }

    /* Get the reuseaddr parameter */
    UA_Boolean reuseaddr = false;
    const UA_Boolean *reuseaddrTmp = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params, TCPConfigParameters[TCP_PARAMINDEX_REUSE].name,
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(reuseaddrTmp)
        reuseaddr = *reuseaddrTmp;

    /* Undefined or empty addresses array -> listen on all interfaces */
    if(addrsSize == 0) {
        UA_LOG_INFO(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                    "TCP\t| Listening on all interfaces");
        return TCP_registerListenSockets(pcm, NULL, *port, application,
                                         context, connectionCallback, validate, reuseaddr);
    }

    /* Iterate over the configured hostnames. Report success if a listen socket
     * was established for at least one of them; otherwise report the first
     * failure so the caller sees the real status code (e.g. a bind failure on an
     * occupied port) instead of a generic BadInternalError. */
    UA_Boolean anyListener = false;
    UA_StatusCode firstError = UA_STATUSCODE_GOOD;
    UA_String *hostStrings = (UA_String*)addrs->data;
    for(size_t i = 0; i < addrsSize; i++) {
        char hostname[512];
        if(hostStrings[i].length >= sizeof(hostname))
            continue;
        memcpy(hostname, hostStrings[i].data, hostStrings[i].length);
        hostname[hostStrings[i].length] = '\0';
        UA_StatusCode rv = TCP_registerListenSockets(pcm, hostname, *port, application,
                                                     context, connectionCallback, validate, reuseaddr);
        if(rv == UA_STATUSCODE_GOOD)
            anyListener = true;
        else if(firstError == UA_STATUSCODE_GOOD)
            firstError = rv;
    }
    if(anyListener)
        return UA_STATUSCODE_GOOD;
    return (firstError != UA_STATUSCODE_GOOD) ? firstError : UA_STATUSCODE_BADINTERNALERROR;
}

/* Open a TCP connection to a remote host */
static UA_StatusCode
TCP_openActiveConnection(UA_LWIPConnectionManager *pcm, const UA_KeyValueMap *params,
                         void *application, void *context,
                         UA_ConnectionManager_connectionCallback connectionCallback,
                         UA_Boolean validate) {
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)pcm->cm.eventSource.eventLoop;
    UA_LOCK_ASSERT(&el->elMutex);

    /* Get the connection parameters */
    char hostname[UA_MAXHOSTNAME_LENGTH];
    char portStr[UA_MAXPORTSTR_LENGTH];

    /* Prepare the port parameter as a string */
    const UA_UInt16 *port = (const UA_UInt16*)
        UA_KeyValueMap_getScalar(params, TCPConfigParameters[TCP_PARAMINDEX_PORT].name,
                                 &UA_TYPES[UA_TYPES_UINT16]);
    UA_assert(port); /* existence is checked before */
    mp_snprintf(portStr, UA_MAXPORTSTR_LENGTH, "%d", *port);

    /* Prepare the hostname string */
    const UA_String *addr = (const UA_String*)
        UA_KeyValueMap_getScalar(params, TCPConfigParameters[TCP_PARAMINDEX_ADDR].name,
                                 &UA_TYPES[UA_TYPES_STRING]);
    if(!addr) {
        UA_LOG_ERROR(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "TCP\t| Open TCP Connection: No hostname defined, aborting");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    if(addr->length >= UA_MAXHOSTNAME_LENGTH) {
        UA_LOG_ERROR(el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP,
                     "TCP\t| Open TCP Connection: Hostname too long, aborting");
        return UA_STATUSCODE_BADINTERNALERROR;
    }
    strncpy(hostname, (const char*)addr->data, addr->length);
    hostname[addr->length] = 0;

    uintptr_t connectionId;
    do {
        connectionId = ++pcm->connectionIdCounter;
    } while(!connectionId || ZIP_FIND(UA_FDTree, &pcm->fds, &connectionId));
    if(!validate)
        UA_LOG_INFO(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                    "TCP %" PRIuPTR " | Connecting to %s%s%s:%s", connectionId,
                    strchr(hostname, ':') ? "[" : "", hostname,
                    strchr(hostname, ':') ? "]" : "", portStr);

#if UA_HAS_GETADDRINFO
    /* Create the socket description from the connectString
     * TODO: Make this non-blocking */
    struct addrinfo hints, *info;
    memset(&hints, 0, sizeof(struct addrinfo));
#if UA_IPV6
    hints.ai_family = AF_UNSPEC; /* Allow IPv4 and IPv6 */
#else
    hints.ai_family = AF_INET;   /* IPv4 only */
#endif
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    int error = UA_getaddrinfo(hostname, portStr, &hints, &info);
    if(error != 0) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Lookup of %s failed (%s)",
                       connectionId, hostname, strerror(error));
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    TCP_FD *newConn = (TCP_FD*)UA_calloc(1, sizeof(TCP_FD));
    if(!newConn) {
        UA_freeaddrinfo(info);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
    newConn->rfd.connectionId = connectionId;
    newConn->rfd.es = &pcm->cm.eventSource;
    newConn->addresses = info;
    UA_FD newSock = TCP_tryNextAddress(newConn, validate);
    if(newSock == UA_INVALID_FD || validate) {
        TCP_clearCandidates(newConn);
        UA_free(newConn);
        if(newSock != UA_INVALID_FD) {
            UA_close(newSock);
            return UA_STATUSCODE_GOOD;
        }
        return UA_STATUSCODE_BADCONNECTIONREJECTED;
    }
    UA_StatusCode res;
#else
    UA_FD newSock = UA_socket(AF_INET, SOCK_STREAM, 0);
    if(newSock == UA_INVALID_FD)
        return UA_STATUSCODE_BADCONNECTIONREJECTED;
    UA_StatusCode res = UA_EventLoopLWIP_setNonBlocking(newSock);
    res |= UA_EventLoopLWIP_setNoSigPipe(newSock);
    res |= TCP_setNoNagle(newSock);
    if(res != UA_STATUSCODE_GOOD || validate) {
        UA_close(newSock);
        return res;
    }
    struct sockaddr_in addr2 = {0};
    ip_addr_t ipaddr = {0};
    IP_SET_TYPE_VAL(ipaddr, IPADDR_TYPE_V4);
    if(!ip4addr_aton(hostname, ip_2_ip4(&ipaddr))) {
        UA_close(newSock);
        return UA_STATUSCODE_BADCONNECTIONREJECTED;
    }
    addr2.sin_family = AF_INET;
    addr2.sin_port = PP_HTONS(*port);
    inet_addr_from_ip4addr(&addr2.sin_addr, ip_2_ip4(&ipaddr));
    UA_TCP_logAddress(el->eventLoop.logger, connectionId, UA_LOGLEVEL_DEBUG, "Trying",
                      (struct sockaddr*)&addr2, sizeof(addr2), (uintptr_t)newSock, 0);
    int error = UA_connect(newSock, (struct sockaddr*)&addr2, sizeof(addr2));
    if(error != 0 && UA_ERRNO != UA_INPROGRESS && UA_ERRNO != UA_WOULDBLOCK) {
        UA_TCP_logAddress(el->eventLoop.logger, connectionId, UA_LOGLEVEL_DEBUG, "",
                          (struct sockaddr*)&addr2, sizeof(addr2), (uintptr_t)newSock, UA_ERRNO);
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP %" PRIuPTR " | Could not connect: address failed", connectionId);
        UA_close(newSock);
        return UA_STATUSCODE_BADCONNECTIONREJECTED;
    }
    TCP_FD *newConn = (TCP_FD*)UA_calloc(1, sizeof(TCP_FD));
    if(!newConn) {
        UA_close(newSock);
        return UA_STATUSCODE_BADOUTOFMEMORY;
    }
#endif

    newConn->rfd.fd = newSock;
    newConn->rfd.connectionId = connectionId;
    newConn->rfd.es = &pcm->cm.eventSource;
    newConn->rfd.eventSourceCB = TCP_connectionSocketCallback;
    newConn->rfd.listenEvents = UA_FDEVENT_OUT; /* Switched to _IN once the
                                                 * connection is open */
    newConn->applicationCB = connectionCallback;
    newConn->application = application;
    newConn->context = context;

    /* Register the fd to trigger when output is possible (the connection is open) */
    res = UA_EventLoopLWIP_registerFD(el, &newConn->rfd);
    if(res != UA_STATUSCODE_GOOD) {
        UA_LOG_WARNING(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                       "TCP\t| Registering the socket to connect to %s failed", hostname);
        UA_close(newSock);
        TCP_clearCandidates(newConn);
        UA_free(newConn);
        return res;
    }

    /* Register internally in the EventSource */
    ZIP_INSERT(UA_FDTree, &pcm->fds, &newConn->rfd);
    pcm->fdsSize++;

    /* Signal the new connection to the application as asynchronously opening */
    UA_UNLOCK(&el->elMutex);
    connectionCallback(&pcm->cm, newConn->rfd.connectionId,
                       application, &newConn->context,
                       UA_CONNECTIONSTATE_OPENING, &UA_KEYVALUEMAP_NULL,
                       UA_BYTESTRING_NULL);
    UA_LOCK(&el->elMutex);

    return UA_STATUSCODE_GOOD;
}

static UA_StatusCode
TCP_openConnection(UA_ConnectionManager *cm, const UA_KeyValueMap *params,
                   void *application, void *context,
                   UA_ConnectionManager_connectionCallback connectionCallback) {
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    UA_LOCK(&el->elMutex);

    if(cm->eventSource.state != UA_EVENTSOURCESTATE_STARTED) {
        UA_LOG_ERROR(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "TCP\t| Cannot open a connection for a "
                     "ConnectionManager that is not started");
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Check the parameters */
    UA_StatusCode res =
        UA_KeyValueMap_validate(params, &TCPConfigParameters[1], TCP_PARAMETERSSIZE-1, false,
                                el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP, "TCP");
    if(res != UA_STATUSCODE_GOOD) {
        UA_UNLOCK(&el->elMutex);
        return res;
    }

    /* Only validate the parameters? */
    UA_Boolean validate = false;
    const UA_Boolean *validateParam = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params,
                                 TCPConfigParameters[TCP_PARAMINDEX_VALIDATE].name,
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(validateParam)
        validate = *validateParam;

    /* Listen or active connection? */
    UA_Boolean listen = false;
    const UA_Boolean *listenParam = (const UA_Boolean*)
        UA_KeyValueMap_getScalar(params,
                                 TCPConfigParameters[TCP_PARAMINDEX_LISTEN].name,
                                 &UA_TYPES[UA_TYPES_BOOLEAN]);
    if(listenParam)
        listen = *listenParam;

    if(listen) {
        res = TCP_openPassiveConnection(pcm, params, application, context,
                                        connectionCallback, validate);
    } else {
        res = TCP_openActiveConnection(pcm, params, application, context,
                                       connectionCallback, validate);
    }

    UA_UNLOCK(&el->elMutex);
    return res;
}

static UA_StatusCode
TCP_eventSourceStart(UA_EventSource *es) {
    UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;
    if(!el)
        return UA_STATUSCODE_BADINTERNALERROR;

    UA_LOCK(&el->elMutex);

    /* Check the state */
    if(cm->eventSource.state != UA_EVENTSOURCESTATE_STOPPED) {
        UA_LOG_ERROR(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                     "TCP\t| To start the ConnectionManager, it has to be "
                     "registered in an EventLoop and not started yet");
        UA_UNLOCK(&el->elMutex);
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    /* Check the parameters */
    UA_StatusCode res =
        UA_KeyValueMap_validate(&cm->eventSource.params, tcpManagerParams, TCP_MANAGERPARAMS,
                                false, el->eventLoop.logger, UA_LOGCATEGORY_EVENTLOOP, "TCP");
    if(res != UA_STATUSCODE_GOOD)
        goto finish;

    /* Allocate the rx buffer */
    res = UA_EventLoopLWIP_allocateStaticBuffers(pcm);
    if(res != UA_STATUSCODE_GOOD)
        goto finish;

    /* Set the EventSource to the started state */
    cm->eventSource.state = UA_EVENTSOURCESTATE_STARTED;

 finish:
    UA_UNLOCK(&el->elMutex);
    return res;
}

static void *
TCP_shutdownCB(void *application, UA_RegisteredFD *rfd) {
    UA_ConnectionManager *cm = (UA_ConnectionManager*)application;
    TCP_FD *conn = (TCP_FD*)rfd;
    if((conn->rfd.listenEvents & UA_FDEVENT_OUT) &&
       (!conn->rfd.dc.callback || conn->rfd.dc.callback == TCP_retry))
        UA_LOG_INFO(cm->eventSource.eventLoop->logger, UA_LOGCATEGORY_NETWORK,
                    "TCP %" PRIuPTR " | Connection attempt cancelled", conn->rfd.connectionId);
    TCP_shutdown(cm, conn);
    return NULL;
}

static void
TCP_eventSourceStop(UA_EventSource *es) {
    UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    UA_EventLoopLWIP *el = (UA_EventLoopLWIP*)cm->eventSource.eventLoop;

    UA_LOCK(&el->elMutex);

    UA_LOG_INFO(el->eventLoop.logger, UA_LOGCATEGORY_NETWORK,
                "TCP\t| Shutting down the ConnectionManager");

    /* Prevent new connections to open */
    cm->eventSource.state = UA_EVENTSOURCESTATE_STOPPING;

    /* Shutdown all existing connection */
    ZIP_ITER(UA_FDTree, &pcm->fds, TCP_shutdownCB, cm);

    /* All sockets closed? Otherwise iterate some more. */
    TCP_checkStopped(pcm);

    UA_UNLOCK(&el->elMutex);
}

static UA_StatusCode
TCP_eventSourceDelete(UA_EventSource *es) {
    UA_ConnectionManager *cm = (UA_ConnectionManager*)es;
    UA_LWIPConnectionManager *pcm = (UA_LWIPConnectionManager*)cm;
    if(cm->eventSource.state >= UA_EVENTSOURCESTATE_STARTING) {
        UA_LOG_ERROR(cm->eventSource.eventLoop->logger, UA_LOGCATEGORY_EVENTLOOP,
                     "TCP\t| The EventSource must be stopped before it can be deleted");
        return UA_STATUSCODE_BADINTERNALERROR;
    }

    UA_ByteString_clear(&pcm->rxBuffer);
    UA_ByteString_clear(&pcm->txBuffer);
    UA_KeyValueMap_clear(&cm->eventSource.params);
    UA_String_clear(&cm->eventSource.name);
    UA_free(cm);

    return UA_STATUSCODE_GOOD;
}

static const char *tcpName = "tcp";

UA_ConnectionManager *
UA_ConnectionManager_new_LWIP_TCP(const UA_String eventSourceName) {
    UA_LWIPConnectionManager *cm = (UA_LWIPConnectionManager*)
        UA_calloc(1, sizeof(UA_LWIPConnectionManager));
    if(!cm)
        return NULL;

#ifndef LWIP_TCPIP_CORE_LOCKING
#error Core locking needs to be enabled
#endif

    cm->cm.eventSource.eventSourceType = UA_EVENTSOURCETYPE_CONNECTIONMANAGER;
    UA_String_copy(&eventSourceName, &cm->cm.eventSource.name);
    cm->cm.eventSource.start = TCP_eventSourceStart;
    cm->cm.eventSource.stop = TCP_eventSourceStop;
    cm->cm.eventSource.free = TCP_eventSourceDelete;
    cm->cm.protocol = UA_STRING((char*)(uintptr_t)tcpName);
    cm->cm.openConnection = TCP_openConnection;
    cm->cm.allocNetworkBuffer = UA_EventLoopLWIP_allocNetworkBuffer;
    cm->cm.freeNetworkBuffer = UA_EventLoopLWIP_freeNetworkBuffer;
    cm->cm.sendWithConnection = TCP_sendWithConnection;
    cm->cm.closeConnection = TCP_shutdownConnection;
    return &cm->cm;
}

#endif
