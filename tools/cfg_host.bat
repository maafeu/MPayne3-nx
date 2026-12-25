@echo off
rem MPayne3-nx: configures the host SDK build (rexglue.exe, the code generator) from this tree's sdk into sdk\out\host;
rem the build installs nothing: tools\codegen.ps1 reads sdk\out\win-amd64\rexglue.exe (tools\build_host.bat copies it).
call "%~dp0pc_env.bat" || exit /b 1
cmake -S "%~dp0..\sdk" -B "%~dp0..\sdk\out\host" -G Ninja -DCMAKE_BUILD_TYPE=Release %REX_CMAKE_COMPILERS% -DREXGLUE_ENABLE_TRACY=OFF
