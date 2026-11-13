/*
 * A socket error as words, per OS (ADR 0012): what libcurl reports as
 * CURLINFO_OS_ERRNO is an errno value on POSIX and a Winsock WSAE* code on
 * Windows, which strerror doesn't know (code review XC-10, PL-21).
 *
 * net_os_posix.c: strerror. net_os_win32.c: a table of the codes a connect
 * gives, worded as glibc words their errno twins, else "Windows socket
 * error <n>".
 */
#ifndef BS_PLATFORM_NET_OS_H
#define BS_PLATFORM_NET_OS_H

/* The words for `code`: never NULL; static, the C library's, or written
 * into buf. */
const char *bs_net_os_strerror(long code, char buf[64]);

#endif
