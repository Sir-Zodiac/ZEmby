/* ZEmby for AmigaOS - http and https
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Several processes load data at the same time (lists, pictures, music). On the Amiga the bases of bsdsocket.library and
 * AmiSSL belong to the process that has opened them. That is why every process has its own "struct Net" with its own
 * bases. The functions copy them into local variables named SocketBase and AmiSSLBase: the library calls are macros
 * that use exactly these names.
 */
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netdb.h>
#include <proto/bsdsocket.h>
#include <proto/amissl.h>
#include <proto/amisslmaster.h>
#include <amissl/amissl.h>
#include <amissl/tags.h>
#include <libraries/amisslmaster.h>
#include <stdlib.h>
#include "common.h"
#ifndef EINPROGRESS
#define EINPROGRESS 36 /* the same in all TCP/IP stacks of the Amiga */
#endif

#define MAX_REPLY (8 * 1024 * 1024) /* larger answers are refused */
#define BLOCK     32768
#define TIMEOUT   30                /* seconds without any data */
#define CONNECT_TIMEOUT 15          /* seconds until the server has answered at all */

struct Library *AmiSSLMasterBase, *AmiSSLBase, *AmiSSLExtBase, *SocketBase; /* only to satisfy the headers, never used */

struct Net {
    struct Library *socketBase, *masterBase, *sslBase, *extBase;
    SSL_CTX *ctx;
    SSL *ssl;
    LONG s;                         /* current connection or -1 */
    int  netErrno;
    char *head;                     /* beginning of the answer: header and first part of the content */
    LONG pos, have;                 /* content in "head" that has not been handed out yet */
    struct Conn c;                  /* the server for the current request */
    volatile BOOL *cancel;          /* somebody may set this to give the request up */
    BOOL last;                      /* the last report before the program ends: it is tried although netStop is set */
    LONG length;                    /* size of the content of the current stream, -1 = unknown */
};
#define HEAD_SIZE 16384

volatile BOOL netStop;

#define BASES                                                                                                                      \
    struct Library *SocketBase = n->socketBase, *AmiSSLBase = n->sslBase, *AmiSSLExtBase = n->extBase;                             \
    (void)SocketBase, (void)AmiSSLBase, (void)AmiSSLExtBase

struct Net *net_open(LONG *err)
{
    struct Net *n = AllocVec(sizeof *n, MEMF_ANY | MEMF_CLEAR);
    *err = ERR_MEMORY;
    if (!n) return NULL;
    n->s = -1;
    if (!(n->head = AllocVec(HEAD_SIZE + 1, MEMF_ANY))) {
        FreeVec(n);
        return NULL;
    }
    if (!(n->socketBase = OpenLibrary("bsdsocket.library", 4))) {
        *err = ERR_NOTCP;
        FreeVec(n->head);
        FreeVec(n);
        return NULL;
    }
    *err = ERR_NONE;
    return n;
}

/* Opens AmiSSL with the first https connection; whoever uses http in the home network does not need it. */
static BOOL ssl_open(struct Net *n)
{
    if (n->ctx) return TRUE;
    if (!n->masterBase && !(n->masterBase = OpenLibrary("amisslmaster.library", AMISSLMASTER_MIN_VERSION))) return FALSE;
    {
        struct Library *AmiSSLMasterBase = n->masterBase;
        if (!n->sslBase && OpenAmiSSLTags(AMISSL_CURRENT_VERSION, AmiSSL_UsesOpenSSLStructs, FALSE, AmiSSL_GetAmiSSLBase,
                                          (ULONG)&n->sslBase, AmiSSL_GetAmiSSLExtBase, (ULONG)&n->extBase, AmiSSL_SocketBase,
                                          (ULONG)n->socketBase, AmiSSL_ErrNoPtr, (ULONG)&n->netErrno, TAG_DONE) != 0) {
            n->sslBase = NULL;
            return FALSE;
        }
    }
    {
        BASES;
        OPENSSL_init_ssl(OPENSSL_INIT_SSL_DEFAULT | OPENSSL_INIT_ADD_ALL_CIPHERS | OPENSSL_INIT_ADD_ALL_DIGESTS, NULL);
        if (!(n->ctx = SSL_CTX_new(TLS_client_method()))) return FALSE;
        SSL_CTX_set_default_verify_paths(n->ctx);
        /* Without a correct clock the validity period of a certificate cannot be judged; everything else is checked. */
        if (!clock_is_set()) X509_VERIFY_PARAM_set_flags(SSL_CTX_get0_param(n->ctx), X509_V_FLAG_NO_CHECK_TIME);
    }
    return TRUE;
}

static void disconnect(struct Net *n)
{
    BASES;
    if (n->ssl) {
        SSL_free(n->ssl);
        ERR_clear_error();
    }
    n->ssl = NULL;
    if (n->s >= 0) CloseSocket(n->s);
    n->s = -1;
}

void net_close(struct Net *n)
{
    if (!n) return;
    disconnect(n);
    if (n->sslBase) {
        struct Library *AmiSSLMasterBase = n->masterBase;
        BASES;
        if (n->ctx) SSL_CTX_free(n->ctx);
        CloseAmiSSL();
    }
    if (n->masterBase) CloseLibrary(n->masterBase);
    CloseLibrary(n->socketBase);
    FreeVec(n->head);
    FreeVec(n);
}

void conn_from_settings(struct Conn *c)
{
    scopy(c->host, cfg.host, sizeof c->host);
    c->port = cfg.port;
    c->https = cfg.https;
    c->verify = cfg.verify;
    scopy(c->userId, cfg.userId, sizeof c->userId);
    scopy(c->token, cfg.token, sizeof c->token);
}

void net_use(struct Net *n, const struct Conn *c, volatile BOOL *cancel, BOOL last)
{
    n->last = last;
    n->c = *c;
    n->cancel = cancel;
}

static BOOL given_up(struct Net *n)
{
    return (BOOL)((netStop && !n->last) || (n->cancel && *n->cancel));
}

/* connect() alone would wait more than a minute for a computer that does not exist. So the socket is switched to "do not wait",
 * and we look once per second whether the connection is there, the time is over or the user has lost patience. */
static BOOL connect_socket(struct Net *n, struct sockaddr_in *sa)
{
    BASES;
    LONG on = 1, i, e, len;
    BOOL ok = FALSE;
    IoctlSocket(n->s, FIONBIO, (char *)&on);
    if (connect(n->s, (struct sockaddr *)sa, sizeof *sa) == 0) ok = TRUE;
    else if (Errno() == EINPROGRESS)
        for (i = 0; i < CONNECT_TIMEOUT && !ok && !given_up(n); i++) {
            fd_set wr;
            struct timeval tv;
            LONG r;
            FD_ZERO(&wr);
            FD_SET(n->s, &wr);
            memset(&tv, 0, sizeof tv);
            *(LONG *)&tv = 1;
            if ((r = WaitSelect(n->s + 1, NULL, &wr, NULL, &tv, NULL)) < 0) break;
            if (r == 0) continue;
            e = 0;
            len = sizeof e;
            if (getsockopt(n->s, SOL_SOCKET, SO_ERROR, &e, &len) < 0 || e) break;
            ok = TRUE;
        }
    on = 0;
    IoctlSocket(n->s, FIONBIO, (char *)&on);
    return ok;
}

/* Is the address a number like 192.168.0.10? */
static BOOL is_ip(const char *h)
{
    for (; *h; h++)
        if ((*h < '0' || *h > '9') && *h != '.') return FALSE;
    return TRUE;
}

/* connects to the server in n->c, encrypted if necessary */
static LONG connect_server(struct Net *n)
{
    struct sockaddr_in sa;
    struct hostent *h;
    struct timeval tv;
    BASES;
    disconnect(n);
    if (n->c.https && !ssl_open(n)) return ERR_NOSSL;
    AmiSSLBase = n->sslBase;
    AmiSSLExtBase = n->extBase;
    if (!n->c.host[0] || !(h = gethostbyname((STRPTR)n->c.host))) return ERR_CONNECT;
    memset(&sa, 0, sizeof sa);
    sa.sin_len = sizeof sa;
    sa.sin_family = AF_INET;
    sa.sin_port = htons(n->c.port);
    memcpy(&sa.sin_addr, h->h_addr, 4);
    if ((n->s = socket(AF_INET, SOCK_STREAM, 0)) < 0) return ERR_CONNECT;
    memset(&tv, 0, sizeof tv);
    *(LONG *)&tv = TIMEOUT; /* seconds; the field has different names in the various SDKs */
    setsockopt(n->s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(n->s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (!connect_socket(n, &sa)) return ERR_CONNECT;
    if (n->c.https) {
        if (!(n->ssl = SSL_new(n->ctx))) return ERR_MEMORY;
        SSL_set_verify(n->ssl, n->c.verify ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, NULL);
        SSL_set_fd(n->ssl, n->s);
        /* the certificate must be valid for exactly this name or number */
        if (!is_ip(n->c.host)) SSL_set_tlsext_host_name(n->ssl, n->c.host);
        if (n->c.verify && !(is_ip(n->c.host) ? SSL_set1_ipaddr(n->ssl, n->c.host) : SSL_set1_dnsname(n->ssl, n->c.host))) return ERR_CERT;
        if (SSL_connect(n->ssl) != 1) return n->c.verify && SSL_get_verify_result(n->ssl) != X509_V_OK ? ERR_CERT : ERR_CONNECT;
    }
    return ERR_NONE;
}

static BOOL send_all(struct Net *n, const char *p, LONG len)
{
    BASES;
    while (len > 0) {
        LONG r = n->ssl ? SSL_write(n->ssl, p, len) : send(n->s, (APTR)p, len, 0);
        if (r <= 0) return FALSE;
        p += r;
        len -= r;
    }
    return TRUE;
}

static LONG receive(struct Net *n, char *p, LONG len)
{
    BASES;
    return n->ssl ? SSL_read(n->ssl, p, len) : recv(n->s, p, len, 0);
}

/* Sends a request and reads the answer up to the end of its header. HTTP/1.0 and "Connection: close": the end of the connection
 * is the end of the content, there is nothing to count. The token proves to the server who we are. */
static LONG begin(struct Net *n, const char *method, const char *path, const char *body, const char *type, LONG *status, char **header)
{
    LONG err, len = body ? strlen(body) : 0, r;
    char *q, *e;
    if ((err = connect_server(n)) != ERR_NONE) return err;
    if (strlen(path) + strlen(n->c.token) > 3000 || !(q = AllocVec(4096, MEMF_ANY))) return ERR_MEMORY;
    fmt(q, 4096,
        "%s /emby%s HTTP/1.0\r\nHost: %s:%ld\r\nUser-Agent: " ZEMBY_NAME "/" ZEMBY_VERSION " (AmigaOS)\r\nAccept: */*\r\n"
        "X-Emby-Authorization: Emby UserId=\"%s\", Client=\"" ZEMBY_NAME "\", Device=\"Amiga\", DeviceId=\"%s\", Version=\"" ZEMBY_VERSION
        "\"\r\n",
        method, path, n->c.host, n->c.port, n->c.userId, cfg.deviceId);
    if (n->c.token[0]) fmt_add(q, 4096, "X-Emby-Token: %s\r\n", n->c.token);
    if (body || !strcmp(method, "POST"))
        fmt_add(q, 4096, "Content-Type: %s\r\nContent-Length: %ld\r\n", type ? type : "application/json", len);
    sadd(q, "Connection: close\r\n\r\n", 4096);
    r = send_all(n, q, strlen(q)) && (!len || send_all(n, body, len));
    FreeVec(q);
    if (!r) return ERR_CONNECT;

    n->have = 0;
    for (;;) {
        if (n->have >= HEAD_SIZE) return ERR_DATA;
        if ((r = receive(n, n->head + n->have, HEAD_SIZE - n->have)) <= 0) return ERR_CONNECT;
        n->have += r;
        n->head[n->have] = 0;
        if ((e = strstr(n->head, "\r\n\r\n"))) break;
    }
    if (strncmp(n->head, "HTTP/", 5)) return ERR_DATA;
    *e = 0;
    n->pos = e + 4 - n->head;
    *status = (q = strchr(n->head, ' ')) ? atol(q + 1) : 0;
    *header = n->head;
    return ERR_NONE;
}

/* Is there a header line "name: value"? (upper/lower case does not matter) */
static BOOL has_header(const char *h, const char *name, const char *value)
{
    LONG l = strlen(name), v = strlen(value), i;
    while ((h = strchr(h, '\n'))) {
        h++;
        for (i = 0; i < l && (h[i] | 32) == (name[i] | 32); i++) ;
        if (i < l || h[l] != ':') continue;
        for (h += l + 1; *h == ' '; h++) ;
        for (i = 0; i < v && (h[i] | 32) == (value[i] | 32); i++) ;
        if (i == v) return TRUE;
    }
    return FALSE;
}

/* the number in the header line "Content-Length", -1 if there is none or if it is too large for us */
static LONG content_length(const char *h)
{
    static const char name[] = "content-length:";
    LONG i;
    while ((h = strchr(h, '\n'))) {
        h++;
        for (i = 0; name[i] && (h[i] | 32) == (name[i] | 32); i++) ;
        if (!name[i]) {
            for (h += i; *h == ' '; h++) ;
            for (i = 0; h[i] >= '0' && h[i] <= '9'; i++) ;
            return i > 0 && i < 10 ? atol(h) : -1;
        }
    }
    return -1;
}

/* "chunked": the content comes in pieces, each with its length in hexadecimal digits in front. Joins them in place. */
static LONG unchunk(char *d, LONG len)
{
    char *s = d, *o = d, *end = d + len;
    while (s < end) {
        LONG c = strtol(s, &s, 16);
        while (s < end && *s != '\n') s++;
        s++;
        if (c <= 0 || s >= end) break;
        if (c > end - s) c = end - s;
        memmove(o, s, c);
        o += c;
        s += c;
        while (s < end && (*s == '\r' || *s == '\n')) s++;
    }
    *o = 0;
    return o - d;
}

/* Complete request. r->data is the content with a 0 byte at the end (free with FreeVec), also if the status is an error. */
LONG net_request(struct Net *n, const char *method, const char *path, const char *body, const char *type, struct Reply *r)
{
    LONG err, size, got;
    char *header, *buf = NULL;
    r->data = NULL;
    r->len = r->status = 0;
    if ((err = begin(n, method, path, body, type, &r->status, &header)) == ERR_NONE) {
        size = 2 * BLOCK;
        if (!(buf = AllocVec(size + 1, MEMF_ANY))) err = ERR_MEMORY;
        else {
            r->len = n->have - n->pos;
            CopyMem(n->head + n->pos, buf, r->len);
            for (;;) {
                if (r->len + BLOCK > size) {
                    char *nb;
                    if (size * 2 > MAX_REPLY || !(nb = AllocVec(size * 2 + 1, MEMF_ANY))) {
                        err = ERR_MEMORY;
                        break;
                    }
                    CopyMem(buf, nb, r->len);
                    FreeVec(buf);
                    buf = nb;
                    size *= 2;
                }
                if (given_up(n)) {
                    err = ERR_ABORT;
                    break;
                }
                if ((got = receive(n, buf + r->len, BLOCK)) <= 0) break;
                r->len += got;
            }
            buf[r->len] = 0;
            /* an answer that has been cut off must not look like a short list */
            if (err == ERR_NONE && content_length(header) > r->len) err = ERR_CONNECT;
            if (has_header(header, "transfer-encoding", "chunked")) r->len = unchunk(buf, r->len);
        }
    }
    disconnect(n);
    if (err != ERR_NONE) {
        if (buf) FreeVec(buf);
        return err;
    }
    r->data = buf;
    return ERR_NONE;
}

/* ---- streams (music): the content is read piece by piece while it is played ---- */
LONG net_stream_open(struct Net *n, const char *path, LONG *status)
{
    LONG err;
    char *header;
    *status = 0;
    n->length = -1;
    if ((err = begin(n, "GET", path, NULL, NULL, status, &header)) == ERR_NONE) {
        n->length = content_length(header);
        if (*status != 200 && *status != 206) err = ERR_HTTP;
        else if (has_header(header, "transfer-encoding", "chunked")) err = ERR_DATA; /* must not happen with HTTP/1.0 */
    }
    if (err != ERR_NONE) disconnect(n);
    return err;
}

LONG net_length(struct Net *n)
{
    return n->length;
}

/* Reads up to size bytes. Waits for data OR for one of the signals in *sigs: so the music process can refill its buffers and still
 * react at once when a sound buffer has been played or the user presses "Stop". Returns -2 and the signals in this case. */
LONG net_stream_read(struct Net *n, void *buf, LONG size, ULONG *sigs, BOOL *timeout)
{
    BASES;
    fd_set rd;
    struct timeval tv;
    ULONG want = *sigs;
    LONG r;
    *timeout = FALSE;
    *sigs = 0;
    if (n->pos < n->have) { /* rest of the block in which the header ended */
        r = n->have - n->pos;
        if (r > size) r = size;
        CopyMem(n->head + n->pos, buf, r);
        n->pos += r;
        return r;
    }
    if (n->s < 0) return 0;
    if (!n->ssl || !SSL_pending(n->ssl)) {
        FD_ZERO(&rd);
        FD_SET(n->s, &rd);
        memset(&tv, 0, sizeof tv);
        *(LONG *)&tv = TIMEOUT;
        *sigs = want;
        r = WaitSelect(n->s + 1, &rd, NULL, NULL, &tv, sigs);
        if (*sigs & want) return -2;
        if (r == 0) *timeout = TRUE;
        if (r <= 0) return -1;
    }
    r = receive(n, buf, size);
    return r < 0 ? -1 : r;
}

void net_stream_close(struct Net *n)
{
    disconnect(n);
}

/* ---- finding a server: Emby answers to the broadcast message "who is EmbyServer?" on UDP port 7359 ---- */
BOOL net_discover(struct Net *n, struct Conn *found, char *name, LONG nameSize)
{
    static const char ask[] = "who is EmbyServer?";
    BASES;
    struct sockaddr_in sa;
    fd_set rd;
    struct timeval tv;
    LONG s, on = 1, try, r;
    char *b, addr[160], *p;
    BOOL ok = FALSE;
    if ((s = socket(AF_INET, SOCK_DGRAM, 0)) < 0) return FALSE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    memset(&sa, 0, sizeof sa);
    sa.sin_len = sizeof sa;
    sa.sin_family = AF_INET;
    sa.sin_port = htons(7359);
    sa.sin_addr.s_addr = 0xFFFFFFFF; /* everybody in the local network */
    if ((b = AllocVec(2048, MEMF_ANY))) {
        for (try = 0; try < 3 && !ok && !given_up(n); try++) {
            sendto(s, (APTR)ask, sizeof ask - 1, 0, (struct sockaddr *)&sa, sizeof sa);
            FD_ZERO(&rd);
            FD_SET(s, &rd);
            memset(&tv, 0, sizeof tv);
            *(LONG *)&tv = 2;
            if (WaitSelect(s + 1, &rd, NULL, NULL, &tv, NULL) <= 0 || (r = recv(s, b, 2047, 0)) <= 0) continue;
            b[r] = 0;
            json_str(json_get(b, "Address"), addr, sizeof addr); /* "http://192.168.0.10:8096" */
            json_str(json_get(b, "Name"), name, nameSize);
            if (!(p = strstr(addr, "://"))) continue;
            found->https = (BOOL)(p > addr && p[-1] == 's');
            p += 3;
            found->port = found->https ? 443 : 80;
            {
                char *c = strchr(p, ':'), *e = strchr(p, '/');
                if (e) *e = 0;
                if (c) {
                    *c = 0;
                    found->port = atol(c + 1);
                }
            }
            scopy(found->host, p, sizeof found->host);
            ok = found->host[0] != 0;
        }
        FreeVec(b);
    }
    CloseSocket(s);
    return ok;
}

/* Prepares a text for an address: Latin-1 becomes UTF-8, everything except letters and digits becomes %XX. */
void url_encode(char *out, const char *in, LONG size)
{
    static const char hex[] = "0123456789ABCDEF";
    LONG o = 0;
    for (; *in && o < size - 7; in++) {
        UBYTE c = *in, b[2];
        int i, k = 0;
        if ((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z' && c < 128)) {
            out[o++] = c;
            continue;
        }
        if (c < 0x80) b[k++] = c;
        else {
            b[k++] = 0xC0 | c >> 6;
            b[k++] = 0x80 | (c & 63);
        }
        for (i = 0; i < k; i++) {
            out[o++] = '%';
            out[o++] = hex[b[i] >> 4];
            out[o++] = hex[b[i] & 15];
        }
    }
    out[o] = 0;
}
