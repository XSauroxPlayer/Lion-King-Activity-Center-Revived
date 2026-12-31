/* LKAC_NOSOUND=1 (set by the test tools): a silent sound card. Tests must not play on the user's speakers, and no
   real device may be opened: Windows keeps a registry entry for every program that opens one
   (HKCU\Software\Microsoft\Internet Explorer\LowRegistry\Audio\PolicyConfig\PropertyStore), and the volume calls
   that name a device by number change the program's volume, which Windows keeps too.
   The game's mixer (GRYPHMIX.DLL) and the films need a sound card, though: they keep time by the wave buffers it
   plays. So the silent card takes wave buffers and gives them
   back when they would have finished playing, with the driver's notifications (WOM_OPEN/DONE/CLOSE); MIDI messages
   are taken and dropped. */
#include "common.h"
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>

static BOOL (WINAPI *real_DriverCallback)(DWORD_PTR, DWORD, HDRVR, DWORD, DWORD_PTR, DWORD_PTR, DWORD_PTR);

static void notify(DWORD_PTR cb, DWORD open_flags, void *dev, UINT msg, DWORD_PTR inst, DWORD_PTR p1)
{
    if (cb && real_DriverCallback)
        real_DriverCallback(cb, HIWORD(open_flags), (HDRVR)dev, msg, inst, p1, 0);
}

/* ---- wave out ---- */
typedef struct {
    DWORD magic;
    WAVEFORMATEX fmt;
    DWORD_PTR cb, inst;
    DWORD flags;
    CRITICAL_SECTION lock;
    WAVEHDR *queue[256];
    int nqueue;
    DWORD started;          /* tick the head buffer began "playing" */
    DWORD played;           /* bytes finished */
    BOOL paused, closing;
    DWORD volume;
    HANDLE wake, thread;
} Wave;
#define WAVE_MAGIC 0x57415645

static Wave *wave_of(HWAVEOUT h)
{
    Wave *w = (Wave *)h;
    return w && !IsBadReadPtr(w, sizeof *w) && w->magic == WAVE_MAGIC ? w : NULL;
}

static DWORD g_speed = 1;       /* LKAC_NOSOUND=2..9: the silent card plays that many times faster, for quick tests */

static DWORD ticks(void) { return GetTickCount() * g_speed; }

static DWORD buffer_ms(const Wave *w, const WAVEHDR *h)
{
    DWORD rate = w->fmt.nAvgBytesPerSec ? w->fmt.nAvgBytesPerSec : 22050;
    DWORD loops = (h->dwFlags & WHDR_BEGINLOOP) && h->dwLoops > 1 ? h->dwLoops : 1;
    return (DWORD)((ULONGLONG)h->dwBufferLength * 1000 * loops / rate);
}

/* takes the head buffer off the queue; the caller notifies outside the lock */
static WAVEHDR *pop_head(Wave *w)
{
    WAVEHDR *h = w->queue[0];
    memmove(w->queue, w->queue + 1, (w->nqueue - 1) * sizeof w->queue[0]);
    w->nqueue--;
    w->played += h->dwBufferLength;
    h->dwFlags = (h->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
    w->started = ticks();
    return h;
}

static DWORD WINAPI wave_thread(void *arg)
{
    Wave *w = arg;
    for (;;) {
        DWORD wait = INFINITE;
        WAVEHDR *done = NULL;
        EnterCriticalSection(&w->lock);
        if (w->closing) {
            LeaveCriticalSection(&w->lock);
            return 0;
        }
        if (w->nqueue && !w->paused) {
            DWORD len = buffer_ms(w, w->queue[0]), gone = ticks() - w->started;
            if (gone >= len) done = pop_head(w);
            else wait = (len - gone + g_speed - 1) / g_speed;
        }
        LeaveCriticalSection(&w->lock);
        if (done) {
            notify(w->cb, w->flags, w, WOM_DONE, w->inst, (DWORD_PTR)done);
            continue;
        }
        WaitForSingleObject(w->wake, wait);
    }
}

static MMRESULT WINAPI my_waveOutOpen(LPHWAVEOUT h, UINT id, LPCWAVEFORMATEX fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id;
    if (!fmt) return MMSYSERR_INVALPARAM;
    if (fmt->wFormatTag != WAVE_FORMAT_PCM) return WAVERR_BADFORMAT;
    if (fl & WAVE_FORMAT_QUERY) return MMSYSERR_NOERROR;
    Wave *w = calloc(1, sizeof *w);
    w->magic = WAVE_MAGIC;
    w->fmt = *fmt;
    w->fmt.cbSize = 0;
    w->cb = cb, w->inst = inst, w->flags = fl;
    w->volume = 0xFFFFFFFF;
    InitializeCriticalSection(&w->lock);
    w->wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    w->thread = CreateThread(NULL, 0, wave_thread, w, 0, NULL);
    if (h) *h = (HWAVEOUT)w;
    log_debug("audio: waveOutOpen %lu Hz %u bit %u ch -> silent device %p", fmt->nSamplesPerSec, fmt->wBitsPerSample,
              fmt->nChannels, (void *)w);
    notify(cb, fl, w, WOM_OPEN, inst, 0);
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutPrepareHeader(HWAVEOUT h, LPWAVEHDR hdr, UINT n)
{
    (void)n;
    if (!wave_of(h) || !hdr) return MMSYSERR_INVALHANDLE;
    hdr->dwFlags = (hdr->dwFlags | WHDR_PREPARED) & ~WHDR_DONE;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutUnprepareHeader(HWAVEOUT h, LPWAVEHDR hdr, UINT n)
{
    (void)n;
    if (!wave_of(h) || !hdr) return MMSYSERR_INVALHANDLE;
    if (hdr->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    hdr->dwFlags &= ~WHDR_PREPARED;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutWrite(HWAVEOUT h, LPWAVEHDR hdr, UINT n)
{
    (void)n;
    Wave *w = wave_of(h);
    if (!w || !hdr) return MMSYSERR_INVALHANDLE;
    if (!(hdr->dwFlags & WHDR_PREPARED)) return WAVERR_UNPREPARED;
    EnterCriticalSection(&w->lock);
    if (w->nqueue >= (int)ARRAYSIZE(w->queue)) {
        LeaveCriticalSection(&w->lock);
        return MMSYSERR_NOMEM;
    }
    hdr->dwFlags = (hdr->dwFlags | WHDR_INQUEUE) & ~WHDR_DONE;
    if (!w->nqueue) w->started = ticks();
    w->queue[w->nqueue++] = hdr;
    LeaveCriticalSection(&w->lock);
    SetEvent(w->wake);
    return MMSYSERR_NOERROR;
}

/* every queued buffer back at once, as done */
static void wave_flush(Wave *w)
{
    for (;;) {
        EnterCriticalSection(&w->lock);
        WAVEHDR *done = w->nqueue ? pop_head(w) : NULL;
        LeaveCriticalSection(&w->lock);
        if (!done) break;
        notify(w->cb, w->flags, w, WOM_DONE, w->inst, (DWORD_PTR)done);
    }
}

static MMRESULT WINAPI my_waveOutReset(HWAVEOUT h)
{
    Wave *w = wave_of(h);
    if (!w) return MMSYSERR_INVALHANDLE;
    wave_flush(w);
    EnterCriticalSection(&w->lock);
    w->played = 0, w->paused = FALSE;
    LeaveCriticalSection(&w->lock);
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutClose(HWAVEOUT h)
{
    Wave *w = wave_of(h);
    if (!w) return MMSYSERR_INVALHANDLE;
    if (w->nqueue) return WAVERR_STILLPLAYING;
    EnterCriticalSection(&w->lock);
    w->closing = TRUE;
    LeaveCriticalSection(&w->lock);
    SetEvent(w->wake);
    if (GetCurrentThreadId() != GetThreadId(w->thread)) WaitForSingleObject(w->thread, 2000);
    CloseHandle(w->thread);
    CloseHandle(w->wake);
    notify(w->cb, w->flags, w, WOM_CLOSE, w->inst, 0);
    w->magic = 0;   /* the memory stays: a late call with the old handle finds no device */
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutPause(HWAVEOUT h)
{
    Wave *w = wave_of(h);
    if (!w) return MMSYSERR_INVALHANDLE;
    w->paused = TRUE;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutRestart(HWAVEOUT h)
{
    Wave *w = wave_of(h);
    if (!w) return MMSYSERR_INVALHANDLE;
    EnterCriticalSection(&w->lock);
    w->paused = FALSE;
    w->started = ticks();
    LeaveCriticalSection(&w->lock);
    SetEvent(w->wake);
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutBreakLoop(HWAVEOUT h)
{
    return wave_of(h) ? MMSYSERR_NOERROR : MMSYSERR_INVALHANDLE;
}

static MMRESULT WINAPI my_waveOutGetPosition(HWAVEOUT h, LPMMTIME t, UINT n)
{
    (void)n;
    Wave *w = wave_of(h);
    if (!w || !t) return MMSYSERR_INVALHANDLE;
    EnterCriticalSection(&w->lock);
    DWORD bytes = w->played;
    if (w->nqueue && !w->paused) {
        DWORD rate = w->fmt.nAvgBytesPerSec ? w->fmt.nAvgBytesPerSec : 22050;
        DWORD in_head = (DWORD)((ULONGLONG)(ticks() - w->started) * rate / 1000);
        bytes += min(in_head, w->queue[0]->dwBufferLength);
    }
    LeaveCriticalSection(&w->lock);
    DWORD align = w->fmt.nBlockAlign ? w->fmt.nBlockAlign : 1;
    bytes -= bytes % align;
    if (t->wType == TIME_SAMPLES) t->u.sample = bytes / align;
    else if (t->wType == TIME_MS) t->u.ms = (DWORD)((ULONGLONG)bytes * 1000 / max(w->fmt.nAvgBytesPerSec, 1));
    else t->wType = TIME_BYTES, t->u.cb = bytes;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutGetVolume(HWAVEOUT h, LPDWORD v)
{
    Wave *w = wave_of(h);
    if (v) *v = w ? w->volume : 0xFFFFFFFF;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutSetVolume(HWAVEOUT h, DWORD v)
{
    Wave *w = wave_of(h);
    if (w) w->volume = v;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutGetDevCapsA(UINT_PTR id, LPWAVEOUTCAPSA caps, UINT n)
{
    log_debug("audio: waveOutGetDevCaps %d size %u", (int)id, n);
    if (!caps || n < sizeof *caps) return MMSYSERR_INVALPARAM;
    memset(caps, 0, sizeof *caps);
    caps->wMid = 1, caps->wPid = 1;
    lstrcpyA(caps->szPname, "Silent sound card");
    caps->dwFormats = 0xFFF;   /* every WAVE_FORMAT_* of 11/22/44 kHz, 8/16 bit, mono/stereo */
    caps->wChannels = 2;
    caps->dwSupport = WAVECAPS_VOLUME | WAVECAPS_LRVOLUME | WAVECAPS_SAMPLEACCURATE;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutGetID(HWAVEOUT h, LPUINT id)
{
    if (!wave_of(h)) return MMSYSERR_INVALHANDLE;
    if (id) *id = 0;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_waveOutMessage(HWAVEOUT h, UINT msg, DWORD_PTR a, DWORD_PTR b)
{
    (void)h; (void)msg; (void)a; (void)b;
    return MMSYSERR_NOTSUPPORTED;
}

static UINT WINAPI my_one_device(void) { log_debug("audio: device count asked: 1"); return 1; }
static UINT WINAPI my_no_devices(void) { return 0; }

/* ---- MIDI out: messages dropped ---- */
typedef struct { DWORD magic; DWORD_PTR cb, inst; DWORD flags; DWORD volume; } Midi;
#define MIDI_MAGIC 0x4D494449

static Midi *midi_of(HMIDIOUT h)
{
    Midi *m = (Midi *)h;
    return m && !IsBadReadPtr(m, sizeof *m) && m->magic == MIDI_MAGIC ? m : NULL;
}

static MMRESULT WINAPI my_midiOutOpen(LPHMIDIOUT h, UINT id, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    Midi *m = calloc(1, sizeof *m);
    m->magic = MIDI_MAGIC, m->cb = cb, m->inst = inst, m->flags = fl, m->volume = 0xFFFFFFFF;
    if (h) *h = (HMIDIOUT)m;
    log_debug("audio: midiOutOpen %d -> silent device %p", (int)id, (void *)m);
    notify(cb, fl, m, MOM_OPEN, inst, 0);
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutClose(HMIDIOUT h)
{
    Midi *m = midi_of(h);
    if (!m) return MMSYSERR_INVALHANDLE;
    notify(m->cb, m->flags, m, MOM_CLOSE, m->inst, 0);
    m->magic = 0;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutShortMsg(HMIDIOUT h, DWORD msg)
{
    (void)msg;
    return midi_of(h) ? MMSYSERR_NOERROR : MMSYSERR_INVALHANDLE;
}

static MMRESULT WINAPI my_midiOutPrepareHeader(HMIDIOUT h, LPMIDIHDR hdr, UINT n)
{
    (void)n;
    if (!midi_of(h) || !hdr) return MMSYSERR_INVALHANDLE;
    hdr->dwFlags |= MHDR_PREPARED;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutUnprepareHeader(HMIDIOUT h, LPMIDIHDR hdr, UINT n)
{
    (void)n;
    if (!midi_of(h) || !hdr) return MMSYSERR_INVALHANDLE;
    hdr->dwFlags &= ~MHDR_PREPARED;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutLongMsg(HMIDIOUT h, LPMIDIHDR hdr, UINT n)
{
    (void)n;
    Midi *m = midi_of(h);
    if (!m || !hdr) return MMSYSERR_INVALHANDLE;
    hdr->dwFlags |= MHDR_DONE;
    notify(m->cb, m->flags, m, MOM_DONE, m->inst, (DWORD_PTR)hdr);
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutReset(HMIDIOUT h)
{
    return midi_of(h) ? MMSYSERR_NOERROR : MMSYSERR_INVALHANDLE;
}

static MMRESULT WINAPI my_midiOutGetVolume(HMIDIOUT h, LPDWORD v)
{
    Midi *m = midi_of(h);
    if (v) *v = m ? m->volume : 0xFFFFFFFF;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutSetVolume(HMIDIOUT h, DWORD v)
{
    Midi *m = midi_of(h);
    if (m) m->volume = v;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutGetDevCapsA(UINT_PTR id, LPMIDIOUTCAPSA caps, UINT n)
{
    log_debug("audio: midiOutGetDevCaps %d size %u", (int)id, n);
    if (!caps || n < sizeof *caps) return MMSYSERR_INVALPARAM;
    memset(caps, 0, sizeof *caps);
    caps->wMid = 1, caps->wPid = 2;
    lstrcpyA(caps->szPname, "Silent synthesizer");
    caps->wTechnology = MOD_SWSYNTH;
    caps->wVoices = 32, caps->wNotes = 32, caps->wChannelMask = 0xFFFF;
    caps->dwSupport = MIDICAPS_VOLUME | MIDICAPS_LRVOLUME;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutGetID(HMIDIOUT h, LPUINT id)
{
    if (!midi_of(h)) return MMSYSERR_INVALHANDLE;
    if (id) *id = 0;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_midiOutMessage(HMIDIOUT h, UINT msg, DWORD_PTR a, DWORD_PTR b)
{
    (void)h; (void)msg; (void)a; (void)b;
    return MMSYSERR_NOTSUPPORTED;
}

static MMRESULT WINAPI my_midiStreamOpen(LPHMIDISTRM h, LPUINT id, DWORD n, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)n; (void)cb; (void)inst; (void)fl;
    log_debug("audio: midiStreamOpen refused");
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

/* ---- no other device ---- */
static BOOL WINAPI my_sndPlaySoundA(LPCSTR sound, UINT flags) { (void)sound; (void)flags; return TRUE; }
static BOOL WINAPI my_PlaySoundA(LPCSTR sound, HMODULE mod, DWORD flags) { (void)sound; (void)mod; (void)flags; return TRUE; }

static MMRESULT WINAPI my_waveInOpen(LPHWAVEIN h, UINT id, LPCWAVEFORMATEX fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)fmt; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_mixerOpen(LPHMIXER h, UINT id, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_no_device2(UINT_PTR dev, DWORD_PTR a) { (void)dev; (void)a; return MMSYSERR_NODRIVER; }
static MMRESULT WINAPI my_no_device3(UINT_PTR dev, DWORD_PTR a, DWORD_PTR b) { (void)dev; (void)a; (void)b; return MMSYSERR_NODRIVER; }

/* Silent runs: Windows' own sounds too. A message box beeps from inside user32, where no import can be replaced, so the
   system call under it returns at once ("mov eax, 1; ret 4") in this process. */
static void no_system_sounds(void)
{
    static const BYTE stub[8] = { 0xB8, 1, 0, 0, 0, 0xC2, 4, 0 };
    HMODULE win32u = GetModuleHandleA("win32u.dll");
    BYTE *fn = win32u ? (BYTE *)GetProcAddress(win32u, "NtUserMessageBeep") : NULL;
    DWORD old;
    if (!fn || fn[0] != 0xB8 || !VirtualProtect(fn, sizeof stub, PAGE_EXECUTE_READWRITE, &old)) {
        log_line("silent run refused: the system sounds cannot be turned off");
        ExitProcess(1);
    }
    memcpy(fn, stub, sizeof stub);
    VirtualProtect(fn, sizeof stub, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof stub);
    log_line("system sounds off");
}

static BOOL WINAPI my_sndPlaySoundW(LPCWSTR name, UINT flags) { (void)name; (void)flags; return TRUE; }
static BOOL WINAPI my_PlaySoundW(LPCWSTR name, HMODULE mod, DWORD flags) { (void)name; (void)mod; (void)flags; return TRUE; }
static BOOL WINAPI my_Beep(DWORD freq, DWORD ms) { (void)freq; (void)ms; return TRUE; }

void audio_install_hooks(HMODULE mod)
{
    char v[8];
    static BOOL logged;
    if (!GetEnvironmentVariableA("LKAC_NOSOUND", v, sizeof v) || v[0] < '1' || v[0] > '9') return;
    g_speed = v[0] - '0';
    if (!logged) log_line("silent sound card (LKAC_NOSOUND)"), no_system_sounds(), logged = TRUE;
    if (!real_DriverCallback) real_DriverCallback = (void *)GetProcAddress(g_winmm, "DriverCallback");
#define HOOK(fn, with) hook_iat(mod, "winmm.dll", fn, with, NULL)
    HOOK("sndPlaySoundA", my_sndPlaySoundA);
    HOOK("PlaySoundA", my_PlaySoundA);
    HOOK("sndPlaySoundW", my_sndPlaySoundW);
    HOOK("PlaySoundW", my_PlaySoundW);
    hook_iat(mod, "kernel32.dll", "Beep", my_Beep, NULL);
    HOOK("waveOutGetNumDevs", my_one_device);
    HOOK("waveOutGetDevCapsA", my_waveOutGetDevCapsA);
    HOOK("waveOutOpen", my_waveOutOpen);
    HOOK("waveOutClose", my_waveOutClose);
    HOOK("waveOutPrepareHeader", my_waveOutPrepareHeader);
    HOOK("waveOutUnprepareHeader", my_waveOutUnprepareHeader);
    HOOK("waveOutWrite", my_waveOutWrite);
    HOOK("waveOutReset", my_waveOutReset);
    HOOK("waveOutPause", my_waveOutPause);
    HOOK("waveOutRestart", my_waveOutRestart);
    HOOK("waveOutBreakLoop", my_waveOutBreakLoop);
    HOOK("waveOutGetPosition", my_waveOutGetPosition);
    HOOK("waveOutGetVolume", my_waveOutGetVolume);
    HOOK("waveOutSetVolume", my_waveOutSetVolume);
    HOOK("waveOutGetID", my_waveOutGetID);
    HOOK("waveOutMessage", my_waveOutMessage);
    HOOK("midiOutGetNumDevs", my_one_device);
    HOOK("midiOutGetDevCapsA", my_midiOutGetDevCapsA);
    HOOK("midiOutOpen", my_midiOutOpen);
    HOOK("midiOutClose", my_midiOutClose);
    HOOK("midiOutShortMsg", my_midiOutShortMsg);
    HOOK("midiOutLongMsg", my_midiOutLongMsg);
    HOOK("midiOutPrepareHeader", my_midiOutPrepareHeader);
    HOOK("midiOutUnprepareHeader", my_midiOutUnprepareHeader);
    HOOK("midiOutReset", my_midiOutReset);
    HOOK("midiOutGetVolume", my_midiOutGetVolume);
    HOOK("midiOutSetVolume", my_midiOutSetVolume);
    HOOK("midiOutGetID", my_midiOutGetID);
    HOOK("midiOutMessage", my_midiOutMessage);
    HOOK("midiStreamOpen", my_midiStreamOpen);
    HOOK("waveInGetNumDevs", my_no_devices);
    HOOK("midiInGetNumDevs", my_no_devices);
    HOOK("mixerGetNumDevs", my_no_devices);
    HOOK("auxGetNumDevs", my_no_devices);
    HOOK("waveInOpen", my_waveInOpen);
    HOOK("mixerOpen", my_mixerOpen);
    HOOK("auxGetVolume", my_no_device2);
    HOOK("auxSetVolume", my_no_device2);
    HOOK("waveInGetDevCapsA", my_no_device3);
    HOOK("auxGetDevCapsA", my_no_device3);
    HOOK("mixerGetDevCapsA", my_no_device3);
    HOOK("mixerGetID", my_no_device3);
    HOOK("mixerGetLineInfoA", my_no_device3);
    HOOK("mixerGetLineControlsA", my_no_device3);
    HOOK("mixerGetControlDetailsA", my_no_device3);
#undef HOOK
}
