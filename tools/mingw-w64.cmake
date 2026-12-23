# Cross-compile the Windows build on Linux:
#   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=tools/mingw-w64.cmake
# Produces the same PE layout as the MSVC build (bin/*.exe, bin/jhp8ts.dll,
# bin/libjhp.dll, bin/ext/*.dll), which makes it a cheap smoke test for the
# _WIN32 code paths when no Windows machine is at hand.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
# the -posix variant, not -win32: the win32 thread model has no __thread, so
# every request-local/thread-local in the runtime would silently become a
# process-wide global.  MSVC uses __declspec(thread) and is unaffected.
find_program(JHP_MINGW_CC NAMES x86_64-w64-mingw32-gcc-posix x86_64-w64-mingw32-gcc REQUIRED)
set(CMAKE_C_COMPILER ${JHP_MINGW_CC})
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
# no libgcc_s_seh-1.dll next to the exe when this preview build is copied
# to a Windows box
set(CMAKE_EXE_LINKER_FLAGS_INIT    "-static-libgcc")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libgcc")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-static-libgcc")
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
