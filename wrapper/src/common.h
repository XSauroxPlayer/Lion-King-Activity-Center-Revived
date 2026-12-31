/* Lion King Activity Center Revived: our winmm.dll, loaded by otvdm (winevdm), which runs the unchanged 16-bit LKAC.EXE
   (Gryphon Software for Disney Interactive, 1996). */
#pragma once
#include <windows.h>

/* log.c: LionKingActivityCenter_log.txt in the game's top folder. LKAC_LOG_LEVEL (or [Debug] LogLevel) 0 off, 1 (default)
   important, 2 debug, 3 trace. */
extern int g_log_level;
void log_open(void);
void log_line(const char *fmt, ...);
void log_stack(const char *what, const DWORD *sp);   /* what, then the code addresses on the stack */
#define log_debug(...) do { if (g_log_level >= 2) log_line(__VA_ARGS__); } while (0)
#define log_trace(...) do { if (g_log_level >= 3) log_line(__VA_ARGS__); } while (0)

/* main.c. Hooks go into every module of otvdm's folder (krnl386.exe16, user.exe16, gdi.exe16...: 32-bit DLLs that
   call Windows for the 16-bit program), also those loaded later, so each install function may run more than once. */
extern char g_root[MAX_PATH];     /* the game's top folder (LionKingActivityCenter.ini, the log), trailing backslash */
extern char g_game[MAX_PATH];     /* the 16-bit program's folder (LKAC\), trailing backslash */
extern char g_vdm_dir[MAX_PATH];  /* otvdm's folder, trailing backslash */
extern char g_ini[MAX_PATH];      /* LionKingActivityCenter.ini */
void hook_new_modules(void);     /* hooks the modules loaded since the last time */
BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig);
void root_path(char *out, const char *name);  /* name relative to the top folder -> full path */
DWORD setting_str(const char *section, const char *key, const char *def, char *out, DWORD n);
int setting_int(const char *section, const char *key, int def);

extern HMODULE g_winmm;            /* the system winmm.dll */

/* winmm_fwd.c (generated) */
void winmm_forward_init(HMODULE sys);

/* vdm.c: the 16-bit program's call stack (return addresses and arguments) into the log */
typedef struct { WORD ip, args[8]; } Frame16;   /* a return address and the words after it */
extern Frame16 g_frames16[16];
extern int g_nframes16;
void log_stack16(const char *what);
void log_mem16(const char *what, WORD sel, WORD off, int before, int count);

void video_install_hooks(HMODULE mod);   /* the films: MCI and the ARBC codec */
void audio_install_hooks(HMODULE mod);   /* LKAC_NOSOUND=1: no sound card (tests) */
/* screen.c: the game's 640x480 picture and its mouse, at the window's size */
#define GAME_W 640
#define GAME_H 480
void screen_init(void);
void screen_install_hooks(HMODULE mod);
void release_mouse(void);
BOOL screen_capture(HDC dst);             /* the picture as it is now, GAME_W x GAME_H */

/* present.c: shows the picture scaled into the game's window (Direct3D 11 or GDI) */
void present_config(void);
void present_start(HWND hwnd);
void present_dirty(void);                /* the picture changed */
void present_dest(HWND hwnd, RECT *r);   /* where it is shown in the client area */
void system_fonts(void);
void follow_folder(void);         /* paths in the players' files, when the game has been moved */
void system_install_hooks(HMODULE mod);  /* system.c: files, INI keys and error boxes into the log */
