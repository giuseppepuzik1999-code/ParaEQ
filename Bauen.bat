@echo off
rem ============================================================
rem  EQT bauen und installieren - einfach doppelt anklicken.
rem  Baut das Plugin (Release) und kopiert es nach
rem  C:\Program Files\Common Files\VST3\EQT.vst3
rem ============================================================
setlocal
title EQT bauen

rem --- 1. Admin-Rechte holen (noetig fuer den VST3-Ordner) ---
net session >nul 2>&1
if errorlevel 1 (
    echo Frage nach Administrator-Rechten ...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

rem --- 2. In den Ordner wechseln, in dem diese Datei liegt ---
cd /d "%~dp0"
echo Projektordner: %cd%
echo.

rem --- 3. FL Studio muss geschlossen sein ---
tasklist /fi "imagename eq FL64.exe" 2>nul | find /i "FL64.exe" >nul
if not errorlevel 1 (
    echo FL Studio laeuft noch. Bitte FL Studio schliessen und dann eine Taste druecken.
    pause
)

rem --- 4. Visual-Studio-Umgebung laden (cmake und Compiler) ---
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo FEHLER: Visual Studio wurde nicht gefunden.
    echo Bitte Visual Studio 2022 Community mit "Desktopentwicklung mit C++" installieren.
    goto :fehler
)
set "VSDIR="
"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%TEMP%\paraeq_vs.txt" 2>nul
set /p VSDIR=<"%TEMP%\paraeq_vs.txt"
del "%TEMP%\paraeq_vs.txt" >nul 2>&1
if not defined VSDIR (
    echo FEHLER: In Visual Studio fehlt "Desktopentwicklung mit C++".
    echo Visual Studio Installer oeffnen, "Aendern" und diesen Punkt anhaken.
    goto :fehler
)
call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 (
    echo FEHLER: Die Visual-Studio-Umgebung konnte nicht geladen werden.
    goto :fehler
)

rem --- 5. Bauen ---
echo [1/2] Build vorbereiten (beim ersten Mal wird JUCE geladen, das dauert ein paar Minuten) ...
cmake -B build
if errorlevel 1 goto :fehler

echo.
echo [2/2] Plugin bauen und installieren ...
cmake --build build --config Release
if errorlevel 1 goto :fehler

rem --- Alte Version unter frueherem Namen entfernen (Plugin hiess bis 0.15 "ParaEQ") ---
if exist "C:\Program Files\Common Files\VST3\ParaEQ.vst3" (
    echo Entferne alte ParaEQ.vst3 ^(frueherer Name^) ...
    rmdir /s /q "C:\Program Files\Common Files\VST3\ParaEQ.vst3"
)

echo.
echo ============================================================
echo  FERTIG! EQT ist installiert in:
echo  C:\Program Files\Common Files\VST3\EQT.vst3
echo  Du kannst jetzt FL Studio starten.
echo ============================================================
echo.
pause
exit /b 0

:fehler
echo.
echo ============================================================
echo  Es hat leider nicht geklappt. Bitte von den Meldungen oben
echo  einen Screenshot machen und an Claude schicken.
echo  Tipp: Bei komischen Fehlern den Ordner "build" loeschen
echo  und Bauen.bat noch einmal starten.
echo ============================================================
echo.
pause
exit /b 1
