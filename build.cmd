@echo off
rem Builds the AMS2 ReShade add-on(s) (x64) with the MSVC toolchain (VS Build Tools).
rem   build.cmd           -> build\ams2-camera-mv.addon64, build\ams2-camera-recon.addon64, build\ams2-nr-hotkey.addon64
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo vswhere.exe not found - install Visual Studio Build Tools with the C++ workload & exit /b 1)
set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH (echo No MSVC x64 toolset found & exit /b 1)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

cd /d "%~dp0"
if not exist build mkdir build

cl /nologo /c /O2 /MT /GS /W3 /std:c++17 /EHsc /Ithird_party\reshade /Fobuild\recon.obj src\recon.cpp || exit /b 1
link /nologo /DLL /MACHINE:X64 /OUT:build\ams2-camera-recon.addon64 /PDB:build\ams2-camera-recon.pdb /PDBALTPATH:%%_PDB%% /DEBUG:FULL /OPT:REF /OPT:ICF ^
     build\recon.obj kernel32.lib user32.lib || exit /b 1
echo Built %CD%\build\ams2-camera-recon.addon64

cl /nologo /c /O2 /MT /GS /W4 /wd4100 /std:c++17 /EHsc /DUNICODE /D_UNICODE /Ithird_party\reshade /Fobuild\nr_hotkey.obj src\nr_hotkey.cpp || exit /b 1
link /nologo /DLL /MACHINE:X64 /OUT:build\ams2-nr-hotkey.addon64 /PDB:build\ams2-nr-hotkey.pdb /PDBALTPATH:%%_PDB%% /DEBUG:FULL /OPT:REF /OPT:ICF ^
     build\nr_hotkey.obj kernel32.lib user32.lib gdi32.lib advapi32.lib || exit /b 1
echo Built %CD%\build\ams2-nr-hotkey.addon64

rem --- the injector: compute shader (fxc from the Windows SDK, put on PATH by vcvars) + add-on
fxc /nologo /T cs_5_0 /E main /O3 /Vn g_mv_cs /Fh build\mv_cs.h shaders\mv_cs.hlsl || exit /b 1
cl /nologo /c /O2 /MT /GS /W3 /std:c++17 /EHsc /Ithird_party\reshade /Ibuild /Fobuild\camera_mv.obj src\camera_mv.cpp || exit /b 1
link /nologo /DLL /MACHINE:X64 /OUT:build\ams2-camera-mv.addon64 /PDB:build\ams2-camera-mv.pdb /PDBALTPATH:%%_PDB%% /DEBUG:FULL /OPT:REF /OPT:ICF ^
     build\camera_mv.obj kernel32.lib user32.lib || exit /b 1
echo Built %CD%\build\ams2-camera-mv.addon64

cl /nologo /O2 /MT /W4 /std:c++17 /EHsc /Fobuild\test_aa_profile.obj /Febuild\test_aa_profile.exe tools\test_aa_profile.cpp advapi32.lib || exit /b 1
