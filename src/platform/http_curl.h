/*
 * The real Catalog Source HTTP port over libcurl. Its own static library
 * (bigscreen_http_curl) so core tests never link libcurl.
 *
 * GET only. The API key goes in an X-Api-Key header, never the URL.
 * Redirects are not followed (they could carry the key to another host).
 * gzip/deflate are accepted.
 */
#ifndef BS_PLATFORM_HTTP_CURL_H
#define BS_PLATFORM_HTTP_CURL_H

#include "core/ports.h"

/* Calls curl_global_init on first use; call bs_curl_http_cleanup at exit. */
const bs_http_port *bs_curl_http(void);
void bs_curl_http_cleanup(void);

#endif
