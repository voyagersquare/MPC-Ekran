#define _GNU_SOURCE
#include "surface_hook.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* ---- MIDI stream framing tracker ---- */
struct midi_track {
    int sysex;
    int need;
    uint8_t status;
    uint8_t d1;
};

static int midi_data_len(uint8_t st)
{
    if (st < 0xC0 || (st >= 0xE0 && st < 0xF0)) return 2;
    if (st < 0xE0) return 1;
    if (st == 0xF2) return 2;
    if (st == 0xF1 || st == 0xF3) return 1;
    return 0;
}

static __attribute__((unused)) void midi_track_feed(struct midi_track *t, const uint8_t *b, size_t n,
                            int *cc_k1, int *cc_k2, int *cc_k3, int *cc_fader)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t c = b[i];
        if (c >= 0xF8) continue;
        if (c == 0xF0) { t->sysex = 1; t->need = 0; t->status = 0; continue; }
        if (c == 0xF7) { t->sysex = 0; t->need = 0; continue; }
        if (c & 0x80) {
            t->sysex = 0;
            t->need = midi_data_len(c);
            t->status = (c < 0xF0) ? c : 0;
            continue;
        }
        if (t->sysex) continue;
        if (t->need == 2) {
            t->d1 = c;
            t->need = 1;
        } else if (t->need == 1) {
            if (t->status == 0xB0) {
                if (t->d1 == 16 && cc_k1) *cc_k1 = c;
                else if (t->d1 == 17 && cc_k2) *cc_k2 = c;
                else if (t->d1 == 18 && cc_k3) *cc_k3 = c;
                else if (t->d1 == 20 && cc_fader) *cc_fader = c;
            }
            t->need = 0;
        } else if (t->status) {
            int dl = midi_data_len(t->status);
            if (dl == 2) {
                t->d1 = c;
                t->need = 1;
            }
        }
    }
}

static __attribute__((unused)) int midi_at_boundary(const struct midi_track *t)
{
    return !t->sysex && t->need == 0;
}

/* ---- Hook state ---- */
#define QMAX 128

static pthread_mutex_t hook_mtx = PTHREAD_MUTEX_INITIALIZER;
static atomic_int hook_enabled = 0;
static atomic_int hook_mode_id = 0; /* 0 = waiting, 1 = rawmidi:read, 2 = rawmidi:tread, 3 = demo */
static int wake_pipe[2] = { -1, -1 };

static uint8_t mq[QMAX][3];
static int mq_head = 0, mq_count = 0, mq_off = 0;
static struct midi_track hw_track;
static uint8_t restatus = 0;
static atomic_ulong injected_total = 0;

static atomic_int state_k1 = 64;
static atomic_int state_k2 = 64;
static atomic_int state_k3 = 64;
static atomic_int state_fader = 100;

/* ---- Public API ---- */
void ekran_surface_enable(void)
{
    const char *demo = getenv("MPC_EKRAN_DEMO");
    if (demo && demo[0] == '1') {
        atomic_store(&hook_mode_id, 3);
    }
    atomic_store(&hook_enabled, 1);
}

int ekran_surface_inject(const uint8_t msg[3])
{
    const char *demo = getenv("MPC_EKRAN_DEMO");
    if (demo && demo[0] == '1') {
        atomic_store(&hook_mode_id, 3);
        atomic_fetch_add(&injected_total, 1);
        return 0;
    }

    pthread_mutex_lock(&hook_mtx);
    int mode = atomic_load(&hook_mode_id);
    if (mode != 1 && mode != 2) {
        pthread_mutex_unlock(&hook_mtx);
        return -1;
    }
    if (mq_count >= QMAX) {
        mq_head = (mq_head + 1) % QMAX;
        mq_count--;
        mq_off = 0;
    }
    int tail = (mq_head + mq_count) % QMAX;
    mq[tail][0] = msg[0];
    mq[tail][1] = msg[1];
    mq[tail][2] = msg[2];
    mq_count++;
    atomic_fetch_add(&injected_total, 1);

    if (wake_pipe[1] >= 0) {
        uint8_t b = 1;
        ssize_t ignored = write(wake_pipe[1], &b, 1);
        (void)ignored;
    }
    pthread_mutex_unlock(&hook_mtx);
    return 0;
}

int ekran_ctrl_button(const char *id, int pressed)
{
    uint8_t note = 0;
    if (!id) return -1;
    if (strcmp(id, "b1") == 0) note = 12;
    else if (strcmp(id, "b2") == 0) note = 13;
    else if (strcmp(id, "b3") == 0) note = 14;
    else if (strcmp(id, "enc") == 0) note = 111;
    else return -1;

    uint8_t msg[3];
    msg[0] = pressed ? 0x90 : 0x80;
    msg[1] = note;
    msg[2] = pressed ? 0x7F : 0x00;
    return ekran_surface_inject(msg);
}

int ekran_ctrl_encoder(int delta)
{
    if (delta == 0) return 0;
    if (delta > 16) delta = 16;
    if (delta < -16) delta = -16;
    int steps = delta > 0 ? delta : -delta;
    uint8_t val = (delta > 0) ? 0x01 : 0x7F;
    uint8_t msg[3] = { 0xB0, 100, val };
    int rc = 0;
    for (int i = 0; i < steps; i++) {
        if (ekran_surface_inject(msg) != 0) rc = -1;
    }
    return rc;
}

int ekran_ctrl_cc(const char *id, int value)
{
    if (!id) return -1;
    if (value < 0) value = 0;
    if (value > 127) value = 127;

    uint8_t cc = 0;
    if (strcmp(id, "k1") == 0) { cc = 16; atomic_store(&state_k1, value); }
    else if (strcmp(id, "k2") == 0) { cc = 17; atomic_store(&state_k2, value); }
    else if (strcmp(id, "k3") == 0) { cc = 18; atomic_store(&state_k3, value); }
    else if (strcmp(id, "fader") == 0) { cc = 20; atomic_store(&state_fader, value); }
    else return -1;

    uint8_t msg[3] = { 0xB0, cc, (uint8_t)value };
    return ekran_surface_inject(msg);
}

int ekran_surface_is_hooked(void)
{
    int m = atomic_load(&hook_mode_id);
    return m == 1 || m == 2 || m == 3;
}

const char *ekran_surface_mode(void)
{
    switch (atomic_load(&hook_mode_id)) {
    case 1: return "rawmidi:read";
    case 2: return "rawmidi:tread";
    case 3: return "demo";
    default: return "waiting";
    }
}

unsigned long ekran_surface_injected_count(void)
{
    return atomic_load(&injected_total);
}

void ekran_surface_get_cc_state(int *k1, int *k2, int *k3, int *fader)
{
    if (k1) *k1 = atomic_load(&state_k1);
    if (k2) *k2 = atomic_load(&state_k2);
    if (k3) *k3 = atomic_load(&state_k3);
    if (fader) *fader = atomic_load(&state_fader);
}

/* ---- LD_PRELOAD ALSA RawMIDI + poll/ppoll Interceptors ---- */
#ifdef MPC_EKRAN_PRELOAD

typedef struct _snd_rawmidi snd_rawmidi_t;
typedef struct _snd_rawmidi_info snd_rawmidi_info_t;

static int (*real_rm_open)(snd_rawmidi_t **, snd_rawmidi_t **, const char *, int);
static int (*real_rm_close)(snd_rawmidi_t *);
static ssize_t (*real_rm_read)(snd_rawmidi_t *, void *, size_t);
static ssize_t (*real_rm_tread)(snd_rawmidi_t *, struct timespec *, void *, size_t);
static int (*real_poll)(struct pollfd *, nfds_t, int);
static int (*real_ppoll)(struct pollfd *, nfds_t, const struct timespec *, const sigset_t *);

#define RESOLVE_NEXT(var, sym)                                    \
    do {                                                          \
        if (!(var)) *(void **)&(var) = dlsym(RTLD_NEXT, (sym));   \
    } while (0)

#define MAX_PORTS 8
struct rm_port {
    _Atomic(snd_rawmidi_t *) h;
    int fd;
    int is_surface;
};
static struct rm_port g_ports[MAX_PORTS];
static atomic_int g_nports = 0;

static _Atomic(snd_rawmidi_t *) hooked_rm = NULL;
static atomic_int hooked_fd = -1;

static void ensure_wake_pipe_locked(void)
{
    if (wake_pipe[0] < 0) {
        if (pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0)
            wake_pipe[0] = wake_pipe[1] = -1;
    }
}

static int queue_ready_locked(void)
{
    return mq_count > 0 && midi_at_boundary(&hw_track);
}

static ssize_t drain_queue_locked(uint8_t *out, size_t size)
{
    size_t n = 0;
    while (n < size && mq_count > 0) {
        out[n++] = mq[mq_head][mq_off++];
        if (mq_off == 3) {
            mq_off = 0;
            mq_head = (mq_head + 1) % QMAX;
            mq_count--;
        }
    }
    restatus = hw_track.status;
    return (ssize_t)n;
}

static int card_id_is_surface(int card)
{
    if (card < 0 || card > 31) return 0;
    char path[64], buf[64];
    snprintf(path, sizeof(path), "/sys/class/sound/card%d/id", card);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return strcasestr(buf, "surface") != NULL;
}

static void activate_surface_port(snd_rawmidi_t *h, int fd, int mode_id)
{
    pthread_mutex_lock(&hook_mtx);
    ensure_wake_pipe_locked();
    if (atomic_load(&hooked_rm) != h) {
        mq_head = mq_count = mq_off = 0;
        memset(&hw_track, 0, sizeof(hw_track));
        restatus = 0;
        atomic_store(&hooked_rm, h);
        atomic_store(&hooked_fd, fd);
    }
    if (atomic_load(&hook_mode_id) == 0 || mode_id == 2) {
        atomic_store(&hook_mode_id, mode_id);
    }
    pthread_mutex_unlock(&hook_mtx);
}

static struct rm_port *find_port(snd_rawmidi_t *h)
{
    int n = atomic_load(&g_nports);
    for (int i = 0; i < n && i < MAX_PORTS; i++) {
        if (atomic_load_explicit(&g_ports[i].h, memory_order_acquire) == h)
            return &g_ports[i];
    }
    return NULL;
}

static void register_port(snd_rawmidi_t *h, const char *open_name)
{
    int is_surf = (open_name && strcasestr(open_name, "surface") != NULL);
    int fd = -1;

    size_t (*info_sizeof)(void) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_sizeof");
    int (*info_fn)(snd_rawmidi_t *, snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info");
    const char *(*get_name)(const snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_get_name");
    const char *(*get_sub)(const snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_get_subdevice_name");
    int (*get_card)(const snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_get_card");
    int (*pdesc)(snd_rawmidi_t *, struct pollfd *, unsigned int) = dlsym(RTLD_DEFAULT, "snd_rawmidi_poll_descriptors");

    if (pdesc) {
        struct pollfd pfd;
        if (pdesc(h, &pfd, 1) == 1) fd = pfd.fd;
    }

    if (info_sizeof && info_fn) {
        size_t sz = info_sizeof();
        if (sz > 0 && sz <= 4096) {
            unsigned char mem[4096] __attribute__((aligned(16)));
            memset(mem, 0, sz);
            snd_rawmidi_info_t *ri = (snd_rawmidi_info_t *)mem;
            if (info_fn(h, ri) == 0) {
                const char *dn = get_name ? get_name(ri) : NULL;
                const char *sn = get_sub ? get_sub(ri) : NULL;
                int card = get_card ? get_card(ri) : -1;
                if ((dn && (strcasestr(dn, "surface") || strcasestr(dn, "private"))) ||
                    (sn && (strcasestr(sn, "surface") || strcasestr(sn, "private"))) ||
                    card_id_is_surface(card)) {
                    is_surf = 1;
                }
            }
        }
    }

    struct rm_port *p = find_port(h);
    if (!p) {
        int n = atomic_load(&g_nports);
        for (int i = 0; i < n && i < MAX_PORTS; i++) {
            if (!atomic_load(&g_ports[i].h)) { p = &g_ports[i]; break; }
        }
        if (!p && n < MAX_PORTS) {
            p = &g_ports[n];
            atomic_store(&g_nports, n + 1);
        }
    }
    if (p) {
        p->fd = fd;
        p->is_surface = is_surf;
        atomic_store_explicit(&p->h, h, memory_order_release);
    }

    if (is_surf && atomic_load(&hook_enabled)) {
        activate_surface_port(h, fd, 1);
    }
}

static void maybe_sniff_sysex(struct rm_port *p, const uint8_t *buf, size_t n)
{
    if (!p || p->is_surface) return;
    for (size_t i = 0; i + 3 < n; i++) {
        if (buf[i] == 0xF0 && buf[i + 1] == 0x47 && buf[i + 2] == 0x7F && buf[i + 3] == 0x5C) {
            p->is_surface = 1;
            if (atomic_load(&hook_enabled)) {
                activate_surface_port(atomic_load(&p->h), p->fd, 1);
            }
            return;
        }
    }
}

static ssize_t handle_rm_read_common(snd_rawmidi_t *h, struct timespec *ts, void *buffer,
                                     size_t size, int is_tread)
{
    if (!size || !buffer) {
        return is_tread ? real_rm_tread(h, ts, buffer, size) : real_rm_read(h, buffer, size);
    }

    snd_rawmidi_t *cur = atomic_load_explicit(&hooked_rm, memory_order_relaxed);
    if (h == cur && cur != NULL) {
        if (is_tread && atomic_load_explicit(&hook_mode_id, memory_order_relaxed) != 2) {
            atomic_store(&hook_mode_id, 2);
        }
        uint8_t *o = (uint8_t *)buffer;
        pthread_mutex_lock(&hook_mtx);
        if (queue_ready_locked()) {
            ssize_t n = drain_queue_locked(o, size);
            pthread_mutex_unlock(&hook_mtx);
            if (is_tread && ts) {
                clock_gettime(CLOCK_MONOTONIC, ts);
            }
            return n;
        }
        int prefix = (restatus && size > 1) ? 1 : 0;
        pthread_mutex_unlock(&hook_mtx);

        ssize_t r = is_tread
            ? real_rm_tread(h, ts, o + prefix, size - (size_t)prefix)
            : real_rm_read(h, o + prefix, size - (size_t)prefix);
        if (r <= 0) return r;

        pthread_mutex_lock(&hook_mtx);
        if (prefix) {
            if (restatus && o[1] < 0x80) {
                o[0] = restatus;
                r++;
            } else {
                memmove(o, o + 1, (size_t)r);
            }
        }
        restatus = 0;
        int k1 = -1, k2 = -1, k3 = -1, fv = -1;
        midi_track_feed(&hw_track, o, (size_t)r, &k1, &k2, &k3, &fv);
        if (k1 >= 0) atomic_store(&state_k1, k1);
        if (k2 >= 0) atomic_store(&state_k2, k2);
        if (k3 >= 0) atomic_store(&state_k3, k3);
        if (fv >= 0) atomic_store(&state_fader, fv);
        pthread_mutex_unlock(&hook_mtx);
        return r;
    }

    ssize_t r = is_tread ? real_rm_tread(h, ts, buffer, size) : real_rm_read(h, buffer, size);
    if (r > 0) {
        struct rm_port *p = find_port(h);
        if (p && !p->is_surface) {
            maybe_sniff_sysex(p, (const uint8_t *)buffer, (size_t)r);
        }
    }
    return r;
}

__attribute__((visibility("default")))
int snd_rawmidi_open(snd_rawmidi_t **in, snd_rawmidi_t **out, const char *name, int mode)
{
    RESOLVE_NEXT(real_rm_open, "snd_rawmidi_open");
    if (!real_rm_open) return -ENOSYS;
    int r = real_rm_open(in, out, name, mode);
    if (r >= 0 && in && *in) {
        register_port(*in, name);
    }
    return r;
}

__attribute__((visibility("default")))
int snd_rawmidi_close(snd_rawmidi_t *h)
{
    RESOLVE_NEXT(real_rm_close, "snd_rawmidi_close");
    if (!real_rm_close) return -ENOSYS;
    struct rm_port *p = find_port(h);
    if (p) atomic_store(&p->h, NULL);

    if (h && h == atomic_load(&hooked_rm)) {
        pthread_mutex_lock(&hook_mtx);
        atomic_store(&hooked_rm, NULL);
        atomic_store(&hooked_fd, -1);
        atomic_store(&hook_mode_id, 0);
        mq_count = mq_off = 0;
        pthread_mutex_unlock(&hook_mtx);
    }
    return real_rm_close(h);
}

__attribute__((visibility("default")))
ssize_t snd_rawmidi_read(snd_rawmidi_t *h, void *buffer, size_t size)
{
    RESOLVE_NEXT(real_rm_read, "snd_rawmidi_read");
    if (!real_rm_read) return -ENOSYS;
    return handle_rm_read_common(h, NULL, buffer, size, 0);
}

__attribute__((visibility("default")))
ssize_t snd_rawmidi_tread(snd_rawmidi_t *h, struct timespec *tstamp, void *buffer, size_t size)
{
    RESOLVE_NEXT(real_rm_tread, "snd_rawmidi_tread");
    if (!real_rm_tread) return -ENOSYS;
    return handle_rm_read_common(h, tstamp, buffer, size, 1);
}

__attribute__((visibility("default")))
int poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    RESOLVE_NEXT(real_poll, "poll");
    if (!real_poll) { errno = ENOSYS; return -1; }

    int pfd = atomic_load_explicit(&hooked_fd, memory_order_relaxed);
    int idx = -1;
    if (pfd >= 0 && wake_pipe[0] >= 0 && nfds < 15) {
        for (nfds_t i = 0; i < nfds; i++) {
            if (fds[i].fd == pfd && (fds[i].events & POLLIN)) {
                idx = (int)i;
                break;
            }
        }
    }
    if (idx < 0) return real_poll(fds, nfds, timeout);

    pthread_mutex_lock(&hook_mtx);
    int ready = queue_ready_locked();
    pthread_mutex_unlock(&hook_mtx);
    if (ready) {
        for (nfds_t i = 0; i < nfds; i++) fds[i].revents = 0;
        fds[idx].revents = POLLIN;
        return 1;
    }

    struct pollfd all[16];
    memcpy(all, fds, nfds * sizeof(*fds));
    all[nfds].fd = wake_pipe[0];
    all[nfds].events = POLLIN;
    all[nfds].revents = 0;

    int r = real_poll(all, nfds + 1, timeout);
    if (r < 0) return r;

    for (nfds_t i = 0; i < nfds; i++) fds[i].revents = all[i].revents;
    if (all[nfds].revents) {
        char drain[64];
        while (read(wake_pipe[0], drain, sizeof(drain)) > 0) {}
        r--;
        pthread_mutex_lock(&hook_mtx);
        ready = queue_ready_locked();
        pthread_mutex_unlock(&hook_mtx);
        if (ready && !fds[idx].revents) {
            fds[idx].revents = POLLIN;
            r++;
        }
    }
    return r;
}

__attribute__((visibility("default")))
int __poll_chk(struct pollfd *fds, nfds_t nfds, int timeout, size_t len)
{
    (void)len;
    return poll(fds, nfds, timeout);
}

__attribute__((visibility("default")))
int ppoll(struct pollfd *fds, nfds_t nfds, const struct timespec *tmo_p, const sigset_t *sigmask)
{
    RESOLVE_NEXT(real_ppoll, "ppoll");
    if (!real_ppoll) { errno = ENOSYS; return -1; }

    int pfd = atomic_load_explicit(&hooked_fd, memory_order_relaxed);
    int idx = -1;
    if (pfd >= 0 && wake_pipe[0] >= 0 && nfds < 15) {
        for (nfds_t i = 0; i < nfds; i++) {
            if (fds[i].fd == pfd && (fds[i].events & POLLIN)) {
                idx = (int)i;
                break;
            }
        }
    }
    if (idx < 0) return real_ppoll(fds, nfds, tmo_p, sigmask);

    pthread_mutex_lock(&hook_mtx);
    int ready = queue_ready_locked();
    pthread_mutex_unlock(&hook_mtx);
    if (ready) {
        for (nfds_t i = 0; i < nfds; i++) fds[i].revents = 0;
        fds[idx].revents = POLLIN;
        return 1;
    }

    struct pollfd all[16];
    memcpy(all, fds, nfds * sizeof(*fds));
    all[nfds].fd = wake_pipe[0];
    all[nfds].events = POLLIN;
    all[nfds].revents = 0;

    int r = real_ppoll(all, nfds + 1, tmo_p, sigmask);
    if (r < 0) return r;

    for (nfds_t i = 0; i < nfds; i++) fds[i].revents = all[i].revents;
    if (all[nfds].revents) {
        char drain[64];
        while (read(wake_pipe[0], drain, sizeof(drain)) > 0) {}
        r--;
        pthread_mutex_lock(&hook_mtx);
        ready = queue_ready_locked();
        pthread_mutex_unlock(&hook_mtx);
        if (ready && !fds[idx].revents) {
            fds[idx].revents = POLLIN;
            r++;
        }
    }
    return r;
}

#endif /* MPC_EKRAN_PRELOAD */
