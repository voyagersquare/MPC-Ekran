#define _GNU_SOURCE
#include "surface_hook.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

/* ---- MIDI stream framing tracker (prevents splitting hardware messages/SysEx) ---- */
struct midi_track {
    int sysex;
    int need;
    uint8_t status;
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
    static uint8_t d1 = 0;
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
            d1 = c;
            t->need = 1;
        } else if (t->need == 1) {
            if (t->status == 0xB0) {
                if (d1 == 16 && cc_k1) *cc_k1 = c;
                else if (d1 == 17 && cc_k2) *cc_k2 = c;
                else if (d1 == 18 && cc_k3) *cc_k3 = c;
                else if (d1 == 20 && cc_fader) *cc_fader = c;
            }
            t->need = 0;
        } else if (t->status) {
            int dl = midi_data_len(t->status);
            if (dl == 2) {
                d1 = c;
                t->need = 1;
            }
        }
    }
}

static int midi_at_boundary(const struct midi_track *t)
{
    return !t->sysex && t->need == 0;
}

/* ---- Dynamic symbol resolution ---- */
typedef struct _snd_rawmidi snd_rawmidi_t;
typedef struct _snd_rawmidi_info snd_rawmidi_info_t;

static struct {
    int (*rawmidi_open)(snd_rawmidi_t **, snd_rawmidi_t **, const char *, int);
    ssize_t (*rawmidi_read)(snd_rawmidi_t *, void *, size_t);
    int (*rawmidi_close)(snd_rawmidi_t *);
    int (*poll)(struct pollfd *, nfds_t, int);
    int (*ppoll)(struct pollfd *, nfds_t, const struct timespec *, const sigset_t *);
    int (*open)(const char *, int, ...);
    int (*open64)(const char *, int, ...);
    int (*openat)(int, const char *, int, ...);
    ssize_t (*read)(int, void *, size_t);
    int (*close)(int);
} real_fn;

static pthread_once_t sym_once = PTHREAD_ONCE_INIT;

static void *resolve_next(const char *name)
{
    static void *(*libc_dlsym)(void *, const char *) = NULL;
    if (!libc_dlsym) {
        static const char *const vers[] = { "GLIBC_2.34", "GLIBC_2.17", "GLIBC_2.2.5", "GLIBC_2.0" };
        for (size_t i = 0; i < sizeof(vers) / sizeof(vers[0]) && !libc_dlsym; i++) {
            libc_dlsym = (void *(*)(void *, const char *))dlvsym(RTLD_DEFAULT, "dlsym", vers[i]);
        }
    }
    return (libc_dlsym ? libc_dlsym : dlsym)(RTLD_NEXT, name);
}

static void load_real_syms(void)
{
    *(void **)&real_fn.rawmidi_open  = resolve_next("snd_rawmidi_open");
    *(void **)&real_fn.rawmidi_read  = resolve_next("snd_rawmidi_read");
    *(void **)&real_fn.rawmidi_close = resolve_next("snd_rawmidi_close");
    *(void **)&real_fn.poll          = resolve_next("poll");
    *(void **)&real_fn.ppoll         = resolve_next("ppoll");
    *(void **)&real_fn.open          = resolve_next("open");
    *(void **)&real_fn.open64        = resolve_next("open64");
    *(void **)&real_fn.openat        = resolve_next("openat");
    *(void **)&real_fn.read          = resolve_next("read");
    *(void **)&real_fn.close         = resolve_next("close");
}

/* ---- Hook state ---- */
#define QMAX 128

static pthread_mutex_t hook_mtx = PTHREAD_MUTEX_INITIALIZER;
static atomic_int hook_enabled = 0;
static _Atomic(snd_rawmidi_t *) hooked_rm = NULL;
static atomic_int hooked_fd = -1;
static atomic_int hook_mode_id = 0; /* 0 = none, 1 = rawmidi, 2 = direct_fd, 3 = demo */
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

static __thread int in_rawmidi_open = 0;

static int card_is_surface(int card)
{
    if (card < 0 || card > 31) return 0;
    char path[64], buf[64];
    snprintf(path, sizeof(path), "/sys/class/sound/card%d/id", card);
    int fd = real_fn.open ? real_fn.open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (fd < 0) return 0;
    ssize_t n = real_fn.read ? real_fn.read(fd, buf, sizeof(buf) - 1) : -1;
    if (real_fn.close) real_fn.close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    return strstr(buf, "Surface") != NULL || strstr(buf, "surface") != NULL;
}

static int path_is_surface_midi(const char *path)
{
    if (!path) return 0;
    int card = -1, dev = -1;
    if (sscanf(path, "/dev/snd/midiC%dD%d", &card, &dev) == 2 && dev == 0) {
        return card_is_surface(card);
    }
    return 0;
}

static int rawmidi_is_surface(snd_rawmidi_t *h, const char *open_name)
{
    if (open_name && (strstr(open_name, "Surface") || strstr(open_name, "surface")))
        return 1;

    size_t (*info_sizeof)(void) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_sizeof");
    int (*info_fn)(snd_rawmidi_t *, snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info");
    const char *(*get_name)(const snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_get_name");
    const char *(*get_sub)(const snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_get_subdevice_name");
    int (*get_card)(const snd_rawmidi_info_t *) = dlsym(RTLD_DEFAULT, "snd_rawmidi_info_get_card");

    if (!info_sizeof || !info_fn) return 0;
    snd_rawmidi_info_t *ri = calloc(1, info_sizeof());
    if (!ri) return 0;

    int match = 0;
    if (info_fn(h, ri) == 0) {
        const char *dn = get_name ? get_name(ri) : NULL;
        const char *sn = get_sub ? get_sub(ri) : NULL;
        int card = get_card ? get_card(ri) : -1;
        if ((dn && (strstr(dn, "Surface") || strstr(dn, "Control Surface") || strstr(dn, "Private"))) ||
            (sn && (strstr(sn, "Surface") || strstr(sn, "Control Surface") || strstr(sn, "Private"))) ||
            card_is_surface(card)) {
            match = 1;
        }
    }
    free(ri);
    return match;
}

static void ensure_wake_pipe_locked(void)
{
    if (wake_pipe[0] < 0) {
        if (pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
            wake_pipe[0] = wake_pipe[1] = -1;
        }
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

/* ---- Public API ---- */
void ekran_surface_enable(void)
{
    pthread_once(&sym_once, load_real_syms);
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
        /* Drop oldest CC if queue is saturated during rapid slider drags */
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
    case 1: return "rawmidi";
    case 2: return "direct_fd";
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

/* ---- LD_PRELOAD Interceptors (only exported in shared library build) ---- */
#ifdef MPC_EKRAN_PRELOAD

__attribute__((visibility("default")))
int snd_rawmidi_open(snd_rawmidi_t **in, snd_rawmidi_t **out, const char *name, int mode)
{
    pthread_once(&sym_once, load_real_syms);
    if (!real_fn.rawmidi_open) return -ENOSYS;

    in_rawmidi_open++;
    int r = real_fn.rawmidi_open(in, out, name, mode);
    in_rawmidi_open--;

    if (r < 0 || !atomic_load(&hook_enabled) || !in || !*in)
        return r;

    if (!rawmidi_is_surface(*in, name))
        return r;

    int (*pdesc)(snd_rawmidi_t *, struct pollfd *, unsigned int) =
        dlsym(RTLD_DEFAULT, "snd_rawmidi_poll_descriptors");
    struct pollfd pfd;
    int fd = (pdesc && pdesc(*in, &pfd, 1) == 1) ? pfd.fd : -1;

    pthread_mutex_lock(&hook_mtx);
    ensure_wake_pipe_locked();
    mq_head = mq_count = mq_off = 0;
    memset(&hw_track, 0, sizeof(hw_track));
    restatus = 0;
    atomic_store(&hooked_rm, *in);
    atomic_store(&hooked_fd, fd);
    atomic_store(&hook_mode_id, 1);
    pthread_mutex_unlock(&hook_mtx);
    return r;
}

__attribute__((visibility("default")))
int snd_rawmidi_close(snd_rawmidi_t *h)
{
    pthread_once(&sym_once, load_real_syms);
    if (!real_fn.rawmidi_close) return -ENOSYS;

    if (h && h == atomic_load(&hooked_rm)) {
        pthread_mutex_lock(&hook_mtx);
        atomic_store(&hooked_rm, NULL);
        atomic_store(&hooked_fd, -1);
        atomic_store(&hook_mode_id, 0);
        mq_count = mq_off = 0;
        pthread_mutex_unlock(&hook_mtx);
    }
    return real_fn.rawmidi_close(h);
}

__attribute__((visibility("default")))
ssize_t snd_rawmidi_read(snd_rawmidi_t *h, void *buffer, size_t size)
{
    pthread_once(&sym_once, load_real_syms);
    if (!real_fn.rawmidi_read) return -ENOSYS;
    if (!size || h != atomic_load_explicit(&hooked_rm, memory_order_relaxed))
        return real_fn.rawmidi_read(h, buffer, size);

    uint8_t *o = (uint8_t *)buffer;
    pthread_mutex_lock(&hook_mtx);
    if (queue_ready_locked()) {
        ssize_t n = drain_queue_locked(o, size);
        pthread_mutex_unlock(&hook_mtx);
        return n;
    }
    int prefix = (restatus && size > 1) ? 1 : 0;
    pthread_mutex_unlock(&hook_mtx);

    ssize_t r = real_fn.rawmidi_read(h, o + prefix, size - (size_t)prefix);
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
    int k1 = -1, k2 = -1, k3 = -1, fd_v = -1;
    midi_track_feed(&hw_track, o, (size_t)r, &k1, &k2, &k3, &fd_v);
    if (k1 >= 0) atomic_store(&state_k1, k1);
    if (k2 >= 0) atomic_store(&state_k2, k2);
    if (k3 >= 0) atomic_store(&state_k3, k3);
    if (fd_v >= 0) atomic_store(&state_fader, fd_v);
    pthread_mutex_unlock(&hook_mtx);
    return r;
}

/* Direct open/read fallback in case MPC Sample opens /dev/snd/midiC<N>D0 without snd_rawmidi_open */
__attribute__((visibility("default")))
int open(const char *pathname, int flags, ...)
{
    pthread_once(&sym_once, load_real_syms);
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    int fd = real_fn.open(pathname, flags, mode);
    if (fd >= 0 && !in_rawmidi_open && atomic_load(&hook_enabled) &&
        atomic_load(&hook_mode_id) == 0 && path_is_surface_midi(pathname)) {
        pthread_mutex_lock(&hook_mtx);
        if (atomic_load(&hook_mode_id) == 0) {
            ensure_wake_pipe_locked();
            mq_head = mq_count = mq_off = 0;
            memset(&hw_track, 0, sizeof(hw_track));
            restatus = 0;
            atomic_store(&hooked_fd, fd);
            atomic_store(&hook_mode_id, 2);
        }
        pthread_mutex_unlock(&hook_mtx);
    }
    return fd;
}

__attribute__((visibility("default")))
int open64(const char *pathname, int flags, ...)
{
    pthread_once(&sym_once, load_real_syms);
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    int (*fn)(const char *, int, ...) = real_fn.open64 ? real_fn.open64 : real_fn.open;
    int fd = fn(pathname, flags, mode);
    if (fd >= 0 && !in_rawmidi_open && atomic_load(&hook_enabled) &&
        atomic_load(&hook_mode_id) == 0 && path_is_surface_midi(pathname)) {
        pthread_mutex_lock(&hook_mtx);
        if (atomic_load(&hook_mode_id) == 0) {
            ensure_wake_pipe_locked();
            mq_head = mq_count = mq_off = 0;
            memset(&hw_track, 0, sizeof(hw_track));
            restatus = 0;
            atomic_store(&hooked_fd, fd);
            atomic_store(&hook_mode_id, 2);
        }
        pthread_mutex_unlock(&hook_mtx);
    }
    return fd;
}

__attribute__((visibility("default")))
ssize_t read(int fd, void *buf, size_t count)
{
    pthread_once(&sym_once, load_real_syms);
    if (atomic_load_explicit(&hook_mode_id, memory_order_relaxed) != 2 ||
        fd != atomic_load_explicit(&hooked_fd, memory_order_relaxed) || !count) {
        return real_fn.read(fd, buf, count);
    }

    uint8_t *o = (uint8_t *)buf;
    pthread_mutex_lock(&hook_mtx);
    if (queue_ready_locked()) {
        ssize_t n = drain_queue_locked(o, count);
        pthread_mutex_unlock(&hook_mtx);
        return n;
    }
    pthread_mutex_unlock(&hook_mtx);

    ssize_t r = real_fn.read(fd, o, count);
    if (r > 0) {
        pthread_mutex_lock(&hook_mtx);
        int k1 = -1, k2 = -1, k3 = -1, fd_v = -1;
        midi_track_feed(&hw_track, o, (size_t)r, &k1, &k2, &k3, &fd_v);
        if (k1 >= 0) atomic_store(&state_k1, k1);
        if (k2 >= 0) atomic_store(&state_k2, k2);
        if (k3 >= 0) atomic_store(&state_k3, k3);
        if (fd_v >= 0) atomic_store(&state_fader, fd_v);
        pthread_mutex_unlock(&hook_mtx);
    }
    return r;
}

__attribute__((visibility("default")))
int close(int fd)
{
    pthread_once(&sym_once, load_real_syms);
    if (atomic_load_explicit(&hook_mode_id, memory_order_relaxed) == 2 &&
        fd >= 0 && fd == atomic_load_explicit(&hooked_fd, memory_order_relaxed)) {
        pthread_mutex_lock(&hook_mtx);
        if (atomic_load(&hook_mode_id) == 2 && fd == atomic_load(&hooked_fd)) {
            atomic_store(&hooked_fd, -1);
            atomic_store(&hook_mode_id, 0);
            mq_count = mq_off = 0;
        }
        pthread_mutex_unlock(&hook_mtx);
    }
    return real_fn.close(fd);
}

__attribute__((visibility("default")))
int poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    pthread_once(&sym_once, load_real_syms);
    if (!real_fn.poll) { errno = ENOSYS; return -1; }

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
    if (idx < 0)
        return real_fn.poll(fds, nfds, timeout);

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

    int r = real_fn.poll(all, nfds + 1, timeout);
    if (r < 0) return r;

    for (nfds_t i = 0; i < nfds; i++) fds[i].revents = all[i].revents;
    if (all[nfds].revents) {
        char drain[64];
        while (real_fn.read(wake_pipe[0], drain, sizeof(drain)) > 0) {}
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

#endif /* MPC_EKRAN_PRELOAD */
