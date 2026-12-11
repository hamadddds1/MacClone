@echo off
rem Builds MacClone.exe and MacCloneSetup.exe on Windows with MSYS2 (UCRT64 or MINGW64 shell tools on PATH).
rem Needs: pacman -S mingw-w64-ucrt-x86_64-gcc   (gives g++ and windres)
setlocal
cd /d "%~dp0"
set CXX=g++
set WINDRES=windres
where sh >nul 2>nul || (echo Could not find sh.exe. Open the MSYS2 UCRT64 shell, or add C:\msys64\usr\bin and C:\msys64\ucrt64\bin to PATH. & exit /b 1)
sh ./build-mingw.sh
