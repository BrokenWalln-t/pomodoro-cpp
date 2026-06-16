@echo off
call "D:\c\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if %ERRORLEVEL% NEQ 0 (
    echo vcvars failed
    exit /b 1
)
set PATH=D:\c\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%
cd /d "d:\creat0r\pomodoro-cpp"
if exist build rmdir /s /q build
mkdir build
cd build
echo === Running CMake configure (VS 2026)... ===
cmake .. -G "Visual Studio 18 2026" -A x64 -DCMAKE_BUILD_TYPE=Release
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%
echo === Running CMake build... ===
cmake --build . --config Release
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%
echo === Build SUCCESS ===
dir Release\pomodoro.exe
