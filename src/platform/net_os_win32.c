/* A socket error as words on Windows: a Winsock WSAE* code; see net_os.h.
 * The words are glibc's for the errno twin, so a reason reads the same on
 * both OSes. */
#include "platform/net_os.h"

#include <stdio.h>

const char *bs_net_os_strerror(long code, char buf[64])
{
    switch (code) {
    case 10013: return "Permission denied";               /* WSAEACCES */
    case 10048: return "Address already in use";          /* WSAEADDRINUSE */
    case 10049: return "Cannot assign requested address"; /* WSAEADDRNOTAVAIL */
    case 10050: return "Network is down";                 /* WSAENETDOWN */
    case 10051: return "Network is unreachable";          /* WSAENETUNREACH */
    case 10052: return "Network dropped connection on reset"; /* WSAENETRESET */
    case 10053: return "Software caused connection abort"; /* WSAECONNABORTED */
    case 10054: return "Connection reset by peer";        /* WSAECONNRESET */
    case 10055: return "No buffer space available";       /* WSAENOBUFS */
    case 10060: return "Connection timed out";            /* WSAETIMEDOUT */
    case 10061: return "Connection refused";              /* WSAECONNREFUSED */
    case 10064: return "Host is down";                    /* WSAEHOSTDOWN */
    case 10065: return "No route to host";                /* WSAEHOSTUNREACH */
    default:
        snprintf(buf, 64, "Windows socket error %ld", code);
        return buf;
    }
}
