#include "ws_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "netinet/tcp.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_tls.h"
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

/* 宿主机编译（ws_client 的单元测试）时没有 esp_log，做成空操作。 */
#if defined(ESP_PLATFORM)
static const char *TAG = "o431_ws";
#define WS_LOGE(fmt, ...) ESP_LOGE(TAG, fmt, ##__VA_ARGS__)
#else
#define WS_LOGE(fmt, ...) do { } while (0)
#endif

struct ws_client {
    int fd;                 /* ws:// 的 socket；wss:// 时由 esp_tls 管理，这里为 -1 */
    bool connected;
    unsigned char *txbuf;   /* 整帧发送缓冲（header+mask+masked payload），一次 send */
    size_t txcap;
#if defined(ESP_PLATFORM)
    bool use_tls;
    esp_tls_t *tls;
#endif
};

/* ---------------- 小工具 ---------------- */

static unsigned int ws_rand32(void)
{
#if defined(ESP_PLATFORM)
    return esp_random();
#else
    return (unsigned int)rand();
#endif
}

static int ws_b64(const unsigned char *in, size_t inlen, char *out, size_t outsz)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, o = 0;
    while (i + 2 < inlen) {
        unsigned v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
        if (o + 4 >= outsz) return -1;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = tbl[v & 63];
        i += 3;
    }
    if (inlen - i == 1) {
        unsigned v = in[i] << 16;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = '=';
        out[o++] = '=';
    } else if (inlen - i == 2) {
        unsigned v = (in[i] << 16) | (in[i + 1] << 8);
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = '=';
    }
    out[o] = 0;
    return (int)o;
}

/* ---------------- 读 / 写 ---------------- */

static int ws_raw_write(ws_client_t *c, const void *buf, size_t len)
{
#if defined(ESP_PLATFORM)
    if (c->use_tls) {
        return (int)esp_tls_conn_write(c->tls, buf, len);
    }
#endif
    return (int)send(c->fd, buf, len, 0);
}

static int ws_raw_read(ws_client_t *c, void *buf, size_t len)
{
#if defined(ESP_PLATFORM)
    if (c->use_tls) {
        return (int)esp_tls_conn_read(c->tls, buf, len);
    }
#endif
    return (int)recv(c->fd, buf, len, 0);
}

static int ws_write_all(ws_client_t *c, const void *buf, size_t len)
{
    const unsigned char *p = (const unsigned char *)buf;
    size_t off = 0;
    while (off < len) {
        int n = ws_raw_write(c, p + off, len - off);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

/** 关掉 Nagle：不做的话小包会等 ACK，叠加延迟 ACK 能拖到几百 ms */
static void ws_disable_nagle(int fd)
{
    if (fd < 0) return;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

static void ws_set_timeout(int fd, int timeout_ms)
{
    if (fd < 0) return;
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

/* ---------------- 连接 ---------------- */

static int ws_tcp_connect(const char *host, int port, int timeout_ms)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    char portstr[8];
    snprintf(portstr, sizeof(portstr), "%d", port);
    if (getaddrinfo(host, portstr, &hints, &res) != 0 || res == NULL) {
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return -1;

    ws_set_timeout(fd, timeout_ms);
    ws_disable_nagle(fd);
    return fd;
}

ws_client_t *ws_connect(const char *uri, int timeout_ms)
{
    if (uri == NULL) return NULL;

    bool use_tls = false;
    const char *p = uri;
    if (strncmp(p, "wss://", 6) == 0) {
        use_tls = true;
        p += 6;
    } else if (strncmp(p, "ws://", 5) == 0) {
        p += 5;
    } else {
        return NULL;
    }

    char host[128] = {0};
    char path[256] = "/";
    int port = use_tls ? 443 : 80;

    const char *slash = strchr(p, '/');
    const char *hostend = slash ? slash : p + strlen(p);
    const char *colon = memchr(p, ':', (size_t)(hostend - p));
    if (colon != NULL) {
        size_t hl = (size_t)(colon - p);
        if (hl >= sizeof(host)) hl = sizeof(host) - 1;
        memcpy(host, p, hl);
        port = atoi(colon + 1);
    } else {
        size_t hl = (size_t)(hostend - p);
        if (hl >= sizeof(host)) hl = sizeof(host) - 1;
        memcpy(host, p, hl);
    }
    if (slash != NULL) {
        snprintf(path, sizeof(path), "%s", slash);
    }

    ws_client_t *c = (ws_client_t *)calloc(1, sizeof(ws_client_t));
    if (c == NULL) return NULL;
    c->fd = -1;

#if !defined(ESP_PLATFORM)
    if (use_tls) {   /* 宿主机测试只跑 ws:// */
        free(c);
        return NULL;
    }
#endif

    if (use_tls) {
#if defined(ESP_PLATFORM)
        c->use_tls = true;
        esp_tls_cfg_t cfg = {
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = timeout_ms,
        };
        c->tls = esp_tls_init();
        int rc = (c->tls == NULL)
                     ? -1
                     : esp_tls_conn_new_sync(host, (int)strlen(host), port, &cfg, c->tls);
        if (c->tls == NULL || rc != 1) {
            /*
             * wss 失败的常见原因，按出现频率排：
             *   - 设备时间不对（刚上电是 1970）-> 证书校验失败，先确认 NTP 对时成功
             *   - DNS 解析不出 test.o431.dpdns.org -> 热点没通外网
             *   - cloudflared 隧道没跑 / 域名没指向隧道 -> TCP 连上了但握手失败
             *   - 证书链不在 bundle 里（CONFIG_MBEDTLS_CERTIFICATE_BUNDLE 要开）
             * 具体的库层错误码（mbedtls/证书）由 esp-tls 自己以 E 级日志打出来。
             */
            int code = 0;
            esp_tls_error_handle_t eh = NULL;
            if (c->tls != NULL &&
                esp_tls_get_error_handle(c->tls, &eh) == ESP_OK && eh != NULL) {
                esp_tls_get_and_clear_last_error(eh, &code, NULL);
            }
            WS_LOGE("TLS 连接失败 %s:%d (rc=%d, last_error=0x%x)", host, port, rc, code);
            ws_close(c);
            return NULL;
        }
        int sock = -1;
        if (esp_tls_get_conn_sockfd(c->tls, &sock) == ESP_OK) {
            ws_disable_nagle(sock);
            ws_set_timeout(sock, timeout_ms);
        }
#else
        free(c);
        return NULL;
#endif
    } else {
        int fd = ws_tcp_connect(host, port, timeout_ms);
        if (fd < 0) {
            free(c);
            return NULL;
        }
        c->fd = fd;
    }

    /* ---- 握手 ---- */
    unsigned char key[16];
    for (int i = 0; i < 16; ++i) {
        key[i] = (unsigned char)(ws_rand32() & 0xff);
    }
    char keyb64[32];
    if (ws_b64(key, sizeof(key), keyb64, sizeof(keyb64)) < 0) {
        ws_close(c);
        return NULL;
    }

    /*
     * Host 头：默认端口不带 :port。带 ":443" 虽然合法，但某些 CDN/反代对这个更敏感，
     * 而且 SNI 用的本来就是不含端口的 host（见上面 esp_tls_conn_new_sync）。
     */
    char hosthdr[136];
    const int default_port = use_tls ? 443 : 80;
    if (port == default_port) {
        snprintf(hosthdr, sizeof(hosthdr), "%s", host);
    } else {
        snprintf(hosthdr, sizeof(hosthdr), "%s:%d", host, port);
    }

    char req[512];
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "\r\n",
                     path, hosthdr, keyb64);
    if (n <= 0 || n >= (int)sizeof(req) || ws_write_all(c, req, (size_t)n) != 0) {
        ws_close(c);
        return NULL;
    }

    /*
     * 一直读到 \r\n\r\n 为止。Cloudflare 的 101 响应会带上 CF-RAY 之类的额外头，
     * 缓冲给小了循环会提前退出，残留的响应字节随后会被当成 WebSocket 帧数据解析。
     * 所以这里留 1KB，而且一旦填满还没见到结束符就直接判失败。
     */
    char resp[1024];
    size_t total = 0;
    bool hdr_done = false;
    while (total < sizeof(resp) - 1) {
        int r = ws_raw_read(c, resp + total, 1);
        if (r <= 0) {
            ws_close(c);
            return NULL;
        }
        total += (size_t)r;
        if (total >= 4 && memcmp(resp + total - 4, "\r\n\r\n", 4) == 0) {
            hdr_done = true;
            break;
        }
    }
    resp[total] = 0;
    if (!hdr_done || strstr(resp, " 101") == NULL) {
        WS_LOGE("WebSocket 握手失败: %s", total ? resp : "(无响应)");
        ws_close(c);
        return NULL;
    }

    c->connected = true;
    return c;
}

/* ---------------- 发送二进制帧（整帧一次 send） ---------------- */

int ws_send_bin(ws_client_t *c, const void *data, size_t len)
{
    if (c == NULL || !c->connected || data == NULL) {
        return -1;
    }

    unsigned char header[14];
    size_t hlen = 0;
    header[0] = 0x82; /* FIN + binary */
    if (len < 126) {
        header[1] = 0x80 | (unsigned char)len;
        hlen = 2;
    } else if (len < 65536) {
        header[1] = 0x80 | 126;
        header[2] = (unsigned char)((len >> 8) & 0xff);
        header[3] = (unsigned char)(len & 0xff);
        hlen = 4;
    } else {
        header[1] = 0x80 | 127;
        for (int i = 0; i < 8; ++i) {
            header[2 + i] = (unsigned char)((len >> (8 * (7 - i))) & 0xff);
        }
        hlen = 10;
    }

    unsigned char mask[4];
    for (int i = 0; i < 4; ++i) {
        mask[i] = (unsigned char)(ws_rand32() & 0xff);
    }

    /* header + mask + masked payload 拼到一块，一次写出，避免 Nagle/延迟 ACK */
    const size_t total = hlen + 4 + len;
    if (total > c->txcap) {
        unsigned char *nb = (unsigned char *)realloc(c->txbuf, total);
        if (nb == NULL) {
            return -1;
        }
        c->txbuf = nb;
        c->txcap = total;
    }

    memcpy(c->txbuf, header, hlen);
    memcpy(c->txbuf + hlen, mask, 4);
    const unsigned char *src = (const unsigned char *)data;
    unsigned char *dst = c->txbuf + hlen + 4;
    for (size_t i = 0; i < len; ++i) {
        dst[i] = src[i] ^ mask[i & 3];
    }

    if (ws_write_all(c, c->txbuf, total) != 0) {
        c->connected = false;
        return -1;
    }
    return 0;
}

bool ws_is_connected(ws_client_t *c)
{
    return c != NULL && c->connected;
}

void ws_close(ws_client_t *c)
{
    if (c == NULL) return;
#if defined(ESP_PLATFORM)
    if (c->tls != NULL) {
        esp_tls_conn_destroy(c->tls);
        c->tls = NULL;
    }
#endif
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    free(c->txbuf);
    c->txbuf = NULL;
    c->connected = false;
    free(c);
}
