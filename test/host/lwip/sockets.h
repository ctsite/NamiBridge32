// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of lwIP's: the network of test_yeelamps.c, which has lamps in it and
// runs by the test's clock.

#pragma once

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

int sim_socket(int family, int type, int protocol);
int sim_connect(int fd, const struct sockaddr *to, socklen_t len);
int sim_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *wait);
int sim_getsockopt(int fd, int level, int what, void *value, socklen_t *len);
ssize_t sim_send(int fd, const void *data, size_t n, int flags);
ssize_t sim_recv(int fd, void *data, size_t n, int flags);
ssize_t sim_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *to, socklen_t len);
ssize_t sim_recvfrom(int fd, void *data, size_t n, int flags, struct sockaddr *from, socklen_t *len);
int sim_close(int fd);
static inline int sim_fcntl(void)
{
    return 0;
}

#define socket sim_socket
#define connect sim_connect
#define select sim_select
#define getsockopt sim_getsockopt
#define send sim_send
#define recv sim_recv
#define sendto sim_sendto
#define recvfrom sim_recvfrom
#define close sim_close
#undef fcntl
#define fcntl(...) sim_fcntl()
