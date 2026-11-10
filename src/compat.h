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

#endif
