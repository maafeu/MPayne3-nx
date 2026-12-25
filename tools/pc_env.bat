@echo off
rem Sets up the Windows host toolchain for building ReXGlue projects:
rem   - MSVC 14.5x headers/libs + Windows SDK (VS 18 Build Tools, vcvars64)
rem   - VS-bundled CMake 4.x and Ninja 1.13 (never the MSYS2 cmake: it mangles Windows paths)
rem   - LLVM clang driving the MSVC ABI (-target x86_64-pc-windows-msvc), linked with lld-link
rem Usage: call tools\pc_env.bat, then run cmake with %REX_CMAKE_COMPILERS%.
rem MPayne3-nx (2026-12-03): this PC's paths. LLVM is the official Windows build in C:\Program Files\LLVM (clang 23),
rem Python 3.15 is the per-user install; the base's C:\devkitPro\msys2\clang64 and C:\Python314 do not exist here.
rem LLVM_BIN and PY can be set beforehand to override.
set "VSROOT=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"
rem vcvars64 looks for vswhere.exe on PATH (the VS Installer folder; renut-nx's porting-start-here.md).
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
rem The per-user Python under %LOCALAPPDATA% (no user name written here).
if "%PY%"=="" set "PY=%LOCALAPPDATA:\=/%/Python/pythoncore-3.15-64/python.exe"
set "PATH=%LOCALAPPDATA%\Python\pythoncore-3.15-64;%PATH%"
if "%LLVM_BIN%"=="" set "LLVM_BIN=C:/Program Files/LLVM/bin"
set REX_CMAKE_COMPILERS="-DCMAKE_C_COMPILER=%LLVM_BIN%/clang.exe" "-DCMAKE_CXX_COMPILER=%LLVM_BIN%/clang++.exe" -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_LINKER_TYPE=LLD "-DCMAKE_RC_COMPILER=%LLVM_BIN%/llvm-rc.exe" "-DCMAKE_AR=%LLVM_BIN%/llvm-ar.exe" "-DCMAKE_C_FLAGS=-march=x86-64-v2" "-DCMAKE_CXX_FLAGS=-march=x86-64-v2" "-DPYTHON_EXECUTABLE=%PY%" "-DPython3_EXECUTABLE=%PY%"
rem The code generator writes the loaded game image here (tools\post_codegen.py: ro_constants.py and the entry modes
rem of flush_mode_flow.py read it). Game data: never committed or distributed.
set "REXGLUE_DUMP_IMAGE=%~dp0..\out\renut_image.bin"
