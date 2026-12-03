@echo off
rem Builds PokerAssist.asi (the mod) and tests.exe (offline tests) with MSVC.
rem Run from a normal command prompt; it finds Visual Studio by itself.
setlocal
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo Visual Studio / Build Tools not found. & exit /b 1)
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

if not exist build mkdir build
set FLAGS=/nologo /std:c++17 /O2 /EHsc /W3 /MT /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Fobuild\ /Fdbuild\

echo === tests
cl %FLAGS% tests\tests.cpp src\cards.cpp src\scanner.cpp src\pokertable.cpp src\blackjack.cpp /Fe:build\tests.exe /link /nologo || exit /b 1
build\tests.exe || exit /b 1

echo === mod
cl %FLAGS% /LD src\main.cpp src\cards.cpp src\scanner.cpp src\pokertable.cpp src\blackjack.cpp /Fe:build\PokerAssist.asi /link /nologo user32.lib || exit /b 1
copy /y PokerAssist.ini build\PokerAssist.ini >nul
echo.
echo Built build\PokerAssist.asi  - copy it and PokerAssist.ini next to RDR2.exe
