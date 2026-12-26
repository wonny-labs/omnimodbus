/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Private: one set of names, os_*, for the sockets of POSIX and of Zephyr. Zephyr has the same calls
 * with names of its own, so that a program does not need its POSIX API. On POSIX, the including file
 * defines _POSIX_C_SOURCE first.
 */
#ifndef SOCKETS_H_
#define SOCKETS_H_

#include <errno.h>

#ifdef __ZEPHYR__

#include <zephyr/net/socket.h>
#include <zephyr/version.h>

#if ZEPHYR_VERSION_CODE < ZEPHYR_VERSION(4, 4, 0)
/* Before that, struct net_sockaddr and the like had other names. */
#error "The TCP transport of omnimodbus needs Zephyr 4.4 or later"
#endif

#define os_accept      zsock_accept
#define os_bind        zsock_bind
#define os_close       zsock_close
#define os_connect     zsock_connect
#define os_getsockname zsock_getsockname
#define os_getsockopt  zsock_getsockopt
#define os_htons       net_htons
#define os_inet_pton   zsock_inet_pton
#define os_listen      zsock_listen
#define os_ntohs       net_ntohs
#define os_poll        zsock_poll
#define os_recv        zsock_recv
#define os_send        zsock_send
#define os_setsockopt  zsock_setsockopt
#define os_socket      zsock_socket

#define os_sockaddr     net_sockaddr
#define os_sockaddr_in  net_sockaddr_in
#define os_sockaddr_in6 net_sockaddr_in6
typedef net_socklen_t os_socklen_t;
typedef int os_nfds_t;
typedef uint8_t os_scope_t;

#define OS_AF_INET      NET_AF_INET
#define OS_AF_INET6     NET_AF_INET6
#define OS_IPPROTO_IPV6 NET_IPPROTO_IPV6
#define OS_IPPROTO_TCP  NET_IPPROTO_TCP
#define OS_IPV6_V6ONLY  ZSOCK_IPV6_V6ONLY
#define OS_MSG_NOSIGNAL 0 /* there are no signals */
#define OS_POLL_MAX     CONFIG_ZVFS_POLL_MAX /* the most entries of one call */
#define OS_POLLIN       ZSOCK_POLLIN
#define OS_POLLOUT      ZSOCK_POLLOUT
#define OS_SO_ERROR     ZSOCK_SO_ERROR
#define OS_SO_KEEPALIVE ZSOCK_SO_KEEPALIVE
#define OS_SO_REUSEADDR ZSOCK_SO_REUSEADDR
#define OS_SOCK_STREAM  NET_SOCK_STREAM
#define OS_SOL_SOCKET   ZSOCK_SOL_SOCKET
#define OS_SOMAXCONN    ZSOCK_SOMAXCONN
#define OS_TCP_NODELAY  ZSOCK_TCP_NODELAY

/* A client that sends also wants to know when the reply comes, which counts as two entries. */
BUILD_ASSERT(CONFIG_ZVFS_POLL_MAX >= 2, "omnimodbus needs CONFIG_ZVFS_POLL_MAX of 2 or more");

/* Returns 0 or an errno value. */
static inline int os_set_nonblocking(int descriptor)
{
	int flags = zsock_fcntl(descriptor, ZVFS_F_GETFL, 0);

	if (flags < 0 || zsock_fcntl(descriptor, ZVFS_F_SETFL, flags | ZVFS_O_NONBLOCK) != 0) {
		return errno;
	}
	return 0;
}

#else /* POSIX */

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#define os_accept      accept
#define os_bind        bind
#define os_close       close
#define os_connect     connect
#define os_getsockname getsockname
#define os_getsockopt  getsockopt
#define os_htons       htons
#define os_inet_pton   inet_pton
#define os_listen      listen
#define os_ntohs       ntohs
#define os_poll        poll
#define os_recv        recv
#define os_send        send
#define os_setsockopt  setsockopt
#define os_socket      socket

#define os_sockaddr     sockaddr
#define os_sockaddr_in  sockaddr_in
#define os_sockaddr_in6 sockaddr_in6
typedef socklen_t os_socklen_t;
typedef nfds_t os_nfds_t;
typedef uint32_t os_scope_t;

#define OS_AF_INET      AF_INET
#define OS_AF_INET6     AF_INET6
#define OS_IPPROTO_IPV6 IPPROTO_IPV6
#define OS_IPPROTO_TCP  IPPROTO_TCP
#define OS_IPV6_V6ONLY  IPV6_V6ONLY
#define OS_MSG_NOSIGNAL MSG_NOSIGNAL
#define OS_POLLIN       POLLIN
#define OS_POLLOUT      POLLOUT
#define OS_SO_ERROR     SO_ERROR
#define OS_SO_KEEPALIVE SO_KEEPALIVE
#define OS_SO_REUSEADDR SO_REUSEADDR
#define OS_SOCK_STREAM  SOCK_STREAM
#define OS_SOL_SOCKET   SOL_SOCKET
#define OS_SOMAXCONN    SOMAXCONN
#define OS_TCP_NODELAY  TCP_NODELAY

/* Returns 0 or an errno value. The socket also closes when the program starts another one. */
static inline int os_set_nonblocking(int descriptor)
{
	int flags = fcntl(descriptor, F_GETFL);

	if (flags < 0 || fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) != 0 ||
	    fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0) {
		return errno;
	}
	return 0;
}

#endif

/* An address of either family. Zephyr's own type for this has no room for IPv6 without
 * CONFIG_NET_IPV6. */
union os_address {
	struct os_sockaddr any;
	struct os_sockaddr_in v4;
	struct os_sockaddr_in6 v6;
};

#endif /* SOCKETS_H_ */
