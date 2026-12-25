/* SCRIPT.H - which script a request runs (src/script.c) */
#ifndef SCRIPT_H
#define SCRIPT_H

/* Look up a request variable by name; NULL when it is not set. */
typedef const char *(*hrx_env_t)(void *ctx, const char *name);

/* The script this request runs: the absolute UFS path the server names in
   SCRIPT_FILENAME. NULL when it names none; nothing is run then. */
const char *hrx_script(hrx_env_t env, void *ctx);

#endif /* SCRIPT_H */
