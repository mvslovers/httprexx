/* tstsend.c - host unit tests for the send loop (send.c).
 *
 * The connection is played by a list of results that send() hands out one
 * after the other, so every way a non-blocking socket answers can be set up
 * without one.
 */
#include <mbtcheck.h>

#include <string.h>

#include "send.h"

#define BODY_LEN 1000
#define ALL      100000          /* send(): take whatever is offered */

typedef struct {
    int           take[8];       /* per step: ALL, a byte count, 0 or -1 */
    int           times[8];      /* how often the step is repeated */
    int           steps;
    int           step;
    int           used;          /* uses of the current step */
    int           calls;
    int           pauses;
    int           stop;          /* answer of stopped() */
    unsigned char got[BODY_LEN];
    int           len;
} fake_t;

/* past the end of the list the last step goes on for ever */
static int fake_send(void *ctx, const unsigned char *buf, int len)
{
    fake_t *f = ctx;
    int     n = f->take[f->step];

    f->calls++;
    if (++f->used >= f->times[f->step] && f->step < f->steps - 1) {
        f->step++;
        f->used = 0;
    }
    if (n > len) {
        n = len;
    }
    if (n > 0) {
        memcpy(f->got + f->len, buf, (size_t)n);
        f->len += n;
    }
    return n;
}

static int fake_stopped(void *ctx)
{
    return ((fake_t *)ctx)->stop;
}

static void fake_pause(void *ctx)
{
    ((fake_t *)ctx)->pauses++;
}

static void add(fake_t *f, int take, int times)
{
    f->take[f->steps]  = take;
    f->times[f->steps] = times;
    f->steps++;
}

static int run(fake_t *f, const unsigned char *body, int len)
{
    hrx_conn_t conn;

    conn.send    = fake_send;
    conn.stopped = fake_stopped;
    conn.pause   = fake_pause;
    conn.ctx     = f;
    return hrx_send_all(&conn, body, len);
}

int main(void)
{
    static unsigned char body[BODY_LEN];
    static fake_t        f;
    int                  i;

    for (i = 0; i < BODY_LEN; i++) {
        body[i] = (unsigned char)(i % 251);
    }

    printf("=== HTTPREXX send loop tests ===\n");

    /* 1. everything goes out at once */
    memset(&f, 0, sizeof(f));
    add(&f, ALL, 1);
    CHECK(run(&f, body, BODY_LEN) == 0,
          "all at once: sent");
    CHECK(f.calls == 1 && f.pauses == 0,
          "all at once: one call, no wait");
    CHECK(f.len == BODY_LEN && memcmp(f.got, body, BODY_LEN) == 0,
          "all at once: content");

    /* 2. short sends: the rest follows, in order */
    memset(&f, 0, sizeof(f));
    add(&f, 7, 1000);
    CHECK(run(&f, body, BODY_LEN) == 0,
          "short sends: sent");
    CHECK(f.len == BODY_LEN && memcmp(f.got, body, BODY_LEN) == 0,
          "short sends: content in order");

    /* 3. no room for a while, then progress again */
    memset(&f, 0, sizeof(f));
    add(&f, 300, 1);
    add(&f, 0, 5);
    add(&f, ALL, 1);
    CHECK(run(&f, body, BODY_LEN) == 0,
          "no room for a while: sent");
    CHECK(f.pauses == 5,
          "no room for a while: one wait per try");
    CHECK(f.len == BODY_LEN && memcmp(f.got, body, BODY_LEN) == 0,
          "no room for a while: content");

    /* 4. the budget counts from the last byte, not from the start */
    memset(&f, 0, sizeof(f));
    add(&f, 0, HRX_STALL_MAX);
    add(&f, 500, 1);
    add(&f, 0, HRX_STALL_MAX);
    add(&f, ALL, 1);
    CHECK(run(&f, body, BODY_LEN) == 0,
          "budget per stall: sent");
    CHECK(f.pauses == 2 * HRX_STALL_MAX,
          "budget per stall: both waited out");
    CHECK(f.len == BODY_LEN && memcmp(f.got, body, BODY_LEN) == 0,
          "budget per stall: content");

    /* 5. a client that takes nothing is given up on */
    memset(&f, 0, sizeof(f));
    add(&f, 400, 1);
    add(&f, 0, 1);
    CHECK(run(&f, body, BODY_LEN) == -1,
          "client takes nothing: cut off");
    CHECK(f.pauses == HRX_STALL_MAX,
          "client takes nothing: whole budget waited");
    CHECK(f.calls == HRX_STALL_MAX + 2 && f.len == 400,
          "client takes nothing: then stops");

    /* 6. a dead connection ends the loop without a wait */
    memset(&f, 0, sizeof(f));
    add(&f, 400, 1);
    add(&f, -1, 1);
    CHECK(run(&f, body, BODY_LEN) == -1,
          "dead connection: cut off");
    CHECK(f.calls == 2 && f.pauses == 0,
          "dead connection: no further try, no wait");

    /* 7. a stopping server does not wait for the client */
    memset(&f, 0, sizeof(f));
    f.stop = 1;
    add(&f, 400, 1);
    add(&f, 0, 1);
    CHECK(run(&f, body, BODY_LEN) == -1,
          "stopping server: cut off");
    CHECK(f.calls == 2 && f.pauses == 0,
          "stopping server: no wait");

    /* 8. ... but a client that takes the data still gets it */
    memset(&f, 0, sizeof(f));
    f.stop = 1;
    add(&f, ALL, 1);
    CHECK(run(&f, body, BODY_LEN) == 0,
          "stopping server, client reads: sent");
    CHECK(f.len == BODY_LEN,
          "stopping server, client reads: all of it");

    /* 9. nothing to send */
    memset(&f, 0, sizeof(f));
    add(&f, -1, 1);
    CHECK(run(&f, body, 0) == 0,
          "empty body: done");
    CHECK(f.calls == 0,
          "empty body: nothing sent");

    return mbt_test_summary("TSTSEND");
}
