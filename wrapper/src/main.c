/* Entry point of our winmm.dll: passes winmm to the system DLL and hooks the imports of otvdm's modules. */
#include "common.h"
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char g_root[MAX_PATH];
char g_game[MAX_PATH];
char g_vdm_dir[MAX_PATH];
char g_ini[MAX_PATH];
HMODULE g_winmm;

/* The IAT slot of dll!fn in mod: by name, else (imports by ordinal) by the address the loader put there. NULL when
   the module does not import it. */
static ULONG_PTR *find_slot(HMODULE mod, const char *dll, const char *fn)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return NULL;
    HMODULE target = GetModuleHandleA(dll);
    ULONG_PTR addr = target ? (ULONG_PTR)GetProcAddress(target, fn) : 0;
    ULONG_PTR *by_addr = NULL;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        BOOL same_dll = !lstrcmpiA((char *)base + d->Name, dll);
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *addrs = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            if (same_dll && !IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) &&
                !lstrcmpA((char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, fn))
                return &addrs->u1.Function;
            if (addr && addrs->u1.Function == addr && !by_addr) by_addr = &addrs->u1.Function;
        }
    }
    return by_addr;
}

BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig)
{
    ULONG_PTR *slot = find_slot(mod, dll, fn);
    if (!slot) {
        log_trace("hook_iat: %s!%s not imported", dll, fn);
        return FALSE;
    }
    if (*slot == (ULONG_PTR)repl) return TRUE;
    DWORD old;
    VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old);
    if (orig && !*orig) *orig = (void *)*slot;
    *slot = (ULONG_PTR)repl;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return TRUE;
}

void root_path(char *out, const char *name)
{
    lstrcpynA(out, g_root, MAX_PATH);
    lstrcpynA(out + lstrlenA(out), name, MAX_PATH - lstrlenA(out));
}

DWORD setting_str(const char *section, const char *key, const char *def, char *out, DWORD n)
{
    return GetPrivateProfileStringA(section, key, def, out, n, g_ini);
}

int setting_int(const char *section, const char *key, int def)
{
    return (int)GetPrivateProfileIntA(section, key, def, g_ini);
}

/* at level 2 crashes are logged where they happen: the exception and the code addresses on the stack */
static void where(DWORD_PTR addr, char *out, size_t n)
{
    HMODULE mod = NULL;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)addr, &mod) && GetModuleFileNameA(mod, name, MAX_PATH)) {
        const char *base = strrchr(name, '\\');
        snprintf(out, n, "%s+%lX", base ? base + 1 : name, (unsigned long)(addr - (DWORD_PTR)mod));
    } else {
        snprintf(out, n, "%08lX", (unsigned long)addr);
    }
}

void log_stack(const char *what, const DWORD *sp)
{
    char at[MAX_PATH + 32], line[1024];
    int len = snprintf(line, sizeof line, "%s; stack:", what);
    for (int i = 0; i < 64 && len < (int)sizeof line - 80; i++) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(sp + i, &mi, sizeof mi) || mi.State != MEM_COMMIT) break;
        DWORD v = sp[i];
        if (v < 0x10000 || !VirtualQuery((void *)(DWORD_PTR)v, &mi, sizeof mi) || mi.Type != MEM_IMAGE ||
            !(mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)))
            continue;
        where(v, at, sizeof at);
        len += snprintf(line + len, sizeof line - len, " %s", at);
    }
    log_line("%s", line);
}

static LONG CALLBACK log_exception(EXCEPTION_POINTERS *e)
{
    DWORD code = e->ExceptionRecord->ExceptionCode;
    /* C++ exceptions, debugger notices, and the faults otvdm's CPU emulator raises and handles itself */
    if (code == 0xE06D7363 || code == 0x40010006 || code == 0x4001000A || code == 0x406D1388 || code < 0x80000000)
        return EXCEPTION_CONTINUE_SEARCH;
    char at[MAX_PATH + 32], what[MAX_PATH + 64];
    where((DWORD_PTR)e->ExceptionRecord->ExceptionAddress, at, sizeof at);
    snprintf(what, sizeof what, "exception %08lX at %s", code, at);
    log_stack(what, (const DWORD *)e->ContextRecord->Esp);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void install_hooks(HMODULE mod)
{
    system_install_hooks(mod);
    screen_install_hooks(mod);
    video_install_hooks(mod);
    audio_install_hooks(mod);
}

/* ---- otvdm loads its Win16 modules as the program needs them, hence the LoadLibrary hooks ---- */
static HMODULE g_self;
static HMODULE g_hooked[128];
static int g_nhooked;
static HMODULE (WINAPI *real_LoadLibraryA)(LPCSTR);
static HMODULE (WINAPI *real_LoadLibraryW)(LPCWSTR);
static HMODULE (WINAPI *real_LoadLibraryExA)(LPCSTR, HANDLE, DWORD);
static HMODULE (WINAPI *real_LoadLibraryExW)(LPCWSTR, HANDLE, DWORD);

static HMODULE WINAPI my_LoadLibraryA(LPCSTR name)
{
    HMODULE m = real_LoadLibraryA(name);
    hook_new_modules();
    return m;
}

static HMODULE WINAPI my_LoadLibraryW(LPCWSTR name)
{
    HMODULE m = real_LoadLibraryW(name);
    hook_new_modules();
    return m;
}

#define AS_DATA (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)

static HMODULE WINAPI my_LoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags)
{
    HMODULE m = real_LoadLibraryExA(name, file, flags);
    if (m && !(flags & AS_DATA)) hook_new_modules();
    return m;
}

static HMODULE WINAPI my_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags)
{
    HMODULE m = real_LoadLibraryExW(name, file, flags);
    if (m && !(flags & AS_DATA)) hook_new_modules();
    return m;
}

/* every module of otvdm's folder and of Windows' AVI player not hooked yet (not us) */
void hook_new_modules(void)
{
    HMODULE mods[512];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &bytes)) return;
    for (DWORD i = 0; i < bytes / sizeof mods[0] && i < ARRAYSIZE(mods); i++) {
        HMODULE m = mods[i];
        char path[MAX_PATH];
        if (m == g_self || !GetModuleFileNameA(m, path, MAX_PATH)) continue;
        const char *name = strrchr(path, '\\');
        name = name ? name + 1 : path;
        BOOL player = !_stricmp(name, "mciavi32.dll") || !_stricmp(name, "msvfw32.dll");
        if (!player && _strnicmp(path, g_vdm_dir, strlen(g_vdm_dir))) continue;
        BOOL done = FALSE;
        for (int k = 0; k < g_nhooked && !done; k++) done = g_hooked[k] == m;
        /* Windows unloads its AVI player with each film and may load it again at the same address: always look again */
        if (done && !player) continue;
        if (!done && g_nhooked < (int)ARRAYSIZE(g_hooked)) {
            g_hooked[g_nhooked++] = m;
            log_debug("module %s: hooked", name);
        }
        install_hooks(m);
        hook_iat(m, "kernel32.dll", "LoadLibraryA", my_LoadLibraryA, NULL);
        hook_iat(m, "kernel32.dll", "LoadLibraryW", my_LoadLibraryW, NULL);
        hook_iat(m, "kernel32.dll", "LoadLibraryExA", my_LoadLibraryExA, NULL);
        hook_iat(m, "kernel32.dll", "LoadLibraryExW", my_LoadLibraryExW, NULL);
    }
}

/* the program otvdm runs: the first argument that is not an option; FALSE without one */
static BOOL vdm_program(char *out)
{
    const char *p = GetCommandLineA();
    BOOL first = TRUE;
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) return FALSE;
        char arg[MAX_PATH];
        size_t n = 0;
        BOOL quoted = FALSE;
        for (; *p && (quoted || (*p != ' ' && *p != '\t')); p++) {
            if (*p == '"') quoted = !quoted;
            else if (n < MAX_PATH - 1) arg[n++] = *p;
        }
        arg[n] = 0;
        if (first) first = FALSE;
        else if (arg[0] != '-' && arg[0] != '/') return GetFullPathNameA(arg, MAX_PATH, out, NULL) != 0;
    }
}

static void parent_dir(char *path)   /* "...\a\b\" -> "...\a\" */
{
    int n = lstrlenA(path);
    if (n > 0) path[n - 1] = 0;
    char *slash = strrchr(path, '\\');
    if (slash) slash[1] = 0;
}

/* otvdm's LoadBitmap goes through a file in the temporary folder: ours, not the user's */
static void temp_folder(void)
{
    char dir[MAX_PATH];
    lstrcpynA(dir, g_vdm_dir, MAX_PATH - 16);
    lstrcatA(dir, "WINDOWS\\TEMP");
    if (!CreateDirectoryA(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        log_line("temporary folder %s: error %lu", dir, GetLastError());
        return;
    }
    SetEnvironmentVariableA("TEMP", dir);
    SetEnvironmentVariableA("TMP", dir);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) release_mouse();
    if (reason != DLL_PROCESS_ATTACH) return TRUE;

    char sys[MAX_PATH];
    GetSystemDirectoryA(sys, MAX_PATH);   /* SysWOW64 for us: the file system redirector maps it */
    lstrcatA(sys, "\\winmm.dll");
    HMODULE real = LoadLibraryA(sys);
    if (!real) return FALSE;
    winmm_forward_init(real);
    g_winmm = real;
    g_self = inst;

    GetModuleFileNameA(NULL, g_vdm_dir, MAX_PATH);
    char *slash = strrchr(g_vdm_dir, '\\');
    if (slash) slash[1] = 0;
    char program[MAX_PATH] = "";
    if (vdm_program(program)) {
        lstrcpyA(g_game, program);
        slash = strrchr(g_game, '\\');
        if (slash) slash[1] = 0;
    } else {
        lstrcpyA(g_game, g_vdm_dir);
    }
    lstrcpyA(g_root, g_vdm_dir);   /* otvdm\ sits in the top folder */
    parent_dir(g_root);
    root_path(g_ini, "LionKingActivityCenter.ini");
    log_open();
    if (g_log_level >= 2) AddVectoredExceptionHandler(1, log_exception);
    log_line("Lion King Activity Center Revived: otvdm %s, program %s", g_vdm_dir, program[0] ? program : "(none)");
    temp_folder();
    if (program[0]) follow_folder();
    screen_init();
    system_fonts();

    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    real_LoadLibraryA = (void *)GetProcAddress(k32, "LoadLibraryA");
    real_LoadLibraryW = (void *)GetProcAddress(k32, "LoadLibraryW");
    real_LoadLibraryExA = (void *)GetProcAddress(k32, "LoadLibraryExA");
    real_LoadLibraryExW = (void *)GetProcAddress(k32, "LoadLibraryExW");
    hook_new_modules();
    return TRUE;
}
