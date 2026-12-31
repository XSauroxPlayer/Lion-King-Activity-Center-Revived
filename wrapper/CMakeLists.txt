cmake_minimum_required(VERSION 3.24)
project(lion_king_activity_center_revived C)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "otvdm is 32-bit: configure with -A Win32")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Our winmm.dll: goes into otvdm's folder, where otvdm's modules load it instead of the system one.
add_library(winmm SHARED src/main.c src/system.c src/screen.c src/present.c src/audio.c src/video.c src/log.c src/vdm.c src/winmm_fwd.c src/winmm.def)
target_compile_definitions(winmm PRIVATE WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(winmm PRIVATE /W3 /utf-8)
target_link_libraries(winmm PRIVATE user32 gdi32 advapi32 dwmapi d3d11 dxgi dxguid vfw32)

# Test tool: runs a program on a hidden desktop of its own (tools/run_test.ps1).
add_executable(deskrun ../tools/deskrun.c)
target_compile_definitions(deskrun PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(deskrun PRIVATE user32 gdi32 advapi32 shlwapi ole32)

# The game's launcher (LionKingActivityCenter.exe in the top folder). tools/build.py gives it the game's icon from the disc.
add_executable(LionKingActivityCenter WIN32 ../launcher/launcher.c ../launcher/launcher.rc)
target_compile_definitions(LionKingActivityCenter PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(LionKingActivityCenter PRIVATE user32)
target_link_options(LionKingActivityCenter PRIVATE /MANIFEST:NO)

# Test tool: our ARBC decoder on a film (tools/arbc_check.py).
add_executable(arbc_test ../tools/arbc_test.c)
target_compile_definitions(arbc_test PRIVATE WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00)
target_link_libraries(arbc_test PRIVATE user32 vfw32)
