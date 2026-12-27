@echo off
rem Compila en Windows. Uso: compilar.cmd <carpeta de Qt msvc2022_64> <carpeta de OpenSSL 3> <carpeta de FFmpeg> <carpeta de salida>
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake -S "%~dp0." -B "%~4" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=%~1" "-DOPENSSL_ROOT_DIR=%~2" "-DFFMPEG_DIR=%~3" || exit /b 1
cmake --build "%~4"
