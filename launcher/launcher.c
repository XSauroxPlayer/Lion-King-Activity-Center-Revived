/* LionKingActivityCenter.exe: starts the game from its folder: otvdm\otvdmw.exe runs LKAC\LKAC.EXE in LKAC\, where
   otvdm's modules load our winmm.dll from otvdm\. Nothing is installed or registered. */
#include <windows.h>
#include <stdio.h>

static void fail(const WCHAR *what, const WCHAR *path)
{
    WCHAR msg[2 * MAX_PATH];
    swprintf(msg, ARRAYSIZE(msg), L"%s:\n%s\n\nRiscarica il pacchetto completo. / Download the complete package again.", what, path);
    MessageBoxW(NULL, msg, L"Lion King Activity Center Revived", MB_ICONERROR);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR args, int show)
{
    WCHAR dir[MAX_PATH], vdm[MAX_PATH], game[MAX_PATH], exe[MAX_PATH], cmd[3 * MAX_PATH];
    GetModuleFileNameW(NULL, dir, MAX_PATH);
    *(wcsrchr(dir, L'\\') + 1) = 0;
    swprintf(vdm, MAX_PATH, L"%sotvdm\\otvdmw.exe", dir);
    swprintf(game, MAX_PATH, L"%sLKAC", dir);
    swprintf(exe, MAX_PATH, L"%s\\LKAC.EXE", game);
    if (GetFileAttributesW(vdm) == INVALID_FILE_ATTRIBUTES) {
        fail(L"Manca / Missing", vdm);
        return 1;
    }
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) {
        fail(L"Manca / Missing", exe);
        return 1;
    }
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%s\" \"%s\"", vdm, exe);
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, game, &si, &pi)) {
        fail(L"Impossibile avviare / Cannot start", vdm);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
