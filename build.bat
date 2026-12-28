@echo off
setlocal
cd /d "%~dp0"
rem Uses gcc from PATH, or a w64devkit folder placed in C:\w64devkit
where gcc >nul 2>nul || set "PATH=C:\w64devkit\bin;%PATH%"
where gcc >nul 2>nul || (
  echo gcc was not found. Install w64devkit to C:\w64devkit or add gcc to PATH.
  exit /b 1
)
windres app.rc -o app.o
if errorlevel 1 exit /b 1
gcc main.c app.o -o ScreenMark.exe -std=c11 -O2 -Wall -Wextra -mwindows -static -lgdiplus -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -ldwmapi -lm
if errorlevel 1 exit /b 1
echo Built ScreenMark.exe
