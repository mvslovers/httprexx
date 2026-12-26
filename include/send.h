/* SEND.H - send a whole buffer over a non-blocking connection (src/send.c) */
#ifndef SEND_H
#define SEND_H

/* A client that takes no data is tried again HRX_STALL_MAX times with a wait
   of HRX_STALL_PAUSE microseconds in between, then given up on. This is the
   budget HTTPD applies to its own sends, 10 seconds. It counts from the last
   byte that went out, not from the start of the send. */
#define HRX_STALL_MAX    100
#define HRX_STALL_PAUSE  100000

/* The connection to send over. ctx is handed to each of the functions. */
typedef struct {
    /* number of bytes taken, 0 when there is no room just now, negative when
       the connection is gone */
    int  (*send)(void *ctx, const unsigned char *buf, int len);
    /* non-zero when the client must not be waited for any longer */
    int  (*stopped)(void *ctx);
    /* wait HRX_STALL_PAUSE */
    void (*pause)(void *ctx);
    void *ctx;
} hrx_conn_t;

/* Send all len bytes of buf. Returns 0 when everything is out, -1 when it is
   not: the response is then incomplete and the connection cannot carry
   another one. */
int hrx_send_all(const hrx_conn_t *conn, const unsigned char *buf, int len);

#endif /* SEND_H */
