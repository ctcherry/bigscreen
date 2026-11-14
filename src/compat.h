/*
 * Compiler and OS spellings (ADR 0012). This header is the only place
 * allowed one-line #ifdef spellings; shared .c files must not contain
 * #ifdef _WIN32 or other OS conditionals. Behaviour differences belong
 * behind ports or in portable helpers (core/util.h), not here.
 */
#ifndef BS_COMPAT_H
#define BS_COMPAT_H

#if defined(__GNUC__)
#define BS_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define BS_PRINTF(fmt, args)
#endif

/* A socket error as libcurl reports it (CURLINFO_OS_ERRNO): an errno
 * value on POSIX, a Winsock WSAE* code on Windows. */
#if defined(_WIN32)
#define BS_SOCKERR_CONNREFUSED 10061 /* WSAECONNREFUSED */
#define BS_SOCKERR_HOSTUNREACH 10065 /* WSAEHOSTUNREACH */
#define BS_SOCKERR_NETUNREACH 10051  /* WSAENETUNREACH */
#define BS_SOCKERR_TIMEDOUT 10060    /* WSAETIMEDOUT */
#define BS_SOCKERR_CONNRESET 10054   /* WSAECONNRESET */
#else
#define BS_SOCKERR_CONNREFUSED ECONNREFUSED
#define BS_SOCKERR_HOSTUNREACH EHOSTUNREACH
#define BS_SOCKERR_NETUNREACH ENETUNREACH
#define BS_SOCKERR_TIMEDOUT ETIMEDOUT
#define BS_SOCKERR_CONNRESET ECONNRESET
#endif

/* Two errnos a dead network share answers on POSIX (a CIFS mount whose
 * server is gone: EHOSTDOWN, ESTALE) that Windows' CRT doesn't have. The
 * Windows fs adapter answers EHOSTUNREACH for a server that is down or a
 * connection that dropped (osfile_win32.c), so there they are that. */
#if defined(_WIN32)
#define BS_EHOSTDOWN EHOSTUNREACH
#define BS_ESTALE EHOSTUNREACH
#else
#define BS_EHOSTDOWN EHOSTDOWN
#define BS_ESTALE ESTALE
#endif

/* localtime_r: POSIX's name, UCRT's localtime_s (arguments swapped). */
#if defined(_WIN32)
#define bs_localtime_r(t, tm) (localtime_s((tm), (t)) == 0 ? (tm) : NULL)
#else
#define bs_localtime_r(t, tm) localtime_r((t), (tm))
#endif

#endif
