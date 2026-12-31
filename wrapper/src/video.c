/* The films. LKAC.EXE plays them with MCI command strings ("open movie\intro.avi alias movie wait"...), which
   otvdm passes to Windows' own AVI player (mciavi32.dll). Windows still has the Cinepak and Microsoft RLE codecs,
   but not Gryphon's ARBC, a 16-bit driver (ARBC.DRV) that the game's setup installed in Windows 3.1: our decoder is
   given to Video for Windows inside this process only (ICInstall with a function), nothing is registered.

   An ARBC frame: a byte (not 0: nothing to draw), a byte (1: transparent) and the transparent colour (three words),
   the number of segments (word), then for each one a colour (three words, red green blue,
   low byte used) and a byte of flags; for each flag from 0x10 to 0x01 (tile sides 1024, 256, 64, 16, 4) a word
   count and as many tiles: row, column (from the bottom), a 16-bit mask of 4x4 cells to fill with the colour.

   The transparent colour shows the game's picture behind the film: around ICOpen/open film LKAC.EXE sends its own
   message 0x4001 to the codec with the 16-bit address of that picture (a DIB), kept by the films opened then. */
#include "common.h"
#include <mmsystem.h>
#include <vfw.h>
#include <stdlib.h>
#include <string.h>

#define ARBC_BACKGROUND 0x4001      /* lParam1 the DIB, lParam2 1 before opening the film, 0 after */
#define FCC_ARBC mmioFOURCC('A', 'R', 'B', 'C')

typedef struct {
    int w, h, stride;
    BYTE *frame;            /* bottom-up, 8 bits a pixel */
    RGBQUAD pal[256];
    DWORD back;             /* the picture behind the film: 16-bit address of a DIB, 0 none */
} Arbc;

static DWORD g_background;

/* The DIB behind the film, NULL if there is none (or its memory is gone). */
static const BITMAPINFOHEADER *background(DWORD segptr)
{
    static void *(WINAPI *map)(DWORD);
    if (!segptr) return NULL;
    if (!map) map = (void *)GetProcAddress(GetModuleHandleA("krnl386.exe16"), "MapSL");
    const BITMAPINFOHEADER *b = map ? map(segptr) : NULL;
    if (!b || IsBadReadPtr(b, sizeof *b) || b->biSize != sizeof *b || b->biBitCount != 8 || b->biCompression != BI_RGB ||
        b->biWidth <= 0 || b->biHeight <= 0)
        return NULL;
    return b;
}

static BYTE color_index(const Arbc *a, int r, int g, int b)
{
    int best = 0, dist = 0x7FFFFFFF;
    for (int i = 0; i < 256; i++) {
        int dr = a->pal[i].rgbRed - r, dg = a->pal[i].rgbGreen - g, db = a->pal[i].rgbBlue - b;
        int d = dr * dr + dg * dg + db * db;
        if (d < dist) dist = d, best = i;
        if (!d) break;
    }
    return (BYTE)best;
}

static BOOL arbc_decode(Arbc *a, const BYTE *p, DWORD size)
{
    const BYTE *end = p + size;
    if (size < 10) return size == 0;
    if (p[0]) return TRUE;
    /* Picture behind the film: same left and top edge, its colours translated to the film's palette. */
    const BITMAPINFOHEADER *back = p[1] ? background(a->back) : NULL;
    const BYTE *back_bits = NULL, *key = p + 2;
    int back_stride = 0, back_up = 0;
    BYTE map[256];
    if (back) {
        int colors = back->biClrUsed && back->biClrUsed <= 256 ? back->biClrUsed : 256;
        const RGBQUAD *q = (const RGBQUAD *)(back + 1);
        back_stride = (back->biWidth + 3) & ~3;
        back_up = back->biHeight - a->h;
        back_bits = (const BYTE *)(q + colors);
        for (int i = 0; i < 256; i++)
            map[i] = i >= colors ? 0 : !memcmp(&q[i], &a->pal[i], 3) ? (BYTE)i : color_index(a, q[i].rgbRed, q[i].rgbGreen, q[i].rgbBlue);
    }
    int segments = p[8] | p[9] << 8;
    p += 10;
    while (segments-- > 0) {
        if (end - p < 7) return FALSE;
        BYTE color = color_index(a, p[0], p[2], p[4]), flags = p[6];
        BOOL transparent = back && p[0] == key[0] && p[2] == key[2] && p[4] == key[4];
        p += 7;
        for (int bit = 4; bit >= 0; bit--) {
            if (!(flags & (1 << bit))) continue;
            int tile = 4 << (2 * bit), cell = tile / 4;
            if (end - p < 2) return FALSE;
            int n = p[0] | p[1] << 8;
            for (p += 2; n > 0; n--, p += 4) {
                if (end - p < 4) return FALSE;
                int y0 = p[0] * tile, x0 = p[1] * tile;
                unsigned mask = p[2] | p[3] << 8;
                for (int c = 0; c < 16; c++, mask <<= 1) {
                    if (!(mask & 0x8000)) continue;
                    int x = x0 + (c & 3) * cell, y = y0 + (c >> 2) * cell;
                    int cw = min(cell, a->w - x), bottom = min(y + cell, a->h);
                    if (cw <= 0) continue;
                    for (; y < bottom; y++) {
                        BYTE *to = a->frame + y * a->stride + x;
                        int by = y + back_up;
                        memset(to, color, cw);
                        if (!transparent || by < 0 || by >= back->biHeight) continue;
                        const BYTE *from = back_bits + by * back_stride + x;
                        for (int i = min(cw, back->biWidth - x) - 1; i >= 0; i--) to[i] = map[from[i]];
                    }
                }
            }
        }
    }
    return TRUE;
}

static BOOL arbc_input(const BITMAPINFOHEADER *in)
{
    return in && (in->biCompression == FCC_ARBC || in->biCompression == mmioFOURCC('a', 'r', 'b', 'c')) &&
           in->biBitCount == 8 && in->biWidth > 0 && in->biHeight > 0;
}

static LRESULT arbc_query(const BITMAPINFOHEADER *in, const BITMAPINFOHEADER *out)
{
    if (!arbc_input(in)) return ICERR_BADFORMAT;
    if (out && (out->biCompression != BI_RGB || out->biBitCount != 8 || out->biWidth != in->biWidth ||
                out->biHeight != in->biHeight))
        return ICERR_BADFORMAT;
    return ICERR_OK;
}

static DWORD palette_bytes(const BITMAPINFOHEADER *in)
{
    return (in->biClrUsed && in->biClrUsed <= 256 ? in->biClrUsed : 256) * sizeof(RGBQUAD);
}

static LRESULT CALLBACK arbc_driver(DWORD_PTR id, HDRVR drv, UINT msg, LPARAM l1, LPARAM l2)
{
    Arbc *a = id > 1 ? (Arbc *)id : NULL;
    switch (msg) {
    case DRV_LOAD:
    case DRV_FREE:
    case DRV_ENABLE:
    case DRV_DISABLE:
        return 1;
    case DRV_OPEN: {
        ICOPEN *o = (ICOPEN *)l2;
        if (!o) return 1;
        if (o->fccType != ICTYPE_VIDEO || o->dwFlags == ICMODE_COMPRESS) return 0;
        o->dwError = ICERR_OK;
        a = calloc(1, sizeof *a);
        if (a) a->back = g_background;
        return (LRESULT)a;
    }
    case DRV_CLOSE:
        if (a) free(a->frame), free(a);
        return 1;
    case DRV_QUERYCONFIGURE:
    case ICM_CONFIGURE:
    case ICM_ABOUT:
        return msg == DRV_QUERYCONFIGURE ? 0 : ICERR_UNSUPPORTED;
    case ARBC_BACKGROUND: {
        g_background = l2 ? (DWORD)l1 : 0;
        const BITMAPINFOHEADER *b = background(g_background);
        if (b) log_debug("video: picture behind the film %ldx%ld, %lu colours", b->biWidth, b->biHeight, b->biClrUsed);
        else if (l2) log_line("video: picture behind the film %08lx not usable", (DWORD)l1);
        return 0;
    }
    case ICM_GETSTATE:
    case ICM_SETSTATE:
        return 0;
    case ICM_GETINFO: {
        ICINFO *i = (ICINFO *)l1;
        if (!i) return sizeof *i;
        if (l2 < sizeof *i) return 0;
        i->dwSize = sizeof *i;
        i->fccType = ICTYPE_VIDEO;
        i->fccHandler = FCC_ARBC;
        i->dwFlags = VIDCF_TEMPORAL;
        i->dwVersion = 0x00010000;
        i->dwVersionICM = ICVERSION;
        lstrcpyW(i->szName, L"ARBC");
        lstrcpyW(i->szDescription, L"Gryphon ARBC");
        return sizeof *i;
    }
    case ICM_DECOMPRESS_QUERY:
        return arbc_query((BITMAPINFOHEADER *)l1, (BITMAPINFOHEADER *)l2);
    case ICM_DECOMPRESS_GET_FORMAT: {
        const BITMAPINFOHEADER *in = (BITMAPINFOHEADER *)l1;
        BITMAPINFOHEADER *out = (BITMAPINFOHEADER *)l2;
        if (!arbc_input(in)) return ICERR_BADFORMAT;
        DWORD n = sizeof *in + palette_bytes(in);
        if (!out) return n;
        memcpy(out, in, n);
        out->biSize = sizeof *out;
        out->biCompression = BI_RGB;
        out->biSizeImage = ((in->biWidth + 3) & ~3) * in->biHeight;
        return ICERR_OK;
    }
    case ICM_DECOMPRESS_GET_PALETTE: {
        const BITMAPINFOHEADER *in = (BITMAPINFOHEADER *)l1;
        BITMAPINFOHEADER *out = (BITMAPINFOHEADER *)l2;
        if (!arbc_input(in) || !out) return ICERR_BADFORMAT;
        memcpy(out + 1, (const BYTE *)in + in->biSize, palette_bytes(in));
        out->biClrUsed = palette_bytes(in) / sizeof(RGBQUAD);
        return ICERR_OK;
    }
    case ICM_DECOMPRESS_BEGIN: {
        const BITMAPINFOHEADER *in = (BITMAPINFOHEADER *)l1;
        LRESULT r = arbc_query(in, (BITMAPINFOHEADER *)l2);
        if (r != ICERR_OK || !a) return r == ICERR_OK ? ICERR_BADHANDLE : r;
        int stride = (in->biWidth + 3) & ~3;
        if (!a->frame || a->w != in->biWidth || a->h != in->biHeight) {
            free(a->frame);
            a->frame = calloc(in->biHeight, stride);
            if (!a->frame) return ICERR_MEMORY;
            a->w = in->biWidth, a->h = in->biHeight, a->stride = stride;
            log_debug("video: ARBC %dx%d", a->w, a->h);
        }
        memcpy(a->pal, (const BYTE *)in + in->biSize, palette_bytes(in));
        return ICERR_OK;
    }
    case ICM_DECOMPRESS: {
        ICDECOMPRESS *d = (ICDECOMPRESS *)l1;
        if (!a || !a->frame) return ICERR_BADHANDLE;
        if (!arbc_decode(a, d->lpInput, d->lpbiInput->biSizeImage)) log_debug("video: ARBC frame cut short");
        if (d->lpOutput && !(d->dwFlags & ICDECOMPRESS_HURRYUP)) memcpy(d->lpOutput, a->frame, (size_t)a->stride * a->h);
        return ICERR_OK;
    }
    case ICM_DECOMPRESS_END:
        return ICERR_OK;
    }
    (void)drv;
    return msg < DRV_USER ? 0 : ICERR_UNSUPPORTED;
}

static MCIERROR (WINAPI *real_mciSendStringA)(LPCSTR, LPSTR, UINT, HWND);
static MCIERROR (WINAPI *real_mciSendCommandA)(MCIDEVICEID, UINT, DWORD_PTR, DWORD_PTR);

static MCIERROR WINAPI my_mciSendStringA(LPCSTR cmd, LPSTR ret, UINT n, HWND cb)
{
    static BOOL installed;
    if (!installed) {
        installed = TRUE;
        BOOL ok = ICInstall(ICTYPE_VIDEO, FCC_ARBC, (LPARAM)arbc_driver, NULL, ICINSTALL_FUNCTION);
        ICInstall(ICTYPE_VIDEO, mmioFOURCC('a', 'r', 'b', 'c'), (LPARAM)arbc_driver, NULL, ICINSTALL_FUNCTION);
        if (!ok) log_line("video: ARBC decoder not installed");
    }
    MCIERROR e = real_mciSendStringA(cmd, ret, n, cb);
    hook_new_modules();   /* the first film loads mciavi32.dll */
    char why[128] = "";
    if (e) {
        BOOL (WINAPI *text)(MCIERROR, LPSTR, UINT) = (void *)GetProcAddress(g_winmm, "mciGetErrorStringA");
        if (text) text(e, why, sizeof why);
    }
    if (e) log_line("mci \"%s\": error %lu %s", cmd ? cmd : "", e, why);
    else log_debug("mci \"%s\" -> \"%s\"", cmd ? cmd : "", ret && n ? ret : "");
    return e;
}

static MCIERROR WINAPI my_mciSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR params)
{
    MCIERROR e = real_mciSendCommandA(id, msg, flags, params);
    hook_new_modules();
    log_debug("mci command %x device %u flags %lx -> %lu", msg, id, (unsigned long)flags, e);
    return e;
}

void video_install_hooks(HMODULE mod)
{
    hook_iat(mod, "winmm.dll", "mciSendStringA", my_mciSendStringA, (void **)&real_mciSendStringA);
    hook_iat(mod, "winmm.dll", "mciSendCommandA", my_mciSendCommandA, (void **)&real_mciSendCommandA);
}
