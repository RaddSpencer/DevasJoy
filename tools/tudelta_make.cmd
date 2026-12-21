@echo off
rem Rebuilds host\tudelta.lzms, the map setup uses to make the updated program from the disc's (host\tudelta.h). Needs private\default.xex and default_patched.xex.
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0.."
if not exist host\build\tools mkdir host\build\tools
clang-cl /nologo /O2 /std:c++20 /EHsc /w /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Ithirdparty\xexpatch /Ithirdparty\libmspack\mspack /Fohost\build\tools\ /Fehost\build\tools\tudelta_make.exe tools\tudelta_make.cpp thirdparty\xexpatch\xex_patcher.cpp thirdparty\xexpatch\memory_mapped_file.cpp thirdparty\xexpatch\aes.c thirdparty\libmspack\mspack\lzxd.c cabinet.lib
if errorlevel 1 exit /b 1
host\build\tools\tudelta_make.exe private\default.xex private\default_patched.xex host\tudelta.lzms
