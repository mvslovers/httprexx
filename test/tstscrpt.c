/*
 * tstscrpt.c - only the script the server names in SCRIPT_FILENAME is run.
 *
 * Drives the real hrx_script() from src/script.c, which httprexx.c calls.
 * Portable C: `mbt test` runs it on the host, `mbt test --mvs` on MVS.
 */
#include <mbtcheck.h>

#include <string.h>

#include "script.h"

/* the request variables a case offers to hrx_script() */
struct env {
    const char *script_filename;
    const char *request_path;
};

static const char *env_get(void *ctx, const char *name)
{
    const struct env *e = ctx;

    if (strcmp(name, "SCRIPT_FILENAME") == 0) {
        return e->script_filename;
    }
    if (strcmp(name, "REQUEST_PATH") == 0) {
        return e->request_path;
    }
    return NULL;
}

static void none_case(const char *script_filename, const char *request_path)
{
    struct env e;
    char       msg[160];

    e.script_filename = script_filename;
    e.request_path = request_path;
    snprintf(msg, sizeof(msg), "SCRIPT_FILENAME %s, request %s: no script",
             script_filename ? script_filename : "(unset)", request_path);
    CHECK(hrx_script(env_get, &e) == NULL, msg);
}

int main(void)
{
    struct env  e;
    const char *got;

    printf("=== HTTPREXX script selection tests ===\n");

    e.script_filename = "/www/rexx/app.rexx";
    e.request_path = "/rexx/other.rexx";
    got = hrx_script(env_get, &e);
    CHECK(got != NULL && strcmp(got, "/www/rexx/app.rexx") == 0,
          "server names the script: that one");

    none_case(NULL, "/rexx/app.rexx");
    none_case(NULL, "/rexx/x/app.rexx");
    none_case(NULL, "/rexx/app.rxp");
    none_case(NULL, "/app.rexx");
    none_case(NULL, "/rexx/");
    none_case("", "/rexx/app.rexx");
    none_case("app.rexx", "/rexx/app.rexx");

    return mbt_test_summary("TSTSCRPT");
}
