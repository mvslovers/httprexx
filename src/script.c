/* SCRIPT.C - which script a request runs */
#include <stddef.h>

#include "script.h"

const char *hrx_script(hrx_env_t env, void *ctx)
{
    const char *script = env(ctx, "SCRIPT_FILENAME");

    return (script && script[0] == '/') ? script : NULL;
}
