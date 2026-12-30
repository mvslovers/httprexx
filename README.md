# httprexx

**HTTPREXX** (httprexx) is the REXX CGI handler for the
[HTTPD](https://github.com/mvslovers/httpd) (httpd) web server on **MVS 3.8j**.
It runs REXX programs and REXX Server Pages from the UFS in answer to HTTP
requests. It is a server module: a single load module, **HTTPREXX**.

## What you need

- HTTPD 4.7.0
- UFSD (ufsd) 2.0.0 or a later 2.x level, the file system that holds the scripts
- REKX/370 ([rekx370](https://github.com/mvslovers/rekx370)), with all its load
  modules in the `STEPLIB` of HTTPD or in the link list. HTTPREXX loads
  `IRXINIT`, `IRXEXEC` and `IRXTERM` at run time, and REKX/370 loads further
  modules of its own, such as `IRXPARMS`, `IRXANCHR` and `IRXLDTSO`.

HTTPREXX 1.0.0 does not support HTTPD 4.6.0 or earlier, or UFSD 1.x.

## Building

HTTPREXX uses [mbt](https://github.com/mvslovers/mbt) 3, a host build. It needs
**CC/370** (cc370) 1.6.6 or later and **LIBC/370** (libc370) 2.30.0 or later.
With an older LIBC/370, `mbt build` stops. An older CC/370 does not stop the
build; only `mbt doctor` warns about it. So check `cc370 --version` first: the
linker up to 1.6.5 can leave a part of the program out of the load module without
a message. Of the steps below, only `mbt deploy` touches MVS.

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

A script cannot read or write files or data sets. REKX/370 has no functions for
this, and it does not run host commands.

A host command, such as `ADDRESS MVS` with `EXECIO`, fails without a message.
REKX/370 sets `RC` to -3 and raises the `FAILURE` condition, or `ERROR` if the
script traps only `ERROR`. Without such a trap the script goes on with the next
clause.

HTTPREXX reads up to 64 KB (65,536 bytes) of a script. It cuts off the rest of
a longer file without a message.

The page that a script produces can be up to 32 KB (32,768 bytes), counting the
end of each `say` line. For a longer page the client gets status 500, and the
console shows `HTTPREXX: output exceeded 32768 bytes`.

A program at UFS `/www/hello.rexx`:

```rexx
/* REXX */
say '<h1>Hello, World!</h1>'
```

is then reachable at `http://host:port/hello.rexx`. There is more in
[examples/](examples/).

### HEAD requests

HTTPREXX answers a `HEAD` request with the headers only, without a page. The
`Content-Length` header is the one a `GET` request gets: it gives the length of
the page that the script has just produced.

The script still runs in full, as for `GET`. A `HEAD` request therefore runs the
script as long as a `GET` request does, and a script that fails gives status 500
and the same console messages. The script cannot tell the two requests apart,
because it gets only the query string.

### Who may read a script

HTTPREXX reads a script as the user who logged in with the request, and as
nobody if the request has no login. UFSD checks the owner, group and mode of the
file. The user needs read permission for the script and search permission for
every directory in its path. A login that HTTPD accepts is therefore not enough
to run a script.

If UFSD refuses access to the file, HTTPREXX answers 404, as for a file that
does not exist. For a static file, HTTPD answers 403 in this case. To run without
a login, a script needs read permission for others, and its directories need
search permission for others.

If HTTPD gets no session from UFSD, for example because UFSD does not run,
HTTPREXX also answers 404, and HTTPD writes `HTTPD043W` on the console. HTTPD
tries again with the next request, so you do not have to restart it when UFSD is
back.

## Request parameters

A program gets the query string of the request as its argument, and
`PARSE ARG` reads it. HTTPREXX does not split it into parameters and does not
decode `%xx` or `+`. For `/hello.rexx?name=Mike&x=1` the argument is
`name=Mike&x=1`. Without a query string the argument is empty. The body of a
POST request does not reach the program.

### Taking one parameter

[examples/hello.rexx](examples/hello.rexx) takes the parameter `name` out of
the query string:

```rexx
parse arg query
parse value '&' || query with '&name=' name '&'
if name = '' then name = 'World'
```

The `&` put in front of the query string lets every parameter start with `&`,
so `surname=Mike` does not count as `name`. The parameter name is case
sensitive: `Name=Mike` does not count either.

### Escaping values for HTML

A value from a request can contain HTML. HTTPREXX does not escape anything,
also not in `<?rexx= ?>`. Replace `&`, `<`, `>` and `"` before you write the
value. The example does it one character at a time:

```rexx
html = ''
do i = 1 to length(name)
  c = substr(name, i, 1)
  select
    when c == '&' then c = '&amp;'
    when c == '<' then c = '&lt;'
    when c == '>' then c = '&gt;'
    when c == '"' then c = '&quot;'
    otherwise nop
  end
  html = html || c
end
say '<html><body>'
say '<h1>Hello, ' || html || '!</h1>'
```

[examples/hello.rxp](examples/hello.rxp) does the same in a server page and
writes the result with `<?rexx= html ?>`.

This escaping is enough for text between tags and for attribute values in
double quotes. It is not enough for attribute values in single quotes or
without quotes, for URLs, or for script code.

If you decode `%xx` yourself, decode first and escape afterwards. Otherwise
`%3C` turns into `<` after the escaping.

## Slow clients

HTTPREXX collects the whole page of a script and then sends it with a
`Content-Length` header. A client that reads slowly gets the whole page.

HTTPREXX gives up on a client that takes no data for about 10 seconds. It closes
the connection, and the client has fewer bytes than `Content-Length` names.
HTTPREXX writes no console message for this.

The 10 seconds count from the last data that went out. A client that keeps
reading is therefore not cut off, however long the page takes. The request
occupies a worker task of HTTPD for that long.

When HTTPD is stopping, HTTPREXX does not wait for a client. A page that is
still on its way to a slow client can then be cut off.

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
