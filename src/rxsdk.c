/* Copied from STREX (src/rxsdk.c); keep the two in step. */
/*
 * STREX SDK - rxsdk.c: ports for host programs, and sending commands.
 * Copyright (c) 2026 Francis C Bullen. MIT licence.
 *
 * See rexxst.h.  Atari builds use AES messages and global memory; host
 * builds use Unix sockets in $STREX_DIR (default /tmp/strex-<uid>).
 * Written in C89 so it drops into older projects (EdWord: -std=gnu89).
 */
#include <stdlib.h>
#include <string.h>
#include "rexxst.h"

#if defined(__MINT__) || defined(__atarist__)
#define RXS_ATARI 1
#include <mint/osbind.h>
#include <gem.h>
#else
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#endif

#define QMAX    8               /* commands waiting while one runs      */
#define RMAX    16              /* results not yet freed by the script  */

struct RxsPort {
    char       base[9];
    char       name[RXS_NAMEMAX + 2];
    short      apid;
    RxsHandler fn;
    void      *user;
    int        busy;
    int        nq;
    void      *queue[QMAX];
    char      *results[RMAX];
    void      *deferred[RXS_MAXDEFER];  /* open tickets                    */
    int        defer_ok;                /* run_cmd: a ticket may be taken  */
#ifndef RXS_ATARI
    int        lfd, rfd;
    char       path[110];
#endif
};

static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int switched_off(void)
{
    const char *e = getenv("STREX");
    return e && up((unsigned char)e[0]) == 'O' && up((unsigned char)e[1]) == 'F' &&
           up((unsigned char)e[2]) == 'F' && !e[3];
}

static void upcopy(char *d, const char *s, int max)
{
    int i;
    for (i = 0; i < max && s[i]; i++) d[i] = (char)up((unsigned char)s[i]);
    d[i] = 0;
}

/* run one command through the handler; returns the code, and the result
 * in *res (owned by the port's results list) when one is to go back */
static long run_cmd(RxsPort *p, const char *cmd, long len, int wantres,
                    char **res, long *reslen, void *ticket);
static char *keep_result(RxsPort *p, const char *s, long len);

/* ===================================================================== */
#ifdef RXS_ATARI
/* ===================================================================== */

/* ---- is STREX possible here? ------------------------------------------ */

static long jar_id, jar_hit;

static long jar_look(void)
{
    long *jar = *(long **)0x5a0L;
    jar_hit = 0;
    if (jar) for (; jar[0]; jar += 2) if (jar[0] == jar_id) { jar_hit = 1; break; }
    return 0;
}

static int cookie(long id)
{
    jar_id = id;
    Supexec(jar_look);
    return (int)jar_hit;
}

static int mt_state = -1;       /* -1 not known yet, 0 no, 1 yes */

/* the system: MiNT (MultiTOS, XaAES, N.AES...), MagiC or Geneva */
static int mt_system(void)
{
    if (mt_state < 0)
        mt_state = !switched_off() &&
                   (cookie(0x4D694E54L /* MiNT */) || cookie(0x4D616758L /* MagX */) ||
                    cookie(0x476E7661L /* Gnva */));
    return mt_state;
}

int rxs_available(void)
{
    if (!mt_system()) return 0;
    /* after appl_init(): an AES for one program at a time can't have
     * REXXD beside us (aes_global[1] is how many may run; 0 before) */
    if (aes_global[1] == 1) return 0;
    return 1;
}

static void *gmalloc(long n)
{
    long r = (long)Mxalloc(n, 0x23);            /* MX_GLOBAL, TT RAM ok */
    if (r == -32L) r = (long)Malloc(n);         /* no Mxalloc: old TOS  */
    return r > 0 ? (void *)r : 0;
}

static void gfree(void *p) { if (p) Mfree(p); }

static void *msg_ptr(const short *msg)
{
    return (void *)(((unsigned long)(unsigned short)msg[3] << 16) | (unsigned short)msg[4]);
}

static void send_msg(short to, short type, short from, const void *ptr, const char *name)
{
    short m[8];
    memset(m, 0, sizeof m);
    m[0] = type;
    m[1] = from;
    if (ptr) {
        m[3] = (short)((unsigned long)ptr >> 16);
        m[4] = (short)(unsigned long)ptr;
    } else if (name) strncpy((char *)(m + 3), name, 10);
    appl_write(to, 16, m);
}

static short rexxd_id(void) { return appl_find("REXXD   "); }

/* an ap_id still running?  (AES 4: ap_id to MiNT pid; else assume so) */
static int alive(short apid)
{
    if (aes_global[0] < 0x400) return 1;
    return appl_find((char *)(0xFFFE0000UL | (unsigned short)apid)) >= 0;
}

static void do_register(RxsPort *p)
{
    short r = rexxd_id();
    p->name[0] = 0;
    if (r >= 0) send_msg(r, RXS_REGISTER, p->apid, 0, p->base);
}

RxsPort *rxs_open(const char *base, short ap_id, RxsHandler fn, void *user)
{
    RxsPort *p;
    if (!rxs_available() || ap_id < 0) return 0;
    p = (RxsPort *)calloc(1, sizeof(RxsPort));
    if (!p) return 0;
    upcopy(p->base, base, 8);
    p->apid = ap_id;
    p->fn = fn;
    p->user = user;
    do_register(p);
    return p;
}

static void reply(RxsPort *p, RxsMsg *m)
{
    char *res = 0;
    long reslen = 0;
    long rc;
    if (m->magic != RXS_MAGIC || m->version < 1) return;
    rc = run_cmd(p, m->cmd, m->cmdlen, (m->flags & RXS_WANTRES) != 0, &res, &reslen, m);
    if (rc == RXS_DEFERRED) return;             /* rxs_reply() answers */
    m->rc = rc;
    m->result = res;
    m->reslen = reslen;
    send_msg(m->client, RXS_REPLY, p->apid, m, 0);
}

static void drain(RxsPort *p)
{
    RxsMsg *m;
    if (p->busy) return;
    p->busy = 1;
    while (p->nq) {
        m = (RxsMsg *)p->queue[0];
        p->nq--;
        memmove(p->queue, p->queue + 1, (size_t)p->nq * sizeof(void *));
        reply(p, m);
    }
    p->busy = 0;
}

int rxs_pending(RxsPort *p) { return p && p->nq && !p->busy; }

void rxs_idle(RxsPort *p) { if (p) drain(p); }

static int handle(RxsPort *p, short *msg, int later)
{
    int i;
    if (!p) return 0;
    switch (msg[0]) {
    case RXS_HELLO:
        do_register(p);
        return 1;
    case RXS_REGISTERED:
        if (!strncmp((char *)(msg + 4), p->base, 8) && msg[3] > 0 && msg[3] < 100) {
            char *s = p->name;
            strcpy(s, p->base);
            s += strlen(s);
            *s++ = '.';
            if (msg[3] >= 10) *s++ = (char)('0' + msg[3] / 10);
            *s++ = (char)('0' + msg[3] % 10);
            *s = 0;
        }
        return 1;
    case RXS_COMMAND: {
        /* queued first, so commands run in the order they came, also
         * when one arrives while another runs (a dialog's own loop) */
        RxsMsg *m = (RxsMsg *)msg_ptr(msg);
        if (p->nq < QMAX) p->queue[p->nq++] = m;
        else { m->rc = RXS_RC_WARN; m->result = 0; m->reslen = 0; send_msg(m->client, RXS_REPLY, p->apid, m, 0); }
        if (!later) drain(p);
        return 1;
    }
    case RXS_FREE: {
        char *r = (char *)msg_ptr(msg);
        for (i = 0; i < RMAX; i++)
            if (p->results[i] == r) { gfree(r); p->results[i] = 0; break; }
        return 1;
    }
    case RXS_REPLY: case RXS_PORT:
        return 1;                               /* stray: not ours      */
    }
    return 0;
}

int rxs_reply(RxsPort *p, void *ticket, long rc, const char *result, long len)
{
    RxsMsg *m = (RxsMsg *)ticket;
    int i;
    if (!p || !m) return 0;
    for (i = 0; i < RXS_MAXDEFER && p->deferred[i] != ticket; i++) ;
    if (i == RXS_MAXDEFER) return 0;
    p->deferred[i] = 0;
    m->result = 0;
    m->reslen = 0;
    if (rc == 0 && result && (m->flags & RXS_WANTRES)) {
        if (len < 0) len = (long)strlen(result);
        m->result = keep_result(p, result, len);
        if (m->result) m->reslen = len;
    }
    m->rc = rc;
    send_msg(m->client, RXS_REPLY, p->apid, m, 0);
    return 1;
}

int rxs_message(RxsPort *p, short *msg) { return handle(p, msg, 0); }
int rxs_message_later(RxsPort *p, short *msg) { return handle(p, msg, 1); }

void rxs_close(RxsPort *p)
{
    int i, left;
    if (!p) return;
    for (i = 0; i < RXS_MAXDEFER; i++)
        if (p->deferred[i]) rxs_reply(p, p->deferred[i], RXS_RC_FATAL, 0, 0);
    if (p->name[0]) {
        short r = rexxd_id();
        if (r >= 0) send_msg(r, RXS_UNREGISTER, p->apid, 0, p->name);
    }
    /* give scripts up to a second to copy results they were sent */
    for (i = 0; i < 10; i++) {
        short msg[8], d, ev;
        int k;
        for (left = 0, k = 0; k < RMAX; k++) if (p->results[k]) left = 1;
        if (!left) break;
        ev = evnt_multi(MU_MESAG | MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, 100L, &d, &d, &d, &d, &d, &d);
        if ((ev & MU_MESAG) && msg[0] == RXS_FREE) rxs_message(p, msg);
    }
    for (i = 0; i < RMAX; i++) gfree(p->results[i]);
    free(p);
}

/* ---- client ---------------------------------------------------------- */

static short c_apid = -1;
static int c_init;
static void (*c_other)(short *msg);     /* the client's own messages */

void rxs_client_attach(short apid, void (*fn)(short *msg))
{
    c_apid = apid;
    c_init = 1;
    c_other = fn;
}

/* the AES as a client (once), where STREX can work: 0 ok, -1 not */
static int client_init(void)
{
    /* plain TOS: no AES calls at all */
    if (!mt_system()) return -1;
    if (!c_init) { c_init = 1; c_apid = appl_init(); }
    if (c_apid < 0 || !rxs_available()) return -1;
    return 0;
}

/* the ap_id of the program with that port, -1 none, -2 break */
static short lookup(const char *port, volatile int *brk)
{
    short msg[8], d, ev, rexxd;
    char name[RXS_NAMEMAX + 1];
    int tries;
    if (client_init() < 0 || strlen(port) > RXS_NAMEMAX) return -1;
    rexxd = rexxd_id();
    if (rexxd < 0) return -1;
    upcopy(name, port, RXS_NAMEMAX);
    send_msg(rexxd, RXS_LOOKUP, c_apid, 0, name);
    for (tries = 0; tries < 30; tries++) {      /* up to 3 seconds */
        ev = evnt_multi(MU_MESAG | MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, 100L, &d, &d, &d, &d, &d, &d);
        if ((ev & MU_MESAG) && msg[0] == RXS_PORT && !strncmp((char *)(msg + 4), name, 8))
            return msg[3] >= 0 ? msg[3] : -1;
        if ((ev & MU_MESAG) && c_other && (msg[0] < RXS_HELLO || msg[0] > RXS_FREE)) c_other(msg);
        if (brk && *brk) return -2;
    }
    return -1;
}

int rxs_exists(const char *port) { return lookup(port, 0) >= 0; }

int rxs_launch(const char *prog, const char *args)
{
    char tail[128];
    const char *e = strrchr(prog, '.');
    long n = args ? (long)strlen(args) : 0;
    int gem = e && (!strcmp(e, ".PRG") || !strcmp(e, ".prg") || !strcmp(e, ".APP") ||
                    !strcmp(e, ".app") || !strcmp(e, ".GTP") || !strcmp(e, ".gtp"));
    if (n > 124) n = 124;
    tail[0] = (char)n;
    if (n) memcpy(tail + 1, args, (size_t)n);
    tail[n + 1] = 0;
    if (client_init() == 0) {
        /* MagiC: mode 1 with 100 runs it in parallel; MultiTOS, XaAES:
         * mode 0 launches beside the others.  0 means it failed. */
        short r = cookie(0x4D616758L /* MagX */) ? shel_write(1, gem, 100, (char *)prog, tail)
                                                 : shel_write(0, gem, 0, (char *)prog, tail);
        if (r > 0) return 0;
    }
    if (!mt_system()) return -1;
    return Pexec(100, prog, tail, 0L) >= 0 ? 0 : -1;    /* MiNT: in the background */
}

int rxs_send(const char *port, const char *cmd, long cmdlen, int wantres,
             long *rc, char **res, long *reslen, volatile int *brk)
{
    short msg[8], d, ev, host;
    RxsMsg *m;
    int n = 0;
    *rc = 0;
    *res = 0;
    *reslen = 0;
    host = lookup(port, brk);
    if (host == -2) return RXS_BREAK;
    if (host < 0) return RXS_NOPORT;

    m = (RxsMsg *)gmalloc((long)sizeof(RxsMsg) + cmdlen);
    if (!m) return RXS_NOMEM;
    memset(m, 0, sizeof(RxsMsg));
    m->magic = RXS_MAGIC;
    m->version = RXS_VERSION;
    m->flags = wantres ? RXS_WANTRES : 0;
    m->client = c_apid;
    m->rc = RXS_RC_FATAL;
    m->cmdlen = cmdlen;
    memcpy(m->cmd, cmd, (size_t)cmdlen);
    m->cmd[cmdlen] = 0;
    send_msg(host, RXS_COMMAND, c_apid, m, 0);
    for (;;) {
        ev = evnt_multi(MU_MESAG | MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, 200L, &d, &d, &d, &d, &d, &d);
        if ((ev & MU_MESAG) && msg[0] == RXS_REPLY && msg_ptr(msg) == (void *)m) break;
        if ((ev & MU_MESAG) && c_other && (msg[0] < RXS_HELLO || msg[0] > RXS_FREE)) c_other(msg);
        /* Control-C, or the host has gone: give up, and leave the
         * message allocated in case the host still writes to it */
        if (brk && *brk) return RXS_BREAK;
        if ((ev & MU_TIMER) && ++n % 10 == 0 && !alive(host)) { *rc = RXS_RC_FATAL; return RXS_SENT; }
    }
    *rc = m->rc;
    if (m->result) {
        if (wantres && m->reslen >= 0) {
            *res = (char *)malloc((size_t)m->reslen + 1);
            if (*res) {
                memcpy(*res, m->result, (size_t)m->reslen);
                (*res)[m->reslen] = 0;
                *reslen = m->reslen;
            }
        }
        send_msg(host, RXS_FREE, c_apid, m->result, 0);
    }
    gfree(m);
    return RXS_SENT;
}

void rxs_client_exit(void)
{
    if (c_apid >= 0) appl_exit();
    c_apid = -1;
    c_init = 0;
    c_other = 0;
}

/* ===================================================================== */
#else   /* host builds: Unix sockets */
/* ===================================================================== */

static void *gmalloc(long n) { return malloc((size_t)n); }
static void gfree(void *p) { free(p); }

static void sock_dir(char *buf, size_t size)
{
    const char *e = getenv("STREX_DIR");
    if (e && *e) snprintf(buf, size, "%s", e);
    else snprintf(buf, size, "/tmp/strex-%ld", (long)getuid());
}

/* dir/name into a socket address; -1 if it does not fit */
static int sun_set(struct sockaddr_un *a, const char *dir, const char *name)
{
    size_t dl = strlen(dir), nl = name ? strlen(name) : 0;
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (dl + nl + 2 > sizeof a->sun_path) return -1;
    memcpy(a->sun_path, dir, dl);
    if (name) { a->sun_path[dl] = '/'; memcpy(a->sun_path + dl + 1, name, nl); }
    return 0;
}

static int sock_connect(const char *name)
{
    struct sockaddr_un a;
    char dir[150];
    int fd;
    sock_dir(dir, sizeof dir);
    if (sun_set(&a, dir, name) < 0) return -1;
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
    return fd;
}

static int wr(int fd, const char *s, long n)
{
    while (n > 0) {
        ssize_t k = write(fd, s, (size_t)n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        s += k;
        n -= (long)k;
    }
    return 0;
}

static int rd(int fd, char *s, long n)
{
    while (n > 0) {
        ssize_t k = read(fd, s, (size_t)n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        s += k;
        n -= (long)k;
    }
    return 0;
}

/* a line up to '\n' (not kept) */
static int rdline(int fd, char *s, int max)
{
    int n = 0;
    char c;
    for (;;) {
        if (rd(fd, &c, 1) < 0) return -1;
        if (c == '\n') break;
        if (n < max - 1) s[n++] = c;
    }
    s[n] = 0;
    return n;
}

int rxs_available(void) { return !switched_off(); }

RxsPort *rxs_open(const char *base, short ap_id, RxsHandler fn, void *user)
{
    RxsPort *p;
    char line[64], dir[150];
    struct sockaddr_un a;
    if (!rxs_available()) return 0;
    p = (RxsPort *)calloc(1, sizeof(RxsPort));
    if (!p) return 0;
    upcopy(p->base, base, 8);
    p->fn = fn;
    p->user = user;
    p->lfd = p->rfd = -1;
    p->rfd = sock_connect("REXXD");
    if (p->rfd < 0) return p;                   /* no REXXD: no name */
    snprintf(line, sizeof line, "REG %s\n", p->base);
    if (wr(p->rfd, line, (long)strlen(line)) < 0 || rdline(p->rfd, line, sizeof line) < 0 ||
        strncmp(line, "OK ", 3)) {
        close(p->rfd);
        p->rfd = -1;
        return p;
    }
    upcopy(p->name, line + 3, RXS_NAMEMAX);
    sock_dir(dir, sizeof dir);
    if (sun_set(&a, dir, p->name) < 0) p->name[0] = 0;
    memcpy(p->path, a.sun_path, sizeof a.sun_path);
    unlink(p->path);
    p->lfd = p->name[0] ? socket(AF_UNIX, SOCK_STREAM, 0) : -1;
    if (p->lfd < 0 || bind(p->lfd, (struct sockaddr *)&a, sizeof a) < 0 || listen(p->lfd, 8) < 0) {
        if (p->lfd >= 0) close(p->lfd);
        p->lfd = -1;
        p->name[0] = 0;
    }
    /* the name is only handed out once the socket is there */
    if (p->name[0]) wr(p->rfd, "UP\n", 3);
    return p;
}

typedef struct HostTicket { int fd, want; } HostTicket;

/* the answer to a command, down its connection, which is then closed */
static void host_answer(RxsPort *p, int fd, long rc, char *res, long reslen)
{
    char line[64];
    int i;
    snprintf(line, sizeof line, "RC %ld %ld\n", rc, res ? reslen : -1L);
    wr(fd, line, (long)strlen(line));
    if (res) {
        wr(fd, res, reslen);
        for (i = 0; i < RMAX; i++) if (p->results[i] == res) p->results[i] = 0;
        gfree(res);
    }
    close(fd);
}

int rxs_reply(RxsPort *p, void *ticket, long rc, const char *result, long len)
{
    HostTicket *t = (HostTicket *)ticket;
    char *res = 0;
    int i;
    if (!p || !t) return 0;
    for (i = 0; i < RXS_MAXDEFER && p->deferred[i] != ticket; i++) ;
    if (i == RXS_MAXDEFER) return 0;
    p->deferred[i] = 0;
    if (rc == 0 && result && t->want) {
        if (len < 0) len = (long)strlen(result);
        res = keep_result(p, result, len);
    }
    host_answer(p, t->fd, rc, res, res ? len : 0);
    free(t);
    return 1;
}

int rxs_fd(RxsPort *p) { return p ? p->lfd : -1; }

int rxs_poll(RxsPort *p, int timeout_ms)
{
    int done = 0;
    if (!p || p->lfd < 0) return 0;
    for (;;) {
        fd_set fs;
        struct timeval tv;
        char line[64], *cmd, *res = 0;
        long len, rc, reslen = 0;
        int fd, want;
        FD_ZERO(&fs);
        FD_SET(p->lfd, &fs);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000L;
        if (select(p->lfd + 1, &fs, 0, 0, timeout_ms < 0 ? 0 : &tv) <= 0) return done;
        timeout_ms = 0;
        fd = accept(p->lfd, 0, 0);
        if (fd < 0) continue;
        if (rdline(fd, line, sizeof line) < 0 || sscanf(line, "CMD %d %ld", &want, &len) != 2 ||
            len < 0 || !(cmd = (char *)malloc((size_t)len + 1))) { close(fd); continue; }
        if (rd(fd, cmd, len) < 0) { free(cmd); close(fd); continue; }
        cmd[len] = 0;
        {
            HostTicket *t = (HostTicket *)malloc(sizeof(HostTicket));
            if (t) { t->fd = fd; t->want = want; }
            rc = run_cmd(p, cmd, len, want, &res, &reslen, t);
            free(cmd);
            if (rc == RXS_DEFERRED) { done++; continue; }     /* rxs_reply() answers */
            free(t);
        }
        host_answer(p, fd, rc, res, reslen);
        done++;
    }
}

void rxs_close(RxsPort *p)
{
    int i;
    if (!p) return;
    for (i = 0; i < RXS_MAXDEFER; i++)
        if (p->deferred[i]) rxs_reply(p, p->deferred[i], RXS_RC_FATAL, 0, 0);
    if (p->lfd >= 0) { close(p->lfd); unlink(p->path); }
    if (p->rfd >= 0) close(p->rfd);             /* REXXD drops the name */
    for (i = 0; i < RMAX; i++) gfree(p->results[i]);
    free(p);
}

int rxs_send(const char *port, const char *cmd, long cmdlen, int wantres,
             long *rc, char **res, long *reslen, volatile int *brk)
{
    char name[RXS_NAMEMAX + 1], line[64];
    long r, n;
    int fd;
    (void)brk;
    *rc = 0;
    *res = 0;
    *reslen = 0;
    if (!rxs_available() || strlen(port) > RXS_NAMEMAX) return RXS_NOPORT;
    upcopy(name, port, RXS_NAMEMAX);
    fd = sock_connect("REXXD");
    if (fd < 0) return RXS_NOPORT;
    snprintf(line, sizeof line, "LOOK %s\n", name);
    r = wr(fd, line, (long)strlen(line)) < 0 || rdline(fd, line, sizeof line) < 0 || strcmp(line, "OK");
    close(fd);
    if (r) return RXS_NOPORT;
    fd = sock_connect(name);
    if (fd < 0) return RXS_NOPORT;
    snprintf(line, sizeof line, "CMD %d %ld\n", wantres ? 1 : 0, cmdlen);
    if (wr(fd, line, (long)strlen(line)) < 0 || wr(fd, cmd, cmdlen) < 0 ||
        rdline(fd, line, sizeof line) < 0 || sscanf(line, "RC %ld %ld", &r, &n) != 2) {
        close(fd);
        *rc = RXS_RC_FATAL;                     /* the host went away */
        return RXS_SENT;
    }
    *rc = r;
    if (n >= 0) {
        char *s = (char *)malloc((size_t)n + 1);
        if (!s) { close(fd); return RXS_NOMEM; }
        if (rd(fd, s, n) < 0) n = 0;
        s[n] = 0;
        if (wantres) { *res = s; *reslen = n; } else free(s);
    }
    close(fd);
    return RXS_SENT;
}

void rxs_client_exit(void) {}
void rxs_client_attach(short apid, void (*fn)(short *msg)) { (void)apid; (void)fn; }

int rxs_exists(const char *port)
{
    char name[RXS_NAMEMAX + 1], line[64];
    int fd, r;
    if (!rxs_available() || strlen(port) > RXS_NAMEMAX) return 0;
    upcopy(name, port, RXS_NAMEMAX);
    fd = sock_connect("REXXD");
    if (fd < 0) return 0;
    snprintf(line, sizeof line, "LOOK %s\n", name);
    r = wr(fd, line, (long)strlen(line)) == 0 && rdline(fd, line, sizeof line) >= 0 && !strcmp(line, "OK");
    close(fd);
    return r;
}

int rxs_launch(const char *prog, const char *args)
{
    pid_t pid = fork();
    int st;
    if (pid < 0) return -1;
    if (pid == 0) {                             /* a grandchild runs it: no zombie */
        if (fork() == 0) {
            char *cmd = (char *)malloc(strlen(prog) + (args ? strlen(args) : 0) + 2);
            if (!cmd) _exit(127);
            strcpy(cmd, prog);
            if (args && *args) { strcat(cmd, " "); strcat(cmd, args); }
            setsid();
            execl("/bin/sh", "sh", "-c", cmd, (char *)0);
            _exit(127);
        }
        _exit(0);
    }
    waitpid(pid, &st, 0);
    return 0;
}

#endif

/* ===================================================================== */

const char *rxs_name(RxsPort *p) { return p ? p->name : ""; }

int rxs_set_result(RxsResult *r, const char *s, long len)
{
    if (len < 0) len = (long)strlen(s);
    if (r->s) gfree(r->s);
    r->s = (char *)gmalloc(len + 1);
    if (!r->s) { r->len = 0; return 0; }
    memcpy(r->s, s, (size_t)len);
    r->s[len] = 0;
    r->len = len;
    return 1;
}

void *rxs_defer(RxsResult *res) { return res ? res->ticket : 0; }

/* a copy of a result in global memory, listed until the script frees it */
static char *keep_result(RxsPort *p, const char *s, long len)
{
    char *r;
    int i;
    for (i = 0; i < RMAX && p->results[i]; i++) ;
    if (i == RMAX) return 0;
    r = (char *)gmalloc(len + 1);
    if (!r) return 0;
    memcpy(r, s, (size_t)len);
    r[len] = 0;
    p->results[i] = r;
    return r;
}

static long run_cmd(RxsPort *p, const char *cmd, long len, int wantres,
                    char **res, long *reslen, void *ticket)
{
    RxsResult r;
    char *c = (char *)malloc((size_t)len + 1);
    long rc;
    int i, slot;
    *res = 0;
    *reslen = 0;
    if (!c) return RXS_RC_FATAL;
    memcpy(c, cmd, (size_t)len);
    c[len] = 0;
    r.s = 0;
    r.len = 0;
    /* a ticket only while there's room to keep it */
    for (slot = 0; slot < RXS_MAXDEFER && p->deferred[slot]; slot++) ;
    r.ticket = slot < RXS_MAXDEFER ? ticket : 0;
    rc = p->fn ? p->fn(p->user, c, &r) : RXS_RC_FATAL;
    free(c);
    if (rc == RXS_DEFERRED) {
        if (r.s) gfree(r.s);
        if (!r.ticket) return RXS_RC_FATAL;     /* deferred without a ticket */
        p->deferred[slot] = r.ticket;
        return rc;
    }
    if (r.s && rc == 0 && wantres) {
        for (i = 0; i < RMAX && p->results[i]; i++) ;
        if (i < RMAX) {
            p->results[i] = r.s;
            *res = r.s;
            *reslen = r.len;
            return rc;
        }
    }
    if (r.s) gfree(r.s);
    return rc;
}
