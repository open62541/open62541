/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef TESTING_LOOPBACK_H_
#define TESTING_LOOPBACK_H_

#include <open62541/types.h>
#include <check.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

/* Connect to the port via the loopback address. Skip this if the host has no
 * loopback address for the address family (e.g. without IPv6). */
static int
connectLoopback(int family, int type, UA_UInt16 port) {
    struct sockaddr_storage address;
    memset(&address, 0, sizeof(address));
    socklen_t size;
    in_port_t *addressPort;
    if(family == AF_INET6) {
        struct sockaddr_in6 *address6 = (struct sockaddr_in6*)&address;
        address6->sin6_family = AF_INET6;
        address6->sin6_addr = in6addr_loopback;
        addressPort = &address6->sin6_port;
        size = sizeof(*address6);
    } else {
        struct sockaddr_in *address4 = (struct sockaddr_in*)&address;
        address4->sin_family = AF_INET;
        address4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addressPort = &address4->sin_port;
        size = sizeof(*address4);
    }

    int fd = socket(family, type, 0);
    if(fd < 0 && (errno == EAFNOSUPPORT || errno == EPROTONOSUPPORT))
        return -1;
    ck_assert_int_ge(fd, 0);
    if(bind(fd, (struct sockaddr*)&address, size) != 0) {
        int error = errno;
        ck_assert_int_eq(close(fd), 0);
        ck_assert_msg(error == EADDRNOTAVAIL || error == ENETDOWN,
                      "Loopback bind failed (%s)", strerror(error));
        return -1;
    }

    *addressPort = htons(port);
    ck_assert_msg(connect(fd, (struct sockaddr*)&address, size) == 0,
                  "Cannot connect via %s to port %u",
                  (family == AF_INET6) ? "IPv6" : "IPv4", (unsigned)port);
    return fd;
}

#endif /* TESTING_LOOPBACK_H_ */
