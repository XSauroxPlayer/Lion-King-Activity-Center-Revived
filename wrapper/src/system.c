/* Diagnostics for the log: the files and INI keys otvdm opens for the game (LogLevel 2), and the game's message
   boxes with its 16-bit call stack (they are its error messages, e.g. "Invalid resource.": see NOTES.md). */
#include "common.h"
#include <stdlib.h>
#include <string.h>

static HANDLE (WINAPI *real_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE (WINAPI *real_CreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static int (WINAPI *real_MessageBoxA)(HWND, LPCSTR, LPCSTR, UINT);
static UINT (WINAPI *real_GetPrivateProfileIntA)(LPCSTR, LPCSTR, INT, LPCSTR);
static DWORD (WINAPI *real_GetPrivateProfileStringA)(LPCSTR, LPCSTR, LPCSTR, LPSTR, DWORD, LPCSTR);

static HANDLE WINAPI my_CreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD fl, HANDLE t)
{
    HANDLE h = real_CreateFileA(name, acc, share, sa, disp, fl, t);
    log_debug("CreateFileA %s acc %lx disp %lu -> %p (%lu)", name, acc, disp, h, h == INVALID_HANDLE_VALUE ? GetLastError() : 0);
    return h;
}

static HANDLE WINAPI my_CreateFileW(LPCWSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD fl, HANDLE t)
{
    HANDLE h = real_CreateFileW(name, acc, share, sa, disp, fl, t);
    DWORD err = GetLastError();
    log_debug("CreateFileW %ls acc %lx disp %lu -> %p (%lu)", name, acc, disp, h, h == INVALID_HANDLE_VALUE ? err : 0);
    SetLastError(err);
    return h;
}

static int WINAPI my_MessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type)
{
    log_line("MessageBox \"%s\": %s", cap ? cap : "", text ? text : "");
    log_stack16("MessageBox");
    return real_MessageBoxA(w, text, cap, type);
}

static UINT WINAPI my_GetPrivateProfileIntA(LPCSTR sec, LPCSTR key, INT def, LPCSTR file)
{
    UINT r = real_GetPrivateProfileIntA(sec, key, def, file);
    log_debug("GetPrivateProfileInt [%s] %s (%d) %s = %u", sec ? sec : "", key ? key : "", def, file ? file : "", r);
    return r;
}

/* The game's folder as the 16-bit program wants it: short names, no backslash at the end */
static int game_dir(char *dir)
{
    DWORD n = GetShortPathNameA(g_game, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) lstrcpyA(dir, g_game);
    n = lstrlenA(dir);
    if (n && dir[n - 1] == '\\') dir[--n] = 0;
    return (int)n;
}

/* One text file of the game: in every line the full path of a file in "...\LKAC" gets the folder where it is now */
static void move_paths(const char *path, const char *dir, int dir_len)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(f, NULL), n = 0;
    char *in = size && size < 0x100000 ? malloc(size) : NULL;
    BOOL ok = in && ReadFile(f, in, size, &n, NULL) && n == size;
    CloseHandle(f);
    size_t lines = 1, len = 0;
    for (DWORD i = 0; ok && i < size; i++) lines += in[i] == '\n';
    char *out = ok ? malloc(size + lines * dir_len) : NULL;
    if (!out) {
        free(in);
        return;
    }
    BOOL changed = FALSE;
    for (DWORD at = 0, next; at < size; at = next) {
        DWORD end = at, from, to = 0;
        while (end < size && in[end] != '\r' && in[end] != '\n') end++;
        next = end;
        while (next < size && (in[next] == '\r' || in[next] == '\n')) next++;
        for (from = at; from + 3 <= end && memcmp(in + from + 1, ":\\", 2); from++) ;
        for (DWORD i = from; i + 5 <= end; i++)
            if (!_memicmp(in + i, "\\LKAC", 5) && (i + 5 == end || in[i + 5] == '\\')) to = i + 5;
        if (to && (to - from != (DWORD)dir_len || _memicmp(in + from, dir, dir_len))) {
            memcpy(out + len, in + at, from - at);
            len += from - at;
            memcpy(out + len, dir, dir_len);
            len += dir_len;
            at = to;
            changed = TRUE;
        }
        memcpy(out + len, in + at, next - at);
        len += next - at;
    }
    if (changed) {
        char tmp[MAX_PATH + 8];
        wsprintfA(tmp, "%s.new", path);
        f = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok = f != INVALID_HANDLE_VALUE && WriteFile(f, out, (DWORD)len, &n, NULL) && n == len;
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        ok = ok && MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
        if (!ok) log_line("%s: error %lu", path, GetLastError());
        else log_line("%s: paths moved to %s", path, dir);
    }
    free(out);
    free(in);
}

/* The program writes full paths in LKAC.INI (each player's folder) and in the players' drawings (*.art): when the game's
   folder has been moved or renamed they are put right, or the drawings would be lost. Before the program starts. */
void follow_folder(void)
{
    char dir[MAX_PATH], path[MAX_PATH], pattern[MAX_PATH];
    WIN32_FIND_DATAA player, art;
    int n = game_dir(dir);
    if (lstrlenA(g_vdm_dir) + 20 >= MAX_PATH || lstrlenA(g_game) + 40 >= MAX_PATH) return;
    wsprintfA(path, "%sWINDOWS\\LKAC.INI", g_vdm_dir);
    move_paths(path, dir, n);
    wsprintfA(pattern, "%s\\*", dir);
    HANDLE p = FindFirstFileA(pattern, &player);
    if (p == INVALID_HANDLE_VALUE) return;
    do {
        if (!(player.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || lstrlenA(player.cFileName) != 8 ||
            strspn(player.cFileName, "0123456789abcdefABCDEF") != 8) continue;
        wsprintfA(pattern, "%s\\%s\\*.art", dir, player.cFileName);
        HANDLE a = FindFirstFileA(pattern, &art);
        if (a == INVALID_HANDLE_VALUE) continue;
        do {
            if (lstrlenA(dir) + lstrlenA(art.cFileName) + 12 >= MAX_PATH) continue;
            wsprintfA(path, "%s\\%s\\%s", dir, player.cFileName, art.cFileName);
            move_paths(path, dir, n);
        } while (FindNextFileA(a, &art));
        FindClose(a);
    } while (FindNextFileA(p, &player));
    FindClose(p);
}

static DWORD WINAPI my_GetPrivateProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR def, LPSTR out, DWORD n, LPCSTR file)
{
    DWORD r = real_GetPrivateProfileStringA(sec, key, def, out, n, file);
    if (sec && key && n && !lstrcmpiA(sec, "Names") && !lstrcmpiA(key, "Directory")) {
        char dir[MAX_PATH];     /* where the game is: its setup wrote it in LKAC.INI */
        game_dir(dir);
        lstrcpynA(out, dir, n);
        r = lstrlenA(out);
    }
    log_debug("GetPrivateProfileString [%s] %s (%s) %s = %s", sec ? sec : "", key ? key : "(all)", def ? def : "", file ? file : "",
              key ? out : "...");
    return r;
}

#include <mmsystem.h>
static HMMIO (WINAPI *real_mmioOpenA)(LPSTR, LPMMIOINFO, DWORD);
static LONG (WINAPI *real_mmioRead)(HMMIO, HPSTR, LONG);
static LONG (WINAPI *real_mmioSeek)(HMMIO, LONG, int);
static MMRESULT (WINAPI *real_mmioClose)(HMMIO, UINT);

static HMMIO WINAPI my_mmioOpenA(LPSTR name, LPMMIOINFO info, DWORD fl)
{
    HMMIO h = real_mmioOpenA(name, info, fl);
    log_debug("mmioOpen %s flags %lx io %p buf %ld -> %p", name ? name : "", fl, info ? (void *)info->pIOProc : NULL,
              info ? info->cchBuffer : 0, (void *)h);
    return h;
}

static LONG WINAPI my_mmioRead(HMMIO h, HPSTR buf, LONG n)
{
    LONG r = real_mmioRead(h, buf, n);
    log_debug("mmioRead %p %ld -> %ld", (void *)h, n, r);
    return r;
}

static LONG WINAPI my_mmioSeek(HMMIO h, LONG off, int org)
{
    LONG r = real_mmioSeek(h, off, org);
    if (org != SEEK_CUR || off) log_debug("mmioSeek %p %ld/%d -> %ld", (void *)h, off, org, r);
    return r;
}

static MMRESULT WINAPI my_mmioClose(HMMIO h, UINT fl)
{
    log_debug("mmioClose %p", (void *)h);
    return real_mmioClose(h, fl);
}

/* the game's two fonts, which its setup installed in Windows: here for this process only */
void system_fonts(void)
{
    static const char *const names[] = { "FAJM____.TTF", "HYENRG__.TTF" };
    for (int i = 0; i < 2; i++) {
        char path[MAX_PATH];
        wsprintfA(path, "%s%s", g_game, names[i]);
        if (!AddFontResourceExA(path, FR_PRIVATE, NULL)) log_line("font %s not loaded", path);
    }
}

/* ---- the program's own code ----
   Two repairs, made in the emulator's view of the program file (private copies of those pages: the file stays
   as it is).
   - Which picture is under a click (seg6:c260, all the moving figures: Simba in the maze...) is read from the
     picture's bitmap, for 1, 8, 15, 16 and 24 bits a pixel. Today's screens have 32: the answer was always
     "none". The case for 24 bits becomes the one for 32.
   - The date on the certificate: the year is 1900 + the year's last two figures, "1926" for 2026. tm_year
     already counts from 1900: the division by 100 goes away (four places). */
static LPVOID (WINAPI *real_MapViewOfFile)(HANDLE, DWORD, DWORD, DWORD, SIZE_T);

static BYTE *find_bytes(BYTE *p, size_t n, const BYTE *what, size_t len)
{
    for (BYTE *end = p + n; n >= len && (p = memchr(p, what[0], end - p - len + 1)) != NULL; p++) {
        if (!memcmp(p, what, len)) return p;
        if (p + len >= end) break;
    }
    return NULL;
}

static int patch_years(BYTE *p, SIZE_T n)
{
    static const BYTE in_ax[] = { 0xB9, 0x64, 0x00, 0x99, 0xF7, 0xF9, 0x8B, 0xC2, 0x05, 0x6C, 0x07 };
    static const BYTE in_dx[] = { 0xB9, 0x64, 0x00, 0x99, 0xF7, 0xF9, 0x81, 0xC2, 0x6C, 0x07 };
    int count = 0;
    BYTE *a;
    while ((a = find_bytes(p, n, in_ax, sizeof in_ax)) != NULL) {       /* cwd; idiv cx; mov ax,dx; add ax,1900 */
        memset(a + 3, 0x90, 5);
        count++;
    }
    while ((a = find_bytes(p, n, in_dx, sizeof in_dx)) != NULL) {       /* cwd; idiv cx; add dx,1900 */
        a[3] = 0x8B, a[4] = 0xD0, a[5] = 0x90;                          /* mov dx,ax; nop */
        count++;
    }
    return count;
}

static void patch_code(BYTE *p, SIZE_T n)
{
    static const BYTE offset[] = { 0x6B, 0x46, 0x0A, 0x03, 0x99 };                       /* imul ax,[bp+0Ah],3; cwd */
    static const BYTE depth[] = { 0x3D, 0x18, 0x00, 0x75, 0x03, 0xE9, 0x40, 0xFF };      /* cmp ax,24; jne; jmp */
    BYTE *a = find_bytes(p, n, offset, sizeof offset);
    if (!a || a + 0xC0 > p + n || memcmp(a + 0xB8, depth, sizeof depth)) return;
    DWORD old;
    if (!VirtualProtect(p, n, PAGE_WRITECOPY, &old)) {
        log_line("the program's code cannot be repaired: error %lu", GetLastError());
        return;
    }
    a[3] = 4;
    a[0xB8 + 1] = 32;
    int years = patch_years(p, n);
    /* The emulator takes the size of the file from VirtualQuery, which stops where the protection changes: with
       one page different, the rest of the program would be missing. One protection for the whole view. */
    VirtualProtect(p, n, PAGE_READONLY, &old);
    log_line("program repaired: clicks on the moving figures, year of the date (%d of 4 places)", years);
}

static LPVOID WINAPI my_MapViewOfFile(HANDLE f, DWORD access, DWORD high, DWORD low, SIZE_T n)
{
    BYTE *p = real_MapViewOfFile(f, access, high, low, n);
    MEMORY_BASIC_INFORMATION mi;
    if (p && VirtualQuery(p, &mi, sizeof mi)) patch_code(p, mi.RegionSize);
    return p;
}

void system_install_hooks(HMODULE mod)
{
#define HOOK(dll, fn) hook_iat(mod, dll, #fn, my_##fn, (void **)&real_##fn)
    HOOK("kernel32.dll", CreateFileA);
    HOOK("kernel32.dll", CreateFileW);
    HOOK("kernel32.dll", MapViewOfFile);
    HOOK("kernel32.dll", GetPrivateProfileIntA);
    HOOK("kernel32.dll", GetPrivateProfileStringA);
    HOOK("user32.dll", MessageBoxA);
    HOOK("winmm.dll", mmioOpenA);
    HOOK("winmm.dll", mmioRead);
    HOOK("winmm.dll", mmioSeek);
    HOOK("winmm.dll", mmioClose);
#undef HOOK
}
