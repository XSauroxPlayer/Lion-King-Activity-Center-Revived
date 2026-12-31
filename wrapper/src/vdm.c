/* Looking into the 16-bit program from otvdm's 32-bit side: its call stack, for the log. */
#include "common.h"
#include <stdio.h>
#include <string.h>

static void *(WINAPI *p_MapSL)(DWORD segptr);
static void *(__cdecl *p_getWOW32Reserved)(void);   /* krnl386.exe16 keeps it per thread (WOW64 owns the TEB field) */

/* the 16-bit frame Wine keeps while 16-bit code is in a 32-bit call: TEB->WOW32Reserved (fs:[0xC0]) is its
   SEGPTR (otvdm: krnl386's getWOW32Reserved), and the frame ends with the caller's bp, ip and cs (STACK16FRAME) */
#pragma pack(push, 1)
typedef struct {
    DWORD frame32, edx, ecx, ebp;
    WORD ds, es, fs, gs;
    DWORD callfrom_ip, module_cs, relay;
    WORD entry_ip;
    DWORD entry_point;
    WORD bp, ip, cs;
} Stack16Frame;
#pragma pack(pop)

static BOOL readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mi;
    return p && VirtualQuery(p, &mi, sizeof mi) && mi.State == MEM_COMMIT &&
           (const BYTE *)p + n <= (const BYTE *)mi.BaseAddress + mi.RegionSize &&
           !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}

Frame16 g_frames16[16];
int g_nframes16;

void log_stack16(const char *what)
{
    g_nframes16 = 0;
    HMODULE k = GetModuleHandleA("krnl386.exe16");
    if (!p_MapSL) p_MapSL = (void *)GetProcAddress(k, "MapSL");
    if (!p_getWOW32Reserved) p_getWOW32Reserved = (void *)GetProcAddress(k, "getWOW32Reserved");
    DWORD segptr = p_getWOW32Reserved ? (DWORD)(DWORD_PTR)p_getWOW32Reserved() : 0;
    if (!p_MapSL || !segptr) {
        log_line("%s: no 16-bit stack", what);
        return;
    }
    WORD ss = HIWORD(segptr);
    const Stack16Frame *f = p_MapSL(segptr);
    if (!readable(f, sizeof *f)) {
        log_line("%s: 16-bit frame %08lx not readable (%p)", what, segptr, (const void *)f);
        return;
    }
    char line[2048];
    int len = snprintf(line, sizeof line, "%s: 16-bit stack ss %04x, called from %04x:%04x", what, ss, f->cs, f->ip);
    WORD bp = f->bp;
    for (int depth = 0; depth < 16 && bp && len < (int)sizeof line - 200; depth++) {
        const WORD *w = p_MapSL(MAKELONG(bp & ~1, ss));
        if (!readable(w, 16 * 2)) break;
        BOOL far_frame = bp & 1;   /* MS C marks far frames with an odd saved bp */
        WORD next = w[0], ip = w[1], cs = far_frame ? w[2] : 0;
        const WORD *args = w + (far_frame ? 3 : 2);
        g_frames16[g_nframes16].ip = ip;
        memcpy(g_frames16[g_nframes16++].args, w + 2, sizeof g_frames16[0].args);
        len += snprintf(line + len, sizeof line - len, " | %s%04x:%04x args %04x %04x %04x %04x %04x %04x",
                        far_frame ? "" : "near ", cs, ip, args[0], args[1], args[2], args[3], args[4], args[5]);
        if ((next & ~1) <= (bp & ~1)) break;
        bp = next;
    }
    log_line("%s", line);
}

/* bytes of 16-bit memory at sel:off, from off - before, into the log */
void log_mem16(const char *what, WORD sel, WORD off, int before, int count)
{
    if (!p_MapSL) return;
    const BYTE *b = p_MapSL(MAKELONG((WORD)(off - before), sel));
    if (!readable(b, count)) {
        log_line("%s %04x:%04x not readable", what, sel, off);
        return;
    }
    char line[4096];
    int len = snprintf(line, sizeof line, "%s %04x:%04x-%d:", what, sel, off, before);
    for (int i = 0; i < count && len < (int)sizeof line - 8; i++)
        len += snprintf(line + len, sizeof line - len, "%s%02x", i == before ? " [" : " ", b[i]);
    log_line("%s", line);
}
