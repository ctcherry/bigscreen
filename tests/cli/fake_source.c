/*
 * A small fake Sonarr/Radarr for the CLI tests: an HTTP/1.1 server on a
 * thread in the test process, on 127.0.0.1 and a free port. Sockets and
 * threads come from cli_harness_os.h.
 *
 * Every request is appended to <dir>/requests.log as
 * "METHOD PATH key=<X-Api-Key or ->". A request without the right
 * X-Api-Key gets 401, as Sonarr and Radarr do.
 *
 * Routes are files in <dir>/routes, read on every request so a test can add
 * them at any time. Each holds "PATH STATUS" on its first line (PATH
 * includes any query string) and the body after it. When several match, the
 * newest wins. Anything unrouted is a 404.
 *
 * One connection at a time, each answered with Connection: close; that is
 * all bigscreen's libcurl requests need.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_harness.h"
#include "cli_harness_os.h"
#include "core/util.h"

/* A request head bigger than this is refused. */
#define HEAD_MAX 65536
/* A client that stalls mid-request is dropped after this long. */
#define RECV_TIMEOUT_MS 5000

struct cli_source {
    char *dir;
    char *routes;
    char *log;
    char *url;
    char *api_key;
    int port;
    cli_sock listener;
    cli_os_thread *thread;
    atomic_bool stopping;
    /* Route files 000000.route up to here exist; the test thread adds them. */
    atomic_int route_count;
    /* Slept before answering each request (cli_source_set_delay_ms). */
    atomic_int delay_ms;
};

typedef struct request {
    char method[16];
    char *target;
    char *api_key; /* NULL if there was none */
} request;

static bool send_all(cli_sock s, const char *data, size_t len)
{
    while (len > 0) {
        long n = cli_os_send(s, data, len > 65536 ? 65536 : (long)len);
        if (n <= 0)
            return false;
        data += n;
        len -= (size_t)n;
    }
    return true;
}

static const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 500: return "Internal Server Error";
    default: return "Status";
    }
}

static void respond(cli_sock s, const request *req, int status, const char *body, size_t len)
{
    char *head = bs_xasprintf("HTTP/1.1 %d %s\r\nContent-Type: application/json\r\n"
                              "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                              status, reason(status), len);
    if (send_all(s, head, strlen(head)) && strcmp(req->method, "HEAD") != 0)
        send_all(s, body, len);
    free(head);
}

/* The value of header `name` in `head` (case-insensitive name, trimmed
 * value), or NULL. */
static char *header(const char *head, const char *name)
{
    size_t nlen = strlen(name);
    for (const char *line = strstr(head, "\r\n"); line; line = strstr(line, "\r\n")) {
        line += 2;
        bool match = true;
        for (size_t i = 0; i < nlen && match; i++) {
            char c = line[i];
            if (c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            char want = name[i];
            if (want >= 'A' && want <= 'Z')
                want = (char)(want - 'A' + 'a');
            match = c == want;
        }
        if (!match || line[nlen] != ':')
            continue;
        const char *v = line + nlen + 1, *end = strstr(v, "\r\n");
        while (*v == ' ' || *v == '\t')
            v++;
        while (end > v && (end[-1] == ' ' || end[-1] == '\t'))
            end--;
        return bs_xstrndup(v, (size_t)(end - v));
    }
    return NULL;
}

/* Reads one request: its head, and any body (thrown away). */
static bool read_request(cli_sock s, request *req)
{
    char *buf = bs_xmalloc(HEAD_MAX + 1);
    size_t len = 0;
    char *end = NULL;
    while (!end) {
        if (len == HEAD_MAX) {
            free(buf);
            return false;
        }
        long n = cli_os_recv(s, buf + len, (long)(HEAD_MAX - len));
        if (n <= 0) {
            free(buf);
            return false;
        }
        len += (size_t)n;
        buf[len] = '\0';
        end = strstr(buf, "\r\n\r\n");
    }
    end[2] = '\0'; /* the head, ending in the last header's \r\n */

    char target[8192];
    if (sscanf(buf, "%15s %8191s HTTP/", req->method, target) != 2) {
        free(buf);
        return false;
    }
    req->target = bs_xstrdup(target);
    req->api_key = header(buf, "X-Api-Key");

    char *length = header(buf, "Content-Length");
    long body = length ? strtol(length, NULL, 10) : 0;
    free(length);
    body -= (long)(len - (size_t)(end + 4 - buf));
    char sink[4096];
    while (body > 0) {
        long n = cli_os_recv(s, sink, body < (long)sizeof sink ? body : (long)sizeof sink);
        if (n <= 0)
            break;
        body -= n;
    }
    free(buf);
    return true;
}

static void log_request(cli_source *src, const request *req)
{
    FILE *f = cli_os_fopen(src->log, "ab");
    if (!f)
        return;
    fprintf(f, "%s %s key=%s\n", req->method, req->target, req->api_key ? req->api_key : "-");
    fclose(f);
}

static char *route_file(const cli_source *src, int i)
{
    char name[32];
    snprintf(name, sizeof name, "%06d.route", i);
    return bs_path_join(cli_path_style(), src->routes, name);
}

/* The newest route for `target`: its status and body (free it), or false. */
static bool find_route(cli_source *src, const char *target, int *status, char **body, size_t *len)
{
    int count = atomic_load(&src->route_count);
    for (int i = count - 1; i >= 0; i--) {
        char *file = route_file(src, i);
        FILE *f = cli_os_fopen(file, "rb");
        free(file);
        if (!f)
            continue;
        size_t cap = 65536, n = 0, got;
        char *data = bs_xmalloc(cap);
        while ((got = fread(data + n, 1, cap - n, f)) > 0)
            if ((n += got) == cap)
                data = bs_xrealloc(data, cap *= 2);
        fclose(f);
        char *nl = memchr(data, '\n', n);
        char *space = NULL;
        for (char *c = data; nl && c < nl; c++)
            if (*c == ' ')
                space = c;
        if (space && (size_t)(space - data) == strlen(target) && memcmp(data, target, strlen(target)) == 0) {
            *status = atoi(space + 1);
            *len = n - (size_t)(nl + 1 - data);
            *body = bs_xmalloc(*len + 1);
            memcpy(*body, nl + 1, *len);
            free(data);
            return true;
        }
        free(data);
    }
    return false;
}

static void serve(cli_source *src, cli_sock s)
{
    request req = {0};
    if (!read_request(s, &req))
        return;
    log_request(src, &req);
    int delay = atomic_load(&src->delay_ms);
    if (delay > 0)
        cli_os_sleep_ms(delay);
    if (!req.api_key || strcmp(req.api_key, src->api_key) != 0) {
        static const char unauthorized[] = "{\"error\":\"Unauthorized\"}";
        respond(s, &req, 401, unauthorized, sizeof unauthorized - 1);
    } else {
        int status;
        char *body;
        size_t len;
        if (find_route(src, req.target, &status, &body, &len)) {
            respond(s, &req, status, body, len);
            free(body);
        } else {
            static const char not_found[] = "{\"message\":\"NotFound\"}";
            respond(s, &req, 404, not_found, sizeof not_found - 1);
        }
    }
    free(req.target);
    free(req.api_key);
}

static void server_thread(void *arg)
{
    cli_source *src = arg;
    for (;;) {
        cli_sock s = cli_os_accept(src->listener, RECV_TIMEOUT_MS);
        if (atomic_load(&src->stopping)) {
            if (s != CLI_SOCK_NONE)
                cli_os_close(s);
            return;
        }
        if (s == CLI_SOCK_NONE)
            continue;
        serve(src, s);
        /* Then wait for the client to close, so closing doesn't reset a
         * connection whose answer it hasn't read yet. */
        cli_os_shutdown_send(s);
        char sink[512];
        while (cli_os_recv(s, sink, sizeof sink) > 0) {
        }
        cli_os_close(s);
    }
}

cli_source *cli_source_start(cli_env *env, const char *api_key)
{
    if (env->source_count == (int)(sizeof env->sources / sizeof *env->sources))
        cli_die("too many fake sources");
    cli_source *s = bs_xcalloc(1, sizeof *s);
    char *rel = bs_xasprintf("source-%d", env->source_count);
    s->dir = bs_path_join(cli_path_style(), env->root, rel);
    free(rel);
    s->routes = bs_path_join(cli_path_style(), s->dir, "routes");
    s->log = bs_path_join(cli_path_style(), s->dir, "requests.log");
    cli_mkdirs(s->routes);
    cli_write_file(s->log, "", 0600);
    s->api_key = bs_xstrdup(api_key);
    atomic_init(&s->stopping, false);
    atomic_init(&s->route_count, 0);
    atomic_init(&s->delay_ms, 0);
    s->listener = cli_os_listen(&s->port);
    s->url = bs_xasprintf("http://127.0.0.1:%d", s->port);
    s->thread = cli_os_thread_start(server_thread, s);
    env->sources[env->source_count++] = s;
    return s;
}

const char *cli_source_url(const cli_source *source) { return source->url; }

/* Writes the next route file whole, under a temp name first, so the server
 * never reads half of one. */
static void add_route(cli_source *source, const char *path, int status, const char *body, size_t len)
{
    int i = atomic_load(&source->route_count);
    char *file = route_file(source, i);
    char *tmp = bs_xasprintf("%s.tmp", file);
    FILE *out = cli_os_fopen(tmp, "wb");
    if (!out)
        cli_die(tmp);
    fprintf(out, "%s %d\n", path, status);
    fwrite(body, 1, len, out);
    if (fclose(out) != 0 || cli_os_rename(tmp, file) != 0)
        cli_die(file);
    atomic_store(&source->route_count, i + 1);
    free(tmp);
    free(file);
}

void cli_source_route(cli_source *source, const char *path, int status, const char *body)
{
    add_route(source, path, status, body, strlen(body));
}

void cli_source_route_file(cli_source *source, const char *path, int status, const char *body_file)
{
    FILE *in = cli_os_fopen(body_file, "rb");
    if (!in)
        cli_die(body_file);
    size_t cap = 65536, len = 0, n;
    char *body = bs_xmalloc(cap);
    while ((n = fread(body + len, 1, cap - len, in)) > 0)
        if ((len += n) == cap)
            body = bs_xrealloc(body, cap *= 2);
    fclose(in);
    add_route(source, path, status, body, len);
    free(body);
}

char *cli_source_requests(const cli_source *source) { return cli_read_file(source->log); }

void cli_source_set_delay_ms(cli_source *source, int ms) { atomic_store(&source->delay_ms, ms); }

void cli_source_stop(cli_source *source)
{
    atomic_store(&source->stopping, true);
    /* Wake the accept: the thread sees `stopping` and returns. */
    cli_sock wake = cli_os_connect(source->port);
    cli_os_thread_join(source->thread);
    if (wake != CLI_SOCK_NONE)
        cli_os_close(wake);
    cli_os_close(source->listener);
    free(source->dir);
    free(source->routes);
    free(source->log);
    free(source->url);
    free(source->api_key);
    free(source);
}
