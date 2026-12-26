/* SEND.C - send a whole buffer over a non-blocking connection */
#include "send.h"

int hrx_send_all(const hrx_conn_t *conn, const unsigned char *buf, int len)
{
    int pos   = 0;
    int stall = 0;
    int rc;

    while (pos < len) {
        rc = conn->send(conn->ctx, buf + pos, len - pos);
        if (rc < 0) {
            return -1;
        }
        if (rc > 0) {
            pos += rc;
            stall = 0;
        } else {
            /* no room: a client that reads slowly, or not at all */
            if (conn->stopped(conn->ctx)) {
                return -1;
            }
            stall++;
            if (stall > HRX_STALL_MAX) {
                return -1;
            }
            conn->pause(conn->ctx);
        }
    }
    return 0;
}
