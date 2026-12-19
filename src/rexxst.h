/* Copied from STREX (src/rexxst.h); keep the two in step. */
/*
 * STREX SDK - rexxst.h: let an Atari program take part in STREX (ARexx
 * style) scripting.
 * Copyright (c) 2026 Francis C Bullen. MIT licence.
 *
 * Add rexxst.h and rxsdk.c to your program.  It then has an ARexx-style
 * port, named like the Amiga's: your base name plus a unit number
 * ("EDWORD.1", "EDWORD.2" for a second copy).  Scripts talk to it with
 *
 *     ADDRESS 'EDWORD.1'
 *     'OPEN C:\LETTERS\BANK.EWR'
 *
 * How it works (Atari: MiNT/MultiTOS, MagiC, XaAES, N.AES...)
 *  - REXXD, the resident process (STREX's RexxMast), hands out and
 *    looks up port names.  Registering and looking up are AES messages
 *    with the name inside the message, so they need no shared memory.
 *  - A command goes straight from the script's process to the host as
 *    an AES message pointing to an RxsMsg in global memory (Mxalloc
 *    with MX_GLOBAL), so it works with MiNT's memory protection.  The
 *    host answers with the return code and, if asked, a result string
 *    in its own global memory; the script copies the result and tells
 *    the host to free it, as ARexx's rexxsyslib does with argstrings.
 *  - Host programs (Linux, macOS) get the same API over Unix sockets in
 *    $STREX_DIR (default /tmp/strex-<uid>), so hosts and scripts can be
 *    tested off the ST.
 *
 * In a GEM program:
 *
 *     static long my_cmd(void *user, char *cmd, RxsResult *res)
 *     {
 *         if (!strcmp(cmd, "VERSION")) { rxs_set_result(res, "My 1.0", -1); return 0; }
 *         return RXS_RC_FATAL;            (unknown command)
 *     }
 *     ...
 *     port = rxs_open("MYAPP", ap_id, my_cmd, NULL);   after appl_init()
 *     ...
 *     in the event loop, before your own message handling:
 *         if ((ev & MU_MESAG) && rxs_message(port, msg)) continue-or-skip;
 *     ...
 *     rxs_close(port);                    before appl_exit()
 *
 * Optional at run time: on a machine without a multitasking system (plain
 * TOS, or a single-tasking AES) rxs_open() returns NULL and every other
 * call does nothing with a NULL port, so one program runs everywhere and
 * only gets a port where STREX can work.  The program needs no MiNT
 * library calls of its own for this.  STREX=OFF in the environment turns
 * it off by hand.
 *
 * The handler runs inside rxs_message(), from your event loop, so it may
 * do anything the menus do.  A command that arrives while the handler
 * is still busy (a dialog with its own event loop calls rxs_message
 * again) is queued and run when the first one has finished.
 */
#ifndef STREX_REXXST_H
#define STREX_REXXST_H

#define RXS_VERSION     1
#define RXS_NAMEMAX     10      /* port names: "EDWORD.1" ... 10 chars */

/* ARexx return codes */
#define RXS_RC_OK       0
#define RXS_RC_WARN     5       /* not possible now                     */
#define RXS_RC_ERROR    10      /* failed                               */
#define RXS_RC_FATAL    20      /* unknown command, or fatal            */

/* AES message numbers ('RX' and up).  msg[1] is always the sender's
 * ap_id and msg[2] is 0.  Names travel in msg[3..7] (10 bytes, NUL
 * padded); pointers in msg[3] (high word) and msg[4] (low word). */
#define RXS_HELLO       0x5258  /* REXXD -> everyone: started, register  */
#define RXS_REGISTER    0x5259  /* host -> REXXD: base name              */
#define RXS_REGISTERED  0x525A  /* REXXD -> host: msg[3] unit (or -1),
                                   msg[4..7] base name's first 8 chars   */
#define RXS_UNREGISTER  0x525B  /* host -> REXXD: full port name         */
#define RXS_LOOKUP      0x525C  /* client -> REXXD: full port name       */
#define RXS_PORT        0x525D  /* REXXD -> client: msg[3] ap_id (or -1),
                                   msg[4..7] name's first 8 chars        */
#define RXS_COMMAND     0x525E  /* client -> host: RxsMsg *              */
#define RXS_REPLY       0x525F  /* host -> client: the same RxsMsg *     */
#define RXS_FREE        0x5260  /* client -> host: result pointer        */

#define RXS_MAGIC       0x5258534DL     /* 'RXSM' */
#define RXS_WANTRES     1               /* RxsMsg.flags: OPTIONS RESULTS */

/* A command, in global memory owned by the script's process. */
typedef struct RxsMsg {
    long  magic;                /* RXS_MAGIC                            */
    short version;              /* RXS_VERSION                          */
    short flags;                /* RXS_WANTRES                          */
    short client;               /* ap_id to reply to                    */
    short pad;
    long  rc;                   /* set by the host: return code          */
    char *result;               /* set by the host: global memory, or 0  */
    long  reslen;
    long  cmdlen;
    char  cmd[2];               /* cmdlen bytes, then a NUL              */
} RxsMsg;

/* ---- hosts ------------------------------------------------------------ */
typedef struct RxsPort RxsPort;
typedef struct RxsResult { char *s; long len; void *ticket; } RxsResult;

/* cmd is a private, writable, NUL ended copy.  Return an RXS_RC_ code
 * (or any number: it becomes RC).  A result is only passed back with
 * return code 0 and when the script asked for one. */
typedef long (*RxsHandler)(void *user, char *cmd, RxsResult *res);

/* Open a port; base is up to 8 characters ("EDWORD", "FARCHIVE"; with 8
 * there can be 9 copies, .1 to .9, else 99).  ap_id is yours
 * from appl_init() (ignored on host builds).  The port gets its name
 * when REXXD answers (rxs_name() is "" until then), and again whenever
 * REXXD is (re)started.  Returns NULL when STREX can't work here (see
 * rxs_available()) or when out of memory; every call accepts NULL. */
RxsPort    *rxs_open(const char *base, short ap_id, RxsHandler fn, void *user);
const char *rxs_name(RxsPort *p);
void        rxs_close(RxsPort *p);

/* 1 when STREX can work here: on the Atari a multitasking system (MiNT,
 * MagiC or Geneva, from the cookie jar) and, once the program has called
 * appl_init(), an AES that runs more than one program; and STREX=OFF is
 * not set.  Cheap: the answer is worked out once. */
int rxs_available(void);

/* Set the result string (len < 0: up to the NUL).  0 when out of memory. */
int rxs_set_result(RxsResult *r, const char *s, long len);

/* Answering later.  A command that starts a long job (loading a file in
 * a background worker, say) can hold the script's command open instead
 * of making the program wait: the handler calls rxs_defer(res), keeps
 * the ticket and returns RXS_DEFERRED; when the job is done the program
 * calls rxs_reply() with the ticket.  The script waits as for any
 * command; other commands (from it or other scripts) run meanwhile.
 * rxs_close() answers tickets still open with RXS_RC_FATAL. */
#define RXS_DEFERRED    (-32767L)
#define RXS_MAXDEFER    8               /* open tickets per port        */
void *rxs_defer(RxsResult *res);        /* NULL: too many open; then
                                           answer now (e.g. RXS_RC_WARN) */
int   rxs_reply(RxsPort *p, void *ticket, long rc, const char *result, long len);
                                        /* result may be NULL; len < 0:
                                           up to the NUL.  0 if ticket bad */

#if defined(__MINT__) || defined(__atarist__)
/* Pass every AES message here; returns 1 if it was STREX's (handled). */
int rxs_message(RxsPort *p, short *msg);
/* The same, for a loop that must not run commands now (pumping redraws
 * while busy): a command is kept for rxs_idle() instead of lost. */
int rxs_message_later(RxsPort *p, short *msg);
int rxs_pending(RxsPort *p);    /* commands kept: don't wait long        */
void rxs_idle(RxsPort *p);      /* run them; call from the main loop     */
#else
int rxs_fd(RxsPort *p);                         /* to wait on           */
int rxs_poll(RxsPort *p, int timeout_ms);       /* run waiting commands */
#endif

/* ---- scripts (used by RX; any program may send commands) -------------- */
#define RXS_SENT        0       /* rc (and result) filled in            */
#define RXS_NOPORT      (-1)    /* REXXD not running, or no such port   */
#define RXS_BREAK       (-2)    /* *brk was set while waiting           */
#define RXS_NOMEM       (-3)

/* Send a command and wait for the answer.  *res (when wantres and the
 * host gave a result) is malloc()ed and NUL ended; free() it. */
int  rxs_send(const char *port, const char *cmd, long cmdlen, int wantres,
              long *rc, char **res, long *reslen, volatile int *brk);
void rxs_client_exit(void);     /* at the end of the program            */

/* A client that is a GEM program itself (RX.PRG): use its ap_id rather
 * than an appl_init() of the SDK's own, and hand fn the messages that
 * arrive while the SDK waits for REXXD or a reply (its window's). */
void rxs_client_attach(short apid, void (*fn)(short *msg));

/* 1 if a program has that port now (REXXD asked), else 0 */
int  rxs_exists(const char *port);

/* Start a program without waiting for it: a GEM program through the AES
 * (shel_write), so it runs beside the others; a TOS/TTP program with
 * Pexec mode 100 (MiNT).  Host builds: in the background with /bin/sh.
 * Returns 0 when it was started, -1 if not. */
int  rxs_launch(const char *prog, const char *args);

#endif
