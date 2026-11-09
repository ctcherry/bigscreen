/* The Catalog Source HTTP port over libcurl's easy interface. */
#include "platform/http_curl.h"

#include <curl/curl.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"

#define MAX_BODY (256 * 1024 * 1024)

static bool initialised;

typedef struct body_buf {
    char *data;
    size_t len, cap;
    bool too_big;
} body_buf;

static size_t on_data(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    body_buf *b = userdata;
    size_t n = size * nmemb;
    if (b->len + n + 1 > MAX_BODY) {
        b->too_big = true;
        return 0;
    }
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 16384;
        while (cap < b->len + n + 1)
            cap *= 2;
        b->data = bs_xrealloc(b->data, cap);
        b->cap = cap;
    }
    memcpy(b->data + b->len, ptr, n);
    b->len += n;
    b->data[b->len] = '\0';
    return n;
}

static char *connect_detail(CURL *curl, CURLcode rc)
{
    if (rc == CURLE_COULDNT_RESOLVE_HOST)
        return bs_xstrdup("host not found");
    long os_errno = 0;
    curl_easy_getinfo(curl, CURLINFO_OS_ERRNO, &os_errno);
    switch (os_errno) {
    case ECONNREFUSED: return bs_xstrdup("connection refused");
    case EHOSTUNREACH: return bs_xstrdup("host unreachable");
    case ENETUNREACH: return bs_xstrdup("network unreachable");
    case 0: return bs_xstrdup("couldn't connect");
    default: return bs_xstrdup(strerror((int)os_errno));
    }
}

static void http_get(void *self, const bs_http_request *req, bs_http_response *out)
{
    (void)self;
    *out = (bs_http_response){0};
    if (!initialised) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        initialised = true;
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        out->outcome = BS_HTTP_FAILED;
        out->error = bs_xstrdup("libcurl failed to start");
        out->body = bs_xstrdup("");
        return;
    }
    body_buf body = {0};
    char errbuf[CURL_ERROR_SIZE] = "";
    struct curl_slist *headers = curl_slist_append(NULL, "Accept: application/json");
    char *key_header = NULL;
    if (req->api_key) {
        key_header = bs_xasprintf("X-Api-Key: %s", req->api_key);
        headers = curl_slist_append(headers, key_header);
    }
    curl_easy_setopt(curl, CURLOPT_URL, req->url);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)(req->timeout_ms > 0 ? req->timeout_ms : 0));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "bigscreen");
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");

    CURLcode rc = curl_easy_perform(curl);
    switch (rc) {
    case CURLE_OK:
        out->outcome = BS_HTTP_OK;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out->status);
        break;
    case CURLE_OPERATION_TIMEDOUT:
        out->outcome = BS_HTTP_TIMEOUT;
        out->error = bs_xstrdup("timed out");
        break;
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_RESOLVE_PROXY:
    case CURLE_COULDNT_CONNECT:
        out->outcome = BS_HTTP_CONNECT_FAILED;
        out->error = connect_detail(curl, rc);
        break;
    default:
        out->outcome = BS_HTTP_FAILED;
        out->error = bs_xstrdup(body.too_big ? "reply too large" : errbuf[0] ? errbuf : curl_easy_strerror(rc));
        break;
    }
    if (out->outcome == BS_HTTP_OK) {
        out->body = body.data ? body.data : bs_xstrdup("");
        out->body_len = body.len;
    } else {
        free(body.data);
        out->body = bs_xstrdup("");
    }
    curl_slist_free_all(headers);
    free(key_header);
    curl_easy_cleanup(curl);
}

static const bs_http_port curl_http = {.self = NULL, .get = http_get};

const bs_http_port *bs_curl_http(void) { return &curl_http; }

void bs_curl_http_cleanup(void)
{
    if (initialised)
        curl_global_cleanup();
    initialised = false;
}
