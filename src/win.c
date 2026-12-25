/*
 * win.c - fview document windows.
 *
 * Every file gets its own GEM window. While a file loads (or is
 * re-rendered, saved or printed) the window shows a progress panel with a
 * Cancel button; the window can be moved, sized and closed meanwhile.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <osbind.h>
#include "gemui.h"
#include "fvrsc.h"
#include "palette.h"

/* ------------------------------------------------- the shared palette */

int share_pal;                   /* Picture > Share one palette          */
static int share_ok;             /* share_rgb is up to date              */
static u8 share_rgb[256 * 3];    /* by pixel value                       */
static JOB *share_job;           /* OP_SHAREPAL running                  */
static VWIN *share_win;          /* ... in this window's progress panel  */
static int share_again;          /* pictures changed while it ran        */

static int share_possible(void)
{
    return !dinfo.truecolor && !dinfo.fixed_palette && scr_planes > 1;
}

static int share_active(void)
{
    return share_pal && share_ok && share_possible();
}


VWIN *wins[MAXWIN];
int   nwins;
static int progdlg_reclaim(void);

#define WKIND_DOC (NAME | CLOSER | FULLER | MOVER | INFO | SIZER | UPARROW | \
                   DNARROW | VSLIDE | LFARROW | RTARROW | HSLIDE)

static TXTDEV scrtd;
static int scrtd_ok;

/* ---------------------------------------------------------------- utils */

static const char *base_name(const char *p)
{
    const char *a = strrchr(p, '\\'), *b = strrchr(p, '/');
    if (b > a) a = b;
    return a ? a + 1 : p;
}

const char *win_base_name(const char *p) { return base_name(p); }

VWIN *win_new(void)
{
    int i;
    for (i = 0; i < nwins; i++)
        if (!wins[i]->used)
            break;
    if (i == nwins) {
        if (nwins >= MAXWIN || !(wins[nwins] = malloc(sizeof(VWIN))))
            return 0;
        nwins++;
    }
    memset(wins[i], 0, sizeof(VWIN));
    wins[i]->used = 1;
    wins[i]->zoom = prefs.zoom;
    return wins[i];
}

VWIN *win_find(int handle)
{
    int i;
    if (handle <= 0)
        return 0;
    for (i = 0; i < nwins; i++)
        if (wins[i]->used && wins[i]->handle == handle)
            return wins[i];
    return 0;
}

VWIN *win_top(void)
{
    short top = 0, d;
    wind_get(0, WF_TOP, &top, &d, &d, &d);
    return win_find(top);
}

int win_busy(VWIN *w)
{
    return w && (w->state == ST_LOADING || w->state == ST_RENDER ||
                 w->state == ST_SAVING || w->state == ST_PRINTING);
}

/* Share one palette: while a shared palette is made and the pictures are
   dithered to it again, the finished ones would show with the wrong
   colours. Until every picture is done they show white (the busy ones
   their progress), and then all of them are drawn, palette and all. */
static void share_blank(void);
static int share_busy(void)
{
    int i;
    if (!share_pal || !share_possible())    /* no palette (true colour, fixed): never */
        return 0;
    for (i = 0; i < nwins; i++) {
        VWIN *v = wins[i];
        if (!v->used || v->kind != K_IMAGE)
            continue;
        if (v->want_rerender)
            return 1;
        /* only work that changes what is shown: not counting colours,
           saving or printing */
        if ((v->state == ST_LOADING || v->state == ST_RENDER) &&
            !(v->job && v->job->q.op == OP_COUNT))
            return 1;
    }
    return 0;
}

static void get_work(VWIN *w)
{
    wind_get_grect(w->handle, WF_WORKXYWH, &w->work);
}

static int kind_flags(VWIN *w)
{
    int k = w->kind == K_MAIN ? (NAME | CLOSER | MOVER) : WKIND_DOC;
    if (aes_iconify)
        k |= SMALLER;
    return k;
}

/* --------------------------------------------------------- open / close */

int win_open(VWIN *w, int kind)
{
    static int cascade;
    GRECT r, wk;
    int k;
    w->kind = kind;
    k = kind_flags(w);
    w->handle = wind_create_grect(k, &desk);
    if (w->handle <= 0 && progdlg_reclaim())
        w->handle = wind_create_grect(k, &desk);   /* their panels gave way */
    if (w->handle <= 0) {
        w->used = 0;
        alert_rs(S_AL_NOWIN);
        return 0;
    }
    if (kind == K_MAIN) {
        wk.g_w = 34 * cell_w;
        wk.g_h = 10 * cell_h;
    } else {
        wk.g_w = desk.g_w * 2 / 3;
        wk.g_h = desk.g_h * 2 / 3;
    }
    wk.g_x = wk.g_y = 0;
    wind_calc_grect(WC_BORDER, k, &wk, &r);
    r.g_x = desk.g_x + 8 + (cascade % 8) * 16;
    r.g_y = desk.g_y + 4 + (cascade % 8) * 12;
    if (kind != K_MAIN)
        cascade++;
    if (r.g_x + r.g_w > desk.g_x + desk.g_w) r.g_w = desk.g_x + desk.g_w - r.g_x;
    if (r.g_y + r.g_h > desk.g_y + desk.g_h) r.g_h = desk.g_y + desk.g_h - r.g_y;
    w->full = kind == K_MAIN ? r : desk;
    wind_set_str(w->handle, WF_NAME, w->title[0] ? w->title : APPNAME);
    if (k & INFO)
        wind_set_str(w->handle, WF_INFO, w->info);
    wind_open_grect(w->handle, &r);
    get_work(w);
    win_set_sliders(w);
    win_post_redraw(w);
    return 1;
}

void win_free_content(VWIN *w)
{
    int i;
    if (w->kind == K_PDF)
        render_cache_flush();          /* cached rasters point into the blob */
    for (i = 0; i < RB_MAX; i++)
        job_release(&w->img, i);
    if (w->dispmem)
        free(w->dispmem);
    w->dispmem = 0;
    memset(&w->disp, 0, sizeof w->disp);
    free(w->lines);
    w->lines = 0;
    w->nlines = 0;
    free(w->pageoff);
    w->pageoff = 0;
    w->npages = 0;
    w->blob = 0;
    w->haspal = 0;
}

static void win_destroy(VWIN *w)
{
    int was_image = w->kind == K_IMAGE && w->img.im.px;
    picdlg_forget(w);
    wd_forget(w);
    progdlg_close(w);
    if (w->handle > 0) {
        wind_close(w->handle);
        wind_delete(w->handle);
        w->handle = 0;
    }
    win_free_content(w);
    if (w->job) {
        free(w->job);
        w->job = 0;
    }
    w->used = 0;
    pal_invalidate();
    menu_update();
    if (was_image && share_pal)
        win_share_update();            /* one picture fewer to share with */
}

void win_close(VWIN *w)
{
    if (w->kind == K_MAIN)
        return;
    if (share_job && w != share_win && w->kind == K_IMAGE && w->img.im.px) {
        /* the shared palette job is reading this picture: hide the
           window now, free it when that job is done                    */
        w->closing = 2;
        picdlg_forget(w);
        if (w->handle > 0) {
            wind_close(w->handle);
            wind_delete(w->handle);
            w->handle = 0;
        }
        pal_invalidate();
        menu_update();
        return;
    }
    if (w->job && !w->job->done) {
        /* stop the job first; the window disappears now, the slot is
           freed when the job reports back */
        w->closing = 1;
        progdlg_close(w);
        job_cancel(w->job);
        if (w->handle > 0) {
            wind_close(w->handle);
            wind_delete(w->handle);
            w->handle = 0;
        }
        pal_invalidate();
        return;
    }
    if (w->state == ST_SAVING || w->state == ST_PRINTING ||
        (w->state == ST_RENDER && !w->job)) {   /* PDF page being built */
        w->closing = 1;
        w->job = 0;
        if (w->handle > 0) {
            wind_close(w->handle);
            wind_delete(w->handle);
            w->handle = 0;
        }
        return;
    }
    win_destroy(w);
}

/* ---------------------------------------------------- progress dialog */

/* Each busy window gets a small non-modal dialog window of its own with
 * the bar, a status line and Cancel (3D look where the AES has it). If no
 * window is available the same panel is drawn inside the document window. */

#define PD_PAD 12

void win_dlg_redraw(VWIN *w, GRECT *area);

static void layout_tree(VWIN *w)
{
    OBJECT *t = w->prog;
    int pw = 34 * cell_w, bh = cell_h > 10 ? 12 : 8;
    t[1].ob_x = PD_PAD;
    t[1].ob_y = PD_PAD;
    t[1].ob_width = pw;
    t[2].ob_x = PD_PAD;
    t[2].ob_y = t[1].ob_y + cell_h + 6;
    t[2].ob_width = pw;
    t[2].ob_height = bh;
    t[3].ob_x = t[3].ob_y = 0;
    t[3].ob_height = bh;
    t[3].ob_width = w->ptotal > 0 ? (int)((long)pw * (w->pdone > w->ptotal ? w->ptotal : w->pdone) / w->ptotal) : 0;
    t[4].ob_x = PD_PAD;
    t[4].ob_y = t[2].ob_y + bh + 6;
    t[4].ob_width = pw - t[5].ob_width - 8;
    t[5].ob_x = PD_PAD + pw - t[5].ob_width;
    t[5].ob_y = t[4].ob_y + cell_h / 2;
    t[0].ob_width = pw + 2 * PD_PAD;
    t[0].ob_height = t[5].ob_y + t[5].ob_height + PD_PAD;
}

/* place the tree's root where it is drawn */
static void layout_progress(VWIN *w)
{
    OBJECT *t = w->prog;
    layout_tree(w);
    if (w->pdlg > 0) {
        GRECT wk;
        wind_get_grect(w->pdlg, WF_WORKXYWH, &wk);
        t[0].ob_x = wk.g_x;
        t[0].ob_y = wk.g_y;
    } else {
        t[0].ob_x = w->work.g_x + (w->work.g_w - t[0].ob_width) / 2;
        t[0].ob_y = w->work.g_y + (w->work.g_h - t[0].ob_height) / 2;
    }
}

/* how many more windows the AES could create now, up to want */
static int spare_windows(int want)
{
    short h[4];
    int n = 0, i;
    if (want > 4)
        want = 4;
    while (n < want && (h[n] = wind_create_grect(NAME, &desk)) > 0)
        n++;
    for (i = 0; i < n; i++)
        wind_delete(h[i]);
    return n;
}

static void progdlg_open(VWIN *w)
{
    GRECT wk, r, doc;
    int k = NAME | MOVER;
    if (w->pdlg > 0)
        return;
    layout_tree(w);
    wk.g_x = wk.g_y = 0;
    wk.g_w = w->prog[0].ob_width;
    wk.g_h = w->prog[0].ob_height;
    wind_calc_grect(WC_BORDER, k, &wk, &r);
    /* centred over the document window, kept on the desktop */
    if (w->handle > 0)
        wind_get_grect(w->handle, WF_CURRXYWH, &doc);
    else
        doc = desk;
    r.g_x = doc.g_x + (doc.g_w - r.g_w) / 2;
    r.g_y = doc.g_y + (doc.g_h - r.g_h) / 2;
    if (r.g_x + r.g_w > desk.g_x + desk.g_w) r.g_x = desk.g_x + desk.g_w - r.g_w;
    if (r.g_y + r.g_h > desk.g_y + desk.g_h) r.g_y = desk.g_y + desk.g_h - r.g_h;
    if (r.g_x < desk.g_x) r.g_x = desk.g_x;
    if (r.g_y < desk.g_y) r.g_y = desk.g_y;
    w->pdlg = wind_create_grect(k, &r);
    dbg("progress dialog for window %d: handle %d at %d,%d %dx%d", w->handle,
        w->pdlg, r.g_x, r.g_y, r.g_w, r.g_h);
    /* the AES's windows are shared by every program (TOS: 7, MagiC: 16
       unless MAGX.INF says more): a progress panel only gets a window of
       its own while one more document could still be opened            */
    if (w->pdlg > 0 && spare_windows(1) < 1) {
        wind_delete(w->pdlg);
        w->pdlg = -1;
    }
    if (w->pdlg <= 0) {
        w->pdlg = 0;                 /* no window: panel in the document */
        return;
    }
    sprintf(w->ptitle, " %.40s ", w->ptext);
    wind_set_str(w->pdlg, WF_NAME, w->ptitle);
    wind_open_grect(w->pdlg, &r);
    /* draw it straight away - while a file loads the redraw message may
       wait behind the work - and ask the AES for one as well */
    {
        GRECT wk2;
        short msg[8];
        wind_get_grect(w->pdlg, WF_WORKXYWH, &wk2);
        win_dlg_redraw(w, &wk2);
        msg[0] = WM_REDRAW; msg[1] = ap_id; msg[2] = 0; msg[3] = w->pdlg;
        msg[4] = wk2.g_x; msg[5] = wk2.g_y; msg[6] = wk2.g_w; msg[7] = wk2.g_h;
        appl_write(ap_id, 16, msg);
    }
}

void progdlg_close(VWIN *w)
{
    if (w->pdlg > 0) {
        wind_close(w->pdlg);
        wind_delete(w->pdlg);
    }
    w->pdlg = 0;
}

/* out of windows: busy documents show their progress inside themselves
   again, freeing their panels' windows; 1 if any was freed            */
static int progdlg_reclaim(void)
{
    int i, n = 0;
    for (i = 0; i < nwins; i++) {
        VWIN *v = wins[i];
        if (v->used && v->pdlg > 0) {
            progdlg_close(v);
            if (v->handle > 0 && !v->iconified)
                win_post_redraw(v);
            n++;
        }
    }
    dbg("out of windows: %d progress panels moved into their documents", n);
    return n > 0;
}

VWIN *win_find_dlg(int handle)
{
    int i;
    if (handle <= 0)
        return 0;
    for (i = 0; i < nwins; i++)
        if (wins[i]->used && wins[i]->pdlg == handle)
            return wins[i];
    return 0;
}

static void begin_panel(VWIN *w, const char *verb)
{
    snprintf(w->ptext, sizeof w->ptext, "%s %.40s", verb, base_name(w->path));
    snprintf(w->pstat, sizeof w->pstat, "%s", rs(S_PR_STARTING));
    build_progress(w->prog, w->ptext, w->pstat);
    w->pdone = 0;
    w->ptotal = 1;
    w->lastpct = -1;
    w->prog[5].ob_state = 0;
    progdlg_open(w);
}

int win_over_cancel(VWIN *w, int mx, int my)
{
    short x, y;
    if (!win_busy(w) || (w->pdlg <= 0 && (w->iconified || w->handle <= 0)))
        return 0;
    layout_progress(w);
    objc_offset(w->prog, 5, &x, &y);
    return mx >= x && mx < x + w->prog[5].ob_width &&
           my >= y && my < y + w->prog[5].ob_height;
}

/* draw the panel, clipped to one object, through the rectangle list */
static void draw_panel_objs(VWIN *w, int obj)
{
    GRECT r, o;
    short x, y;
    int h = w->pdlg > 0 ? w->pdlg : w->handle;
    if (h <= 0 || (w->pdlg <= 0 && w->iconified))
        return;
    layout_progress(w);
    objc_offset(w->prog, obj, &x, &y);
    o.g_x = x - 3; o.g_y = y - 3;
    o.g_w = w->prog[obj].ob_width + 6;
    o.g_h = w->prog[obj].ob_height + 6;
    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0);
    wind_get_grect(h, WF_FIRSTXYWH, &r);
    while (r.g_w && r.g_h) {
        if (rc_intersect(&o, &r) && rc_intersect(&desk, &r))
            objc_draw_grect(w->prog, 0, 8, &r);
        wind_get_grect(h, WF_NEXTXYWH, &r);
    }
    graf_mouse(M_ON, 0);
    wind_update(END_UPDATE);
}

/* WM_REDRAW for a progress dialog */
void win_dlg_redraw(VWIN *w, GRECT *area)
{
    GRECT r, a = *area;
    if (w->pdlg <= 0 || !rc_intersect(&desk, &a))
        return;
    layout_progress(w);
    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0);
    wind_get_grect(w->pdlg, WF_FIRSTXYWH, &r);
    while (r.g_w && r.g_h) {
        if (rc_intersect(&a, &r))
            objc_draw_grect(w->prog, 0, 8, &r);
        wind_get_grect(w->pdlg, WF_NEXTXYWH, &r);
    }
    graf_mouse(M_ON, 0);
    wind_update(END_UPDATE);
}

static void do_cancel(VWIN *w)
{
    w->prog[5].ob_state |= SELECTED;
    draw_panel_objs(w, 5);
    snprintf(w->pstat, sizeof w->pstat, "%s", rs(S_PR_CANCELLING));
    draw_panel_objs(w, 4);
    if (w->job)
        job_cancel(w->job);
    else
        w->closing |= 2;              /* save / print cancel flag */
}

/* click in a progress dialog */
void win_dlg_click(VWIN *w, int mx, int my)
{
    if (win_over_cancel(w, mx, my) && !(w->prog[5].ob_state & SELECTED))
        do_cancel(w);
}

/* the job moved on from loading the file to converting it for the screen */
void win_stage(VWIN *w, int stage)
{
    if (stage != 1 || w->state != ST_LOADING)
        return;
    rsf(w->ptext, sizeof w->ptext, S_PR_DITHERING, base_name(w->path));
    strcpy(w->pstat, "0%");
    w->lastpct = -1;
    if (w->pdlg > 0) {
        sprintf(w->ptitle, " %.40s ", w->ptext);
        wind_set_str(w->pdlg, WF_NAME, w->ptitle);
    }
    draw_panel_objs(w, 1);
    draw_panel_objs(w, 4);
    dbg("window %d: dithering stage", w->handle);
}

/* FArchive's jobs send log lines; FView's and FConv's do not */
void win_note(VWIN *w, int kind, const char *text)
{
    (void)w;
    (void)kind;
    (void)text;
}

void win_progress(VWIN *w, long done, long total)
{
    int pct;
    if (total <= 0) total = 1;
    if (done > total) done = total;
    w->pdone = done;
    w->ptotal = total;
    pct = (int)(done * 100 / total);
    if (pct == w->lastpct)
        return;
    sprintf(w->pstat, "%d%%", pct);
    if (w->lastpct < 0) {
        /* first update: draw the whole panel, in case it hasn't been */
        w->lastpct = pct;
        if (w->pdlg > 0) {
            GRECT wk2;
            wind_get_grect(w->pdlg, WF_WORKXYWH, &wk2);
            win_dlg_redraw(w, &wk2);
        } else if (w->handle > 0 && !w->iconified)
            win_redraw(w, &w->work);
        return;
    }
    w->lastpct = pct;
    draw_panel_objs(w, 2);
    draw_panel_objs(w, 4);
}

/* ------------------------------------------------------------ palette */

static VWIN *pal_owner = (VWIN *)-1;
short syspal[256][3];
static int npens;
static int pen2pix[256];

void pal_init(void)
{
    int i;
    /* standard GEM pen colours, for drivers that don't report them */
    static const short stdpal[16][3] = {
        {1000,1000,1000},{0,0,0},{1000,0,0},{0,1000,0},{0,0,1000},{0,1000,1000},
        {1000,1000,0},{1000,0,1000},{752,752,752},{502,502,502},{502,0,0},
        {0,502,0},{0,0,502},{0,502,502},{502,502,0},{502,0,502}
    };
    int nq, same = 1;
    npens = dinfo.truecolor ? 0 : (scr_planes >= 8 ? 256 : 1 << scr_planes);
    for (i = 0; i < npens; i++)
        pen2pix[i] = vdi2pix(i, scr_planes);
    /* The page renderer matches colours against the first 16 pens, so
       they are needed on true colour screens too (no hardware palette,
       but the VDI pens still have colours).                           */
    nq = npens ? npens : 16;
    for (i = 0; i < nq; i++)
#ifdef PCGEM
        vq_color(vdih, i, 1, syspal[i]);    /* the colours really set: they're written back */
#else
        vq_color(vdih, i, 0, syspal[i]);
#endif
    for (i = 1; i < 16 && i < nq; i++)
        if (memcmp(syspal[i], syspal[0], sizeof syspal[0]))
            same = 0;
    if (same && nq >= 2)
        for (i = 0; i < 16 && i < nq; i++)
            memcpy(syspal[i], stdpal[i], sizeof syspal[i]);
    dbg("pens: %d palette, pen 0 %d,%d,%d pen 1 %d,%d,%d%s", npens,
        syspal[0][0], syspal[0][1], syspal[0][2], syspal[1][0], syspal[1][1],
        syspal[1][2], same ? " (standard colours used)" : "");
}

void pal_set_pen2pix(int pen, int pix) { pen2pix[pen] = pix; }
int  pal_pen2pix(int pen) { return pen2pix[pen & 255]; }

static void pal_apply(VWIN *w)
{
    int i;
    for (i = 0; i < npens; i++) {
        int pix = pen2pix[i];
        short rgb[3];
        if (dinfo.reserved[pix])
            continue;
        if (w) {
            rgb[0] = (w->pal[pix * 3] * 1000 + 127) / 255;
            rgb[1] = (w->pal[pix * 3 + 1] * 1000 + 127) / 255;
            rgb[2] = (w->pal[pix * 3 + 2] * 1000 + 127) / 255;
            vs_color(vdih, i, rgb);
        } else
            vs_color(vdih, i, syspal[i]);
    }
}

/* the palette goes with the top window; a picture's own progress dialog
   on top counts as the picture, and "fresh", just made ready, counts as
   on top while the top window is none of FView's (the AES may not have
   topped it yet), so its first drawing already has its colours */
static int share_was_busy;
static void pal_check_top_for(VWIN *fresh)
{
    short top = 0, d;
    VWIN *w, *want = 0;
    int busy = share_busy();
    if (share_was_busy && !busy) {
        /* the shared palette work is over, however it ended: every
           picture is drawn again, with the palette below */
        int i;
        share_was_busy = 0;
        dbg("shared palette: every picture done, drawing them all");
        pal_owner = (VWIN *)-1;
        for (i = 0; i < nwins; i++)
            if (wins[i]->used && wins[i]->kind == K_IMAGE && !wins[i]->iconified &&
                wins[i]->handle > 0)
                win_post_redraw(wins[i]);
    }
    share_was_busy = busy;
    if (npens == 0 || dinfo.fixed_palette)
        return;
    wind_get(0, WF_TOP, &top, &d, &d, &d);
    w = win_find(top);
    if (!w)
        w = win_find_dlg(top);
    if (!w && fresh)
        w = fresh;
    /* one of FView's own dialogs on top (an alert, Preferences, picture
       settings): the colours stay as they are, so the pictures behind
       don't change; another program's window gets the system ones */
    if (!w && !busy && pal_owner != (VWIN *)-1 &&
        (wd_find(top) || picdlg_handle(top) || prefs_handle(top)))
        return;
    if (w && w->kind == K_IMAGE && w->haspal && !w->iconified && w->disp.fd_addr &&
        !busy)
        want = w;
    if (want != pal_owner) {
        dbg("palette: top window %d, %s", top, want ? "the picture's own" : "the system one");
        pal_apply(want);
        pal_owner = want;
    }
}

void pal_check_top(void) { pal_check_top_for(0); }

void pal_invalidate(void) { pal_owner = (VWIN *)-1; }

void pal_restore(void)
{
    if (npens && !dinfo.fixed_palette)
        pal_apply(0);
    pal_owner = 0;
}

/* page scale in pixels per point * 1000, horizontal and vertical */
static void pdf_scale(VWIN *w, long *sx, long *sy)
{
    long pw, ph, x0, y0;
    pdf_page_size(w->blob, w->pageoff[w->page], &pw, &ph, &x0, &y0);
    if (pw < 16) pw = 16;
    if (w->pdfzoom == 0 && w->work.g_w > 4 * MARGIN)
        *sx = (long)(w->work.g_w - 2 * MARGIN) * 16000L / pw;
    else
        *sx = 25400L * 10L * (w->pdfzoom ? w->pdfzoom : 100) / 72L /
              (pix_w_um > 0 ? pix_w_um : 278);
    *sy = *sx * (pix_w_um > 0 ? pix_w_um : 1) / (pix_h_um > 0 ? pix_h_um : 1);
}

/* ------------------------------------------------------------- layout */

static void doc_size(VWIN *w)
{
    w->docw = w->doch = 0;
    if (w->kind == K_IMAGE) {
        w->docw = w->disp.fd_addr ? w->img.dw : 0;
        w->doch = w->disp.fd_addr ? w->img.dh : 0;
    } else if (w->kind == K_TEXT && w->lines && w->nlines && w->lines[0].rich) {
        TLINE *l = &w->lines[w->nlines - 1];
        w->docw = l->avail + 2 * MARGIN;
        w->doch = l->y + l->h + 2 * MARGIN;
    } else if (w->kind == K_TEXT && w->lines && w->nlines) {
        long i, mx = 0;
        TLINE *l = &w->lines[w->nlines - 1];
        for (i = 0; i < w->nlines; i++) {
            long v = w->lines[i].indent * scrtd.cw[PS_NORMAL] +
                     txt_vis(w->blob + w->lines[i].para + 4 + w->lines[i].start, w->lines[i].len) *
                     scrtd.cw[w->lines[i].style];
            if (v > mx) mx = v;
        }
        w->docw = mx + 2 * MARGIN;
        w->doch = l->y + l->h + 2 * MARGIN;
    } else if (w->kind == K_PDF && w->npages) {
        long sx, sy, pw, ph, x0, y0;
        pdf_scale(w, &sx, &sy);
        pdf_page_size(w->blob, w->pageoff[w->page], &pw, &ph, &x0, &y0);
        w->docw = pw * sx / 16000L + 2 * MARGIN;
        w->doch = ph * sy / 16000L + 2 * MARGIN;
    }
}

/* long documents take a while to lay out on a 68000: they are done from
   the main loop with the progress bar and Cancel (win_prepare_pending) */
#define LAYOUT_INLINE 24000L

void win_relayout(VWIN *w)
{
    if (w->kind == K_TEXT && w->blob && w->img.doclen > LAYOUT_INLINE) {
        w->need_layout = 1;
        doc_size(w);
        win_scroll_to(w, w->xoff, w->yoff);
        win_set_sliders(w);
        return;
    }
    if (w->kind == K_TEXT && w->blob) {
        TLINE *l = 0;
        long n;
        if (!scrtd_ok) {
            txt_measure(&scrtd, vdih, cell_h > 10 ? 13 : 6, 1 << (scr_planes > 8 ? 8 : scr_planes),
                        pix_w_um);
            scrtd_ok = 1;
        }
        n = txt_layout(w->blob, w->img.doclen, &scrtd, w->work.g_w, &l, 0);
        if (n >= 0) {
            free(w->lines);
            w->lines = l;
            w->nlines = n;
        }
        w->laywidth = w->work.g_w;
    }
    doc_size(w);
    win_scroll_to(w, w->xoff, w->yoff);
    win_set_sliders(w);
}

void win_update_info(VWIN *w)
{
    if (w->handle <= 0 || w->kind == K_MAIN)
        return;
    int n, sz = sizeof w->info;
    w->info[0] = 0;
    if (w->state == ST_ERROR)
        snprintf(w->info, sz, "%s", rs(S_I_ERROR));
    else if (w->kind == K_IMAGE && w->disp.fd_addr)
    {
        long rw, rh;
        img_display_size(&w->img.im, &dinfo, &rw, &rh);
        rsf(w->info, sz, S_I_PICTURE, w->img.im.w, w->img.im.h,
            w->img.im.fmtinfo,
            rs(w->zoom == ZOOM_FIT ? S_I_FIT : (rw != w->img.im.w || rh != w->img.im.h) ?
               S_I_REALSIZE : S_I_ONE),
            (rw != w->img.im.w || rh != w->img.im.h) ? rs(S_I_ASPECT) : "");
        n = (int)strlen(w->info);
        if (w->cnt_real >= 0 && n < sz - 1)
            rsf(w->info + n, sz - n, S_I_COLOURS, w->cnt_real);
        n = (int)strlen(w->info);
        if (w->cnt_real >= 0 && w->cnt_seen >= 0 && n < sz - 1)
            rsf(w->info + n, sz - n, S_I_SEEN, w->cnt_seen);
    }
    else if (w->kind == K_IMAGE)
        snprintf(w->info, sz, " %s", ftype_name(w->ftype));
    else if (w->kind == K_PDF && w->npages) {
        long sx, sy;
        pdf_scale(w, &sx, &sy);
        if (w->ftype == FT_GEM)
            rsf(w->info, sz, S_I_GEM, w->pdfzoom ? "" : rs(S_I_FITZ),
                sx * (pix_w_um > 0 ? pix_w_um : 278) * 72L / 254000L);
        else
            rsf(w->info, sz, S_I_PDF, w->page + 1, w->npages, w->pdfzoom ? "" : rs(S_I_FITZ),
                sx * (pix_w_um > 0 ? pix_w_um : 278) * 72L / 254000L);
    }
    else if (w->kind == K_TEXT)
        rsf(w->info, sz, S_I_LINES, ftype_name(w->ftype), w->nlines);
    if (w->kind == K_IMAGE && w->disp.fd_addr && w->zoom == ZOOM_FIT) {
        n = (int)strlen(w->info);
        snprintf(w->info + n, sz - n, " %ld%%", w->img.dw * 100 / (w->img.im.w ? w->img.im.w : 1));
    }
    wind_set_str(w->handle, WF_INFO, w->info);
}

/* ------------------------------------------------------------- drawing */

static void clear_rect(GRECT *r, int color)
{
    short pxy[4];
    vsf_interior(vdih, FIS_SOLID);
    vsf_color(vdih, color);
    vsf_perimeter(vdih, 0);
    vswr_mode(vdih, MD_REPLACE);
    pxy[0] = r->g_x; pxy[1] = r->g_y;
    pxy[2] = r->g_x + r->g_w - 1; pxy[3] = r->g_y + r->g_h - 1;
    vr_recfl(vdih, pxy);
}

static void grey_rect(GRECT *r)
{
    short pxy[4];
    vswr_mode(vdih, MD_REPLACE);
    vsf_perimeter(vdih, 0);
    if (scr_planes >= 4 && !dinfo.truecolor) {
        vsf_interior(vdih, FIS_SOLID);
        vsf_color(vdih, 8);              /* light grey */
    } else if (dinfo.truecolor) {
        vsf_interior(vdih, FIS_SOLID);
        vsf_color(vdih, 8);
    } else {
        vsf_interior(vdih, FIS_PATTERN);
        vsf_style(vdih, 2);
        vsf_color(vdih, 1);
    }
    pxy[0] = r->g_x; pxy[1] = r->g_y;
    pxy[2] = r->g_x + r->g_w - 1; pxy[3] = r->g_y + r->g_h - 1;
    vr_recfl(vdih, pxy);
}

/* ------------------------------------------------------- picture blit */

/* How pictures get onto the screen. 0: vro_cpyfm to the screen MFDB
 * (fd_addr 0); 1: vro_cpyfm to an explicit screen MFDB (Logbase); 2: our
 * own copy straight into ST-style interleaved screen memory. fview checks
 * the first copy by reading pixels back and steps down if it didn't land. */
static int blit_mode, blit_checked;

static void screen_mfdb(MFDB *m)
{
    memset(m, 0, sizeof *m);
    if (blit_mode >= 1) {
        m->fd_addr = Logbase();
        m->fd_w = (short)((scr_w + 15) & ~15);
        m->fd_h = (short)scr_h;
        m->fd_wdwidth = (short)((scr_w + 15) / 16);
        m->fd_nplanes = (short)scr_planes;
    }
}

/* pixel value at x,y in an interleaved device raster */
static int ilv_pixel(const MFDB *m, int x, int y)
{
    const u16 *g = (const u16 *)m->fd_addr +
                   ((long)y * m->fd_wdwidth + (x >> 4)) * m->fd_nplanes;
    int p, v = 0, bit = 15 - (x & 15);
    for (p = 0; p < m->fd_nplanes; p++)
        v |= ((g[p] >> bit) & 1) << p;
    return v;
}

/* mode 2: copy a rectangle into interleaved screen memory ourselves */
static void direct_copy(const MFDB *src, short *pxy)
{
    MFDB d;
    int planes = src->fd_nplanes, y, p;
    int sx = pxy[0], sy = pxy[1], dx = pxy[4], dy = pxy[5];
    int w = pxy[2] - pxy[0] + 1, h = pxy[3] - pxy[1] + 1;
    screen_mfdb(&d);
    d.fd_addr = Logbase();
    d.fd_wdwidth = (short)((scr_w + 15) / 16);
    for (y = 0; y < h; y++) {
        const u16 *srow = (const u16 *)src->fd_addr + (long)(sy + y) * src->fd_wdwidth * planes;
        u16 *drow = (u16 *)d.fd_addr + (long)(dy + y) * d.fd_wdwidth * planes;
        int x = 0;
        while (x < w) {
            int dpx = dx + x, dbit = dpx & 15, n = 16 - dbit;
            u16 mask;
            if (n > w - x) n = w - x;
            mask = (u16)(((1UL << n) - 1) << (16 - dbit - n));
            for (p = 0; p < planes; p++) {
                /* gather n source bits starting at sx + x */
                int spx = sx + x, sbit = spx & 15;
                const u16 *sg = srow + (spx >> 4) * planes + p;
                unsigned long bits = ((unsigned long)sg[0] << 16) |
                                     (((spx >> 4) + 1 < src->fd_wdwidth) ? sg[planes] : 0);
                u16 v = (u16)((bits << sbit) >> 16);      /* bits at the top */
                u16 *dg = drow + (dpx >> 4) * planes + p;
                v = (u16)(v >> dbit);
                *dg = (u16)((*dg & ~mask) | (v & mask));
            }
            x += n;
        }
    }
}

/* check a few copied pixels against the picture */
static int blit_landed(VWIN *w, short *pxy)
{
    int k, bad = 0;
    for (k = 0; k < 4; k++) {
        int fx = k & 1 ? 3 : 1, fy = k & 2 ? 3 : 1;
        int sx = pxy[0] + (pxy[2] - pxy[0]) * fx / 4;
        int sy = pxy[1] + (pxy[3] - pxy[1]) * fy / 4;
        int x = pxy[4] + (sx - pxy[0]), y = pxy[5] + (sy - pxy[1]);
        short pel = -1, idx = -1;
        int want = ilv_pixel(&w->disp, sx, sy);
        v_get_pixel(vdih, x, y, &pel, &idx);
        dbg("  check %d,%d: screen pel %d idx %d, picture %d", x, y, pel, idx, want);
        if (pel != want)
            bad++;
    }
    return bad < 2;                 /* allow one coincidental mismatch */
}

static void blit_image(VWIN *w, short *pxy)
{
    MFDB scr;
    if (blit_mode == 2) {
        direct_copy(&w->disp, pxy);
        return;
    }
    screen_mfdb(&scr);
    vro_cpyfm(vdih, S_ONLY, pxy, &w->disp, &scr);
    if (blit_checked || !screen_interleaved)
        return;
    blit_checked = 1;
    if (blit_landed(w, pxy)) {
        dbg("picture copy mode %d works", blit_mode);
        return;
    }
    dbg("picture copy mode %d did not reach the screen", blit_mode);
    blit_mode = 1;
    screen_mfdb(&scr);
    vro_cpyfm(vdih, S_ONLY, pxy, &w->disp, &scr);
    if (blit_landed(w, pxy)) {
        dbg("picture copy mode 1 (explicit screen MFDB %lx) works", (long)scr.fd_addr);
        return;
    }
    dbg("picture copy mode 1 failed too: copying into screen memory directly");
    blit_mode = 2;
    direct_copy(&w->disp, pxy);
    dbg("direct copy %s", blit_landed(w, pxy) ? "works" : "FAILED as well");
}

static void image_origin(VWIN *w, int *ox, int *oy)
{
    *ox = w->work.g_x - (int)w->xoff;
    *oy = w->work.g_y - (int)w->yoff;
    if (w->docw < w->work.g_w) *ox = w->work.g_x + (w->work.g_w - (int)w->docw) / 2;
    if (w->doch < w->work.g_h) *oy = w->work.g_y + (w->work.g_h - (int)w->doch) / 2;
}

static void draw_main(VWIN *w, GRECT *r)
{
    int i, y, n = 0;
    short d;
    char line[64];
    clear_rect(r, 0);
    vst_height(vdih, cell_h > 10 ? 13 : 6, &d, &d, &d, &d);
    vst_alignment(vdih, 0, 5, &d, &d);
    vst_color(vdih, 1);
    vswr_mode(vdih, MD_TRANS);
    vst_effects(vdih, TA_BOLD);
    y = w->work.g_y + 4;
    rsf(line, sizeof line, S_MAIN_DROP, FV_VERSION);
    v_gtext(vdih, w->work.g_x + 8, y, line);
    vst_effects(vdih, 0);
    y += cell_h + 4;
    for (i = 0; i < nwins; i++) {
        VWIN *v = wins[i];
        if (!v->used || v->kind == K_MAIN || v->handle <= 0)
            continue;
        snprintf(line, sizeof line, "%c %-24.24s %s", win_busy(v) ? '*' : ' ', base_name(v->path),
                 v->state == ST_ERROR ? rs(S_ST_ERROR) : win_busy(v) ? rs(S_ST_BUSY) : "");
        v_gtext(vdih, w->work.g_x + 8, y, line);
        y += cell_h;
        n++;
    }
    if (!n)
        v_gtext(vdih, w->work.g_x + 8, y, (char *)rs(S_MAIN_NONE));
}

static void draw_content(VWIN *w, GRECT *r)
{
    short pxy[8];
    int ox, oy;

    if (w->kind == K_MAIN) {
        draw_main(w, r);
        return;
    }
    if (win_busy(w)) {
        short d;
        clear_rect(r, 0);
        if (w->pdlg <= 0) {                 /* no dialog: panel in here */
            layout_progress(w);
            objc_draw_grect(w->prog, 0, 8, r);
            return;
        }
        vst_height(vdih, cell_h > 10 ? 13 : 6, &d, &d, &d, &d);
        vst_alignment(vdih, 0, 5, &d, &d);
        vst_color(vdih, 1);
        vswr_mode(vdih, MD_TRANS);
        v_gtext(vdih, w->work.g_x + 8, w->work.g_y + 8, w->ptext);
        return;
    }
    if (w->state == ST_ERROR) {
        short d;
        clear_rect(r, 0);
        vst_height(vdih, cell_h > 10 ? 13 : 6, &d, &d, &d, &d);
        vst_alignment(vdih, 0, 5, &d, &d);
        vst_color(vdih, 1);
        vswr_mode(vdih, MD_TRANS);
        v_gtext(vdih, w->work.g_x + 8, w->work.g_y + 8, w->errmsg);
        return;
    }
    if (w->kind == K_IMAGE && share_busy()) {
        clear_rect(r, 0);                  /* until the shared palette is in */
        return;
    }
    image_origin(w, &ox, &oy);
    if (w->kind == K_IMAGE && w->disp.fd_addr) {
        GRECT img, c = *r;
        MFDB scr;
        img.g_x = ox; img.g_y = oy;
        img.g_w = (int)w->img.dw; img.g_h = (int)w->img.dh;
        /* background around a small picture */
        if (img.g_x > r->g_x || img.g_y > r->g_y ||
            img.g_x + img.g_w < r->g_x + r->g_w || img.g_y + img.g_h < r->g_y + r->g_h)
            grey_rect(r);
        if (rc_intersect(&img, &c)) {
            memset(&scr, 0, sizeof scr);
            pxy[0] = c.g_x - ox; pxy[1] = c.g_y - oy;
            pxy[2] = pxy[0] + c.g_w - 1; pxy[3] = pxy[1] + c.g_h - 1;
            pxy[4] = c.g_x; pxy[5] = c.g_y;
            pxy[6] = c.g_x + c.g_w - 1; pxy[7] = c.g_y + c.g_h - 1;
            dbg(" copy %d,%d-%d,%d to %d,%d mode %d", pxy[0], pxy[1], pxy[2], pxy[3],
                pxy[4], pxy[5], blit_mode);
            (void)scr;
            blit_image(w, pxy);
        }
    } else if (w->kind == K_TEXT && w->lines) {
        long lo = 0, hi = w->nlines - 1, first = 0, i;
        long top = r->g_y - oy - MARGIN;
        clear_rect(r, 0);
        while (lo <= hi) {                 /* first line intersecting r */
            long m = (lo + hi) / 2;
            if (w->lines[m].y + w->lines[m].h <= top) { first = m + 1; lo = m + 1; }
            else hi = m - 1;
        }
        for (i = first; i < w->nlines; i++) {
            TLINE *l = &w->lines[i];
            int y = oy + MARGIN + (int)l->y;
            if (y > r->g_y + r->g_h)
                break;
            txt_draw_line(&scrtd, w->blob, l, ox + MARGIN, y, (int)w->docw);
        }
    } else if (w->kind == K_PDF && w->npages) {
        long sx, sy, pw, ph, x0, y0;
        GRECT page, c = *r;
        pdf_scale(w, &sx, &sy);
        pdf_page_size(w->blob, w->pageoff[w->page], &pw, &ph, &x0, &y0);
        page.g_x = ox + MARGIN; page.g_y = oy + MARGIN;
        page.g_w = (int)(pw * sx / 16000L); page.g_h = (int)(ph * sy / 16000L);
        grey_rect(r);
        if (rc_intersect(&page, &c)) {
            short clip[4];
            clear_rect(&c, 0);
            clip[0] = c.g_x; clip[1] = c.g_y;
            clip[2] = c.g_x + c.g_w - 1; clip[3] = c.g_y + c.g_h - 1;
            vs_clip(vdih, 1, clip);
            pdf_draw_page(vdih, w->blob, w->pageoff[w->page], page.g_x, page.g_y,
                          sx, sy, npens ? npens : 256, scr_planes == 1, &c);
        }
    } else
        clear_rect(r, 0);
}

static void draw_iconified(VWIN *w, GRECT *r)
{
    OBJECT *t = build_icon(w->kind == K_MAIN ? APPNAME : w->title);
    clear_rect(r, 0);
    t[0].ob_x = w->work.g_x;
    t[0].ob_y = w->work.g_y;
    t[0].ob_width = w->work.g_w;
    t[0].ob_height = w->work.g_h;
    t[1].ob_x = (w->work.g_w - t[1].ob_width) / 2;
    t[1].ob_y = (w->work.g_h - t[1].ob_height) / 2;
    if (t[1].ob_y < 0) t[1].ob_y = 0;
    objc_draw_grect(t, 0, 2, r);
}

void win_redraw(VWIN *w, GRECT *area)
{
    GRECT r, a = *area;
    short clip[4];
    if (w->handle <= 0)
        return;
    get_work(w);
    if (!rc_intersect(&desk, &a))
        return;
    /* PDF pages: the page's images are scaled and dithered once per page
       and size. Small amounts are done here; anything that takes a while
       is left blank and done from the main loop with a progress dialog. */
    render_nobuild = 0;
    render_boxes = 0;
    if (w->kind == K_PDF && w->npages && !win_busy(w) && !w->iconified &&
        w->state != ST_ERROR) {
        long sx, sy, miss;
        pdf_scale(w, &sx, &sy);
        if (w->prepst == 0) {
            miss = pdf_page_missing(vdih, w->blob, w->pageoff[w->page], sx, sy,
                                    npens ? npens : 256, scr_planes == 1);
            if (miss > 150000L) {
                w->need_prep = 1;
                render_nobuild = 1;
            } else if (miss > 0)
                pdf_build_page(vdih, w->blob, w->pageoff[w->page], sx, sy,
                               npens ? npens : 256, scr_planes == 1, 0);
        } else if (w->prepst == 2) {
            render_nobuild = 1;                 /* cancelled: boxes only */
            render_boxes = 1;
        }
    }
    if (w->kind == K_IMAGE)
        dbg("redraw window %d area %d,%d %dx%d state %d", w->handle,
            a.g_x, a.g_y, a.g_w, a.g_h, w->state);
    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0);
    vst_font(vdih, 1);                   /* rich text may have left a GDOS font */
    scrtd.cur_font = -1;
    wind_get_grect(w->handle, WF_FIRSTXYWH, &r);
    while (r.g_w && r.g_h) {
        if (rc_intersect(&a, &r) && rc_intersect(&w->work, &r)) {
            clip[0] = r.g_x; clip[1] = r.g_y;
            clip[2] = r.g_x + r.g_w - 1; clip[3] = r.g_y + r.g_h - 1;
            vs_clip(vdih, 1, clip);
            if (w->iconified)
                draw_iconified(w, &r);
            else
                draw_content(w, &r);
        }
        wind_get_grect(w->handle, WF_NEXTXYWH, &r);
    }
    vs_clip(vdih, 0, clip);
    render_nobuild = 0;
    render_boxes = 0;
    vst_font(vdih, 1);
    vst_effects(vdih, 0);
    scrtd.cur_font = -1;
    graf_mouse(M_ON, 0);
    wind_update(END_UPDATE);
    if (w->kind == K_IMAGE)
        dbg("redraw window %d done", w->handle);
}

void win_redraw_all(VWIN *w)
{
    if (w->handle <= 0)
        return;
    get_work(w);
    win_redraw(w, &w->work);
}

/* ------------------------------------------------------------ scrolling */

void win_set_sliders(VWIN *w)
{
    long v;
    if (w->handle <= 0 || w->kind == K_MAIN || w->iconified)
        return;
    get_work(w);
    if (w->docw > w->work.g_w) {
        v = 1000L * w->work.g_w / w->docw;
        wind_set(w->handle, WF_HSLSIZE, (short)(v < 1 ? 1 : v), 0, 0, 0);
        v = 1000L * w->xoff / (w->docw - w->work.g_w);
        wind_set(w->handle, WF_HSLIDE, (short)v, 0, 0, 0);
    } else {
        wind_set(w->handle, WF_HSLSIZE, 1000, 0, 0, 0);
        wind_set(w->handle, WF_HSLIDE, 0, 0, 0, 0);
    }
    if (w->doch > w->work.g_h) {
        v = 1000L * w->work.g_h / w->doch;
        wind_set(w->handle, WF_VSLSIZE, (short)(v < 1 ? 1 : v), 0, 0, 0);
        v = 1000L * w->yoff / (w->doch - w->work.g_h);
        wind_set(w->handle, WF_VSLIDE, (short)v, 0, 0, 0);
    } else {
        wind_set(w->handle, WF_VSLSIZE, 1000, 0, 0, 0);
        wind_set(w->handle, WF_VSLIDE, 0, 0, 0, 0);
    }
}

void win_scroll_to(VWIN *w, long x, long y)
{
    long mx, my, dx, dy;
    GRECT first;
    get_work(w);
    mx = w->docw - w->work.g_w;
    my = w->doch - w->work.g_h;
    if (x > mx) x = mx;
    if (y > my) y = my;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    dx = x - w->xoff;
    dy = y - w->yoff;
    if (!dx && !dy)
        return;
    w->xoff = x;
    w->yoff = y;
    win_set_sliders(w);
    if (w->handle <= 0 || win_busy(w) || w->iconified)
        return;

    /* blit when the window is fully visible, otherwise redraw */
    wind_get_grect(w->handle, WF_FIRSTXYWH, &first);
    if (first.g_x == w->work.g_x && first.g_y == w->work.g_y &&
        first.g_w == w->work.g_w && first.g_h == w->work.g_h &&
        (dx == 0 || dy == 0) && labs(dx) < w->work.g_w && labs(dy) < w->work.g_h &&
        w->docw >= w->work.g_w && w->doch >= w->work.g_h) {
        MFDB scr;
        short pxy[8];
        GRECT ex = w->work;
        memset(&scr, 0, sizeof scr);
        pxy[0] = w->work.g_x + (dx > 0 ? (short)dx : 0);
        pxy[1] = w->work.g_y + (dy > 0 ? (short)dy : 0);
        pxy[2] = w->work.g_x + w->work.g_w - 1 - (dx < 0 ? (short)-dx : 0);
        pxy[3] = w->work.g_y + w->work.g_h - 1 - (dy < 0 ? (short)-dy : 0);
        pxy[4] = w->work.g_x + (dx < 0 ? (short)-dx : 0);
        pxy[5] = w->work.g_y + (dy < 0 ? (short)-dy : 0);
        pxy[6] = pxy[4] + (pxy[2] - pxy[0]);
        pxy[7] = pxy[5] + (pxy[3] - pxy[1]);
        wind_update(BEG_UPDATE);
        graf_mouse(M_OFF, 0);
        vro_cpyfm(vdih, S_ONLY, pxy, &scr, &scr);
        graf_mouse(M_ON, 0);
        wind_update(END_UPDATE);
        if (dy > 0) { ex.g_y = w->work.g_y + w->work.g_h - (int)dy; ex.g_h = (int)dy; }
        else if (dy < 0) ex.g_h = (int)-dy;
        else if (dx > 0) { ex.g_x = w->work.g_x + w->work.g_w - (int)dx; ex.g_w = (int)dx; }
        else ex.g_w = (int)-dx;
        win_redraw(w, &ex);
    } else
        win_redraw(w, &w->work);
}

void win_arrow(VWIN *w, int what)
{
    long lx = w->kind == K_TEXT ? cell_w : 16, ly = w->kind == K_TEXT ? cell_h : 16;
    get_work(w);
    switch (what) {
    case WA_UPPAGE: win_scroll_to(w, w->xoff, w->yoff - w->work.g_h + ly); break;
    case WA_DNPAGE: win_scroll_to(w, w->xoff, w->yoff + w->work.g_h - ly); break;
    case WA_UPLINE: win_scroll_to(w, w->xoff, w->yoff - ly); break;
    case WA_DNLINE: win_scroll_to(w, w->xoff, w->yoff + ly); break;
    case WA_LFPAGE: win_scroll_to(w, w->xoff - w->work.g_w + lx, w->yoff); break;
    case WA_RTPAGE: win_scroll_to(w, w->xoff + w->work.g_w - lx, w->yoff); break;
    case WA_LFLINE: win_scroll_to(w, w->xoff - lx, w->yoff); break;
    case WA_RTLINE: win_scroll_to(w, w->xoff + lx, w->yoff); break;
    }
}

void win_hslide(VWIN *w, int pos)
{
    get_work(w);
    win_scroll_to(w, (w->docw - w->work.g_w) * pos / 1000, w->yoff);
}

void win_vslide(VWIN *w, int pos)
{
    get_work(w);
    win_scroll_to(w, w->xoff, (w->doch - w->work.g_h) * pos / 1000);
}

/* ------------------------------------------------------- size / move */

static void start_render(VWIN *w);

void win_sized(VWIN *w, GRECT *r)
{
    GRECT n = *r;
    w->prepst = 0;                /* PDF: page images at the new size */
    int minw = 12 * cell_w, minh = 6 * cell_h;
    if (n.g_w < minw) n.g_w = minw;
    if (n.g_h < minh) n.g_h = minh;
    wind_set_grect(w->handle, WF_CURRXYWH, &n);
    get_work(w);
    if (w->kind == K_TEXT && w->laywidth != w->work.g_w && !win_busy(w))
        win_relayout(w);
    else if (w->kind == K_PDF && prefs.pdf_zoom == PDFZ_FITW && !win_busy(w))
        win_relayout(w);
    else {
        doc_size(w);
        win_scroll_to(w, w->xoff, w->yoff);
    }
    win_set_sliders(w);
    if (w->kind == K_IMAGE && w->zoom == ZOOM_FIT && w->disp.fd_addr)
        start_render(w);
    /* AES only redraws newly exposed areas; centred content moves */
    win_redraw_all(w);
}

void win_moved(VWIN *w, GRECT *r)
{
    wind_set_grect(w->handle, WF_CURRXYWH, r);
    get_work(w);
}

void win_fulled(VWIN *w)
{
    GRECT cur, prev;
    wind_get_grect(w->handle, WF_CURRXYWH, &cur);
    wind_get_grect(w->handle, WF_PREVXYWH, &prev);
    if (cur.g_x == desk.g_x && cur.g_y == desk.g_y && cur.g_w == desk.g_w &&
        cur.g_h == desk.g_h && prev.g_w > 0)
        win_sized(w, &prev);
    else
        win_sized(w, &desk);
}

/* Ask the AES to send us a redraw of the whole work area. Used after
 * iconify / uniconify: drawing straight away can happen before the AES
 * has finished with the window frame, and then the contents get lost.  */
void win_post_redraw(VWIN *w)
{
    short msg[8];
    if (w->handle <= 0)
        return;
    get_work(w);
    msg[0] = WM_REDRAW;
    msg[1] = ap_id;
    msg[2] = 0;
    msg[3] = w->handle;
    msg[4] = w->work.g_x;
    msg[5] = w->work.g_y;
    msg[6] = w->work.g_w;
    msg[7] = w->work.g_h;
    appl_write(ap_id, 16, msg);
}

void win_iconify(VWIN *w, GRECT *r)
{
    if (!aes_iconify)
        return;
    wind_set_grect(w->handle, WF_ICONIFY, r);
    w->iconified = 1;
    wind_set_str(w->handle, WF_NAME, w->kind == K_MAIN ? APPNAME : w->title);
    get_work(w);
    pal_invalidate();
    win_post_redraw(w);
}

/* For AESes without WF_ICONIFY: shrink the window to icon size and
 * draw the icon in it; a click opens it out again.                    */
void win_fake_iconify(VWIN *w, GRECT *r)
{
    wind_get_grect(w->handle, WF_CURRXYWH, &w->full);   /* to restore */
    wind_set_grect(w->handle, WF_CURRXYWH, r);
    w->iconified = 2;
    get_work(w);
    pal_invalidate();
    win_post_redraw(w);          /* the AES only moved stale pixels */
}

void win_fake_uniconify(VWIN *w)
{
    GRECT r = w->full;
    if (r.g_w <= 0 || r.g_h <= 0) {
        GRECT wk;
        wk.g_x = wk.g_y = 0;
        wk.g_w = 34 * cell_w;
        wk.g_h = 10 * cell_h;
        wind_calc_grect(WC_BORDER, kind_flags(w), &wk, &r);
        r.g_x = desk.g_x + 8;
        r.g_y = desk.g_y + desk.g_h - r.g_h - 8;
    }
    wind_set_grect(w->handle, WF_CURRXYWH, &r);
    w->iconified = 0;
    get_work(w);
    win_post_redraw(w);
}

void win_uniconify(VWIN *w, GRECT *r)
{
    if (!aes_iconify)
        return;
    wind_set_grect(w->handle, WF_UNICONIFY, r);
    w->iconified = 0;
    get_work(w);
    win_set_sliders(w);
    pal_invalidate();
    win_post_redraw(w);
}

/* ------------------------------------------------------------- loading */

static void make_job(VWIN *w, int op)
{
    JOB *j = calloc(1, sizeof(JOB));
    if (!j)
        return;
    j->q.op = op;
    strncpy(j->q.path, w->path, sizeof j->q.path - 1);
    j->q.ftype = w->ftype;
    j->q.pf = w->kind == K_IMAGE ? w->wpf : prefs;
    j->q.disp = dinfo;
    /* the window's own palette choice decides which colours are free */
    disp_reserved_for(&j->q.disp, j->q.pf.palmode);
    if (w->kind == K_IMAGE && share_active()) {
        /* Share one palette: every picture is dithered onto it */
        j->q.disp.palmode = PAL_SYSTEM;
        memcpy(j->q.disp.sysrgb, share_rgb, sizeof share_rgb);
    }
    j->win = w;
    w->job = j;
}

void win_load(VWIN *w, const char *path)
{
    w->wpf = prefs;
    w->cnt_real = -1;
    strncpy(w->path, path, sizeof w->path - 1);
    w->ftype = ftype_detect(path);
    sprintf(w->title, " %.60s ", base_name(path));
    w->kind = FT_IS_GRAPHIC(w->ftype) ? K_IMAGE : FT_IS_PAGE(w->ftype) ? K_PDF : K_TEXT;
    w->pdfzoom = prefs.pdf_zoom == PDFZ_FITW ? 0 : 100;
    if (!win_open(w, w->kind))
        return;
    w->state = ST_LOADING;
    begin_panel(w, rs(S_PR_READING));
    win_update_info(w);
    make_job(w, OP_LOAD);
    if (!w->job) {
        win_destroy(w);
        return;
    }
    if (w->kind == K_IMAGE && w->zoom == ZOOM_FIT) {
        w->job->q.tw = w->work.g_w;
        w->job->q.th = w->work.g_h;
    }
    job_start(w->job);
    share_blank();
    menu_update();
}

/* Share one palette: as soon as work starts that will change the shared
   palette (a picture loading, being dithered again, the palette made), the
   other pictures go white at once and the screen has the system colours */
static void share_blank(void)
{
    int i;
    if (!share_busy())
        return;
    pal_invalidate();
    pal_check_top();
    for (i = 0; i < nwins; i++)
        if (wins[i]->used && wins[i]->kind == K_IMAGE && !wins[i]->iconified &&
            wins[i]->handle > 0)
            win_redraw_all(wins[i]);
}

static void start_render(VWIN *w)
{
    JOB *j;
    if (w->job) {                         /* render once this job is done */
        w->want_rerender = 1;
        if (w->job->q.op == OP_RENDER && !w->job->done)
            job_cancel(w->job);           /* restart a render in progress */
        return;
    }
    make_job(w, OP_RENDER);
    j = w->job;
    if (!j)
        return;
    get_work(w);
    j->q.src = w->img.im;
    strcpy(j->q.src_shm, w->img.shm[RB_ORIG]);
    img_display_size(&w->img.im, &dinfo, &j->q.tw, &j->q.th);
    if (w->zoom == ZOOM_FIT)
        img_fit(j->q.tw, j->q.th, w->work.g_w, w->work.g_h, &j->q.tw, &j->q.th);
    w->state = ST_RENDER;
    begin_panel(w, rs(S_PR_DITH));
    win_redraw_all(w);
    job_start(j);
    share_blank();
}

void win_set_zoom(VWIN *w, int zoom)
{
    if (w->kind != K_IMAGE || !w->img.im.px)
        return;
    w->zoom = zoom;
    w->xoff = w->yoff = 0;
    start_render(w);
    menu_update();
}

/* standard -> device format, one band at a time */
static int to_device(VWIN *w, JOBRES *r)
{
    long wdw = r->wdwidth, h = r->dh, rowbytes, y;
    u8 *dev;
    if (dinfo.truecolor || dinfo.chunky) {
        /* the worker already produced device pixels: keep its block */
        w->dispmem = 0;
        memset(&w->disp, 0, sizeof w->disp);
        w->disp.fd_addr = r->ptr[RB_DISP];
        w->disp.fd_w = (short)(wdw * 16);
        w->disp.fd_h = (short)h;
        w->disp.fd_wdwidth = (short)wdw;
        w->disp.fd_stand = 0;
        w->disp.fd_nplanes = scr_planes;
        return 1;
    }
    rowbytes = wdw * 2 * scr_planes;
    dev = malloc(rowbytes * h);
    if (!dev)
        return 0;
#ifdef PCGEM
    /* PC GEM: the whole picture as one standard bitmap, planes one after
     * another (the bands put together); the layer's vr_trnfm keeps it in
     * standard format, marked, and converts it a strip at a time when it
     * is copied to the screen */
    {
        MFDB s, d;
        long psize;
        int p;
        for (y = 0; y < h; y++) {
            const u16 *row = std_row((u16 *)r->ptr[RB_DISP], y, h, wdw, scr_planes, &psize);
            for (p = 0; p < scr_planes; p++)
                memcpy(dev + (p * h + y) * wdw * 2, row + p * psize, wdw * 2);
        }
        memset(&s, 0, sizeof s);
        s.fd_addr = dev;
        s.fd_w = (short)(wdw * 16);
        s.fd_h = (short)h;
        s.fd_wdwidth = (short)wdw;
        s.fd_stand = 1;
        s.fd_nplanes = scr_planes;
        d = s;
        d.fd_stand = 0;
        vr_trnfm(vdih, &s, &d);
        job_release(r, RB_DISP);
        if (w->dispmem)
            free(w->dispmem);
        w->dispmem = dev;
        w->disp = d;
        return 1;
    }
#endif
    for (y = 0; y < h; y += STD_BAND) {
        MFDB s, d;
        long psize;
        int rows = (int)(h - y > STD_BAND ? STD_BAND : h - y);
        memset(&s, 0, sizeof s);
        s.fd_addr = std_row((u16 *)r->ptr[RB_DISP], y, h, wdw, scr_planes, &psize);
        s.fd_w = (short)(wdw * 16);
        s.fd_h = rows;
        s.fd_wdwidth = (short)wdw;
        s.fd_stand = 1;
        s.fd_nplanes = scr_planes;
        d = s;
        d.fd_addr = dev + y * rowbytes;
        d.fd_stand = 0;
        vr_trnfm(vdih, &s, &d);
    }
    job_release(r, RB_DISP);
    if (w->dispmem)
        free(w->dispmem);
    w->dispmem = dev;
    memset(&w->disp, 0, sizeof w->disp);
    w->disp.fd_addr = dev;
    w->disp.fd_w = (short)(wdw * 16);
    w->disp.fd_h = (short)h;
    w->disp.fd_wdwidth = (short)wdw;
    w->disp.fd_nplanes = scr_planes;
    return 1;
}

static void fit_window_to_image(VWIN *w)
{
    GRECT cur, wk, out;
    int k = kind_flags(w);
    wind_get_grect(w->handle, WF_CURRXYWH, &cur);
    wk.g_x = wk.g_y = 0;
    wk.g_w = (int)w->img.dw;
    wk.g_h = (int)w->img.dh;
    if (wk.g_w < 16 * cell_w) wk.g_w = 16 * cell_w;
    if (wk.g_h < 4 * cell_h) wk.g_h = 4 * cell_h;
    wind_calc_grect(WC_BORDER, k, &wk, &out);
    out.g_x = cur.g_x;
    out.g_y = cur.g_y;
    if (out.g_w > desk.g_w) out.g_w = desk.g_w;
    if (out.g_h > desk.g_h) out.g_h = desk.g_h;
    if (out.g_x + out.g_w > desk.g_x + desk.g_w) out.g_x = desk.g_x + desk.g_w - out.g_w;
    if (out.g_y + out.g_h > desk.g_y + desk.g_h) out.g_y = desk.g_y + desk.g_h - out.g_h;
    dbg("fit window %d to %d,%d %dx%d", w->handle, out.g_x, out.g_y, out.g_w, out.g_h);
    wind_set_grect(w->handle, WF_CURRXYWH, &out);
    get_work(w);
    /* smaller now: have what was under the old size redrawn, desktop and
       windows (PC GEM's AES left strips of the old window behind) */
    if (out.g_w < cur.g_w || out.g_h < cur.g_h)
        form_dial(FMD_FINISH, 0, 0, 0, 0, cur.g_x, cur.g_y, cur.g_w, cur.g_h);
}

static void show_error(VWIN *w, JOBRES *r)
{
    w->state = ST_ERROR;
    sprintf(w->errmsg, "%.60s%s%.50s", fv_errstr(r->err),
            r->detail[0] ? ": " : "", r->detail);
}

/* the alert for a job that failed */
static int op_alert(int op)
{
    switch (op) {
    case OP_RENDER:  return S_AL_F_RENDER;
    case OP_DUP:     return S_AL_F_COPY;
    case OP_REDUCE:  return S_AL_F_REDUCE;
    case OP_RESIZE:  return S_AL_F_RESIZE;
    case OP_COUNT:   return S_AL_F_COUNT;
    case OP_SHAREPAL: return S_AL_F_SHARE;
    }
    return S_AL_F_READ;
}

/* the windows the shared palette job left hidden: free them now */
static void share_done_cleanup(void)
{
    int i;
    for (i = 0; i < nwins; i++)
        if (wins[i]->used && wins[i]->closing == 2 && !wins[i]->job)
            win_destroy(wins[i]);
}

/* a picture's display arrived (load, render or a picture tool) */
static void take_display(VWIN *w, JOB *j, JOBRES *r)
{
    int op = j->q.op;
    if (op == OP_RENDER) {
        w->img.dw = r->dw;
        w->img.dh = r->dh;
        w->img.wdwidth = r->wdwidth;
        memcpy(w->img.pal, r->pal, sizeof r->pal);
        /* swap in the new display block */
        job_release(&w->img, RB_DISP);
        w->img.ptr[RB_DISP] = r->ptr[RB_DISP];
        w->img.size[RB_DISP] = r->size[RB_DISP];
        w->img.attached[RB_DISP] = r->attached[RB_DISP];
        strcpy(w->img.shm[RB_DISP], r->shm[RB_DISP]);
    } else {
        /* a new picture for this window: the old copy goes */
        int k;
        for (k = 0; k < RB_MAX; k++)
            job_release(&w->img, k);
        w->img = *r;                      /* takes ownership of blocks */
        w->img.im.px = r->ptr[RB_ORIG];
        w->cnt_real = -1;
        if (op == OP_LOAD)
            w->wpf.dither = (char)r->rdither;   /* none for 8-bit pictures */
    }
}

static void job_finished(VWIN *w, JOB *j);

/* a job is over: FView deals with it, then a STREX script waiting for
 * it gets its answer */
void win_job_finished(VWIN *w, JOB *j)
{
    int op = j->q.op, err = j->res.err;
    job_finished(w, j);
#ifndef PCGEM
    fv_rexx_job_done(w, op, err);
#else
    (void)op; (void)err;
#endif
}

#ifndef PCGEM
#define SCRIPTED(w, op) fv_rexx_waiting(w, op)
#else
#define SCRIPTED(w, op) 0
#endif

static void job_finished(VWIN *w, JOB *j)
{
    JOBRES *r = &j->res;
    int i, op = j->q.op;
    VWIN *dst = w;                        /* where the picture goes */

    dbg("job finished for window %d: op %d err %d kind %d closing %d",
        w->handle, op, r->err, r->kind, w->closing);
    w->job = 0;
    progdlg_close(w);
    if (op == OP_SHAREPAL)
        remove(j->q.list);
    if (j == share_job) {
        share_job = 0;
        share_win = 0;
    }
    if (w->closing) {
        for (i = 0; i < RB_MAX; i++)
            job_release(r, i);
        free(j);
        win_destroy(w);
        share_done_cleanup();
        return;
    }
    if (r->err) {
        for (i = 0; i < RB_MAX; i++)
            job_release(r, i);
        free(j);
        if (op != OP_LOAD) {
            /* the picture and its old rendering are still there */
            w->state = ST_IDLE;
            share_done_cleanup();
            if (w->want_rerender) {
                w->want_rerender = 0;
                start_render(w);
                return;
            }
            if (r->err != E_CANCEL && !SCRIPTED(w, op))
                alert_rs(op_alert(op), base_name(w->path),
                         r->detail[0] ? r->detail : fv_errstr(r->err));
            doc_size(w);
            win_set_sliders(w);
            win_redraw_all(w);
            menu_update();
            return;
        }
        if (r->err == E_CANCEL) {         /* cancelled load: drop window */
            win_destroy(w);
            return;
        }
        show_error(w, r);
        win_update_info(w);
        win_redraw_all(w);
        menu_update();
        return;
    }

    if (op == OP_COUNT) {
        w->state = ST_IDLE;
        w->cnt_real = r->acount[0];
        w->cnt_seen = r->acount[1];
        w->cnt_used = (int)r->acount[2];
        free(j);
        win_update_info(w);
        win_redraw_all(w);
        picdlg_refresh(w);
        menu_update();
        if (SCRIPTED(w, OP_COUNT))
            ;                             /* the script gets the numbers */
        else if (w->img.im.type == IT_INDEXED)
            alert_rs(S_AL_CNT_PAL, base_name(w->path), w->cnt_real, w->cnt_used,
                     w->img.im.ncolors, w->cnt_seen);
        else
            alert_rs(S_AL_CNT_RGB, base_name(w->path), w->cnt_real, w->cnt_seen);
        return;
    }
    if (op == OP_SHAREPAL) {
        w->state = ST_IDLE;
        memcpy(share_rgb, r->pal, sizeof share_rgb);
        share_ok = 1;
        free(j);
        share_done_cleanup();
        if (share_again) {                /* pictures changed meanwhile */
            share_again = 0;
            win_share_update();
            return;
        }
        for (i = 0; i < nwins; i++)      /* everyone onto the new palette */
            if (wins[i]->used && wins[i]->kind == K_IMAGE && wins[i]->img.im.px &&
                wins[i]->handle > 0)
                start_render(wins[i]);
        win_redraw_all(w);
        menu_update();
        return;
    }

    if (r->kind == K_IMAGE) {
        if (op == OP_DUP) {
            /* the copy gets a window of its own */
            dst = win_new();
            if (dst) {
                *dst = *w;                /* settings, path, size... */
                dst->handle = 0;
                dst->job = 0;
                dst->pdlg = 0;
                dst->iconified = 0;
                dst->closing = 0;
                dst->want_rerender = 0;
                dst->state = ST_LOADING;
                dst->dispmem = 0;
                memset(&dst->disp, 0, sizeof dst->disp);
                memset(&dst->img, 0, sizeof dst->img);
                dst->copyno = w->copyno ? w->copyno + 1 : 2;
                for (i = 0; i < nwins; i++)   /* a number no other copy has */
                    if (wins[i]->used && wins[i] != dst && wins[i] != w &&
                        !strcmp(wins[i]->path, w->path) && wins[i]->copyno >= dst->copyno)
                        dst->copyno = wins[i]->copyno + 1;
                rsf(dst->title, sizeof dst->title, S_T_COPY, base_name(w->path), dst->copyno);
                dst->xoff = dst->yoff = 0;
                if (!win_open(dst, K_IMAGE)) {
                    dst->used = 0;
                    dst = 0;
                }
            }
            w->state = ST_IDLE;
            win_redraw_all(w);
            if (!dst) {
                for (i = 0; i < RB_MAX; i++)
                    job_release(r, i);
                free(j);
                alert_rs(S_AL_NOCOPYWIN);
                menu_update();
                return;
            }
        }
        take_display(dst, j, r);
        dbg("to_device %ldx%ld wdwidth %ld planes %d from %lx",
            dst->img.dw, dst->img.dh, dst->img.wdwidth, scr_planes, (long)dst->img.ptr[RB_DISP]);
        if (!to_device(dst, &dst->img)) {
            r->err = E_NOMEM;
            show_error(dst, r);
            free(j);
            win_redraw_all(dst);
            return;
        }
        memcpy(dst->pal, dst->img.pal, sizeof dst->pal);
        /* the window sets its palette when it is on top: its own one, or
           the shared one (the same in every window, so nothing flickers) */
        dst->haspal = !dinfo.truecolor && !dinfo.fixed_palette &&
                      (j->q.pf.palmode == PAL_OPTIMISE || j->q.disp.palmode != j->q.pf.palmode);
        dbg("display MFDB addr %lx w %d h %d wd %d planes %d", (long)dst->disp.fd_addr,
            dst->disp.fd_w, dst->disp.fd_h, dst->disp.fd_wdwidth, dst->disp.fd_nplanes);
        dst->state = ST_IDLE;
        if ((op == OP_LOAD || op == OP_DUP || op == OP_RESIZE) && dst->zoom == ZOOM_REAL)
            fit_window_to_image(dst);
        /* fitted with its aspect kept, the picture fills one direction only:
           the window takes in the other, so there's no border */
        else if (dst->zoom == ZOOM_FIT && dst->disp.fd_addr &&
                 (dst->img.dw < dst->work.g_w || dst->img.dh < dst->work.g_h))
            fit_window_to_image(dst);
        doc_size(dst);
        if (op != OP_RENDER)
            picdlg_refresh(dst);
        /* a new picture to share the palette with */
        if (share_pal && (op == OP_LOAD || op == OP_DUP || op == OP_REDUCE || op == OP_RESIZE))
            win_share_update();
    } else {
        w->img = *r;
        w->blob = r->ptr[RB_DOC];
        w->state = ST_IDLE;
        if (r->kind == K_PDF) {
            w->npages = pdf_index(w->blob, r->doclen, &w->pageoff);
            w->page = 0;
            if (!w->npages) {
                r->err = E_FORMAT;
                show_error(w, r);
            }
        }
        win_relayout(w);
    }
    free(j);
    if (dst != w && w->want_rerender) {   /* the original, after a copy */
        w->want_rerender = 0;
        start_render(w);
    }
    if (dst->want_rerender) {
        dst->want_rerender = 0;
        start_render(dst);
        return;
    }
    win_update_info(dst);
    win_set_sliders(dst);
    pal_invalidate();
    pal_check_top_for(dst);     /* its colours before it is first drawn */
    /* the window may just have been resized: let the AES finish with the
       frame and tell us what to draw, as well as drawing now           */
    win_redraw_all(dst);
    win_post_redraw(dst);
    dbg("window %d ready, work %d,%d %dx%d", dst->handle, dst->work.g_x, dst->work.g_y,
        dst->work.g_w, dst->work.g_h);
    pal_check_top();                    /* the last shared one: all drawn */
    menu_update();
}

/* ---------------------------------------------------------- picture tools */

int win_tool_ok(VWIN *w)
{
    return w && w->used && w->kind == K_IMAGE && w->img.im.px && w->disp.fd_addr &&
           !win_busy(w) && !w->job && !w->closing && !share_job && !coop_busy;
}

/* start a picture tool on w's copy of its picture */
static JOB *tool_job(VWIN *w, int op, const char *verb)
{
    JOB *j;
    if (!win_tool_ok(w)) {
        if (share_job)
            alert_rs(S_AL_WAITSHARE);
        return 0;
    }
    make_job(w, op);
    j = w->job;
    if (!j)
        return 0;
    get_work(w);
    j->q.src = w->img.im;
    strcpy(j->q.src_shm, w->img.shm[RB_ORIG]);
    if (op == OP_COUNT) {                 /* as shown now */
        j->q.tw = w->img.dw;
        j->q.th = w->img.dh;
    } else if (w->zoom == ZOOM_FIT) {
        j->q.tw = w->work.g_w;
        j->q.th = w->work.g_h;
    }
    w->state = ST_RENDER;
    begin_panel(w, verb);
    win_redraw_all(w);
    return j;
}

static void tool_go(VWIN *w)
{
    job_start(w->job);
    share_blank();
    menu_update();
}

void win_duplicate(VWIN *w)
{
    if (tool_job(w, OP_DUP, rs(S_PR_COPYING)))
        tool_go(w);
}

void win_reduce(VWIN *w, int ncol, const u8 *pal, int npal)
{
    JOB *j = tool_job(w, OP_REDUCE, rs(pal ? S_PR_MAPPING : S_PR_REDUCING));
    if (!j)
        return;
    j->q.ncol = ncol;
    if (pal && npal > 0) {
        j->q.xpal_n = npal > 256 ? 256 : npal;
        memcpy(j->q.xpal, pal, j->q.xpal_n * 3);
    }
    tool_go(w);
}

void win_resize(VWIN *w, long nw, long nh, int smooth)
{
    JOB *j = tool_job(w, OP_RESIZE, rs(S_PR_RESIZING));
    if (!j)
        return;
    j->q.nw = nw;
    j->q.nh = nh;
    j->q.smooth = smooth;
    tool_go(w);
}

void win_count(VWIN *w)
{
    if (tool_job(w, OP_COUNT, rs(S_PR_COUNTING)))
        tool_go(w);
}

void win_rerender(VWIN *w)
{
    if (w && w->kind == K_IMAGE && w->img.im.px && !w->closing) {
        w->cnt_seen = -1;                 /* the shown colours change */
        start_render(w);
    }
}

/* ------------------------------------------------------- palette files */

/* path is 300 bytes; the file selector's name buffer 256 */
static int pal_select(VWIN *w, char *path, const char *title, int save)
{
    char name[256], *s;
    strcpy(path, w->path);
    s = strrchr(path, '\\');
    if (s) s[1] = 0; else path[0] = 0;
    /* the picture's name with .PAL: long where the drive takes it */
    if (!save || !fv_make_name(name, sizeof name, path, w->path, "PAL", 0))
        name[0] = 0;
    strcat(path, "*.PAL");
    if (!file_select(path, name, title) || !name[0])
        return 0;
    s = strrchr(path, '\\');
    if (s) s[1] = 0;
    return fv_join(path, 300, path, name);
}

void win_save_palette(VWIN *w)
{
    char path[300];
    const u8 *pal;
    int n, e;
    if (!w || w->kind != K_IMAGE || !w->img.im.px)
        return;
    if (w->img.im.type == IT_INDEXED) {
        pal = w->img.im.pal;              /* the picture's own palette */
        n = w->img.im.ncolors;
    } else if (w->haspal) {
        pal = w->pal;                     /* the one it is shown with */
        n = scr_planes >= 8 ? 256 : 1 << scr_planes;
    } else {
        alert_rs(S_AL_NOPAL, base_name(w->path));
        return;
    }
    if (!pal_select(w, path, rs(S_F_SAVEPAL), 1))
        return;
    graf_mouse(BUSYBEE, 0);
    e = pal_save_file(path, pal, n);
    graf_mouse(ARROW, 0);
    desk_changed(path);
    if (e)
        alert_rs(S_AL_PALSAVE, base_name(path));
}

/* a palette file read, waiting for the answer to Replace / Map: one
   for each question, so several can be open                          */
typedef struct { VWIN *w; u8 pal[256 * 3]; int n; int indexed; } PALQ;

static void pal_answer(int b, void *ctx)
{
    PALQ *q = ctx;
    VWIN *w = q->w;
    if (b == 0 || !win_tool_ok(w)) {      /* dropped, or w is busy */
        free(q);
        return;
    }
    if (!q->indexed)                      /* Map | Cancel */
        b = b == 1 ? 2 : 3;
    if (b == 1 && w->img.im.type != IT_INDEXED)
        b = 3;                            /* no longer a palette picture */
    if (b == 1) {
        /* new colours for the same pixel numbers: only the header of
           the window's copy changes, then it is shown again           */
        memcpy(w->img.im.pal, q->pal, q->n * 3);
        if (q->n > w->img.im.ncolors)
            w->img.im.ncolors = q->n;
        w->cnt_real = -1;
        if (share_pal)
            win_share_update();
        else
            start_render(w);
    } else if (b == 2)
        win_reduce(w, q->n, q->pal, q->n);
    free(q);
}

void win_load_palette(VWIN *w)
{
    char path[300];
    int e;
    PALQ *q;
    if (!win_tool_ok(w))
        return;
    if (!pal_select(w, path, rs(S_F_LOADPAL), 0))
        return;
    if (!(q = calloc(1, sizeof *q))) {
        alert_rs(S_AL_F_READ, base_name(path), fv_errstr(E_NOMEM));
        return;
    }
    graf_mouse(BUSYBEE, 0);
    e = pal_load_file(path, q->pal, &q->n);
    graf_mouse(ARROW, 0);
    if (e || q->n < 1) {
        free(q);
        alert_rs(S_AL_NOTPAL, base_name(path));
        return;
    }
    q->w = w;
    q->indexed = w->img.im.type == IT_INDEXED;
    /* the question is a window of its own: the answer comes later */
    if (q->indexed)
        alert_ask(1, pal_answer, q, w, S_AL_PALREPL, q->n, base_name(path));
    else
        alert_ask(1, pal_answer, q, w, S_AL_PALMAP, base_name(w->path), q->n,
                  base_name(path));
}

/* --------------------------------------------------------- sharing it */

void win_share_palette(int on)
{
    int i;
    if (on && !share_possible()) {
        alert_rs(S_AL_SHARENEED);
        return;
    }
    share_pal = on;
    share_ok = 0;
    if (on)
        win_share_update();
    else
        for (i = 0; i < nwins; i++)      /* back to their own palettes */
            if (wins[i]->used && wins[i]->kind == K_IMAGE && wins[i]->img.im.px &&
                wins[i]->handle > 0)
                start_render(wins[i]);
    menu_update();
}

/* make the palette from every picture shown now (a job, with progress) */
void win_share_update(void)
{
    VWIN *host = 0;
    char list[300];
    FILE *f;
    int i, n = 0, all_shm = 1;
    if (!share_pal || !share_possible() || quitting)
        return;
    if (share_job) {                      /* again once this one is done */
        share_again = 1;
        return;
    }
    /* the list of pictures goes through a file, like FArchive's lists */
    sprintf(list, "%sFVSHARE.TMP", fv_temp_dir());
    f = fopen(list, "wb");
    if (!f)
        return;
    for (i = 0; i < nwins; i++) {
        VWIN *w = wins[i];
        SPREC rec;
        if (!w->used || w->kind != K_IMAGE || !w->img.im.px || w->closing)
            continue;
        memset(&rec, 0, sizeof rec);
        rec.im = w->img.im;
        strcpy(rec.shm, w->img.shm[RB_ORIG]);
        if (!rec.shm[0])
            all_shm = 0;
        fwrite(&rec, sizeof rec, 1, f);
        n++;
        if (!host && !win_busy(w) && !w->job && w->handle > 0)
            host = w;
    }
    fclose(f);
    if (!n) {
        remove(list);
        share_ok = 0;
        return;
    }
    if (!host) {                          /* all busy: try again later */
        share_again = 1;
        return;
    }
    make_job(host, OP_SHAREPAL);
    if (!host->job)
        return;
    strcpy(host->job->q.list, list);
    disp_reserved_for(&host->job->q.disp, PAL_OPTIMISE);
    strcpy(host->job->q.src_shm, all_shm ? "all" : "");
    share_job = host->job;
    share_win = host;
    host->state = ST_RENDER;
    begin_panel(host, rs(S_PR_SHARING));
    win_redraw_all(host);
    job_start(host->job);
    share_blank();
    menu_update();
}

/* called from the main loop: a shared palette wanted while all were busy */
void win_share_pending(void)
{
    if (share_again && !share_job) {
        share_again = 0;
        win_share_update();
    }
}

/* ---------------------------------------------------------------- pages */

void win_page(VWIN *w, long page)
{
    if (w->kind != K_PDF || !w->npages || win_busy(w))
        return;
    if (page < 0) page = 0;
    if (page >= w->npages) page = w->npages - 1;
    if (page == w->page)
        return;
    w->page = page;
    w->yoff = 0;
    w->prepst = 0;
    doc_size(w);
    win_set_sliders(w);
    win_update_info(w);
    win_redraw_all(w);
}

/* PDF zoom: fit width, or 50..400 % in steps; step -1 out, +1 in,
   0 fit width, 100 real size */
void win_pdf_zoom(VWIN *w, int step)
{
    static const int z[] = { 50, 75, 100, 125, 150, 200, 300, 400 };
    int n = (int)(sizeof z / sizeof z[0]), i, cur, nz;
    long sx, sy, cx, cy;
    if (w->kind != K_PDF || !w->npages || win_busy(w))
        return;
    /* current zoom in percent, also when fitting the width */
    pdf_scale(w, &sx, &sy);
    cur = (int)(sx * (pix_w_um > 0 ? pix_w_um : 278) * 72L / 254000L);
    if (step == 0)
        nz = 0;
    else if (step == 100)
        nz = 100;
    else if (step > 0) {
        for (i = 0; i < n && z[i] <= cur + 2; i++)
            ;
        nz = i < n ? z[i] : z[n - 1];
    } else {
        for (i = n - 1; i >= 0 && z[i] >= cur - 2; i--)
            ;
        nz = i >= 0 ? z[i] : z[0];
    }
    if (nz == w->pdfzoom)
        return;
    /* keep the centre of the view where it was */
    cx = w->docw ? (w->xoff + w->work.g_w / 2) * 1000L / w->docw : 0;
    cy = w->doch ? (w->yoff + w->work.g_h / 2) * 1000L / w->doch : 0;
    w->pdfzoom = nz;
    w->prepst = 0;
    doc_size(w);
    w->xoff = cx * w->docw / 1000L - w->work.g_w / 2;
    w->yoff = cy * w->doch / 1000L - w->work.g_h / 2;
    if (w->xoff > w->docw - w->work.g_w) w->xoff = w->docw - w->work.g_w;
    if (w->yoff > w->doch - w->work.g_h) w->yoff = w->doch - w->work.g_h;
    if (w->xoff < 0) w->xoff = 0;
    if (w->yoff < 0) w->yoff = 0;
    win_set_sliders(w);
    win_update_info(w);
    win_redraw_all(w);
}

/* --------------------------------------------------------------- clicks */

int win_click(VWIN *w, int mx, int my, int clicks)
{
    if (w->iconified == 2) {
        win_fake_uniconify(w);
        return 1;
    }
    if (w->kind == K_MAIN && !w->iconified) {
        int i, row = (my - w->work.g_y - 4 - cell_h - 4) / cell_h, n = 0;
        if (row < 0)
            return 0;
        for (i = 0; i < nwins; i++) {
            VWIN *v = wins[i];
            if (!v->used || v->kind == K_MAIN || v->handle <= 0)
                continue;
            if (n++ == row) {
                if (v->iconified && aes_iconify) {
                    GRECT r;
                    wind_get_grect(v->handle, WF_UNICONIFY, &r);
                    win_uniconify(v, &r);
                }
                wind_set(v->handle, WF_TOP, 0, 0, 0, 0);
                pal_check_top();
                return 1;
            }
        }
        return 0;
    }
    if (win_busy(w) && w->pdlg <= 0 && win_over_cancel(w, mx, my)) {
        do_cancel(w);
        return 1;
    }
    if (win_busy(w) && w->pdlg > 0) {       /* bring its dialog forward */
        wind_set(w->pdlg, WF_TOP, 0, 0, 0, 0);
        return 1;
    }
    if (clicks == 2 && w->kind == K_IMAGE && w->disp.fd_addr && !win_busy(w)) {
        win_set_zoom(w, w->zoom == ZOOM_FIT ? ZOOM_REAL : ZOOM_FIT);
        return 1;
    }
    return 0;
}

/* --------------------------------------------- preferences take effect */

void win_apply_prefs(void)
{
    int i;
    scrtd_ok = 0;
    for (i = 0; i < nwins; i++) {
        VWIN *w = wins[i];
        if (!w->used || w->handle <= 0 || win_busy(w))
            continue;
        if (w->kind == K_PDF) {
            render_cache_flush();            /* dither may have changed */
            w->prepst = 0;
        }
        if (w->kind == K_IMAGE && w->img.im.px) {
            /* windows not set up in their own Dithering dialog follow */
            if (!w->wpf_own) {
                w->wpf.dither = prefs.dither;
                w->wpf.serpentine = prefs.serpentine;
                w->wpf.smooth = prefs.smooth;
                w->wpf.palmode = prefs.palmode;
            }
            w->wpf.keep_sys = prefs.keep_sys;
            w->cnt_seen = -1;
            start_render(w);                 /* dither / palette changes */
        }
        else if (w->kind == K_TEXT || w->kind == K_PDF) {
            win_relayout(w);
            win_update_info(w);
            win_redraw_all(w);
        }
    }
}

/* ---------------------------------------------------------------- saving */

static VWIN *op_win;

static int op_prog(PROG *p, long done, long total)
{
    static long last;
    long t = now_ms();
    (void)p;
    if (op_win->handle > 0)
        win_progress(op_win, done, total);
    if (t - last >= 60) {
        last = t;
        gui_coop_poll();
    }
    return op_win->closing || quitting;
}

/* Build PDF page images that the redraw left for later, with a progress
   dialog and Cancel. Called from the main loop only.                   */
void win_status(VWIN *w, const char *text)
{
    if (!w)
        return;
    strncpy(w->pstat, text, sizeof w->pstat - 1);
    w->pstat[sizeof w->pstat - 1] = 0;
    draw_panel_objs(w, 4);
}

static void layout_pending(VWIN *w)
{
    PROG pg;
    TLINE *l = 0;
    long n;
    int width;
    if (win_busy(w) || coop_busy || w->handle <= 0 || w->iconified)
        return;                               /* try again later */
    w->need_layout = 0;
    if (!scrtd_ok) {
        txt_measure(&scrtd, vdih, cell_h > 10 ? 13 : 6, 1 << (scr_planes > 8 ? 8 : scr_planes),
                    pix_w_um);
        scrtd_ok = 1;
    }
    get_work(w);
    width = w->work.g_w;
    if (!win_begin_op(w, ST_RENDER, rs(S_PR_FORMATTING), &pg))
        return;
    n = txt_layout(w->blob, w->img.doclen, &scrtd, width, &l, &pg);
    if (n >= 0 && !pg.cancelled && !(w->closing & 1)) {
        free(w->lines);
        w->lines = l;
        w->nlines = n;
        w->laywidth = width;
    } else
        free(l);
    win_end_op(w);                            /* may free the window */
    if (!w->used)
        return;
    doc_size(w);
    win_scroll_to(w, w->xoff, w->yoff);
    win_set_sliders(w);
    win_update_info(w);
    win_redraw_all(w);
}

void win_prepare_pending(void)
{
    int i;
    for (i = 0; i < nwins; i++)
        if (wins[i]->used && wins[i]->need_layout && wins[i]->kind == K_TEXT && wins[i]->blob)
            layout_pending(wins[i]);
    for (i = 0; i < nwins; i++) {
        VWIN *w = wins[i];
        PROG pg;
        long sx, sy;
        int ok;
        if (!w->used || !w->need_prep || w->handle <= 0)
            continue;
        if (w->kind != K_PDF || !w->npages || w->iconified || w->state == ST_ERROR) {
            w->need_prep = 0;
            continue;
        }
        if (win_busy(w) || coop_busy)
            continue;                         /* try again later */
        w->need_prep = 0;
        pdf_scale(w, &sx, &sy);
        if (!win_begin_op(w, ST_RENDER, rs(S_PR_RENDERING), &pg))
            continue;
        w->prepst = 3;                        /* building; a resize resets it */
        ok = pdf_build_page(vdih, w->blob, w->pageoff[w->page], sx, sy,
                            npens ? npens : 256, scr_planes == 1, &pg);
        if (w->prepst == 3)
            w->prepst = ok ? 1 : 2;           /* cancelled or no memory: boxes */
        dbg("window %d: page images built, ok %d", w->handle, ok);
        win_end_op(w);                        /* redraws */
        if (w->used)
            menu_update();
    }
}

/* at exit: every window goes, jobs have been stopped already */
void win_shutdown(void)
{
    int i;
    for (i = 0; i < nwins; i++)
        if (wins[i]->used) {
            if (wins[i]->job) {
                wins[i]->job->win = 0;
                free(wins[i]->job);
                wins[i]->job = 0;
            }
            win_destroy(wins[i]);
        }
}

int win_begin_op(VWIN *w, int state, const char *verb, PROG *pg)
{
    if (win_busy(w) || coop_busy)
        return 0;
    w->state = state;
    w->closing = 0;
    begin_panel(w, verb);
    win_redraw_all(w);
    memset(pg, 0, sizeof *pg);
    pg->fn = op_prog;
    op_win = w;
    coop_busy = 1;
    return 1;
}

void win_end_op(VWIN *w)
{
    progdlg_close(w);
    coop_busy = 0;
    w->state = ST_IDLE;
    if (w->closing & 1) {
        win_destroy(w);
        return;
    }
    w->closing = 0;
    win_redraw_all(w);
}

static void tc_getrow(void *ctx, long y, u8 *rgb)
{
    VWIN *w = ctx;
    const u8 *s = (const u8 *)w->disp.fd_addr + y * w->disp.fd_wdwidth * 16L * dinfo.bytespp;
    long x;
    for (x = 0; x < w->img.dw; x++, s += dinfo.bytespp) {
        u32 p;
        int c, i;
        if (dinfo.bytespp == 2) p = dinfo.intel ? s[0] | (s[1] << 8) : (s[0] << 8) | s[1];
        else if (dinfo.bytespp == 3) p = ((u32)s[0] << 16) | (s[1] << 8) | s[2];
        else p = dinfo.intel ? s[0] | ((u32)s[1] << 8) | ((u32)s[2] << 16) | ((u32)s[3] << 24)
                             : ((u32)s[0] << 24) | ((u32)s[1] << 16) | (s[2] << 8) | s[3];
        for (c = 0; c < 3; c++) {
            int v = 0, nb = dinfo.nbits[c];
            for (i = 0; i < nb; i++)
                if (p & (1UL << dinfo.bitpos[c][i]))
                    v |= 0x80 >> i;
            if (nb && nb < 8)
                v |= v >> nb;               /* replicate into low bits */
            rgb[x * 3 + c] = (u8)v;
        }
    }
}

static int save_img(VWIN *w, int dithered, const char *path);

/* a save waiting for the answer to "Replace it?", one per question */
typedef struct { VWIN *w; int dithered; char path[256]; } SAVEQ;

static void save_answer(int b, void *ctx)
{
    SAVEQ *q = ctx;
    VWIN *w = q->w;
    if (b == 1 && w->kind == K_IMAGE && w->img.im.px && !win_busy(w))
    {
        int e = save_img(w, q->dithered, q->path);
        if (e && e != E_CANCEL)
            alert_rs(S_AL_SAVEFAIL, fv_errstr(e));
    }
    free(q);
}

void win_save_img(VWIN *w, int dithered)
{
    char path[256], name[256], *d;

    if (w->kind != K_IMAGE || !w->img.im.px || win_busy(w))
        return;
    strcpy(path, w->path);
    d = (char *)base_name(path);
    *d = 0;
    /* the picture's name with .IMG: long where the drive takes it */
    if (!fv_make_name(name, sizeof name, path, w->path, "IMG", 0))
        name[0] = 0;
    strcat(path, "*.IMG");
    if (!file_select(path, name, rs(dithered ? S_F_SAVEDITH : S_F_SAVEORIG)))
        return;
    d = strrchr(path, '\\');
    if (d) d[1] = 0;
    if (!name[0] || !fv_join(path, sizeof path, path, name))
        return;
    if (Fattrib(path, 0, 0) >= 0) {       /* asked in a window: later */
        SAVEQ *q = calloc(1, sizeof *q);
        if (!q)
            return;
        q->w = w;
        q->dithered = dithered;
        strcpy(q->path, path);
        alert_ask(2, save_answer, q, w, S_AL_EXISTS);
        return;
    }
    {
        int e = save_img(w, dithered, path);
        if (e && e != E_CANCEL)
            alert_rs(S_AL_SAVEFAIL, fv_errstr(e));
    }
}

static int save_img(VWIN *w, int dithered, const char *path)
{
    PROG pg;
    int e;

    if (!win_begin_op(w, ST_SAVING, rs(S_PR_SAVING), &pg))
        return E_NOMEM;
    if (!dithered)
        e = img_save(path, &w->img.im, &prefs, &pg);
    else if (dinfo.truecolor)
        e = img_save_rgbrows(path, w->img.dw, w->img.dh, tc_getrow, w, &pg);
    else if (dinfo.chunky) {
        /* bytes per pixel -> standard planes for the IMG writer */
        long wdw = w->disp.fd_wdwidth, h = w->disp.fd_h, y, psize;
        u16 *std = malloc(wdw * 2 * scr_planes * h);
        e = E_NOMEM;
        if (std) {
            for (y = 0; y < h; y++) {
                u16 *dst = std_row(std, y, h, wdw, scr_planes, &psize);
                chunky_to_planes((const u8 *)w->disp.fd_addr + y * wdw * 16L, wdw * 16,
                                 scr_planes, dst, psize, wdw);
            }
            e = img_save_planes(path, std, w->img.dw, h, wdw, scr_planes,
                                w->haspal ? w->pal : dinfo.sysrgb, &prefs, &pg);
            free(std);
        }
    } else {
        long wdw = w->disp.fd_wdwidth, h = w->disp.fd_h, y, psize;
        u16 *std = malloc(wdw * 2 * scr_planes * h);
        e = E_NOMEM;
        if (std) {
            for (y = 0; y < h; y += STD_BAND) {
                MFDB s, t;
                int rows = (int)(h - y > STD_BAND ? STD_BAND : h - y);
                s = w->disp;
                s.fd_addr = (u8 *)w->disp.fd_addr + y * wdw * 2 * scr_planes;
                s.fd_h = rows;
                s.fd_stand = 0;
                t = s;
                t.fd_addr = std_row(std, y, h, wdw, scr_planes, &psize);
                t.fd_stand = 1;
                vr_trnfm(vdih, &s, &t);
            }
            e = img_save_planes(path, std, w->img.dw, h, wdw, scr_planes,
                                w->haspal ? w->pal : dinfo.sysrgb, &prefs, &pg);
            free(std);
        }
    }
    win_end_op(w);
    desk_changed(path);                   /* the desktop shows the file */
    return e;
}

/* Save as IMG to a name a script gave: 0, or the error */
int win_save_img_to(VWIN *w, int dithered, const char *path)
{
    if (w->kind != K_IMAGE || !w->img.im.px || win_busy(w))
        return E_FORMAT;
    return save_img(w, dithered, path);
}

/* the shared palette, when there is one ready: its entries, else 0 */
int win_shared_palette(u8 *pal)
{
    int n = scr_planes >= 8 ? 256 : 1 << scr_planes;
    if (!share_pal || !share_ok || !share_possible())
        return 0;
    memcpy(pal, share_rgb, n * 3);
    return n;
}

int win_share_possible(void) { return share_possible(); }
int win_share_busy(void) { return share_job != 0; }
