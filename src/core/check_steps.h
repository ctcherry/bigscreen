/*
 * The start-up source check for one Catalog Source, as steps driven by
 * answers (spec, Contracts -> Startup checks):
 *   1. /system/status answers with its key, and is the right app;
 *   2. every root folder it lists has a [[path_map]] rule;
 *   3. one sample file per root folder is readable after Path Mapping.
 * It starts nothing itself: bs_check_steps_next says what to start, the
 * caller starts it (blocking, for `bigscreen --check`; through the ports'
 * asynchronous calls, in the app) and gives the answer back. Each thing
 * found comes out once, as a finding that carries both its --check line
 * and its Notice sentence. No ports, no core state, no SQLite.
 */
#ifndef BS_CHECK_STEPS_H
#define BS_CHECK_STEPS_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/sources/client.h"
#include "core/startup.h" /* bs_check_status */
#include "core/util.h"

/* ---- Findings -------------------------------------------------------------- */

typedef enum bs_check_finding_kind {
    BS_CHECK_FINDING_SOURCE,       /* the source answered, or why it can't be used */
    BS_CHECK_FINDING_ROOT_FOLDERS, /* it lists no root folders */
    BS_CHECK_FINDING_FOLDER,       /* a root folder and its [[path_map]] rule */
    BS_CHECK_FINDING_SAMPLE_RULE,  /* a root folder's sample file has no rule */
    BS_CHECK_FINDING_SAMPLE,       /* a root folder's sample file: read, none, or why not */
} bs_check_finding_kind;

/* Valid during the emit call only. */
typedef struct bs_check_finding {
    bs_check_finding_kind kind;
    bs_source_kind source;
    bs_check_status status;
    size_t folder;           /* FOLDER, SAMPLE_RULE, SAMPLE: index into the root folders */
    const char *folder_path; /* the same folder as the source reports it; else NULL */
    const char *report_key;  /* the report item's key: "sonarr" / "radarr", or "path_map" */
    char *report;            /* the --check line; never NULL */
    char *notice;            /* the Notice's sentence; NULL: nothing to tell the Household */
    bool media_share;        /* the Notice is the shared "media-share" one */
    int err;                 /* SAMPLE: what opening the file gave (0: fine or not opened) */
    char *path;              /* SAMPLE: the file on the Media Share as shown; NULL: none opened */
} bs_check_finding;

typedef void (*bs_check_emit)(void *ctx, const bs_check_finding *finding);

/* What is known of one sample file once it has been opened. */
typedef struct bs_check_sample_facts {
    const bs_source_client *client;
    bs_path_style style;
    size_t folder_index;
    const char *folder;     /* the root folder, as the source reports it */
    const char *to;         /* that folder through Path Mapping (this machine's path) */
    const char *mapped;     /* the sample file through Path Mapping */
    const char *share_root; /* the `to` of the [[path_map]] rule the file went through */
    int err;                /* opening `mapped`: 0, an errno value or BS_FS_ESIGNIN */
    bool share_up;          /* err != 0: does the Media Share itself answer? */
    bool unc_share_missing; /* err == ENOENT below a UNC share: the share isn't on its
                             * server. Only --check asks; the app passes false. */
} bs_check_sample_facts;

/* The one place a sample file's outcome becomes words: the status, the
 * --check line and the Notice. Fills *out; free its strings with
 * bs_check_finding_clear. */
void bs_check_sample_finding(const bs_check_sample_facts *facts, bs_check_finding *out);
void bs_check_finding_clear(bs_check_finding *finding);

/* ---- Steps ----------------------------------------------------------------- */

typedef enum bs_check_samples {
    BS_CHECK_SAMPLES_FROM_SOURCE,  /* ask the source: GET /movie, or /series then /episodefile */
    BS_CHECK_SAMPLES_FROM_CATALOG, /* wait for bs_check_steps_on_catalog_paths */
} bs_check_samples;

typedef enum bs_check_want_kind {
    BS_CHECK_WANT_NOTHING, /* waiting for an answer, or over: see bs_check_steps_done */
    BS_CHECK_WANT_HTTP,    /* GET url; answer with bs_check_steps_on_http */
    BS_CHECK_WANT_PROBE,   /* open path; answer with bs_check_steps_on_probe(folder, ...) */
    BS_CHECK_WANT_CATALOG, /* the catalog's file paths; answer with bs_check_steps_on_catalog_paths */
} bs_check_want_kind;

typedef struct bs_check_want {
    bs_check_want_kind kind;
    char *url;              /* HTTP: malloc'd, the caller frees it */
    const char *api_key;    /* HTTP: the config's; never in the URL */
    int timeout_ms;         /* HTTP */
    size_t folder;          /* PROBE */
    const char *path;       /* PROBE: on the Media Share; the steps' until they are freed */
    const char *share_root; /* PROBE: the rule's `to` the path is under */
} bs_check_want;

typedef struct bs_check_probe_answer {
    int err;
    bool share_up;
    bool unc_share_missing;
} bs_check_probe_answer;

typedef struct bs_check_steps bs_check_steps;

/* `config` must outlive the steps. `emit` is called from inside
 * bs_check_steps_next and the three answer functions, on the caller's
 * thread. */
bs_check_steps *bs_check_steps_new(bs_source_kind kind, const bs_config *config, bs_path_style style,
                                   bs_check_samples samples, bs_check_emit emit, void *ctx);
void bs_check_steps_free(bs_check_steps *steps);

/* The next thing to start. Call it until it gives BS_CHECK_WANT_NOTHING,
 * and again after every answer. The steps' state has moved on before it
 * returns, so the answer may be given from inside whatever the caller
 * starts (the test fakes do that) and bs_check_steps_next may be called
 * again from there. At most one GET is out at a time. Probes are handed
 * out one per call, in root folder order; a caller that answers each
 * before calling again gets its findings in that order. */
bs_check_want bs_check_steps_next(bs_check_steps *steps);
/* The answer to the GET that is out. Takes the body out of *response on
 * success, as bs_source_reply_from_response does. */
void bs_check_steps_on_http(bs_check_steps *steps, bs_http_response *response);
void bs_check_steps_on_probe(bs_check_steps *steps, size_t folder, const bs_check_probe_answer *answer);
/* File paths as the source reports them, in the order to offer them. The
 * first one under each root folder is its sample. Copied. */
void bs_check_steps_on_catalog_paths(bs_check_steps *steps, char *const *paths, size_t count);
bool bs_check_steps_done(const bs_check_steps *steps);

#endif
