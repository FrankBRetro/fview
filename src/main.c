/*
 * main.c - fview: application start-up, menus, event loop, drag & drop.
 *
 * fview starts with its menu bar and an iconified main window that
 * accepts dropped files (AP_DRAGDROP), VA_START from desktops and file
 * names on the command line. Each file opens in its own window.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <osbind.h>
#include <mintbind.h>
#include <mint/cookie.h>
#include "gemui.h"
#include "fvrsc.h"

#ifndef VA_START
#define VA_START      0x4711
#define AV_STARTED    0x4738
#define AV_PROTOKOLL  0x4700
#define VA_PROTOSTATUS 0x4701
#endif
#ifndef WM_UNICONIFY
#define WM_UNICONIFY  35
#define WM_ALLICONIFY 36
#endif
#ifndef WF_UNICONIFY
#define WF_UNICONIFY  27
#endif
#define DD_OK    0
#define DD_NAK   1
#define DD_EXT   2

/* stb_image and the PDF interpreter want more than mintlib's default */
long _stksize = 64 * 1024L;

int  vdih, ap_id;
int  scr_w, scr_h, scr_planes, pix_w_um, pix_h_um;
int  cell_w, cell_h;
GRECT desk;
PREFS prefs;
DISPINFO dinfo;
int  quitting;
FONTSET scrfonts;
int  aes_iconify;
int  aes_3d;
int  aes_xbutton;
int  aes_magic;
int  screen_interleaved;

static OBJECT *menu;
static int scr_sysfonts;
static void main_to_icon(VWIN *w);
static VWIN *mainw;
static int bee_on;
static char last_dir[256];

/* --------------------------------------------------------------- utils */

long now_ms(void)
{
    return (long)(clock() * 1000L / CLOCKS_PER_SEC);
}

int file_select(char *path, char *name, const char *title)
{
    short btn = 0, ok;
    if (_AESversion >= 0x0140)
        ok = fsel_exinput(path, name, &btn, title);
    else
        ok = fsel_input(path, name, &btn);
    return ok && btn;
}

/* --------------------------------------------------------- the display */

/* The pens a picture's palette may not take. Whatever the settings, the
 * GEM desktop and menus stay readable. With *Keep menu pens* on, pens 0
 * and 1 (white and black: the menu bar, window frames and text) are never
 * redefined, nor are 8 and 9 (the greys 3D objects are drawn with) on
 * 16+ colour screens. With it off a picture may use them too, but the
 * ditherer gives them its lightest and darkest colours (and the nearest
 * greys), adding white and black if it has no contrast (ui_pix).
 * Keep GEM colours keeps the first 16 pens on 256 colour screens.     */
void disp_reserved_for(DISPINFO *d, int palmode)
{
    int i, n = d->truecolor ? 0 : (scr_planes >= 8 ? 256 : 1 << scr_planes);
    memset(d->reserved, 0, sizeof d->reserved);
    d->palmode = palmode;
    d->ui_n = 0;
    for (i = 0; i < n; i++) {
#ifdef PCGEM
        int pix = pal_pen2pix(i);       /* the driver's own order, as probed */
#else
        int pix = vdi2pix(i, scr_planes);
#endif
        int ui = i < 2 || (aes_3d && n >= 16 && (i == 8 || i == 9));
        if (d->fixed_palette || palmode == PAL_SYSTEM)
            d->reserved[pix] = 1;
        else if (prefs.keep_sys && n >= 256 && i < 16)
            d->reserved[pix] = 1;
        else if (ui && prefs.ui_pens)
            d->reserved[pix] = 1;
        else if (ui)
            d->ui_pix[i < 2 ? i : i - 6] = pix;
    }
    if (!d->fixed_palette && palmode != PAL_SYSTEM && !prefs.ui_pens &&
        !(prefs.keep_sys && n >= 256))
        d->ui_n = (aes_3d && n >= 16) ? 4 : (n >= 2 ? 2 : 0);
}

void disp_setup_reserved(void)
{
    disp_reserved_for(&dinfo, prefs.palmode);
    pal_restore();
    pal_invalidate();
}

/* temporary files: $TMPDIR / $TEMP / $TMP, else where FView started */
static char start_dir[256];

const char *fv_temp_dir(void)
{
    static char t[256];
    const char *e = getenv("TMPDIR");
    size_t n;
    if (!e || !*e) e = getenv("TEMP");
    if (!e || !*e) e = getenv("TMP");
    if (e && *e && strlen(e) < 240) {
        strcpy(t, e);
        for (n = 0; t[n]; n++)
            if (t[n] == '/') t[n] = '\\';
        if (t[1] != ':' && t[0] == '\\') {    /* "\tmp": on the boot drive */
            memmove(t + 2, t, strlen(t) + 1);
            t[0] = 'U';                        /* MiNT's root, all drives */
            t[1] = ':';
        }
    } else {
        if (!start_dir[0]) {
            start_dir[0] = Dgetdrv() + 'A';
            start_dir[1] = ':';
            Dgetpath(start_dir + 2, 0);
        }
        strcpy(t, start_dir);
    }
    n = strlen(t);
    if (n && t[n - 1] != '\\')
        strcat(t, "\\");
    return t;
}


/* ------------------------------------------------------- format probe */

/* Measure the screen format instead of trusting the driver's description:
 * draw n pixels on a one pixel high strip at the top left of the screen
 * (saved first and put back), copy it into memory and look at the bits.
 * mode 0: pixel i is VDI pen i. mode 1: pen 1 is set to rgb[i] for
 * pixel i (true colour). raw gets the device-format strip; vals (palette
 * screens) the pixel value of each pixel after vr_trnfm.                */
static int probe_strip(int n, int mode, const short (*rgb)[3], u8 *raw, int *vals)
{
    MFDB scr, sv, rd, st;
    short pxy[8], r4[4], keep[3];
    int w16 = (n + 15) & ~15, wdw = w16 / 16, i, p;
    long bytes = (long)wdw * 2 * scr_planes;
    u8 *bsv = calloc(1, bytes), *brd = calloc(1, bytes), *bst = calloc(1, bytes);
    if (!bsv || !brd || !bst || w16 > scr_w) {
        free(bsv); free(brd); free(bst);
        return 0;
    }
    memset(&scr, 0, sizeof scr);
    memset(&sv, 0, sizeof sv);
    sv.fd_addr = bsv; sv.fd_w = (short)w16; sv.fd_h = 1;
    sv.fd_wdwidth = (short)wdw; sv.fd_stand = 0; sv.fd_nplanes = (short)scr_planes;
    rd = sv; rd.fd_addr = brd;
    pxy[0] = 0; pxy[1] = 0; pxy[2] = (short)(w16 - 1); pxy[3] = 0;
    pxy[4] = 0; pxy[5] = 0; pxy[6] = (short)(w16 - 1); pxy[7] = 0;

    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0);
    vs_clip(vdih, 0, pxy);
    vro_cpyfm(vdih, S_ONLY, pxy, &scr, &sv);            /* save */
    vswr_mode(vdih, MD_REPLACE);
    vsf_interior(vdih, 1);
    vsf_perimeter(vdih, 0);
    if (mode == 1)
        vq_color(vdih, 1, 0, keep);
    for (i = 0; i < w16; i++) {
        if (mode == 1)
            vs_color(vdih, 1, (short *)rgb[i < n ? i : 0]);
        vsf_color(vdih, mode == 1 ? 1 : (i < n ? i : 0));
        r4[0] = r4[2] = (short)i;
        r4[1] = r4[3] = 0;
        vr_recfl(vdih, r4);
    }
    vro_cpyfm(vdih, S_ONLY, pxy, &scr, &rd);            /* read back */
    vro_cpyfm(vdih, S_ONLY, pxy, &sv, &scr);            /* restore */
    if (mode == 1)
        vs_color(vdih, 1, keep);
    vsf_color(vdih, 1);
    graf_mouse(M_ON, 0);
    wind_update(END_UPDATE);

    memcpy(raw, brd, bytes);
    if (vals) {
        st = rd;
        st.fd_addr = bst;
        st.fd_stand = 1;
        vr_trnfm(vdih, &rd, &st);
        for (i = 0; i < n; i++) {
            int v = 0;
            for (p = 0; p < scr_planes; p++)
                if (((u16 *)bst)[p * wdw + (i >> 4)] & (0x8000 >> (i & 15)))
                    v |= 1 << p;
            vals[i] = v;
        }
    }
    free(bsv); free(brd); free(bst);
    return 1;
}

static int all_distinct(const int *v, int n)
{
    static u8 seen[256];
    int i;
    memset(seen, 0, sizeof seen);
    for (i = 0; i < n; i++) {
        if (v[i] < 0 || v[i] > 255 || seen[v[i]])
            return 0;
        seen[v[i]] = 1;
    }
    return 1;
}

/* a channel mask: contiguous run of bits -> MSB-first bit list */
static int mask_bits(u32 m, int *pos)
{
    int hi = -1, lo = -1, b, n = 0;
    for (b = 31; b >= 0; b--)
        if (m & (1UL << b)) {
            if (hi < 0) hi = b;
            lo = b;
        }
    if (hi < 0)
        return 0;
    for (b = hi; b >= lo; b--) {
        if (!(m & (1UL << b)))
            return 0;                   /* not contiguous */
        if (n < 16)
            pos[n++] = b;
    }
    return n;
}

static void probe_palette(int pal_known_interleaved)
{
    static u8 raw[256 * 2 * 8 / 16 * 2];
    static int vals[256], rb[256];
    int n = scr_planes >= 8 ? 256 : 1 << scr_planes, i, *map = 0;
#ifdef PCGEM
    /* PC GEM's VDI doesn't draw into memory: each pen goes on the top-left
     * pixel of the screen and is read back, then that pixel is put back */
    {
        short r4[4] = { 0, 0, 0, 0 }, pel = 0, idx = 0, was;
        (void)raw; (void)rb; (void)pal_known_interleaved;
        if (scr_planes < 2 || scr_planes > 8)
            return;
        wind_update(BEG_UPDATE);
        graf_mouse(M_OFF, NULL);
        vs_clip(vdih, 0, NULL);
        v_get_pixel(vdih, 0, 0, &pel, &idx);
        was = idx;
        vswr_mode(vdih, MD_REPLACE);
        vsf_interior(vdih, FIS_SOLID);
        vsf_perimeter(vdih, 0);
        for (i = 0; i < n; i++) {
            vsf_color(vdih, i);
            vr_recfl(vdih, r4);
            pel = idx = 0;
            v_get_pixel(vdih, 0, 0, &pel, &idx);
            vals[i] = pel & 0xFF;
        }
        vsf_color(vdih, was);
        vr_recfl(vdih, r4);
        vsf_color(vdih, 1);
        graf_mouse(M_ON, NULL);
        wind_update(END_UPDATE);
    }
#else
    if (scr_planes < 2 || scr_planes > 8 || !probe_strip(n, 0, 0, raw, vals))
        return;
#endif
#ifdef PCGEM
    (void)pal_known_interleaved;    /* PC GEM: always standard planes and vr_trnfm */
    if (0) {
#else
    if (scr_planes == 8 && !pal_known_interleaved) {
#endif
        for (i = 0; i < n; i++)
            rb[i] = raw[i];
        if (all_distinct(rb, n)) {
            dinfo.chunky = 1;           /* one byte per pixel */
            map = rb;
        }
    }
    if (!map && all_distinct(vals, n))
        map = vals;
#ifdef PCGEM
    if (!map) {                 /* read off the screen: trust it unless every pen looked the same */
        for (i = 1; i < n && vals[i] == vals[0]; i++) ;
        dbg("palette probe: pens not all distinct%s", i < n ? ", used anyway" : ", all the same: not used");
        if (i < n)
            map = vals;
    }
#endif
    dbg("palette probe: chunky %d, pen 0 -> %d, 1 -> %d, 2 -> %d, 15 -> %d, 255 -> %d",
        dinfo.chunky, map ? map[0] : -1, map ? map[1] : -1, map ? map[2] : -1,
        map && n > 15 ? map[15] : -1, map && n > 255 ? map[255] : -1);
    if (!map)
        return;
    memset(dinfo.sysrgb, 0, sizeof dinfo.sysrgb);
    for (i = 0; i < n; i++) {
        short rgb[3];
        pal_set_pen2pix(i, map[i]);
        vq_color(vdih, i, 1, rgb);
        dinfo.sysrgb[map[i] * 3]     = (u8)(rgb[0] * 255L / 1000);
        dinfo.sysrgb[map[i] * 3 + 1] = (u8)(rgb[1] * 255L / 1000);
        dinfo.sysrgb[map[i] * 3 + 2] = (u8)(rgb[2] * 255L / 1000);
    }
}

static void probe_truecolor(void)
{
    static const short col[4][3] = { {1000,0,0}, {0,1000,0}, {0,0,1000}, {0,0,0} };
    static u8 raw[16 * 4];
    u32 v[4], m[3];
    int i, k, bpp = dinfo.bytespp, swap, nb[3], pos[3][16];
    if (bpp < 2 || bpp > 4 || !probe_strip(4, 1, col, raw, 0))
        return;
    for (swap = 0; swap < 2; swap++) {
        int ok = 1;
        if (swap && bpp != 2)
            break;
        for (i = 0; i < 4; i++) {
            const u8 *s = raw + i * bpp;
            u32 p = 0;
            for (k = 0; k < bpp; k++)
                p = (p << 8) | s[swap ? bpp - 1 - k : k];
            v[i] = p;
        }
        for (i = 0; i < 3; i++) {
            m[i] = v[i] & ~v[3];
            nb[i] = mask_bits(m[i], pos[i]);
            if (!nb[i]) ok = 0;
        }
        if (ok && ((m[0] & m[1]) || (m[0] & m[2]) || (m[1] & m[2])))
            ok = 0;
        dbg("true colour probe%s: red %lx green %lx blue %lx black %lx -> %s",
            swap ? " (bytes swapped)" : "", v[0], v[1], v[2], v[3], ok ? "ok" : "no");
        if (ok) {
            for (i = 0; i < 3; i++) {
                dinfo.nbits[i] = nb[i];
                for (k = 0; k < nb[i]; k++)
                    dinfo.bitpos[i][k] = pos[i][k];
            }
            dinfo.intel = swap;
            return;
        }
    }
}

static void disp_init(void)
{
    short out[57], scr[272];
    long edDI = 0;
    int i, n;

    memset(&dinfo, 0, sizeof dinfo);
    dinfo.pix_w = pix_w_um > 0 ? pix_w_um : 278;
    dinfo.pix_h = pix_h_um > 0 ? pix_h_um : 278;
    vq_extnd(vdih, 1, out);
    scr_planes = out[4];
    dinfo.planes = scr_planes;
    dinfo.truecolor = scr_planes > 8;
    dinfo.fixed_palette = scr_planes == 1 || !out[5];   /* no colour table */

    memset(scr, 0, sizeof scr);
    if (Getcookie(C_EdDI, &edDI) == C_FOUND)
        vq_scrninfo(vdih, scr);

    if (dinfo.truecolor) {
        int c;
        dinfo.fixed_palette = 1;
        if (edDI && scr[0] == 2 && scr[8] > 0) {
            dinfo.bytespp = scr_planes == 15 ? 2 : (scr_planes + 7) / 8;
            for (c = 0; c < 3; c++) {
                int nb = scr[8 + c], k;
                if (nb > 16) nb = 16;
                dinfo.nbits[c] = nb;
                /* the table lists bit numbers from the least significant
                   intensity bit up; we keep them most significant first */
                for (k = 0; k < nb; k++)
                    dinfo.bitpos[c][k] = scr[16 + c * 16 + (nb - 1 - k)];
            }
            dinfo.intel = (scr[14] & 0x80) != 0;   /* bit 7: bytes swapped */
        } else {
            /* Falcon style defaults */
            if (scr_planes == 16 || scr_planes == 15) {
                dinfo.bytespp = 2;
                dinfo.nbits[0] = 5; dinfo.nbits[1] = scr_planes == 16 ? 6 : 5; dinfo.nbits[2] = 5;
                for (i = 0; i < 5; i++) {
                    dinfo.bitpos[0][i] = (scr_planes == 16 ? 15 : 14) - i;
                    dinfo.bitpos[2][i] = 4 - i;
                }
                for (i = 0; i < dinfo.nbits[1]; i++)
                    dinfo.bitpos[1][i] = (scr_planes == 16 ? 10 : 9) - i;
            } else {
                dinfo.bytespp = scr_planes == 24 ? 3 : 4;
                for (c = 0; c < 3; c++) {
                    dinfo.nbits[c] = 8;
                    for (i = 0; i < 8; i++)
                        dinfo.bitpos[c][i] = 23 - c * 8 - i;
                }
            }
        }
    }

    /* ST-style interleaved bitplanes, the layout fview can check and,
       if need be, write to directly */
#ifdef PCGEM
    /* PC GEM: the screen is the VDI's alone (no Logbase), and its device
       format isn't the ST's: every copy goes through vro_cpyfm */
    screen_interleaved = 0;
#else
    screen_interleaved = !dinfo.truecolor && (!edDI || scr[0] == 0);
#endif
    pal_init();
    /* current palette by pixel value */
    n = dinfo.truecolor ? 0 : (scr_planes >= 8 ? 256 : 1 << scr_planes);
    for (i = 0; i < n; i++) {
        short rgb[3];
        int pix = vdi2pix(i, scr_planes);
        if (edDI && scr[1] == 1 && scr[16 + i] >= 0 && scr[16 + i] < 256) {
            pix = scr[16 + i];            /* EdDI: VDI index -> pixel value */
            pal_set_pen2pix(i, pix);
        }
        vq_color(vdih, i, 1, rgb);
        dinfo.sysrgb[pix * 3]     = (u8)(rgb[0] * 255L / 1000);
        dinfo.sysrgb[pix * 3 + 1] = (u8)(rgb[1] * 255L / 1000);
        dinfo.sysrgb[pix * 3 + 2] = (u8)(rgb[2] * 255L / 1000);
    }
    dbg("screen: EdDI %d format %d clut %d bits %d flags %x, bytes/pixel %d, intel %d,"
        " red %d bits from %d, green %d from %d, blue %d from %d", edDI ? 1 : 0, scr[0], scr[1],
        scr[2], scr[14], dinfo.bytespp, dinfo.intel, dinfo.nbits[0], dinfo.bitpos[0][0],
        dinfo.nbits[1], dinfo.bitpos[1][0], dinfo.nbits[2], dinfo.bitpos[2][0]);
    /* check against what the screen really does */
    if (dinfo.truecolor)
        probe_truecolor();
    else
        probe_palette(screen_interleaved && edDI && scr[0] == 0);
    if (dinfo.truecolor)
        dbg("screen after probe: intel %d, red %d bits from %d, green %d from %d, blue %d from %d",
            dinfo.intel, dinfo.nbits[0], dinfo.bitpos[0][0], dinfo.nbits[1], dinfo.bitpos[1][0],
            dinfo.nbits[2], dinfo.bitpos[2][0]);
    disp_setup_reserved();
}

/* ------------------------------------------------------------- pointer */

/* The busy bee is shown only while the mouse is over one of fview's own
 * windows that is busy (never over other programs, and the arrow comes
 * back over the Cancel button). We only ever reset what we set.        */
void update_pointer(void)
{
    short mx, my, mb, ks;
    int want = 0;
    VWIN *w;
    graf_mkstate(&mx, &my, &mb, &ks);
    w = win_find(wind_find(mx, my));
    if (w && win_busy(w) && !w->iconified && !win_over_cancel(w, mx, my)) {
        GRECT wk;
        wind_get_grect(w->handle, WF_WORKXYWH, &wk);
        want = mx >= wk.g_x && my >= wk.g_y &&
               mx < wk.g_x + wk.g_w && my < wk.g_y + wk.g_h;
    }
    if (mb)                       /* don't change shape while dragging */
        return;
    if (want && !bee_on) {
        graf_mouse(BUSYBEE, 0);
        bee_on = 1;
    } else if (!want && bee_on) {
        graf_mouse(ARROW, 0);
        bee_on = 0;
    }
}

/* ---------------------------------------------------------------- menu */

static VWIN *cur_win(void)
{
    VWIN *w = win_top();
    if (w && w->kind != K_MAIN)
        return w;
    return 0;
}

void menu_update(void)
{
    VWIN *w = cur_win();
    int img = w && w->kind == K_IMAGE && w->disp.fd_addr && !win_busy(w);
    int pdf = w && w->kind == K_PDF && w->npages && !win_busy(w);
    int any = w && !win_busy(w) && w->state != ST_ERROR;
    if (!menu)
        return;
    menu_ienable(menu, MI_CLOSE, w != 0);
    menu_ienable(menu, MI_SAVEORIG, img);
    menu_ienable(menu, MI_SAVEDITH, img);
    menu_ienable(menu, MI_PRINT, any);
    menu_ienable(menu, MI_REAL, img || pdf);
    menu_ienable(menu, MI_FIT, img || pdf);
    menu_ienable(menu, MI_ZOOMIN, pdf);
    menu_ienable(menu, MI_ZOOMOUT, pdf);
    menu_icheck(menu, MI_REAL, (img && w->zoom == ZOOM_REAL) || (pdf && w->pdfzoom == 100));
    menu_icheck(menu, MI_FIT, (img && w->zoom == ZOOM_FIT) || (pdf && w->pdfzoom == 0));
    menu_ienable(menu, MI_PREVPG, pdf && w->page > 0);
    menu_ienable(menu, MI_NEXTPG, pdf && w->page < w->npages - 1);
    menu_ienable(menu, MI_FIRSTPG, pdf);
    menu_ienable(menu, MI_LASTPG, pdf);
    {
        int tool = win_tool_ok(w);
        menu_ienable(menu, MI_DUP, tool);
        menu_ienable(menu, MI_DITHER, img);
        menu_ienable(menu, MI_REDUCE, tool);
        menu_ienable(menu, MI_RESIZE, tool);
        menu_ienable(menu, MI_COUNT, tool);
        menu_ienable(menu, MI_LOADPAL, tool);
        menu_ienable(menu, MI_SAVEPAL, img);
        {
            /* sharing needs two pictures at least; once on, it can go off */
            int i, npics = 0;
            for (i = 0; i < nwins; i++)
                if (wins[i]->used && wins[i]->kind == K_IMAGE && wins[i]->img.im.px)
                    npics++;
            menu_ienable(menu, MI_SHAREPAL, !dinfo.truecolor && !dinfo.fixed_palette &&
                                            scr_planes > 1 && (share_pal || npics >= 2));
        }
        menu_icheck(menu, MI_SHAREPAL, share_pal);
    }
}

static void about(void)
{
    alert_rs(S_AL_ABOUT, FV_VERSION, FV_CPU,
             rs(!have_mint ? S_AB_TOS : !have_shm ? S_AB_NOSHM :
                !have_worker ? S_AB_NOWORKER :
                prefs.use_workers ? S_AB_WORKERS : S_AB_WKOFF));
}

static void cycle_windows(void)
{
    VWIN *top = win_top();
    int i, start = 0;
    for (i = 0; top && i < nwins; i++)
        if (wins[i] == top)
            start = i + 1;
    for (i = 0; i < nwins; i++) {
        VWIN *w = wins[(start + i) % nwins];
        if (w->used && w->handle > 0 && w != top) {
            wind_set(w->handle, WF_TOP, 0, 0, 0, 0);
            break;
        }
    }
    pal_check_top();
    menu_update();
}

/* The file selector's path and name buffers are 256 bytes each: an AES
   that hands out long names (shel_write 9, 0x0100) can fill them.     */
static void do_open(void)
{
    char path[256], name[256];
    if (!last_dir[0]) {
        last_dir[0] = Dgetdrv() + 'A';
        last_dir[1] = ':';
        Dgetpath(last_dir + 2, 0);
        strcat(last_dir, "\\");
    }
    strcpy(path, last_dir);
    strcat(path, "*.*");
    name[0] = 0;
    if (!file_select(path, name, rs(S_F_OPEN)))
        return;
    {
        char *s = strrchr(path, '\\');
        if (s) s[1] = 0;
        strcpy(last_dir, path);
        if (!fv_join(path, sizeof path, path, name))
            return;                         /* longer than a path can be */
    }
    if (name[0])
        open_file(path);
}

/* Quitting is a two step affair: stop everything here, tear down from
 * the main loop, so a cooperative job or a save/print in progress can
 * unwind first.                                                        */
static void quit(void)
{
    quitting = 1;
    job_kill_all();
}

void fv_quit(void) { quit(); }          /* STREX's QUIT */

static void do_menu(int title, int item)
{
    VWIN *w = cur_win();
    switch (item) {
    case MI_ABOUT:    about(); break;
    case MI_OPEN:     do_open(); break;
    case MI_CLOSE:    if (w) win_close(w); break;
    case MI_SAVEORIG: if (w) win_save_img(w, 0); break;
    case MI_SAVEDITH: if (w) win_save_img(w, 1); break;
    case MI_PRINT:    if (w) print_window(w); break;
    case MI_QUIT:     quit(); break;
    case MI_REAL:     if (w && w->kind == K_PDF) win_pdf_zoom(w, 100);
                      else if (w) win_set_zoom(w, ZOOM_REAL);
                      break;
    case MI_FIT:      if (w && w->kind == K_PDF) win_pdf_zoom(w, 0);
                      else if (w) win_set_zoom(w, ZOOM_FIT);
                      break;
    case MI_ZOOMIN:   if (w) win_pdf_zoom(w, 1); break;
    case MI_ZOOMOUT:  if (w) win_pdf_zoom(w, -1); break;
    case MI_PREVPG:   if (w) win_page(w, w->page - 1); break;
    case MI_NEXTPG:   if (w) win_page(w, w->page + 1); break;
    case MI_FIRSTPG:  if (w) win_page(w, 0); break;
    case MI_LASTPG:   if (w) win_page(w, w->npages - 1); break;
    case MI_CYCLE:    cycle_windows(); break;
    case MI_DUP:      win_duplicate(w); break;
    case MI_DITHER:   if (w && w->kind == K_IMAGE) picdlg_open(w); break;
    case MI_REDUCE:   reduce_dialog(w); break;
    case MI_RESIZE:   resize_dialog(w); break;
    case MI_COUNT:    win_count(w); break;
    case MI_LOADPAL:  win_load_palette(w); break;
    case MI_SAVEPAL:  win_save_palette(w); break;
    case MI_SHAREPAL: win_share_palette(!share_pal); break;
    case MI_PREFS:    prefs_open(); break;
    }
    menu_tnormal(menu, title, 1);
    menu_update();
}

/* ---------------------------------------------------------- open files */

void open_file(const char *path)
{
    VWIN *w;
    if (quitting)
        return;
    w = win_new();
    if (!w) {
        alert_rs(S_AL_TOOMANY);
        return;
    }
    win_load(w, path);
    if (mainw && !mainw->iconified)
        win_redraw_all(mainw);
}

/* "ARGS" format: names separated by spaces, names with spaces in single
 * quotes ('' is a quote). Double quotes are accepted as well.          */
void open_files_from_string(char *s)
{
    char name[256];
    while (*s) {
        int n = 0;
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
            s++;
        if (!*s)
            break;
        if (*s == '\'' || *s == '"') {
            char q = *s++;
            while (*s) {
                if (*s == q) {
                    if (q == '\'' && s[1] == '\'') {
                        if (n < 255) name[n++] = '\'';
                        s += 2;
                        continue;
                    }
                    s++;
                    break;
                }
                if (n < 255) name[n++] = *s;
                s++;
            }
        } else
            while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') {
                if (n < 255) name[n++] = *s;
                s++;
            }
        name[n] = 0;
        if (n)
            open_file(name);
    }
}

/* MultiTOS drag & drop protocol */
static void drag_drop(short *msg)
{
    char pipe[24], ext[32], hdr[256];
    short hlen;
    long fd, size;
    char c;
    int tries;

    strcpy(pipe, "U:\\PIPE\\DRAGDROP.AA");
    pipe[17] = (char)(msg[7] >> 8);
    pipe[18] = (char)(msg[7] & 0xFF);
    fd = Fopen(pipe, 2);
    if (fd < 0)
        return;
    c = DD_OK;
    Fwrite((short)fd, 1, &c);
    memset(ext, 0, sizeof ext);
    memcpy(ext, "ARGS", 4);
    Fwrite((short)fd, 32, ext);

    for (tries = 0; tries < 8; tries++) {
        char type[5];
        if (Fread((short)fd, 2, &hlen) != 2 || hlen < 8)
            break;
        if (hlen > (short)sizeof hdr) {
            /* a pipe cannot seek: read the rest and drop it */
            long left = hlen - (long)sizeof hdr;
            Fread((short)fd, sizeof hdr, hdr);
            while (left > 0) {
                char junk[64];
                long k = left > 64 ? 64 : left;
                if (Fread((short)fd, k, junk) != k)
                    break;
                left -= k;
            }
        } else
            Fread((short)fd, hlen, hdr);
        memcpy(type, hdr, 4);
        type[4] = 0;
        size = ((long)(u8)hdr[4] << 24) | ((long)(u8)hdr[5] << 16) |
               ((u8)hdr[6] << 8) | (u8)hdr[7];
        if (!strcmp(type, "ARGS") && size > 0 && size < 32768L) {
            char *buf = malloc(size + 1);
            if (!buf) {
                c = DD_NAK;
                Fwrite((short)fd, 1, &c);
                break;
            }
            c = DD_OK;
            Fwrite((short)fd, 1, &c);
            size = Fread((short)fd, size, buf);
            Fclose((short)fd);
            if (size > 0) {
                buf[size] = 0;
                open_files_from_string(buf);
            }
            free(buf);
            return;
        }
        c = DD_EXT;                   /* ask for another type */
        Fwrite((short)fd, 1, &c);
    }
    Fclose((short)fd);
}

static void va_start_msg(short *msg)
{
    char *args = *(char **)&msg[3];
    short reply[8];
    if (args) {
        char copy[1024];
        strncpy(copy, args, sizeof copy - 1);
        copy[sizeof copy - 1] = 0;
        open_files_from_string(copy);
    }
    memset(reply, 0, sizeof reply);
    reply[0] = AV_STARTED;
    reply[1] = ap_id;
    reply[3] = msg[3];
    reply[4] = msg[4];
    appl_write(msg[1], 16, reply);
}

/* AV desktops report files dragged onto one of our windows with
   VA_DRAGACCWIND (msg[3] window, msg[6]/[7] the names)              */
static void drag_acc_wind(short *msg)
{
    char *args = *(char **)&msg[6];
    char copy[1024];
    if (!args)
        return;
    strncpy(copy, args, sizeof copy - 1);
    copy[sizeof copy - 1] = 0;
    dbg("VA_DRAGACCWIND window %d: '%s'", msg[3], copy);
    open_files_from_string(copy);
}

static void av_hello(void)
{
    char *srv = getenv("AVSERVER");
    static char myname[9] = "FVIEW   ";
    short msg[8], id;
    char name[9];
    if (!srv)
        return;
    memset(name, ' ', 8);
    name[8] = 0;
    memcpy(name, srv, strlen(srv) > 8 ? 8 : strlen(srv));
    id = appl_find(name);
    if (id < 0)
        return;
    memset(msg, 0, sizeof msg);
    msg[0] = AV_PROTOKOLL;
    msg[1] = ap_id;
    msg[3] = 0x0012;              /* VA_START, quoted names */
    *(char **)&msg[6] = myname;
    appl_write(id, 16, msg);
}

/* ------------------------------------------------------------ messages */

static int in_coop;

void gui_dispatch_message(short *msg)
{
    VWIN *w;
    GRECT *r = (GRECT *)&msg[4];

#ifndef PCGEM
    /* STREX first (msg[3] isn't a window); while a cooperative job runs,
       its commands wait for the main loop */
    if (fv_rexx_message(msg, in_coop))
        return;
#endif
    if (wd_message(msg))                   /* alerts, Reduce, Resize */
        return;
    w = win_find(msg[3]);

    if (msg[0] >= WM_REDRAW && msg[0] <= 40 && prefs_handle(msg[3])) {
        switch (msg[0]) {
        case WM_REDRAW: prefs_redraw(r); break;
        case WM_TOPPED: prefs_top(); break;
        case WM_CLOSED: prefs_close(); break;
        case WM_MOVED:  prefs_moved(r); break;
        case WM_BOTTOMED: wind_set(msg[3], WF_BOTTOM, 0, 0, 0, 0); break;
        }
        return;
    }
    if (msg[0] >= WM_REDRAW && msg[0] <= 40 && picdlg_handle(msg[3])) {
        switch (msg[0]) {
        case WM_REDRAW: picdlg_redraw(r); break;
        case WM_TOPPED: picdlg_top(); break;
        case WM_CLOSED: picdlg_close(); break;
        case WM_MOVED:  picdlg_moved(r); break;
        case WM_BOTTOMED: wind_set(msg[3], WF_BOTTOM, 0, 0, 0, 0); break;
        }
        return;
    }
    switch (msg[0]) {
    case MN_SELECTED:
        do_menu(msg[3], msg[4]);
        return;
    case AP_TERM:
        quit();
        return;
    case AP_DRAGDROP:
        drag_drop(msg);
        return;
    case VA_START:
        va_start_msg(msg);
        return;
    case 0x4725:                    /* VA_DRAGACCWIND */
        drag_acc_wind(msg);
        return;
    }
    if (!w) {
        VWIN *dw = win_find_dlg(msg[3]);       /* a progress dialog */
        if (!dw)
            return;
        switch (msg[0]) {
        case WM_REDRAW: win_dlg_redraw(dw, r); break;
        case WM_TOPPED: wind_set(msg[3], WF_TOP, 0, 0, 0, 0); break;
        case WM_MOVED:  wind_set_grect(msg[3], WF_CURRXYWH, r); break;
        case WM_CLOSED: if (dw->job) job_cancel(dw->job); break;
        case WM_BOTTOMED: wind_set(msg[3], WF_BOTTOM, 0, 0, 0, 0); break;
        }
        return;
    }
    switch (msg[0]) {
    case WM_REDRAW:
        win_redraw(w, r);
        break;
    case WM_TOPPED:
        wind_set(w->handle, WF_TOP, 0, 0, 0, 0);
        pal_check_top();
        menu_update();
        break;
    case WM_ONTOP:
    case WM_UNTOPPED:
        pal_check_top();
        menu_update();
        break;
    case WM_CLOSED:
        if (w->kind == K_MAIN) {
            /* closing the main window turns it back into the icon;
               File > Quit ends fview */
            if (!w->iconified)
                main_to_icon(w);
            else
                quit();
        } else
            win_close(w);
        menu_update();
        break;
    case WM_FULLED:
        if (w->kind != K_MAIN && !w->iconified) win_fulled(w);
        break;
    case WM_ARROWED:
        if (!w->iconified) win_arrow(w, msg[4]);
        break;
    case WM_HSLID:
        if (!w->iconified) win_hslide(w, msg[4]);
        break;
    case WM_VSLID:
        if (!w->iconified) win_vslide(w, msg[4]);
        break;
    case WM_SIZED:
        if (w->kind != K_MAIN && !w->iconified) win_sized(w, r);
        break;
    case WM_MOVED:
        win_moved(w, r);
        break;
    case WM_ICONIFY:
    case WM_ALLICONIFY:
        win_iconify(w, r);
        break;
    case WM_UNICONIFY:
        win_uniconify(w, r);
        break;
    case WM_BOTTOMED:
        wind_set(w->handle, WF_BOTTOM, 0, 0, 0, 0);
        pal_check_top();
        break;
    }
}

/* ---------------------------------------------------------- keyboard */

void gui_handle_key(int ks, int key)
{
    VWIN *w = cur_win();
    int scan = (key >> 8) & 0xFF, asc = key & 0xFF;
    int ctrl = ks & K_CTRL, shift = ks & (K_LSHIFT | K_RSHIFT);

    if (wd_key(ks, key))                   /* a dialog window on top */
        return;
    if (ctrl) {
        switch (asc | 0x40) {
        case 'O': do_open(); return;
        case 'U': if (w) win_close(w); menu_update(); return;
        case 'Q': quit(); return;
        case 'S': if (w) win_save_img(w, shift ? 1 : 0); return;
        case 'D': win_duplicate(w); return;
        case 'T': if (w && w->kind == K_IMAGE) picdlg_open(w); return;
        case 'K': reduce_dialog(w); return;
        case 'R': resize_dialog(w); return;
        case 'I': win_count(w); return;
        case 'L': if (shift) win_save_palette(w); else win_load_palette(w); return;
        case 'G': if (!dinfo.truecolor && !dinfo.fixed_palette && scr_planes > 1)
                      win_share_palette(!share_pal);
                  return;
        case 'P': if (w) print_window(w); return;
        case 'B': if (w) win_page(w, w->page - 1); menu_update(); return;
        case 'N': if (w) win_page(w, w->page + 1); menu_update(); return;
        case 'W': cycle_windows(); return;
        case 'E': prefs_open(); return;
        }
        if (scan == 0x02 || scan == 0x78) {
            if (w && w->kind == K_PDF) win_pdf_zoom(w, 100);
            else if (w) win_set_zoom(w, ZOOM_REAL);
            menu_update();
            return;
        }
        if (scan == 0x03 || scan == 0x79) {
            if (w && w->kind == K_PDF) win_pdf_zoom(w, 0);
            else if (w) win_set_zoom(w, ZOOM_FIT);
            menu_update();
            return;
        }
    }
    if (scan == 0x62) {                    /* Help */
        about();
        return;
    }
    if (!w || w->iconified || win_busy(w))
        return;
    switch (scan) {
    case 0x48: win_arrow(w, shift ? WA_UPPAGE : WA_UPLINE); break;
    case 0x50: win_arrow(w, shift ? WA_DNPAGE : WA_DNLINE); break;
    case 0x4B: win_arrow(w, shift ? WA_LFPAGE : WA_LFLINE); break;
    case 0x4D: win_arrow(w, shift ? WA_RTPAGE : WA_RTLINE); break;
    case 0x47:                             /* Clr/Home */
        if (w->kind == K_PDF)
            win_page(w, shift ? w->npages - 1 : 0);
        else
            win_scroll_to(w, 0, shift ? w->doch : 0);
        menu_update();
        break;
    default:
        if (asc == ' ')
            win_arrow(w, shift ? WA_UPPAGE : WA_DNPAGE);
        else if (w->kind == K_PDF && (asc == '+' || asc == '-')) {
            win_pdf_zoom(w, asc == '+' ? 1 : -1);    /* main or keypad +/- */
            menu_update();
        }
    }
}

void gui_handle_button(int mx, int my, int mb, int ks, int clicks)
{
    int h = wind_find(mx, my);
    VWIN *w;
    (void)mb; (void)ks;
    if (wd_button(h, mx, my, clicks))
        return;
    if (prefs_handle(h)) {
        prefs_click(mx, my);
        return;
    }
    if (picdlg_handle(h)) {
        picdlg_click(mx, my);
        return;
    }
    w = win_find(h);
    if (w)
        win_click(w, mx, my, clicks);
    else if ((w = win_find_dlg(h)) != 0)
        win_dlg_click(w, mx, my);
}

/* --------------------------------------------------------- event loop */

int gui_coop_poll(void)
{
    short msg[8], mx, my, mb, ks, key, clicks, ev;
    if (in_coop)
        return 0;
    in_coop = 1;
    {
        /* handle everything that is waiting (redraws first of all), not
           just one event, so windows catch up while a file loads      */
        int n = 0;
        do {
            ev = evnt_multi(MU_MESAG | MU_KEYBD | MU_BUTTON | MU_TIMER,
                            0x102, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                            msg, 0L, &mx, &my, &mb, &ks, &key, &clicks);
            if (ev & MU_MESAG)
                gui_dispatch_message(msg);
            if (ev & MU_BUTTON)
                gui_handle_button(mx, my, mb, ks, clicks);
            if (ev & MU_KEYBD)
                gui_handle_key(ks, key);
        } while ((ev & (MU_MESAG | MU_KEYBD | MU_BUTTON)) && ++n < 16 && !quitting);
    }
    job_poll();
    update_pointer();
    pal_check_top();
    in_coop = 0;
    return 0;
}

/* outer rectangle for the main window as an icon: bottom left of the
   desktop, where desktop icons usually live */
static void icon_rect(GRECT *r)
{
    GRECT wk;
    if (aes_iconify) {
        r->g_w = 72;
        r->g_h = 72;
    } else {
        /* our own icon-sized window: room for the 32x32 icon + label */
        wk.g_x = wk.g_y = 0;
        wk.g_w = 72;
        wk.g_h = 44;
        wind_calc_grect(WC_BORDER, NAME | CLOSER | MOVER, &wk, r);
    }
    r->g_x = desk.g_x;
    r->g_y = desk.g_y + desk.g_h - r->g_h;
}

/* Iconify the main window: with the AES when it can, otherwise by
   shrinking it to an icon-sized window that shows the same icon.     */
static void main_to_icon(VWIN *w)
{
    GRECT r;
    icon_rect(&r);
    if (aes_iconify)
        win_iconify(w, &r);
    else
        win_fake_iconify(w, &r);
}

static void open_main_window(void)
{
    mainw = win_new();
    if (!mainw)
        return;
    strcpy(mainw->title, " FView ");
    strcpy(mainw->path, "fview");
    if (!win_open(mainw, K_MAIN))
        return;
    if (prefs.start_iconified)
        main_to_icon(mainw);
    else
        win_post_redraw(mainw);
}

/* appl_getinfo is there: AES 4.0 and later, MagiC, or ?AGI (WINX etc.) */
static int have_agi(void)
{
    return _AESversion >= 0x0400 || aes_magic || appl_find("?AGI") >= 0;
}

/* MagiC 3+ (and XaAES) draw check boxes and round radio buttons for
   G_BUTTONs with WHITEBAK: appl_getinfo(13), fourth word, bit 2       */
static int detect_xbutton(void)
{
    short o1 = 0, o2 = 0, o3 = 0, o4 = 0;
    return have_agi() && appl_getinfo(13, &o1, &o2, &o3, &o4) && (o4 & 4);
}

/* 3D objects: AES 3.40 (TOS 4) and later, or whatever appl_getinfo says */
static int detect_3d(void)
{
    short o1 = 0, o2 = 0, o3 = 0, o4 = 0;
    if (have_agi() && appl_getinfo(13, &o1, &o2, &o3, &o4))
        return o1 != 0;
    return _AESversion >= 0x0340;
}

static int detect_iconify(void)
{
    short o1 = 0, o2 = 0, o3 = 0, o4 = 0;
    /* AES 4.1 (MultiTOS) and later always have WF_ICONIFY, whatever
       appl_getinfo says */
    if (_AESversion >= 0x0410)
        return 1;
    if (!have_agi())
        return 0;
    if (!appl_getinfo(11, &o1, &o2, &o3, &o4))
        return 0;
    return (o1 & 0x80) != 0;
}

int main(int argc, char **argv)
{
    short work_in[11], work_out[57], d = 0;
    int i;

    ap_id = appl_init();
    if (ap_id < 0)
        return 1;
    {
        short cw, ch, bw, bh, h;
        h = graf_handle(&cw, &ch, &bw, &bh);
        cell_w = cw;
        cell_h = ch;
        for (i = 0; i < 10; i++) work_in[i] = 1;
        work_in[10] = 2;
        v_opnvwk(work_in, &h, work_out);
        vdih = h;
        scr_sysfonts = work_out[10];
    }
    (void)d;
    if (vdih <= 0) {
        form_alert(1, "[3][fview: no VDI workstation.][ Quit ]");
        appl_exit();
        return 1;
    }
    scr_w = work_out[0] + 1;
    scr_h = work_out[1] + 1;
    pix_w_um = work_out[3];
    pix_h_um = work_out[4];
    wind_get_grect(0, WF_WORKXYWH, &desk);

    prefs_load(&prefs);
    job_init_system();      /* first: it opens the log disp_init writes to */
    disp_init();
    fonts_load(&scrfonts, vdih, scr_sysfonts);   /* GDOS fonts, if any */
    {
        long v;
        aes_magic = Getcookie(0x4D616758L /* MagX */, &v) == C_FOUND;
    }
    aes_iconify = detect_iconify();
    aes_3d = detect_3d();
    aes_xbutton = detect_xbutton();
    if (!rsc_open("FVIEW", prefs.lang)) {
        form_alert(1, "[3][FVIEW.RSC is missing.|Copy it next to FVIEW.PRG.][ Quit ]");
        v_clsvwk(vdih);
        appl_exit();
        return 1;
    }
    wd_alert_tree = T_ALERT;
    wd_app_title = " FView ";
    for (i = 0; i < 8; i++)                   /* error texts, translated */
        fv_err_text[i] = rs(S_E_OK + i);
    disp_setup_reserved();                    /* again: 3D greys are kept */
    fv_temp_dir();                            /* note the start folder now */
    dbg("MagiC %d, check buttons %d", aes_magic, aes_xbutton);
    dbg("AES %04x apps %d iconify %d 3d %d screen %dx%d planes %d truecolor %d cell %dx%d",
        _AESversion, _AESnumapps, aes_iconify, aes_3d, scr_w, scr_h, scr_planes,
        dinfo.truecolor, cell_w, cell_h);

    /* tell the AES what we understand: AP_TERM (0x0001, FView quits on
       it) and long file names from the file selector (0x0100; every
       file selector buffer is 256 bytes). Never on older AESes: TOS 1.04
       and 2.06 would try to start a program from it when FView quits. */
    if (_AESversion >= 0x0400 || aes_magic)
        shel_write(9, 0x0101, 0, 0L, 0L);
    if (_AESnumapps != 1 || _AESversion >= 0x0400)
        menu_register(ap_id, "  FView");
#ifndef PCGEM
    fv_rexx_open();                           /* FVIEW.1, where STREX can work */
#endif

    menu = build_menu();
    menu_bar(menu, 1);
    menu_update();
    graf_mouse(ARROW, 0);
    av_hello();

    open_main_window();

    /* files given on the command line */
    for (i = 1; i < argc; i++)
        open_file(argv[i]);

    while (!quitting) {
        short msg[8], mx, my, mb, ks, key, clicks, ev;
        long timer = job_any_active() ? 100L : 400L;
#ifndef PCGEM
        if (fv_rexx_pending())
            timer = 0;                        /* script commands kept */
#endif
        ev = evnt_multi(MU_MESAG | MU_KEYBD | MU_BUTTON | MU_TIMER,
                        0x102, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, timer, &mx, &my, &mb, &ks, &key, &clicks);
        if (ev & MU_MESAG)
            gui_dispatch_message(msg);
        if (ev & MU_BUTTON)
            gui_handle_button(mx, my, mb, ks, clicks);
        if (ev & MU_KEYBD)
            gui_handle_key(ks, key);
        job_poll();
        job_run_pending();          /* TOS / workers off: one at a time */
        win_prepare_pending();      /* PDF page images, text layout, with progress */
        win_share_pending();        /* a shared palette that had to wait */
#ifndef PCGEM
        fv_rexx_idle();
#endif
        update_pointer();
        pal_check_top();
    }
#ifndef PCGEM
    fv_rexx_close();
#endif

    if (bee_on)
        graf_mouse(ARROW, 0);
    wd_close_all();
    picdlg_close();
    prefs_close();
    win_shutdown();
    fonts_unload(&scrfonts);
    pal_restore();
    menu_bar(menu, 0);
    rsrc_free();
    v_clsvwk(vdih);
    appl_exit();
    return 0;
}
