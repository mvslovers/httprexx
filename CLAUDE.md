# CLAUDE.md — httprexx

## Project Overview

HTTPREXX is the REXX CGI handler for the HTTPD web server on MVS 3.8j. It runs
REXX programs (`.rexx`) and REXX Server Pages (`.rxp`) from the UFS in answer
to HTTP requests. It was extracted from the HTTPD codebase (issue
mvslovers/httpd#61) into a standalone project to keep the REXX runtime
dependency out of the HTTP server core.

HTTPREXX produces one load module, **HTTPREXX**, which serves both kinds of
file. It is registered as an external CGI module in HTTPD's Parmlib
configuration:
```
MOD=HTTPREXX *.rexx
MOD=HTTPREXX *.rxp
```

Only an **extension** pattern makes HTTPD set `SCRIPT_FILENAME`. HTTPREXX runs
the script the server names and nothing else: a request on any other route (a
prefix pattern such as `/rexx/*`, or an exact path) is answered with 404.

## REXX Interpreter

The interpreter is REKX/370 (rekx370). HTTPREXX loads its `IRXINIT`, `IRXEXEC`
and `IRXTERM` modules at run time (`src/httprexx.c`, `asm/htrxterm.asm`); they
are not linked in. The control block layouts and function codes HTTPREXX needs
are reproduced in `include/irxbind.h`.

REKX/370 is a runtime prerequisite, never a `[dependencies]` entry in
`mbt.toml`.

## Build

HTTPREXX is built with mbt 3 (`mbt.toml`, no Makefile), cc370 and libc370. A
release is built with the toolchain versions named under `[toolchain]` in
`mbt.toml`. The C standard is `-std=gnu99` (same as HTTPD).

```
mbt deps      # stage httpd and ufsd
mbt build     # build on the host
mbt test      # host tests: .rxp transpiler, script selection
mbt deploy    # -> HTTPREXX.DEV.LINKLIB
```

## Dependencies

As declared under `[dependencies]` in `mbt.toml`:

- **httpd** — the CGI module interface (`httpcgi.h`) and the CGI start code
- **ufsd** — libufs, to read the scripts from the UFS. The UFSD 2.x line; its
  range and the httpd floor move together, because the module works on the UFS
  session that HTTPD hands out.

At run time HTTPREXX needs HTTPD, UFSD and REKX/370.
