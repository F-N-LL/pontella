@echo off
rem Builds on Windows. Usage: compilar.cmd <Qt msvc2022_64 folder> <OpenSSL 3 folder> <FFmpeg folder> <output folder>
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake -S "%~dp0." -B "%~4" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=%~1" "-DOPENSSL_ROOT_DIR=%~2" "-DFFMPEG_DIR=%~3" || exit /b 1
cmake --build "%~4"
