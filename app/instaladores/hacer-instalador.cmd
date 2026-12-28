@echo off
rem Hace el instalador de Windows. Uso: hacer-instalador.cmd <Qt> <OpenSSL> <FFmpeg> <compilado> <salida>
rem Deja en <salida>\paquete lo que se instala y, si esta Inno Setup 6.3 o posterior, el instalador en <salida>.
setlocal
if "%~5"=="" echo Uso: hacer-instalador.cmd ^<Qt^> ^<OpenSSL^> ^<FFmpeg^> ^<compilado^> ^<salida^>& exit /b 1
set "P=%~f5\paquete"
if exist "%P%" echo Ya existe "%P%": borralo antes, para no mezclar versiones.& exit /b 1
for /f "tokens=3" %%v in ('findstr /b /c:"project(pontella VERSION" "%~dp0..\CMakeLists.txt"') do set V=%%v
if not defined V echo No se encuentra la version en CMakeLists.txt.& exit /b 1
call "%~dp0..\empaquetar.cmd" "%~1" "%~2" "%~3" "%~4" "%P%" || exit /b 1

rem Runtime de Visual C++: sus DLL junto al programa, como permite Microsoft con las de la carpeta Redist
set VS=
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%i"
set /p R=<"%VS%\VC\Auxiliary\Build\Microsoft.VCRedistVersion.default.txt"
for /d %%d in ("%VS%\VC\Redist\MSVC\%R%\x64\Microsoft.VC*.CRT") do copy /y "%%d\*.dll" "%P%" >nul
if not exist "%P%\vcruntime140.dll" echo Falta el runtime de Visual C++ en "%VS%".& exit /b 1

mkdir "%P%\licencias"
copy /y "%~dp0licencias\*.txt" "%P%\licencias" >nul || exit /b 1
copy /y "%~dp0controlador\LICENSE" "%P%\licencias\Virtual-Display-Driver.txt" >nul || exit /b 1
copy /y "%~3\LICENSE.txt" "%P%\licencias\FFmpeg.txt" >nul || exit /b 1

set ISCC=
for %%i in ("%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" "%LocalAppData%\Programs\Inno Setup 6\ISCC.exe" "%ProgramFiles%\Inno Setup 7\ISCC.exe") do if exist %%i set "ISCC=%%~i"
if not defined ISCC echo Falta Inno Setup ^(jrsoftware.org^). Lo que se instala esta en "%P%".& exit /b 1
"%ISCC%" /Qp "/DVersion=%V%" "/DPaquete=%P%" "/O%~f5" "%~dp0pontella.iss"
