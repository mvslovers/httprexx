# httprexx

**HTTPREXX** (httprexx) is the REXX CGI handler for the
[HTTPD](https://github.com/mvslovers/httpd) (httpd) web server on **MVS 3.8j**.
It runs REXX programs and REXX Server Pages from the UFS in answer to HTTP
requests. It is a server module: a single load module, **HTTPREXX**.

## What you need

- HTTPD
- UFSD (ufsd), the file system that holds the scripts
- REKX/370 ([rekx370](https://github.com/mvslovers/rekx370)). HTTPREXX loads its
  `IRXINIT`, `IRXEXEC` and `IRXTERM` modules at run time, so they must be in the
  `STEPLIB` of HTTPD or in the link list.

## Building

HTTPREXX uses [mbt](https://github.com/mvslovers/mbt) 3, a host build with the
**cc370** toolchain. MVS is only touched by `mbt deploy`.

```bash
git clone https://github.com/mvslovers/httprexx.git
cd httprexx
mbt deps                 # stage httpd and ufsd
mbt build                # build on the host
mbt deploy               # -> HTTPREXX.DEV.LINKLIB
```

## Installing / activating

1. Copy the `HTTPREXX` member from the deploy library into a load library of
   HTTPD's `STEPLIB`.
2. Add the routes and the document root to the HTTPD Parmlib member:
   ```
   UFS=1
   DOCROOT=/www
   MOD=HTTPREXX *.rexx
   MOD=HTTPREXX *.rxp
   ```
3. Restart HTTPD.

## Scripts

HTTPREXX knows two kinds of file:

- `.rexx` is a REXX program. What it writes with `say` is the response.
- `.rxp` is a REXX Server Page: text with `<?rexx ... ?>` for statements and
  `<?rexx= ... ?>` for values.

The response is sent as `text/html`.

A program at UFS `/www/hello.rexx`:

```rexx
/* REXX */
say '<h1>Hello, World!</h1>'
```

is then reachable at `http://host:port/hello.rexx`. There is more in
[examples/](examples/).

## Routes and logins

HTTPREXX runs one file: the script that HTTPD names for the request. HTTPD names
it only on an extension route, that is, a route whose pattern starts with `*.`.

A request on a prefix pattern (`/rexx/*`) or on an exact path
(`/rexx/admin.rexx`) is answered with 404 and no script runs. Replace such
routes with extension routes, and keep the scripts below `DOCROOT`. For each
such request that reaches HTTPREXX, the console shows:

```
HTTPREXX: the server named no script for this request
```

Write the pattern on the `MOD=` line. Without one, `MOD=HTTPREXX` claims
`*.httprexx`.

### Logins

A route without `AUTH=` or `RES=` is public. `AUTH=` belongs to the route, so
all scripts of one suffix share it. To leave some scripts open and protect the
rest, give the open ones a suffix of their own and list their routes first,
because HTTPD uses the first route that matches:

```
MOD=HTTPREXX *.pub.rexx AUTH=NONE
MOD=HTTPREXX *.pub.rxp  AUTH=NONE
MOD=HTTPREXX *.rexx     AUTH=BASIC
MOD=HTTPREXX *.rxp      AUTH=BASIC
```

- **Write the suffix of a file exactly as the route writes it.** The match is
  case sensitive. A file `report.REXX` does not match `*.rexx`: HTTPD serves it
  as a file, so a client gets its source, and the login of the script route
  does not apply.
- **Do not give a script directly below `DOCROOT` a name that starts with
  `login.` or `favicon.`.**

## License

MIT, see [LICENSE](LICENSE).
