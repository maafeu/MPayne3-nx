@echo off
rem MPayne3-nx: builds the host SDK (tools\cfg_host.bat configures it first if needed); rexglue.exe lands in
rem sdk\out\win-amd64 (the SDK's REX_PLATFORM output folder), where tools\codegen.ps1 reads it.
rem Usage: tools\build_host.bat [target]   (no target: everything the host build has)
call "%~dp0pc_env.bat" || exit /b 1
if not exist "%~dp0..\sdk\out\host\CMakeCache.txt" (
  cmake -S "%~dp0..\sdk" -B "%~dp0..\sdk\out\host" -G Ninja -DCMAKE_BUILD_TYPE=Release %REX_CMAKE_COMPILERS% -DREXGLUE_ENABLE_TRACY=OFF || exit /b 1
)
if "%1"=="" (
  cmake --build "%~dp0..\sdk\out\host" -j 14
) else (
  cmake --build "%~dp0..\sdk\out\host" --target %1 -j 14
)
