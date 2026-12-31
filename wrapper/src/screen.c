/* The game's picture and mouse, at any resolution.

   LKAC.EXE (MFC) makes one popup window over the whole screen with a 640x480 picture in its middle, made of many child
   windows: views, owner-drawn buttons, the windows its films play in (drawn by MCI). So the game's window stays as it
   is, where it is, but nobody sees it: layered with alpha 0 (Windows keeps its contents) and transparent to the mouse.
   Over it there is a window of ours, the "view" (owned by the game's, same thread): present.c copies the 640x480
   pixels in the middle of the game's window and shows them there, scaled.

   Mouse messages arrive at our view. Before the game looks at its message queue they are posted again to the child
   window under the same point of the picture, with that window's coordinates (pump). The game's positions on the screen
   are those of its invisible window: GetCursorPos, SetCursorPos, ClipCursor and WindowFromPoint are converted.
   The keyboard needs nothing: the game's window is the active one. */
#include "common.h"
#include <windowsx.h>
#include <string.h>

#define VIEW_CLASS "LionKingActivityCenterView"

static HWND g_game_wnd;              /* the game's main window, invisible */
static HWND g_view;                  /* ours, what the player sees */
static HWND volatile g_dialog;       /* the game's message box while one is open, invisible too */
static BOOL g_fullscreen = TRUE;     /* [Display] Fullscreen; Alt+Enter switches */
static int g_window_scale;           /* [Display] WindowScale: window mode client = 640x480 times this (0: fits) */
static BOOL g_cursor_scale = TRUE;   /* [Display] ScaleCursor: the game's cursors grow with the picture */
static BOOL g_test_mouse;            /* LKAC_TESTMOUSE: the mouse is where the last message to the view said */
static POINT g_test_pos;
static BOOL g_test_down;

static BOOL (WINAPI *real_ShowWindow)(HWND, int);
static HWND (WINAPI *real_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static BOOL (WINAPI *real_PeekMessageA)(MSG *, HWND, UINT, UINT, UINT);
static BOOL (WINAPI *real_PeekMessageW)(MSG *, HWND, UINT, UINT, UINT);
static BOOL (WINAPI *real_GetMessageA)(MSG *, HWND, UINT, UINT);
static BOOL (WINAPI *real_GetCursorPos)(POINT *);
static BOOL (WINAPI *real_SetCursorPos)(int, int);
static BOOL (WINAPI *real_ClipCursor)(const RECT *);
static DWORD (WINAPI *real_GetMessagePos)(void);
static HCURSOR (WINAPI *real_SetCursor)(HCURSOR);
static HCURSOR (WINAPI *real_GetCursor)(void);
static HWND (WINAPI *real_WindowFromPoint)(POINT);
static SHORT (WINAPI *real_GetAsyncKeyState)(int);
static SHORT (WINAPI *real_GetKeyState)(int);
static INT_PTR (WINAPI *real_DialogBoxIndirectParamA)(HINSTANCE, LPCDLGTEMPLATEA, HWND, DLGPROC, LPARAM);

void screen_init(void)
{
    /* The spoken explanations stop the game for up to 25 s: Windows must not cover the window as "not responding". */
    DisableProcessWindowsGhosting();
    char v[8];
    /* the window gets the screen's real pixels, not a scaled-up copy for 96 dpi */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_fullscreen = setting_int("Display", "Fullscreen", 1) != 0;
    g_window_scale = setting_int("Display", "WindowScale", 0);
    g_cursor_scale = setting_int("Display", "ScaleCursor", 1) != 0;
    g_test_mouse = GetEnvironmentVariableA("LKAC_TESTMOUSE", v, sizeof v) != 0;
    log_line("display: %s", g_fullscreen ? "full screen" : "window");
    present_config();
}

static BOOL mapping(void)
{
    return g_view && IsWindow(g_view) && IsWindow(g_game_wnd) && !IsIconic(g_game_wnd);
}

/* the picture's corner in the client area of the game's window */
static POINT picture_corner(void)
{
    RECT rc;
    GetClientRect(g_game_wnd, &rc);
    POINT p = { max(0, (rc.right - GAME_W) / 2), max(0, (rc.bottom - GAME_H) / 2) };
    return p;
}

/* present.c's thread: the game's picture as it is now, into a 640x480 bitmap */
BOOL screen_capture(HDC dst)
{
    if (!mapping()) return FALSE;
    POINT p = picture_corner();
    HDC dc = GetDC(g_game_wnd);
    if (!dc) return FALSE;
    BOOL ok = BitBlt(dst, 0, 0, GAME_W, GAME_H, dc, p.x, p.y, SRCCOPY);
    ReleaseDC(g_game_wnd, dc);
    HWND box = g_dialog;
    RECT r;
    if (ok && box && IsWindowVisible(box) && GetWindowRect(box, &r) && (dc = GetWindowDC(box)) != NULL) {
        ClientToScreen(g_game_wnd, &p);
        BitBlt(dst, r.left - p.x, r.top - p.y, r.right - r.left, r.bottom - r.top, dc, 0, 0, SRCCOPY);
        ReleaseDC(box, dc);
    }
    GdiFlush();
    return ok;
}

/* ---- positions: the view's client area <-> the screen as the game sees it (its invisible window) ---- */

static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

static POINT view_to_game(POINT p)
{
    RECT d;
    present_dest(g_view, &d);
    int dw = max(1, d.right - d.left), dh = max(1, d.bottom - d.top);
    int x = floor_div((p.x - d.left) * GAME_W, dw), y = floor_div((p.y - d.top) * GAME_H, dh);
    POINT r = picture_corner();
    r.x += max(0, min(GAME_W - 1, x));
    r.y += max(0, min(GAME_H - 1, y));
    ClientToScreen(g_game_wnd, &r);
    return r;
}

static POINT screen_to_game(POINT p)
{
    ScreenToClient(g_view, &p);
    return view_to_game(p);
}

/* centre: the middle of the shown pixel (a cursor position), else its corner (a rectangle's side) */
static POINT game_to_screen(POINT p, BOOL centre)
{
    RECT d;
    present_dest(g_view, &d);
    int dw = d.right - d.left, dh = d.bottom - d.top;
    POINT c = picture_corner();
    ScreenToClient(g_game_wnd, &p);
    POINT r = { d.left + ((p.x - c.x) * dw + (centre ? dw / 2 : 0)) / GAME_W, d.top + ((p.y - c.y) * dh + (centre ? dh / 2 : 0)) / GAME_H };
    ClientToScreen(g_view, &r);
    return r;
}

/* ---- the mouse ---- */

/* the window of the game at a point of its screen, found as Windows does for the mouse */
static HWND hit(HWND w, POINT p)
{
    for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        RECT r;
        if (!IsWindowVisible(c) || !IsWindowEnabled(c) || !GetWindowRect(c, &r) || !PtInRect(&r, p)) continue;
        if (SendMessageA(c, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y)) == HTTRANSPARENT) continue;
        return hit(c, p);
    }
    return w;
}

/* the window of the game that has the mouse: its message box, else the main one; NULL: a dialog of Windows is open */
static HWND mouse_root(void)
{
    return g_dialog ? g_dialog : IsWindowEnabled(g_game_wnd) ? g_game_wnd : NULL;
}

/* The messages pump() posted and the game has not taken yet. Others that reach the game's windows come straight from
   Windows, because the window captured the mouse: their coordinates are still to be converted. */
static struct { HWND w; UINT msg; WPARAM wp; LPARAM lp; } g_posted[64];
static unsigned g_nposted;

static void post_mouse(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    unsigned i = g_nposted++ % ARRAYSIZE(g_posted);
    g_posted[i].w = w, g_posted[i].msg = msg, g_posted[i].wp = wp, g_posted[i].lp = lp;
    PostMessageA(w, msg, wp, lp);
}

static BOOL was_posted(const MSG *m, BOOL removed)
{
    for (int i = 0; i < ARRAYSIZE(g_posted); i++) {
        if (g_posted[i].w != m->hwnd || g_posted[i].msg != m->message || g_posted[i].wp != m->wParam || g_posted[i].lp != m->lParam) continue;
        if (removed) g_posted[i].w = NULL;
        return TRUE;
    }
    return FALSE;
}

/* a mouse message of the view: again, for the game's window at that point */
static void forward(const MSG *m)
{
    POINT p = { GET_X_LPARAM(m->lParam), GET_Y_LPARAM(m->lParam) };
    if (g_test_mouse) {
        g_test_pos = p;
        ClientToScreen(g_view, &g_test_pos);
        if (m->message == WM_LBUTTONDOWN || m->message == WM_LBUTTONDBLCLK) g_test_down = TRUE;
        if (m->message == WM_LBUTTONUP) g_test_down = FALSE;
    }
    if (!mapping() || m->message == WM_MOUSEWHEEL || m->message == WM_MOUSEHWHEEL) return;
    p = view_to_game(p);
    HWND w = GetCapture();
    if (!w || w == g_view) {
        RECT r;
        w = mouse_root();
        if (!w || !GetWindowRect(w, &r) || !PtInRect(&r, p)) return;
        w = hit(w, p);
    }
    UINT msg = m->message;
    if ((msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK) && !(GetClassLongA(w, GCL_STYLE) & CS_DBLCLKS)) msg -= 2;
    ScreenToClient(w, &p);
    if (msg != WM_MOUSEMOVE) log_debug("mouse %04x -> window %p id %d at %ld,%ld", msg, (void *)w, GetDlgCtrlID(w), p.x, p.y);
    /* Windows asks for the cursor before every mouse message (the maze walks on it): not for a test's messages */
    if (g_test_mouse && !GetCapture()) SendMessageA(w, WM_SETCURSOR, (WPARAM)w, MAKELPARAM(HTCLIENT, msg));
    post_mouse(w, msg, m->wParam, MAKELPARAM(p.x, p.y));
}

static BOOL is_mouse(UINT msg) { return msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST; }

static void pump(void)
{
    MSG m;
    if (!g_view) return;
    while (PeekMessageA(&m, g_view, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) forward(&m);
}

static void set_mode(BOOL fullscreen);

static void fix_message(MSG *m, BOOL removed)
{
    if (!mapping()) return;
    /* Alt+Enter: full screen <-> window; the game does not see it */
    if (m->message == WM_SYSKEYDOWN && m->wParam == VK_RETURN && (m->lParam & (1 << 29))) {
        if (removed && !(m->lParam & (1 << 30))) set_mode(!g_fullscreen);
        m->message = WM_NULL;
        return;
    }
    if ((m->message == WM_SYSKEYUP || m->message == WM_SYSCHAR) && m->wParam == VK_RETURN) {
        m->message = WM_NULL;
        return;
    }
    if (m->hwnd && is_mouse(m->message) && m->message != WM_MOUSEWHEEL && m->message != WM_MOUSEHWHEEL &&
        (m->hwnd == g_game_wnd || IsChild(g_game_wnd, m->hwnd)) && !was_posted(m, removed)) {
        POINT p = screen_to_game(m->pt);
        ScreenToClient(m->hwnd, &p);
        m->lParam = MAKELPARAM(p.x, p.y);
    }
    m->pt = screen_to_game(g_test_mouse ? g_test_pos : m->pt);
}

#define PEEK(real) \
    for (;;) { \
        pump(); \
        if (!real(m, w, a, b, flags)) return FALSE; \
        if (g_view && m->hwnd == g_view && is_mouse(m->message)) { \
            if (!(flags & PM_REMOVE)) continue; /* pump takes it */ \
            forward(m); \
            continue; \
        } \
        fix_message(m, flags & PM_REMOVE); \
        return TRUE; \
    }

static BOOL WINAPI my_PeekMessageA(MSG *m, HWND w, UINT a, UINT b, UINT flags) { PEEK(real_PeekMessageA) }
static BOOL WINAPI my_PeekMessageW(MSG *m, HWND w, UINT a, UINT b, UINT flags) { PEEK(real_PeekMessageW) }

static BOOL WINAPI my_GetMessageA(MSG *m, HWND w, UINT a, UINT b)
{
    for (;;) {
        pump();
        BOOL r = real_GetMessageA(m, w, a, b);
        if (r > 0 && g_view && m->hwnd == g_view && is_mouse(m->message)) {
            forward(m);
            continue;
        }
        if (r > 0) fix_message(m, TRUE);
        return r;
    }
}

static BOOL WINAPI my_GetCursorPos(POINT *p)
{
    BOOL r = real_GetCursorPos(p);
    if (g_test_mouse) *p = g_test_pos, r = TRUE;
    if (r && p && mapping()) *p = screen_to_game(*p);
    return r;
}

static BOOL WINAPI my_SetCursorPos(int x, int y)
{
    POINT p = { x, y };
    if (mapping()) p = game_to_screen(p, TRUE);
    if (g_test_mouse) {         /* nor move it */
        g_test_pos = p;
        return TRUE;
    }
    return real_SetCursorPos(p.x, p.y);
}

/* The maze keeps the mouse inside while Simba follows it. Windows does not always undo that by itself: we do it when
   the player goes to another program, the window changes size or the game ends in the middle. */
static BOOL g_clipped;

/* a hidden test must never confine the user's real mouse: there it is only written in the log */
static BOOL clip_mouse(const RECT *r)
{
    if (r) log_debug("ClipCursor %ld,%ld-%ld,%ld%s", r->left, r->top, r->right, r->bottom, g_test_mouse ? " (test: not done)" : "");
    else log_debug("ClipCursor none%s", g_test_mouse ? " (test: not done)" : "");
    return g_test_mouse || real_ClipCursor(r);
}

void release_mouse(void)
{
    if (!g_clipped) return;
    g_clipped = FALSE;
    clip_mouse(NULL);
}

static BOOL WINAPI my_ClipCursor(const RECT *r)
{
    g_clipped = r != NULL;
    if (!r || !mapping()) return clip_mouse(r);
    POINT a = game_to_screen((POINT){ r->left, r->top }, FALSE), b = game_to_screen((POINT){ r->right, r->bottom }, FALSE);
    RECT s = { a.x, a.y, b.x, b.y };
    return clip_mouse(&s);
}

static DWORD WINAPI my_GetMessagePos(void)
{
    DWORD r = real_GetMessagePos();
    if (!mapping()) return r;
    POINT p = { GET_X_LPARAM(r), GET_Y_LPARAM(r) };
    p = screen_to_game(g_test_mouse ? g_test_pos : p);
    return MAKELONG(p.x, p.y);
}

static HWND WINAPI my_WindowFromPoint(POINT p)
{
    RECT r;
    HWND w = mapping() ? mouse_root() : NULL;
    if (w && GetWindowRect(w, &r) && PtInRect(&r, p)) return hit(w, p);
    return real_WindowFromPoint(p);
}

/* tests: the button of the test mouse */
static SHORT WINAPI my_GetAsyncKeyState(int k)
{
    if (g_test_mouse && k == VK_LBUTTON) return g_test_down ? (SHORT)0x8000 : 0;
    return real_GetAsyncKeyState(k);
}

static SHORT WINAPI my_GetKeyState(int k)
{
    if (g_test_mouse && k == VK_LBUTTON) return g_test_down ? (SHORT)0x8000 : 0;
    return real_GetKeyState(k);
}

/* ---- the cursor: the game's own cursors (32x32), as large as the picture is scaled ---- */

/* a copy of the cursor k times larger, pixels doubled (nearest), hot spot moved with them */
static HCURSOR scaled_cursor(HCURSOR c, int k)
{
    ICONINFO ii;
    if (!GetIconInfo(c, &ii)) return NULL;
    BITMAP bm;
    GetObjectA(ii.hbmMask, sizeof bm, &bm);
    int w = bm.bmWidth, h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;  /* monochrome: AND mask over XOR mask */
    HDC screen = GetDC(NULL), src = CreateCompatibleDC(screen), dst = CreateCompatibleDC(screen);
    ICONINFO out = { FALSE, ii.xHotspot * k, ii.yHotspot * k, NULL, NULL };
    out.hbmMask = CreateBitmap(w * k, (ii.hbmColor ? h : 2 * h) * k, 1, 1, NULL);
    SelectObject(src, ii.hbmMask);
    SelectObject(dst, out.hbmMask);
    StretchBlt(dst, 0, 0, w * k, (ii.hbmColor ? h : 2 * h) * k, src, 0, 0, w, ii.hbmColor ? h : 2 * h, SRCCOPY);
    if (ii.hbmColor) {
        BITMAPINFOHEADER bi = { sizeof bi, w * k, -h * k, 1, 32, BI_RGB };
        void *bits;
        out.hbmColor = CreateDIBSection(screen, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
        SelectObject(src, ii.hbmColor);
        SelectObject(dst, out.hbmColor);
        StretchBlt(dst, 0, 0, w * k, h * k, src, 0, 0, w, h, SRCCOPY);
    }
    DeleteDC(src);
    DeleteDC(dst);
    ReleaseDC(NULL, screen);
    HCURSOR r = CreateIconIndirect(&out);
    DeleteObject(out.hbmMask);
    if (out.hbmColor) DeleteObject(out.hbmColor);
    DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    return r;
}

static struct { HCURSOR from, to; int k; } g_cursors[32];
static int g_ncursors;

/* our large copy -> the game's cursor (what the game gets back from SetCursor) */
static HCURSOR game_cursor(HCURSOR c)
{
    for (int i = 0; i < g_ncursors; i++)
        if (g_cursors[i].to == c) return g_cursors[i].from;
    return c;
}

static HCURSOR shown_cursor(HCURSOR c)
{
    HCURSOR show = c;
    if (c && g_cursor_scale && mapping()) {
        RECT d;
        present_dest(g_view, &d);
        int k = (d.bottom - d.top) / GAME_H;   /* whole times: the cursor's pixels stay square and sharp */
        if (k >= 2) {
            int i = 0;
            while (i < g_ncursors && !(g_cursors[i].from == c && g_cursors[i].k == k)) i++;
            if (i < g_ncursors) {
                show = g_cursors[i].to;
            } else if (g_ncursors < ARRAYSIZE(g_cursors) && (show = scaled_cursor(c, k))) {
                log_debug("cursor %p: x%d -> %p", (void *)c, k, (void *)show);
                g_cursors[g_ncursors].from = c, g_cursors[g_ncursors].to = show, g_cursors[g_ncursors].k = k;
                g_ncursors++;
            } else {
                show = c;
            }
        }
    }
    return show;
}

static HCURSOR WINAPI my_SetCursor(HCURSOR c)
{
    static HCURSOR last;
    if (c != last) log_debug("SetCursor %p", (void *)c);
    last = c;
    return game_cursor(real_SetCursor(shown_cursor(game_cursor(c))));
}

static HCURSOR WINAPI my_GetCursor(void)
{
    return game_cursor(real_GetCursor());
}

/* ---- the view ---- */

/* Full screen: a popup over the whole monitor. Window mode: a normal window, its client area the largest multiple of
   640x480 that fits 90% of the work area (or WindowScale times). */
static void set_mode(BOOL fullscreen)
{
    g_fullscreen = fullscreen;
    HWND w = g_view;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &mi);
    DWORD keep = GetWindowLongA(w, GWL_STYLE) & WS_VISIBLE;
    if (fullscreen) {
        RECT m = mi.rcMonitor;
        RemovePropA(g_game_wnd, "NonRudeHWND");
        SetWindowLongA(w, GWL_STYLE, keep | WS_POPUP);
        SetWindowPos(w, NULL, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        DWORD style = keep | WS_OVERLAPPEDWINDOW;
        RECT work = mi.rcWork, frame = { 0, 0, 0, 0 };
        /* the game's window covers the screen, but the taskbar is not to be hidden for it */
        SetPropA(g_game_wnd, "NonRudeHWND", (HANDLE)TRUE);
        AdjustWindowRectEx(&frame, style, FALSE, GetWindowLongA(w, GWL_EXSTYLE));
        int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
        int k = g_window_scale;
        if (k <= 0) k = max(1, min(((work.right - work.left) * 9 / 10 - fw) / GAME_W, ((work.bottom - work.top) * 9 / 10 - fh) / GAME_H));
        int cw = GAME_W * k, ch = GAME_H * k;
        if (cw + fw > work.right - work.left || ch + fh > work.bottom - work.top) {
            ch = min(work.bottom - work.top - fh, (work.right - work.left - fw) * 3 / 4);
            cw = ch * 4 / 3;
        }
        SetWindowLongA(w, GWL_STYLE, style);
        SetWindowPos(w, NULL, work.left + (work.right - work.left - cw - fw) / 2, work.top + (work.bottom - work.top - ch - fh) / 2,
                     cw + fw, ch + fh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    RECT rc;
    GetClientRect(w, &rc);
    log_line("%s: client %ldx%ld", fullscreen ? "full screen" : "window", rc.right, rc.bottom);
}

static LRESULT CALLBACK view_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (is_mouse(msg) && g_dialog) {
        MSG m = { w, msg, wp, lp };
        forward(&m);
        return 0;
    }
    switch (msg) {
    case WM_MOUSEACTIVATE:      /* the active window is the game's: it has the keyboard */
        if (mouse_root()) SetForegroundWindow(mouse_root());
        return MA_NOACTIVATE;
    case WM_NCACTIVATE:         /* our title bar follows the game's window */
        return DefWindowProcA(w, msg, GetForegroundWindow() == g_game_wnd, lp);
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && mapping()) {
            POINT p;
            my_GetCursorPos(&p);
            HWND t = mouse_root() ? hit(mouse_root(), p) : NULL;
            if (t) SendMessageA(t, WM_SETCURSOR, (WPARAM)t, lp);
            else real_SetCursor(LoadCursorA(NULL, IDC_ARROW));
            HCURSOR c = real_GetCursor(), s = shown_cursor(game_cursor(c));
            if (s != c) real_SetCursor(s);
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(w, NULL);
        present_dirty();
        return 0;
    case WM_ACTIVATEAPP:
        if (!wp) release_mouse();
        break;
    case WM_SIZE:
        release_mouse();
        present_dirty();
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MINIMIZE) {
            ShowWindow(g_game_wnd, SW_MINIMIZE);
            return 0;
        }
        break;
    case WM_CLOSE:
        PostMessageA(g_game_wnd, WM_CLOSE, 0, 0);
        return 0;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

static void make_view(HWND game)
{
    HINSTANCE inst = GetModuleHandleA(NULL);
    char title[128] = "";
    HICON icon = (HICON)SendMessageA(game, WM_GETICON, ICON_BIG, 0);
    if (!icon) icon = (HICON)(LONG_PTR)GetClassLongA(game, GCL_HICON);
    WNDCLASSA wc = { CS_DBLCLKS, view_proc, 0, 0, inst, icon, NULL, GetStockObject(BLACK_BRUSH), NULL, VIEW_CLASS };
    RegisterClassA(&wc);
    GetWindowTextA(game, title, sizeof title);
    g_game_wnd = game;
    g_view = CreateWindowExA(0, VIEW_CLASS, title, WS_POPUP, 0, 0, GAME_W, GAME_H, game, NULL, inst, NULL);
    log_line("game window %p, view %p", (void *)game, (void *)g_view);
    set_mode(g_fullscreen);
    present_start(g_view);
}

static BOOL is_game_window(HWND w)
{
    char cls[80];
    if (GetWindowLongA(w, GWL_STYLE) & WS_CHILD || GetWindow(w, GW_OWNER) || !GetClassNameA(w, cls, sizeof cls)) return FALSE;
    return !strncmp(cls, "WIN16", 5) && strstr(cls, "Afx:");
}

static HWND WINAPI my_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    HWND r = real_CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    char c[64] = "?";
    if (r) GetClassNameA(r, c, sizeof c);
    log_debug("CreateWindowEx %s \"%s\" style %08lx %d,%d %dx%d parent %p id %d -> %p", c, name && HIWORD(name) ? name : "", style,
              x, y, w, h, (void *)parent, style & WS_CHILD ? (int)(INT_PTR)menu : 0, (void *)r);
    if (r && !g_game_wnd && is_game_window(r)) {
        SetWindowLongA(r, GWL_EXSTYLE, GetWindowLongA(r, GWL_EXSTYLE) | WS_EX_LAYERED | WS_EX_TRANSPARENT);
        if (!SetLayeredWindowAttributes(r, 0, 0, LWA_ALPHA)) log_line("the game's window cannot be hidden: %lu", GetLastError());
        make_view(r);
    }
    return r;
}

/* ---- the game's own message boxes: "Vuoi salvare il tuo lavoro?" ----

   Popups without a title bar, with a picture and drawn buttons, in the middle of the game's window. They are shown the
   same way: invisible, copied into the picture. Their message loop is inside Windows (DialogBox), so for as long as
   they are open the view passes on the mouse itself and a hook converts the messages. Ordinary dialogs, with a title
   (printing), stay as Windows shows them. */

static LRESULT CALLBACK dialog_created(int code, WPARAM wp, LPARAM lp)
{
    if (code == HCBT_CREATEWND) {
        /* its first control is being made: the dialog exists and is not visible yet */
        HWND w = ((CBT_CREATEWNDA *)lp)->lpcs->hwndParent;
        char cls[16];
        if (w && !g_dialog && GetWindow(w, GW_OWNER) == g_game_wnd && GetClassNameA(w, cls, sizeof cls) && !strcmp(cls, "#32770") &&
            (GetWindowLongA(w, GWL_STYLE) & (WS_CHILD | WS_CAPTION)) == 0) {
            SetWindowLongA(w, GWL_EXSTYLE, GetWindowLongA(w, GWL_EXSTYLE) | WS_EX_LAYERED | WS_EX_TRANSPARENT);
            SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA);
            g_dialog = w;
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static LRESULT CALLBACK dialog_message(int code, WPARAM wp, LPARAM lp)
{
    MSG *m = (MSG *)lp;
    if (code == HC_ACTION && mapping() && g_dialog && is_mouse(m->message) && (m->hwnd == g_dialog || IsChild(g_dialog, m->hwnd)) &&
        !was_posted(m, wp == PM_REMOVE)) {
        POINT p = screen_to_game(m->pt);
        ScreenToClient(m->hwnd, &p);
        m->lParam = MAKELPARAM(p.x, p.y);
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static INT_PTR WINAPI my_DialogBoxIndirectParamA(HINSTANCE inst, LPCDLGTEMPLATEA t, HWND parent, DLGPROC proc, LPARAM lp)
{
    if (!mapping() || g_dialog) return real_DialogBoxIndirectParamA(inst, t, parent, proc, lp);
    HHOOK created = SetWindowsHookExA(WH_CBT, dialog_created, NULL, GetCurrentThreadId());
    HHOOK message = SetWindowsHookExA(WH_GETMESSAGE, dialog_message, NULL, GetCurrentThreadId());
    INT_PTR r = real_DialogBoxIndirectParamA(inst, t, parent, proc, lp);
    UnhookWindowsHookEx(message);
    UnhookWindowsHookEx(created);
    log_debug("dialog %p: %d", (void *)g_dialog, (int)r);
    g_dialog = NULL;
    return r;
}

static BOOL WINAPI my_ShowWindow(HWND w, int cmd)
{
    if (!GetParent(w)) log_debug("ShowWindow %p %d", (void *)w, cmd);
    BOOL r = real_ShowWindow(w, cmd);
    if (w == g_game_wnd) ShowWindow(g_view, IsWindowVisible(w) ? SW_SHOWNOACTIVATE : SW_HIDE);
    return r;
}

void screen_install_hooks(HMODULE mod)
{
#define HOOK(fn) hook_iat(mod, "USER32.dll", #fn, my_##fn, (void **)&real_##fn)
    HOOK(CreateWindowExA);
    HOOK(ShowWindow);
    HOOK(DialogBoxIndirectParamA);
    HOOK(PeekMessageA);
    HOOK(PeekMessageW);
    HOOK(GetMessageA);
    HOOK(GetCursorPos);
    HOOK(SetCursorPos);
    HOOK(ClipCursor);
    HOOK(GetMessagePos);
    HOOK(SetCursor);
    HOOK(GetCursor);
    HOOK(WindowFromPoint);
    HOOK(GetAsyncKeyState);
    HOOK(GetKeyState);
#undef HOOK
}
