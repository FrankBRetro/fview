/*
 * FView - fvrexx.c: the STREX port, FVIEW.1
 * Copyright (c) 2026 Francis C Bullen. MIT licence (see LICENSE).
 *
 * Scripts (STREX, the Atari's ARexx) open pictures in FView's windows,
 * use its picture tools on them (resize, reduce, map onto the shared or
 * a loaded palette, count colours) and save them.  Loading and the tools
 * run as jobs, in FView's background worker under MiNT, so FView stays
 * non-modal: those commands are answered when their job has finished
 * (rxs_defer), and the script waits for the answer meanwhile.
 *
 * The commands work on "the script's window": the one OPEN made last,
 * or WINDOW n; otherwise the top one.  Windows are numbered from 1.
 *
 * Optional at run time: without MiNT, MagiC or Geneva there is no port
 * (rexxst.h).  Not in the PC GEM version.
 */
#ifndef PCGEM
#include <gem.h>
#include <osbind.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gemui.h"
#include "job.h"
#include "palette.h"
#include "rexxst.h"

static RxsPort *fv_port;
static VWIN *cur;                       /* the script's window */

typedef struct { VWIN *w; void *ticket; int op; } WAIT;
static WAIT waits[RXS_MAXDEFER];

static int win_no(VWIN *w)
{
    int i;
    for (i = 0; i < nwins; i++) if (wins[i] == w) return i + 1;
    return 0;
}

static VWIN *alive(VWIN *w)
{
    return w && win_no(w) && w->used && !w->closing ? w : 0;
}

static VWIN *target(void)
{
    if (!alive(cur)) cur = win_top();
    return alive(cur);
}

/* a picture window ready for a tool: else the return code to give */
static long need_picture(VWIN **wp)
{
    VWIN *w = target();
    *wp = w;
    if (!w || w->kind != K_IMAGE) return RXS_RC_WARN;
    if (!win_tool_ok(w)) return RXS_RC_WARN;        /* busy, or a shared palette being made */
    return 0;
}

static char *word(char **p)
{
    char *s = *p, *w;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) { *p = s; return NULL; }
    if (*s == '"' || *s == '\'') {
        char q = *s++;
        w = s;
        while (*s && *s != q) s++;
    } else {
        w = s;
        while (*s && *s != ' ' && *s != '\t') s++;
    }
    if (*s) *s++ = 0;
    *p = s;
    return w;
}

static void upper(char *s) { for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32; }

/* hold the script's command until w's job op has finished */
static long wait_for(VWIN *w, int op, RxsResult *res)
{
    void *t = rxs_defer(res);
    int i;
    if (!t) return 0;                   /* no room to wait: answer now */
    for (i = 0; i < RXS_MAXDEFER && waits[i].ticket; i++) ;
    if (i == RXS_MAXDEFER) return 0;
    waits[i].w = w;
    waits[i].ticket = t;
    waits[i].op = op;
    return RXS_DEFERRED;
}

/* is a script waiting for this job? (then FView says nothing itself) */
int fv_rexx_waiting(VWIN *w, int op)
{
    int i;
    for (i = 0; i < RXS_MAXDEFER; i++)
        if (waits[i].ticket && waits[i].op == op && (waits[i].w == w || op == OP_SHAREPAL)) return 1;
    return 0;
}

static void picture_line(VWIN *w, char *buf)
{
    sprintf(buf, "%ld %ld %s %d", (long)w->img.im.w, (long)w->img.im.h,
            w->img.im.type == IT_INDEXED ? "INDEXED" : "RGB", w->img.im.ncolors);
}

/* win.c, when a job has finished (after FView has dealt with it) */
void fv_rexx_job_done(VWIN *w, int op, int err)
{
    char buf[80];
    int i;
    for (i = 0; i < RXS_MAXDEFER; i++) {
        WAIT *q = &waits[i];
        if (!q->ticket || q->op != op || (q->w != w && op != OP_SHAREPAL)) continue;
        buf[0] = 0;
        if (!err && op == OP_LOAD && alive(w)) sprintf(buf, "%d", win_no(w));
        else if (!err && op == OP_COUNT) sprintf(buf, "%ld %ld %d", w->cnt_real, w->cnt_seen, w->cnt_used);
        else if (!err && (op == OP_RESIZE || op == OP_REDUCE) && alive(w)) picture_line(w, buf);
        rxs_reply(fv_port, q->ticket, err ? RXS_RC_ERROR : 0, buf[0] ? buf : NULL, -1);
        q->ticket = 0;
    }
}

static long fv_command(void *user, char *line, RxsResult *res)
{
    char *p = line, *cmd = word(&p), *arg, buf[300];
    VWIN *w;
    long rc;
    int i;
    (void)user;
    if (!cmd) return RXS_RC_WARN;
    upper(cmd);

    if (!strcmp(cmd, "VERSION")) { sprintf(buf, "FView %s", FV_VERSION); rxs_set_result(res, buf, -1); return 0; }
    if (!strcmp(cmd, "QUIT")) { fv_quit(); return 0; }

    /* import: any picture or document FView reads */
    if (!strcmp(cmd, "OPEN") || !strcmp(cmd, "IMPORT")) {
        arg = word(&p);
        if (!arg || Fattrib(arg, 0, 0) < 0) return RXS_RC_ERROR;
        if (quitting || !(w = win_new())) return RXS_RC_WARN;
        win_load(w, arg);
        if (!alive(w) || !w->job) return RXS_RC_ERROR;
        cur = w;
        return wait_for(w, OP_LOAD, res);
    }
    if (!strcmp(cmd, "WINDOW")) {           /* WINDOW n: the script's window */
        arg = word(&p);
        i = arg ? atoi(arg) : 0;
        if (i < 1 || i > nwins || !alive(wins[i - 1])) return RXS_RC_ERROR;
        cur = wins[i - 1];
        rxs_set_result(res, cur->path, -1);
        return 0;
    }
    if (!strcmp(cmd, "WINDOWS")) {          /* "n name;n name" */
        char *o = (char *)malloc(nwins * 270L + 1);
        if (!o) return RXS_RC_ERROR;
        o[0] = 0;
        for (i = 0; i < nwins; i++)
            if (alive(wins[i]) && wins[i]->path[0]) {
                if (o[0]) strcat(o, ";");
                sprintf(o + strlen(o), "%d %s", i + 1, wins[i]->path);
            }
        rxs_set_result(res, o, -1);
        free(o);
        return 0;
    }
    if (!(w = target())) return RXS_RC_WARN;
    if (!strcmp(cmd, "CLOSE")) { win_close(w); cur = 0; return 0; }
    if (!strcmp(cmd, "ACTIVATE")) {
        if (w->handle > 0) wind_set(w->handle, WF_TOP, 0, 0, 0, 0);
        return 0;
    }
    if (!strcmp(cmd, "ZOOM")) {             /* ZOOM FIT | REAL */
        arg = word(&p);
        if (!arg || w->kind != K_IMAGE) return RXS_RC_ERROR;
        upper(arg);
        if (!strcmp(arg, "FIT")) win_set_zoom(w, ZOOM_FIT);
        else if (!strcmp(arg, "REAL")) win_set_zoom(w, ZOOM_REAL);
        else return RXS_RC_ERROR;
        return 0;
    }
    if (!strcmp(cmd, "INFO")) {             /* "width height INDEXED|RGB colours" */
        if (w->kind != K_IMAGE || !w->img.im.px) return RXS_RC_WARN;
        picture_line(w, buf);
        rxs_set_result(res, buf, -1);
        return 0;
    }

    /* the picture tools: answered when their job is done */
    if (!strcmp(cmd, "COUNT")) {            /* "real seen used" */
        if ((rc = need_picture(&w)) != 0) return rc;
        win_count(w);
        return w->job ? wait_for(w, OP_COUNT, res) : RXS_RC_WARN;
    }
    if (!strcmp(cmd, "RESIZE")) {           /* RESIZE w [h] [SMOOTH]; w or h may be n% */
        long nw, nh, ow, oh;
        int smooth = 0;
        char *a1 = word(&p), *a2 = word(&p), *a3 = word(&p);
        if ((rc = need_picture(&w)) != 0) return rc;
        if (a2) { upper(a2); if (!strcmp(a2, "SMOOTH")) { smooth = 1; a2 = 0; } }
        if (a3) { upper(a3); if (!strcmp(a3, "SMOOTH")) smooth = 1; }
        if (!a1) return RXS_RC_ERROR;
        ow = w->img.im.w;
        oh = w->img.im.h;
        nw = atol(a1);
        if (strchr(a1, '%')) nw = ow * nw / 100;
        if (a2) { nh = atol(a2); if (strchr(a2, '%')) nh = oh * nh / 100; }
        else nh = ow ? oh * nw / ow : nw;               /* in proportion */
        if (nw < 1 || nh < 1 || nw > 8000 || nh > 8000) return RXS_RC_ERROR;
        win_resize(w, nw, nh, smooth);
        return w->job ? wait_for(w, OP_RESIZE, res) : RXS_RC_WARN;
    }
    if (!strcmp(cmd, "REDUCE")) {           /* REDUCE colours */
        arg = word(&p);
        i = arg ? atoi(arg) : 0;
        if (i < 2 || i > 256) return RXS_RC_ERROR;
        if ((rc = need_picture(&w)) != 0) return rc;
        win_reduce(w, i, NULL, 0);
        return w->job ? wait_for(w, OP_REDUCE, res) : RXS_RC_WARN;
    }
    if (!strcmp(cmd, "REMAP")) {            /* REMAP [file.PAL]: the shared palette, or a file's */
        static u8 pal[256 * 3];
        int n;
        arg = word(&p);
        if ((rc = need_picture(&w)) != 0) return rc;
        if (arg) {
            if (pal_load_file(arg, pal, &n) || n < 1) return RXS_RC_ERROR;
        } else if ((n = win_shared_palette(pal)) < 1) return RXS_RC_WARN;     /* SHARE ON first */
        win_reduce(w, n, pal, n);
        return w->job ? wait_for(w, OP_REDUCE, res) : RXS_RC_WARN;
    }
    if (!strcmp(cmd, "SHARE")) {            /* SHARE ON | OFF: one palette for all pictures */
        arg = word(&p);
        if (!arg) { rxs_set_result(res, share_pal ? "ON" : "OFF", -1); return 0; }
        upper(arg);
        if (!strcmp(arg, "OFF")) { if (share_pal) win_share_palette(0); return 0; }
        if (strcmp(arg, "ON")) return RXS_RC_ERROR;
        if (!win_share_possible()) return RXS_RC_WARN;      /* a true colour screen */
        if (!share_pal) win_share_palette(1);
        return win_share_busy() ? wait_for(w, OP_SHAREPAL, res) : 0;
    }

    /* export */
    if (!strcmp(cmd, "SAVE")) {             /* SAVE file.IMG [DITHERED] */
        char *dith;
        int e;
        arg = word(&p);
        dith = word(&p);
        if (!arg || w->kind != K_IMAGE || !w->img.im.px) return RXS_RC_ERROR;
        if (dith) upper(dith);
        e = win_save_img_to(w, dith && !strcmp(dith, "DITHERED"), arg);
        if (e) return RXS_RC_ERROR;
        rxs_set_result(res, arg, -1);
        return 0;
    }
    if (!strcmp(cmd, "SAVEPALETTE")) {      /* the shared palette, or the picture's */
        static u8 pal[256 * 3];
        int n = win_shared_palette(pal);
        arg = word(&p);
        if (!arg) return RXS_RC_ERROR;
        if (n < 1) {
            if (w->kind != K_IMAGE || w->img.im.type != IT_INDEXED) return RXS_RC_WARN;
            n = w->img.im.ncolors;
            memcpy(pal, w->img.pal, n * 3);
        }
        n = pal_save_file(arg, pal, n);
        desk_changed(arg);
        return n ? RXS_RC_ERROR : 0;
    }
    if (!strcmp(cmd, "EXPORT")) {           /* EXPORT file [IMG|PDF] [ORIGINAL|TRUE|SCREEN|MONO] [maxw maxh] */
        int pdf = 0, xfmt = XF_ORIGINAL, e;
        long mw = 0, mh = 0;
        char *out = word(&p);
        if (!out || !w->path[0] || !FT_IS_GRAPHIC(w->ftype)) return RXS_RC_ERROR;
        while ((arg = word(&p)) != NULL) {
            upper(arg);
            if (!strcmp(arg, "PDF")) pdf = 1;
            else if (!strcmp(arg, "IMG")) pdf = 0;
            else if (!strcmp(arg, "ORIGINAL")) xfmt = XF_ORIGINAL;
            else if (!strcmp(arg, "TRUE")) xfmt = XF_TRUE;
            else if (!strcmp(arg, "SCREEN")) xfmt = XF_SCREEN;
            else if (!strcmp(arg, "MONO")) xfmt = XF_MONO;
            else if (arg[0] >= '0' && arg[0] <= '9') { if (!mw) mw = atol(arg); else mh = atol(arg); }
            else return RXS_RC_ERROR;
        }
        graf_mouse(BUSYBEE, 0);
        e = convert_picture(w->path, w->ftype, out, xfmt, pdf, mw, mh, &prefs, &dinfo, NULL);
        graf_mouse(ARROW, 0);
        desk_changed(out);
        if (e) return RXS_RC_ERROR;
        rxs_set_result(res, out, -1);
        return 0;
    }
    return RXS_RC_FATAL;
}

void fv_rexx_open(void)
{
    fv_port = rxs_open("FVIEW", (short)ap_id, fv_command, NULL);
}

void fv_rexx_close(void)
{
    rxs_close(fv_port);
    fv_port = NULL;
}

int fv_rexx_message(short *msg, int later)
{
    if (!fv_port) return 0;
    return later ? rxs_message_later(fv_port, msg) : rxs_message(fv_port, msg);
}

int  fv_rexx_pending(void) { return rxs_pending(fv_port); }
void fv_rexx_idle(void) { rxs_idle(fv_port); }
#endif
