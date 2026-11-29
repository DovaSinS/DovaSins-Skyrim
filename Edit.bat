@echo off
rem DovahKin v6: build the C++ code, then open the Unreal editor.  "Edit.bat play": the game window instead (more words go to the game, e.g. "-ExecCmds=viewmode unlit").
rem Caches stay in this folder (not C:). Engine path: set UE_ROOT to change it. Game paths: DK_GAME_DATA, DK_LOAD_ORDER.
setlocal
if "%UE_ROOT%"=="" set "UE_ROOT=C:\Program Files\Epic Games\UE_5.9"
if "%DK_GAME_DATA%"=="" set "DK_GAME_DATA=C:\Program Files (x86)\Steam\steamapps\common\Skyrim Special Edition\Data"
rem Load order: the lab copy when this PC has one, else the game's own list (Skyrim writes it on first start).
if "%DK_LOAD_ORDER%"=="" if exist "%~dp0test-data\Skyrim\plugins.txt" set "DK_LOAD_ORDER=%~dp0test-data\Skyrim\plugins.txt"
if "%DK_LOAD_ORDER%"=="" set "DK_LOAD_ORDER=%LOCALAPPDATA%\Skyrim Special Edition\Plugins.txt"
rem Window place: set DK_WINPOS, e.g. set DK_WINPOS=-WinX=3440 -WinY=356 for a third screen; empty = Windows picks.
set "UE-LocalDataCachePath=%~dp0DerivedDataCache"
title DovahKin v6 - build
rem Size check (project rule): a source file over 3000 lines prints a red TOO BIG line. Split it before the job.
setlocal enabledelayedexpansion
for %%f in ("%~dp0Source\DovahKin\*.cpp" "%~dp0Source\DovahKin\*.h") do for /f %%n in ('find /c /v "" ^< "%%f"') do if %%n gtr 3000 powershell -NoProfile -Command "Write-Host 'TOO BIG: %%~nxf is %%n lines (limit 3000): split it by job' -ForegroundColor Red"
endlocal
call "%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" DovahKinEditor Win64 Development -Project="%~dp0DovahKin.uproject" -WaitMutex
if errorlevel 1 (echo BUILD FAILED & pause & exit /b 1)
rem Before play / test / fly: the game window cannot make script Blueprints, so the missing or changed ones are made here first,
rem from the game's own load order. Only the first run is long; later ones remake only what a mod or the game changed. DK_MAKE=0 skips it.
if "%DK_MAKE%"=="0" goto skipmake
if "%~1"=="" goto skipmake
echo Making script Blueprints that are missing or changed - log: Saved\Logs\make_blueprints.log
"%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "%~dp0DovahKin.uproject" -run=DumpRefs "-Scripts=%DK_GAME_DATA%" -Make=stale "-Order=%DK_LOAD_ORDER%" -nullrhi -unattended "-abslog=%~dp0Saved\Logs\make_blueprints.log" "-LocalDataCachePath=%~dp0DerivedDataCache" >nul
:skipmake
rem "Edit.bat fly": the Helgen intro (no menu, MQ101, intro log) to look round with the free camera. In the game: F7 = fly + slow motion (1%), F8 = back to normal (Config\DefaultInput.ini).
if /i "%~1"=="fly" (
  set "DK_MENU=0" & set "DK_QUEST=MQ101" & set "DK_INTRO_LOG=1"
  start "" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DovahKin.uproject" -game -windowed -ResX=1920 -ResY=1080 %DK_WINPOS% -LocalDataCachePath="%~dp0DerivedDataCache" -log %2 %3 %4
  exit /b 0
)
if /i "%~1"=="play" (
  start "" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DovahKin.uproject" -game -windowed -ResX=1920 -ResY=1080 %DK_WINPOS% -LocalDataCachePath="%~dp0DerivedDataCache" -log %2 %3 %4
  exit /b 0
)
rem "Edit.bat test": the game on the same clock every run (fixed 1/60 s frames, Chaos deterministic order), no Live Coding (so a build
rem is never blocked by it); waits for the game to end itself (DK_TEST_UNTIL / DK_TEST_MAX / DK_MEM_MAX knobs) and prints Saved\test_result.txt.
if /i "%~1"=="test" (
  start "" /wait "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DovahKin.uproject" -game -windowed -ResX=1920 -ResY=1080 %DK_WINPOS% -LocalDataCachePath="%~dp0DerivedDataCache" -log -UseFixedTimeStep -FPS=60 -LiveCoding=false -dpcvars=p.Chaos.Solver.Deterministic=1 %2 %3 %4
  type "%~dp0Saved\test_result.txt"
  exit /b 0
)
start "" "%UE_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DovahKin.uproject" -LocalDataCachePath="%~dp0DerivedDataCache"
rem Optional: set DK_EDITOR_DISPLAY=DISPLAY3 (a Windows display name) to move the editor to that screen and maximise it. Unset = Windows places it.
if defined DK_EDITOR_DISPLAY powershell -NoProfile -Command "Add-Type -AssemblyName System.Windows.Forms; Add-Type -Name W -Namespace U -MemberDefinition '[DllImport(\"user32.dll\")] public static extern bool MoveWindow(IntPtr h,int x,int y,int w,int ht,bool r); [DllImport(\"user32.dll\")] public static extern bool ShowWindow(IntPtr h,int c);'; $s=[System.Windows.Forms.Screen]::AllScreens | Where-Object {$_.DeviceName -eq '\\.\%DK_EDITOR_DISPLAY%'}; if(-not $s){ exit }; for($i=0;$i -lt 600;$i++){ $p=Get-Process UnrealEditor -ErrorAction SilentlyContinue | Where-Object {$_.MainWindowTitle -like 'DovahKin - Unreal Editor*'} | Select-Object -First 1; if($p){ $b=$s.Bounds; [U.W]::ShowWindow($p.MainWindowHandle,1)|Out-Null; [U.W]::MoveWindow($p.MainWindowHandle,$b.X,$b.Y,$b.Width,$b.Height,$true)|Out-Null; [U.W]::ShowWindow($p.MainWindowHandle,3)|Out-Null; break }; Start-Sleep 1 }"
