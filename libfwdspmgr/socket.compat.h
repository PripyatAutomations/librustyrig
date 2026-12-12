/* SPDX-License-Identifier: GPL-2.0-only
 * fwdsp POSIX socket send behavior shared across client/server.
 * Darwin lacks MSG_NOSIGNAL; SO_NOSIGPIPE must be set on each socket.
 */
#ifndef RR_FWDSP_SOCKET_COMPAT_H
#define RR_FWDSP_SOCKET_COMPAT_H
#ifndef _WIN32
#include <sys/socket.h>
#ifdef __APPLE__
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
static inline int rr_fwdsp_socket_no_sigpipe(int fd) {
   int on=1;
   return setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&on,sizeof(on));
}
#else
static inline int rr_fwdsp_socket_no_sigpipe(int fd) {
   (void)fd;
   return 0;
}
#endif
#endif
#endif
