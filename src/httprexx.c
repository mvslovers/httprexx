/* HTTPREXX.C - CGI handler for REXX Server Pages (.rexx / .rxp).
 *
 * Drives the rexx370 IRX services (installed as load modules) to run a REXX
 * program per request and capture its SAY output into the HTTP response:
 *
 *   read .rexx/.rxp from UFS  ->  (.rxp: transpile to REXX)  ->  IRXINIT a fresh
 *   LPE  ->  overwrite IRXEXTE.io_routine with httprexx_io  ->  IRXEXEC the
 *   in-storage source  ->  IRXTERM  ->  flush the buffered page to httpc.
 *
 * The IRX services are reached at runtime via the MVS LINK service (__linkds);
 * rexx370 is not linked in -- only its struct layouts are reproduced locally in
 * irxbind.h. See doc/rexx370-bindings.md for the full contract.
 */
#include <mvs/crt.h>
#include <mvs/wto.h>
#include <mvs/link.h>
#include "libufs.h"
#include "httpcgi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>      /* usleep() */

#include "irxbind.h"
#include "rxptrans.h"
#include "script.h"
#include "send.h"

/* The httpd v4 macro layer (http_resp/http_send/...) routes through the HTTPX
 * vector and needs `httpx` in scope; resolve it from the `httpd` pointer that
 * every function below holds (same convention as httplua). */
#define httpx http_get_httpx(httpd)

/* Caps. The output buffer is fixed so the SAY path never reallocs from inside
 * IRXEXEC's call context; overflow is flagged and the request fails cleanly.
 * (Streaming large responses is a Phase-2 concern -- spec section 6.) */
#define HRX_SRC_MAX  (64u * 1024u)   /* max .rexx/.rxp source read from UFS */
#define HRX_OUT_MAX  (32u * 1024u)   /* max rendered page (buffered)        */

/* Call a routine with the ENVBLOCK in R0 (asm/htrxterm.asm). IRXTERM's entry
 * point is obtained in C via __load(); this shim just calls it with R0 = env. */
extern int hrx_call(void *ep, void *env) asm("HRXCALL");

/* C stack of this module. HTTPD LINKs it for every request, and the C startup
 * takes the stack as one contiguous piece of subpool 0. Without this the
 * libc370 default applies, 262328 bytes per request.
 *
 * Measured on MVS with HTTPD 4.7.0 and UFSD 2.0.0: about 8 KB. About 12 KB at
 * most, computed from the frame sizes and not provoked, when HTTPD reports on
 * the console that it gives up on a client which stopped reading an error page.
 * The largest frames are HTTPD's own: http_printf() runs on this stack. REXX
 * does not, the interpreter brings its own. An overrun is not detected, hence
 * 32 KB. */
unsigned __stklen = 32 * 1024;

/* the CGI launcher (httpd.a, src/cgistart.c) calls main() */
int main(int argc, char **argv);

/* Request context, reached from httprexx_io via the ENVBLOCK user field. */
typedef struct {
    char  *buf;        /* fixed output buffer (no realloc on the SAY path) */
    size_t cap;
    size_t len;
    int    overflow;
} reqctx_t;

/* ------------------------------------------------------------------ */
/*  I/O replaceable routine: SAY -> buffer (heap-free)               */
/* ------------------------------------------------------------------ */

/* Bound to IRXEXTE.io_routine after IRXINIT. Runs nested inside IRXEXEC's call
 * context, so it touches no heap: it only memcpy's into the pre-allocated
 * buffer. Recovers the request context from env->userfield (no globals). */
static int httprexx_io(int function, IRX_LSTR *data, IRX_ENVBLOCK *env)
{
    reqctx_t *ctx = env ? (reqctx_t *)env->userfield : NULL;

    switch (function) {
    case RXFWRITE:                       /* SAY: append the line + newline */
        if (ctx && data) {
            size_t n = data->len;
            if (ctx->len + n + 1 > ctx->cap) {
                ctx->overflow = 1;       /* drop -- do not grow */
            } else {
                if (n && data->pstr) {
                    memcpy(ctx->buf + ctx->len, data->pstr, n);
                    ctx->len += n;
                }
                ctx->buf[ctx->len++] = '\n';
            }
        }
        return 0;

    case RXFTWRITE:                      /* trace / error -> log, not body */
    case RXFWRITERR:
        if (data && data->pstr && data->len) {
            wtof("HTTPREXX: %.*s", (int)data->len, (char *)data->pstr);
        }
        return 0;

    case RXFREAD:                        /* PULL: EOF in Phase 1 (spec 4.2) */
    case RXFREADP:
        if (data) {
            data->len = 0;               /* empty line */
        }
        return 0;

    default:                             /* EXECIO / open / close: Phase 2 */
        return 0;
    }
}

/* Remove CR (0x0D) bytes in place -- tolerate CRLF line endings in the source
 * so the transpiler and the REXX tokenizer see clean, newline-only text.
 * Returns the new length. */
static size_t strip_cr(char *buf, size_t len)
{
    size_t r;
    size_t w = 0;

    for (r = 0; r < len; r++) {
        if (buf[r] != '\r') {
            buf[w++] = buf[r];
        }
    }
    return w;
}

/* ------------------------------------------------------------------ */
/*  in-storage source (INSTBLK)                                      */
/* ------------------------------------------------------------------ */

/* Build an INSTBLK over a REXX source buffer: one entry per source line
 * (newline excluded). The source must outlive the IRXEXEC call -- the entries
 * point into it. Returns the malloc'd entry array (caller frees) and fills
 * *ib; returns NULL on OOM or an empty program. */
static IRX_INSTBLK_ENTRY *build_instblk(char *src, size_t len,
                                        IRX_INSTBLK *ib, int *nlines_out)
{
    IRX_INSTBLK_ENTRY *ent;
    int    nlines = 0;
    int    k;
    size_t i;
    size_t start;

    /* count lines (a trailing newline adds no empty final line) */
    start = 0;
    for (i = 0; i <= len; i++) {
        if (i == len || src[i] == '\n') {
            if (i == len && i == start) {
                break;
            }
            nlines++;
            start = i + 1;
        }
    }
    if (nlines == 0) {
        return NULL;
    }

    ent = (IRX_INSTBLK_ENTRY *)malloc((size_t)nlines * sizeof(IRX_INSTBLK_ENTRY));
    if (!ent) {
        return NULL;
    }

    k = 0;
    start = 0;
    for (i = 0; i <= len; i++) {
        if (i == len || src[i] == '\n') {
            if (i == len && i == start) {
                break;
            }
            ent[k].stmt = src + start;
            ent[k].len  = (int)(i - start);
            k++;
            start = i + 1;
        }
    }

    memset(ib, 0, sizeof(*ib));
    memcpy(ib->acronym, IRX_INSTBLK_ID, 8);
    ib->hdrlen  = IRX_INSTBLK_HDRLEN;
    ib->address = ent;
    ib->usedlen = nlines * (int)sizeof(IRX_INSTBLK_ENTRY);
    memset(ib->member, ' ', 8);          /* blank for PARSE SOURCE */
    memset(ib->ddname, ' ', 8);
    memset(ib->subcom, ' ', 8);

    *nlines_out = nlines;
    return ent;
}

/* ------------------------------------------------------------------ */
/*  responses                                                        */
/* ------------------------------------------------------------------ */

/* The response is incomplete. Nothing more may follow it and the connection
 * must not be kept: the client would take the next response for the missing
 * rest. */
static void drop_client(HTTPC *httpc)
{
    httpc->keepalive = 0;
    httpc->state     = CSTATE_DONE;
}

/* The three functions hrx_send_all() reaches the client through. */
static int client_send(void *ctx, const unsigned char *buf, int len)
{
    HTTPC *httpc = ctx;
    HTTPD *httpd = httpc->httpd;         /* the http_*() macros go through it */

    return http_send(httpc, buf, len);
}

/* A failed send marks the client done. A stopping server waits for its
 * workers, so none of them may sit out the stall budget. */
static int client_stopped(void *ctx)
{
    HTTPC *httpc = ctx;

    return httpc->state >= CSTATE_DONE
        || (http_get_flag(httpc->httpd)
            & (HTTPD_FLAG_QUIESCE | HTTPD_FLAG_SHUTDOWN)) != 0;
}

static void client_pause(void *ctx)
{
    (void)ctx;
    usleep(HRX_STALL_PAUSE);
}

/* http_printf() waits for the client itself, but only reports a failure: it
 * leaves the connection to be kept. */
static int send_error(HTTPD *httpd, HTTPC *httpc, int code)
{
    if (http_resp(httpc, code) != 0
        || http_printf(httpc, "Content-Type: text/plain\r\n") != 0
        || http_printf(httpc, "\r\n") != 0
        || http_printf(httpc, "HTTPREXX: error processing request (%d)\n",
                       code) != 0) {
        drop_client(httpc);
    }
    return 0;
}

/* default content type text/html (spec section 6). The body comes from UFS,
 * which stores IBM-1047 -- translate it EBCDIC(1047)->ASCII with the 1047 table
 * and send it raw, exactly as httpd's static-file path does (httpfile.c). The
 * server default (often CP037) would mangle the variant characters [ ] { } # @
 * | that differ between CP037 and IBM-1047. Headers are invariant, so the
 * http_printf default codepage is fine for them. */
static int send_page(HTTPD *httpd, HTTPC *httpc, char *body, size_t len)
{
    /* The whole page is buffered, so the exact length is known here. Emit
     * Content-Length (as httpd's static path does, httpget.c) rather than
     * leaning on httpd's fallback that injects Transfer-Encoding: chunked when
     * no length is present -- Content-Length is deterministic, keeps keep-alive
     * without the per-chunk framing sends, and lets the client size the body.
     * The EBCDIC->ASCII translation below is 1:1, so the byte count is stable.
     *
     * A header that did not get out whole must not be followed by the body. */
    if (http_resp(httpc, 200) != 0
        || http_printf(httpc, "Content-Type: text/html\r\n") != 0
        || http_printf(httpc, "Content-Length: %u\r\n", (unsigned)len) != 0
        || http_printf(httpc, "\r\n") != 0) {
        drop_client(httpc);
        return 0;
    }
    /* A response to HEAD ends here, and the connection stays usable.
     * http_printf() drops body text for HEAD by itself, http_send() does not.
     * The script has run as for GET, so Content-Length is the one GET gets. */
    if (httpc->state == CSTATE_HEAD) {
        return 0;
    }
    if (len) {
        hrx_conn_t conn;

        http_xlate((unsigned char *)body, (int)len, httpx->xlate_1047->etoa);
        /* The socket is non-blocking and the response is not chunked, so one
         * http_send() takes only what fits in the send buffer. */
        conn.send    = client_send;
        conn.stopped = client_stopped;
        conn.pause   = client_pause;
        conn.ctx     = httpc;
        if (hrx_send_all(&conn, (unsigned char *)body, (int)len) != 0) {
            drop_client(httpc);
        }
    }
    /* 0 also for a client that was given up on: HTTPD takes a negative rc for
     * a failed module. */
    return 0;
}

/* ------------------------------------------------------------------ */
/*  run an in-storage REXX program                                   */
/* ------------------------------------------------------------------ */

static int run_rexx(HTTPD *httpd, HTTPC *httpc, char *program, size_t prog_len,
                    char *query)
{
    reqctx_t           ctx;
    IRX_INSTBLK        ib;
    IRX_INSTBLK_ENTRY *ent = NULL;
    int                nlines = 0;
    int                ok = 0;
    int                prc = 0;
    int                rc;

    /* IRXINIT parameters (the VLIST holds the ADDRESS of each, CALL,VL style) */
    static const char fcode[] = "INITENVB";
    void         *p_parmmod = NULL;
    void         *p_userfld = NULL;
    void         *p_wkblk   = NULL;
    void         *p_resv    = NULL;
    IRX_ENVBLOCK *env       = NULL;
    int           reason    = 0;
    unsigned      vinit[7];

    /* IRXEXEC parameters */
    void               *p_execblk = NULL;
    void               *p_argtab  = NULL;
    int                 p_flags   = IRXEXEC_SUBROUTINE;
    void               *p_instblk;
    void               *p_resv5   = NULL;
    void               *p_evalblk = NULL;
    void               *p_wkarea  = NULL;
    void               *p_usrfld  = NULL;
    void               *p_envblk;
    int                 rexxrc    = 0;
    IRX_ARGTABLE_ENTRY  argt[2];
    unsigned            vexec[10];

    ctx.buf = (char *)malloc(HRX_OUT_MAX + 1);   /* +1 for the NUL terminator */
    if (!ctx.buf) {
        return send_error(httpd, httpc, 500);
    }
    ctx.cap = HRX_OUT_MAX;
    ctx.len = 0;
    ctx.overflow = 0;

    ent = build_instblk(program, prog_len, &ib, &nlines);
    if (!ent) {
        free(ctx.buf);
        return send_page(httpd, httpc, NULL, 0);   /* empty program -> empty page */
    }

    /* --- IRXINIT: create a fresh LPE --- */
    vinit[0] = (unsigned)fcode;
    vinit[1] = (unsigned)&p_parmmod;
    vinit[2] = (unsigned)&p_userfld;
    vinit[3] = (unsigned)&p_wkblk;
    vinit[4] = (unsigned)&p_resv;
    vinit[5] = (unsigned)&env;
    vinit[6] = (unsigned)&reason | 0x80000000U;   /* last slot: VL marker */
    rc = __linkds("IRXINIT", NULL, vinit, &prc);
    if (rc != 0 || prc != 0 || env == NULL) {
        wtof("HTTPREXX: IRXINIT failed link=%d rc=%d", rc, prc);
        goto done;                                /* ok stays 0 -> 500 */
    }

    /* --- overwrite the I/O routine and bind the request context --- */
    {
        IRX_IRXEXTE *exte = (IRX_IRXEXTE *)env->irxexte;
        if (exte) {
            exte->io_routine = (void *)httprexx_io;
            exte->irxinout   = (void *)httprexx_io;
        }
        env->userfield = &ctx;
    }

    /* --- IRXEXEC: run the in-storage source --- */
    p_instblk = &ib;
    p_envblk  = env;
    if (query && *query) {
        argt[0].str = query;
        argt[0].len = (int)strlen(query);
        memset(&argt[1], 0xFF, sizeof(argt[1]));  /* 8-byte 0xFF terminator */
        p_argtab = argt;
    }
    vexec[0] = (unsigned)&p_execblk;
    vexec[1] = (unsigned)&p_argtab;
    vexec[2] = (unsigned)&p_flags;
    vexec[3] = (unsigned)&p_instblk;
    vexec[4] = (unsigned)&p_resv5;
    vexec[5] = (unsigned)&p_evalblk;
    vexec[6] = (unsigned)&p_wkarea;
    vexec[7] = (unsigned)&p_usrfld;
    vexec[8] = (unsigned)&p_envblk;
    vexec[9] = (unsigned)&rexxrc | 0x80000000U;   /* last slot: VL marker */
    rc = __linkds("IRXEXEC", NULL, vexec, &prc);

    /* --- IRXTERM: tear down the request's LPE via __load + HRXCALL
     * (R0 = ENVBLOCK, the documented TSO/E register interface).
     * Re-enabled: the "S0C1 after IRXTERM" crash was never in rexx370 —
     * it was HRXCALL's own epilog restoring R0-R12 from PSA low core
     * because the RS-format operand was written 20(,R13) and as370
     * silently assembles that with BASE=0.  Fixed in asm/htrxterm.asm;
     * full analysis in rexx370 docs/irxterm-c-host-crash.md. */
    {
        unsigned int lsize = 0;
        char         lac   = 0;
        void        *ep    = __load(NULL, "IRXTERM", &lsize, &lac);
        if (ep) {
            hrx_call(ep, env);
            __delete("IRXTERM");
        } else {
            /* Without IRXTERM the IRXINIT LPE cannot be torn down; in a
             * persistent worker that storage would leak per request. Log it
             * loudly -- it means IRXTERM is not installed/reachable. */
            wtof("HTTPREXX: __load(IRXTERM) failed -- LPE not terminated");
        }
    }

    if (rc != 0 || prc != 0) {
        wtof("HTTPREXX: IRXEXEC failed link=%d rc=%d rexxrc=%d", rc, prc, rexxrc);
        goto done;
    }
    if (ctx.overflow) {
        wtof("HTTPREXX: output exceeded %u bytes", (unsigned)HRX_OUT_MAX);
        goto done;
    }
    ok = 1;

done:
    free(ent);
    if (ok) {
        rc = send_page(httpd, httpc, ctx.buf, ctx.len);
    } else {
        rc = send_error(httpd, httpc, 500);
    }
    free(ctx.buf);
    return rc;
}

/* ------------------------------------------------------------------ */
/*  loader & routing                                                 */
/* ------------------------------------------------------------------ */

/* Read up to HRX_SRC_MAX bytes of a UFS file into a malloc'd buffer. The buffer
 * is sized to the file (capped at HRX_SRC_MAX) so a small script does not pin a
 * fixed 64 KB per request -- the target is memory-constrained. If ufs_stat is
 * unavailable or the file is at/over the cap, fall back to the full cap. */
static char *read_ufs(UFS *ufs, const char *path, size_t *len_out)
{
    UFSFILE  *fp;
    char     *buf;
    UFSDLIST  st;
    size_t    cap = HRX_SRC_MAX;
    UINT32    n;
    size_t    total = 0;

    if (!ufs) {
        return NULL;
    }
    if (ufs_stat(ufs, path, &st) == 0 && st.filesize > 0
        && (size_t)st.filesize < HRX_SRC_MAX) {
        cap = (size_t)st.filesize;
    }
    fp = ufs_fopen(ufs, path, "r");
    if (!fp) {
        return NULL;
    }
    buf = (char *)malloc(cap);
    if (!buf) {
        ufs_fclose(&fp);
        return NULL;
    }
    while (total < cap &&
           (n = ufs_fread(buf + total, 1, (UINT32)(cap - total), fp)) > 0) {
        total += n;
    }
    ufs_fclose(&fp);
    *len_out = total;
    return buf;
}

static int ends_with(const char *s, const char *suffix)
{
    size_t ls = strlen(s);
    size_t lf = strlen(suffix);
    return ls >= lf && strcmp(s + ls - lf, suffix) == 0;
}

static const char *server_env(void *ctx, const char *name)
{
    HTTPC *httpc = ctx;
    HTTPD *httpd = httpc->httpd;         /* the http_*() macros go through it */

    return (const char *)http_get_env(httpc, name);
}

static int dispatch(HTTPD *httpd, HTTPC *httpc, const char *script)
{
    CLIBCRT *crt = __crtget();
    UFS     *ufs = crt ? (UFS *)crt->crtufs : NULL;
    char    *src = NULL;
    size_t   src_len = 0;
    char    *query;
    int      rc;

    if (!script) {
        wtof("HTTPREXX: the server named no script for this request");
        return send_error(httpd, httpc, 404);
    }
    src = read_ufs(ufs, script, &src_len);
    if (!src) {
        return send_error(httpd, httpc, 404);
    }

    /* tolerate CRLF line endings: strip CR so the transpiler and the REXX
     * tokenizer see clean, newline-only text */
    src_len = strip_cr(src, src_len);

    query = http_get_env(httpc, "QUERY_STRING");

    if (ends_with(script, ".rxp")) {
        char  *prog = NULL;
        size_t prog_len = 0;
        if (rxp_transpile(src, src_len, &prog, &prog_len) != 0) {
            free(src);
            return send_error(httpd, httpc, 500);
        }
        free(src);
        rc = run_rexx(httpd, httpc, prog, prog_len, query);
        free(prog);
    } else {
        /* .rexx (or anything routed here): run the source directly */
        rc = run_rexx(httpd, httpc, src, src_len, query);
        free(src);
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/*  entry                                                            */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    int      rc      = 0;
    CLIBGRT *grt     = __grtget();
    CLIBCRT *crt     = __crtget();
    void    *crtapp1 = NULL;
    void    *crtapp2 = NULL;
    void    *crtufs  = NULL;
    HTTPD   *httpd   = grt->grtapp1;
    HTTPC   *httpc   = grt->grtapp2;
    const char *script = NULL;

    (void)argc;

    if (!httpd) {
        wtof("This program %s must be called by the HTTPD web server%s",
             argv[0], "");
        printf("This program %s must be called by the HTTPD web server%s",
               argv[0], "\n");
        return 12;
    }

    /* save the CRT app slots, publish httpd/httpc, init the UFS session */
    if (crt) {
        crtapp1      = crt->crtapp1;
        crtapp2      = crt->crtapp2;
        crtufs       = crt->crtufs;
        crt->crtapp1 = httpd;
        crt->crtapp2 = httpc;
        crt->crtufs  = http_get_ufs(httpc);
    }

    /* HTTPD sets SCRIPT_FILENAME to the full UFS path for extension routes
     * (MOD=HTTPREXX *.rexx / *.rxp). It is the only source of the script to
     * run. */
    script = hrx_script(server_env, httpc);

    rc = dispatch(httpd, httpc, script);

    if (crt) {
        crt->crtapp1 = crtapp1;
        crt->crtapp2 = crtapp2;
        crt->crtufs  = crtufs;
    }
    return rc;
}
