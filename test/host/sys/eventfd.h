/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* For host tests on a computer without it: enough to compile */
#ifndef HOST_EVENTFD_H
#define HOST_EVENTFD_H
#include <stdint.h>
#include <unistd.h>
typedef uint64_t eventfd_t;
#define EFD_CLOEXEC 0
#define EFD_NONBLOCK 0
static inline int eventfd(unsigned v, int flags) { (void)v; (void)flags; return -1; }
static inline int eventfd_write(int fd, eventfd_t v) { return write(fd, &v, sizeof v) == (ssize_t)sizeof v ? 0 : -1; }
#endif
