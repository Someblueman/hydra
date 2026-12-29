#ifndef HYDRA_FLEET_PHONE_HTTP_H
#define HYDRA_FLEET_PHONE_HTTP_H
#include "fleet/fleet.h"

/* The little of HTTP/1.1 that the phone page needs: one request for each
 * connection, with a body of known length. Whatever is out of the ordinary,
 * such as a header given twice, is refused rather than understood. */

#define HTTP_BODY 65536U
struct http_request {
    char method[8], path[256];
    char host[300], origin[320], login[512], cookie[4096], type[128];
    bool forwarded;                  /* a proxy passed it on */
    char body[HTTP_BODY + 1]; size_t length;
};
/* 0, or the status to refuse it with; -1 when there is nobody to answer. */
int http_read(int socket, struct http_request *request);

/* cookie, unless NULL, is the whole value of Set-Cookie. */
struct http_answer { int status; const char *type, *cookie, *body; };
/* False when the other side has gone. */
bool http_write(int socket, const struct http_answer *answer);
#endif
