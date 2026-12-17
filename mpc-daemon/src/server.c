#define _GNU_SOURCE
#include "server.h"
#include "capture.h"
#include "png_enc.h"
#include "surface_hook.h"
#include "web_ui.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_W 1280
#define MAX_H 960
#define MAX_RGB_BYTES (MAX_W * MAX_H * 3)
#define MAX_PNG_BYTES (MAX_W * MAX_H * 4)
#define MAX_STREAMS 4

static atomic_int g_running = 0;
static atomic_int g_listen_fd = -1;
static atomic_int g_active_streams = 0;
static atomic_int g_last_w = 320;
static atomic_int g_last_h = 240;

/* Shared latest-frame cache so multiple clients don't re-encode the same frame */
static pthread_mutex_t frame_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *cached_png = NULL;
static size_t cached_png_len = 0;
static uint64_t cached_hash = 0;
static long long cached_time_ms = 0;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static int send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int get_latest_png(uint8_t *out_buf, size_t out_cap, size_t *out_len, uint64_t *out_hash)
{
    static uint8_t *rgb_scratch = NULL;

    pthread_mutex_lock(&frame_mtx);
    long long now = now_ms();
    /* Refresh at most every 33ms (~30 fps) */
    if (cached_png && cached_png_len > 0 && (now - cached_time_ms) < 33) {
        if (cached_png_len <= out_cap) {
            memcpy(out_buf, cached_png, cached_png_len);
            *out_len = cached_png_len;
            if (out_hash) *out_hash = cached_hash;
            pthread_mutex_unlock(&frame_mtx);
            return 0;
        }
    }

    if (!rgb_scratch) rgb_scratch = malloc(MAX_RGB_BYTES);
    if (!cached_png) cached_png = malloc(MAX_PNG_BYTES);
    if (!rgb_scratch || !cached_png) {
        pthread_mutex_unlock(&frame_mtx);
        return -1;
    }

    int w = 0, h = 0;
    uint64_t hash = 0;
    int r = ekran_cap_frame(rgb_scratch, MAX_RGB_BYTES, &w, &h, &hash);
    if (r != 0) {
        pthread_mutex_unlock(&frame_mtx);
        return r;
    }

    atomic_store(&g_last_w, w);
    atomic_store(&g_last_h, h);
    cached_time_ms = now;

    if (hash != cached_hash || cached_png_len == 0) {
        size_t plen = ekran_encode_png(rgb_scratch, w, h, cached_png, MAX_PNG_BYTES);
        if (plen == 0) {
            pthread_mutex_unlock(&frame_mtx);
            return -1;
        }
        cached_png_len = plen;
        cached_hash = hash;
    }

    if (cached_png_len > out_cap) {
        pthread_mutex_unlock(&frame_mtx);
        return -1;
    }
    memcpy(out_buf, cached_png, cached_png_len);
    *out_len = cached_png_len;
    if (out_hash) *out_hash = cached_hash;
    pthread_mutex_unlock(&frame_mtx);
    return 0;
}

static int query_param(const char *qs, const char *key, char *out, size_t cap)
{
    if (!qs || !key || !out || cap == 0) return 0;
    size_t klen = strlen(key);
    const char *p = qs;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            p += klen + 1;
            size_t i = 0;
            while (*p && *p != '&' && *p != ' ' && i + 1 < cap) {
                out[i++] = *p++;
            }
            out[i] = '\0';
            return 1;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static void send_http_response(int fd, int code, const char *status, const char *ctype,
                               const void *body, size_t len, int keep_alive)
{
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: %s\r\n\r\n",
        code, status, ctype, len, keep_alive ? "keep-alive" : "close");
    if (send_all(fd, hdr, (size_t)hlen) == 0 && len > 0) {
        send_all(fd, body, len);
    }
}

static void handle_stream(int fd, const char *qs)
{
    if (atomic_fetch_add(&g_active_streams, 1) >= MAX_STREAMS) {
        atomic_fetch_sub(&g_active_streams, 1);
        const char *msg = "Too many active streams\n";
        send_http_response(fd, 503, "Service Unavailable", "text/plain", msg, strlen(msg), 0);
        return;
    }

    int fps = 20;
    char fps_s[16];
    if (query_param(qs, "fps", fps_s, sizeof(fps_s))) {
        int v = atoi(fps_s);
        if (v >= 1 && v <= 30) fps = v;
    }
    int interval_ms = 1000 / fps;

    const char *hdr =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=mpcekran\r\n"
        "Cache-Control: no-store, no-cache\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n\r\n";
    if (send_all(fd, hdr, strlen(hdr)) != 0) {
        atomic_fetch_sub(&g_active_streams, 1);
        return;
    }

    uint8_t *png_buf = malloc(MAX_PNG_BYTES);
    if (!png_buf) {
        atomic_fetch_sub(&g_active_streams, 1);
        return;
    }

    uint64_t last_sent_hash = 0;
    int first_frame = 1;
    long long last_sent_ms = 0;

    while (atomic_load(&g_running)) {
        long long t0 = now_ms();
        size_t plen = 0;
        uint64_t hash = 0;
        if (get_latest_png(png_buf, MAX_PNG_BYTES, &plen, &hash) == 0 && plen > 0) {
            /* Always send first frame, any changed frame, or a heartbeat every 2000ms */
            if (first_frame || hash != last_sent_hash || (t0 - last_sent_ms) >= 2000) {
                char part_hdr[160];
                int ph = snprintf(part_hdr, sizeof(part_hdr),
                    "--mpcekran\r\n"
                    "Content-Type: image/png\r\n"
                    "Content-Length: %zu\r\n\r\n", plen);
                if (send_all(fd, part_hdr, (size_t)ph) != 0 ||
                    send_all(fd, png_buf, plen) != 0 ||
                    send_all(fd, "\r\n", 2) != 0) {
                    break;
                }
                last_sent_hash = hash;
                last_sent_ms = t0;
                first_frame = 0;
            }
        }
        long long elapsed = now_ms() - t0;
        if (elapsed < interval_ms) {
            struct timespec ts;
            long long rem = interval_ms - elapsed;
            ts.tv_sec = rem / 1000;
            ts.tv_nsec = (rem % 1000) * 1000000L;
            nanosleep(&ts, NULL);
        }
    }

    free(png_buf);
    atomic_fetch_sub(&g_active_streams, 1);
}

static void *client_thread(void *arg)
{
    int fd = (int)(intptr_t)arg;

    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char req[2048];
    for (int req_count = 0; req_count < 256 && atomic_load(&g_running); req_count++) {
        size_t total = 0;
        int found_end = 0;
        while (total + 1 < sizeof(req)) {
            ssize_t n = recv(fd, req + total, sizeof(req) - 1 - total, 0);
            if (n <= 0) break;
            total += (size_t)n;
            req[total] = '\0';
            if (strstr(req, "\r\n\r\n")) {
                found_end = 1;
                break;
            }
        }
        if (!found_end) break;

        char method[16] = {0}, target[512] = {0};
        if (sscanf(req, "%15s %511s", method, target) != 2) break;

        if (strcmp(method, "OPTIONS") == 0) {
            send_http_response(fd, 204, "No Content", "text/plain", "", 0, 1);
            continue;
        }

        char *qs = strchr(target, '?');
        if (qs) { *qs = '\0'; qs++; }

        if (strcmp(target, "/") == 0 || strcmp(target, "/index.html") == 0) {
            send_http_response(fd, 200, "OK", "text/html; charset=utf-8",
                               WEB_UI_HTML, strlen(WEB_UI_HTML), 1);
        } else if (strcmp(target, "/stream") == 0) {
            handle_stream(fd, qs);
            break;
        } else if (strcmp(target, "/screen.png") == 0) {
            uint8_t *png = malloc(MAX_PNG_BYTES);
            size_t plen = 0;
            if (png && get_latest_png(png, MAX_PNG_BYTES, &plen, NULL) == 0) {
                send_http_response(fd, 200, "OK", "image/png", png, plen, 1);
            } else {
                const char *err = "{\"ok\":false,\"error\":\"capture_failed\"}";
                send_http_response(fd, 503, "Service Unavailable", "application/json", err, strlen(err), 1);
            }
            free(png);
        } else if (strcmp(target, "/api/status") == 0) {
            int k1, k2, k3, fader;
            ekran_surface_get_cc_state(&k1, &k2, &k3, &fader);
            char body[512];
            int blen = snprintf(body, sizeof(body),
                "{\"ok\":true,\"version\":\"1.0.0\",\"w\":%d,\"h\":%d,"
                "\"capture\":\"%s\",\"hooked\":%s,\"hook_mode\":\"%s\","
                "\"injected\":%lu,\"k1\":%d,\"k2\":%d,\"k3\":%d,\"fader\":%d}",
                atomic_load(&g_last_w), atomic_load(&g_last_h),
                ekran_cap_status(),
                ekran_surface_is_hooked() ? "true" : "false",
                ekran_surface_mode(),
                ekran_surface_injected_count(),
                k1, k2, k3, fader);
            send_http_response(fd, 200, "OK", "application/json", body, (size_t)blen, 1);
        } else if (strcmp(target, "/api/btn") == 0) {
            char id[16] = {0}, state[16] = {0};
            query_param(qs, "id", id, sizeof(id));
            query_param(qs, "state", state, sizeof(state));
            int rc = -1;
            if (strcmp(state, "down") == 0) {
                rc = ekran_ctrl_button(id, 1);
            } else if (strcmp(state, "up") == 0) {
                rc = ekran_ctrl_button(id, 0);
            } else {
                rc = ekran_ctrl_button(id, 1);
                if (rc == 0) {
                    struct timespec ts = { .tv_sec = 0, .tv_nsec = 65000000L };
                    nanosleep(&ts, NULL);
                    rc = ekran_ctrl_button(id, 0);
                }
            }
            const char *res = (rc == 0) ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"not_hooked_or_bad_id\"}";
            send_http_response(fd, (rc == 0) ? 200 : 400, (rc == 0) ? "OK" : "Bad Request",
                               "application/json", res, strlen(res), 1);
        } else if (strcmp(target, "/api/enc") == 0) {
            char ds[16] = {0};
            int delta = 0;
            if (query_param(qs, "delta", ds, sizeof(ds))) delta = atoi(ds);
            int rc = ekran_ctrl_encoder(delta);
            const char *res = (rc == 0) ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"not_hooked\"}";
            send_http_response(fd, (rc == 0) ? 200 : 400, (rc == 0) ? "OK" : "Bad Request",
                               "application/json", res, strlen(res), 1);
        } else if (strcmp(target, "/api/cc") == 0) {
            char id[16] = {0}, vs[16] = {0};
            query_param(qs, "id", id, sizeof(id));
            query_param(qs, "val", vs, sizeof(vs));
            int val = atoi(vs);
            int rc = ekran_ctrl_cc(id, val);
            const char *res = (rc == 0) ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"not_hooked_or_bad_id\"}";
            send_http_response(fd, (rc == 0) ? 200 : 400, (rc == 0) ? "OK" : "Bad Request",
                               "application/json", res, strlen(res), 1);
        } else {
            const char *nf = "Not Found\n";
            send_http_response(fd, 404, "Not Found", "text/plain", nf, strlen(nf), 1);
        }
    }

    close(fd);
    return NULL;
}

static void *server_loop(void *arg)
{
    int port = (int)(intptr_t)arg;

    /* Run at lower priority so audio/MIDI threads inside MPC Sample are never starved */
    setpriority(PRIO_PROCESS, 0, 10);

    while (atomic_load(&g_running)) {
        int sfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (sfd < 0) { sleep(2); continue; }

        int one = 1;
        setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);

        if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
            listen(sfd, 16) != 0) {
            close(sfd);
            sleep(3);
            continue;
        }

        atomic_store(&g_listen_fd, sfd);

        while (atomic_load(&g_running)) {
            int cfd = accept4(sfd, NULL, NULL, SOCK_CLOEXEC);
            if (cfd < 0) {
                if (errno == EINTR) continue;
                break;
            }
            pthread_t th;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attr, 256 * 1024);
            if (pthread_create(&th, &attr, client_thread, (void *)(intptr_t)cfd) != 0) {
                close(cfd);
            }
            pthread_attr_destroy(&attr);
        }

        close(sfd);
        atomic_store(&g_listen_fd, -1);
    }
    return NULL;
}

static void *bg_server_thread(void *arg)
{
    sigset_t set;
    sigfillset(&set);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    return server_loop(arg);
}

int ekran_server_start(int port)
{
    if (atomic_exchange(&g_running, 1) == 1) return 0;

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    int r = pthread_create(&th, &attr, bg_server_thread, (void *)(intptr_t)port);
    pthread_attr_destroy(&attr);
    if (r != 0) {
        atomic_store(&g_running, 0);
        return -1;
    }
    return 0;
}

int ekran_server_run(int port)
{
    atomic_store(&g_running, 1);
    server_loop((void *)(intptr_t)port);
    return 0;
}

void ekran_server_stop(void)
{
    atomic_store(&g_running, 0);
    int fd = atomic_exchange(&g_listen_fd, -1);
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    ekran_cap_close();
}
