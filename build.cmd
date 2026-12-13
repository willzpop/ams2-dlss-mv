@echo off
rem Builds the AMS2 ReShade add-on(s) (x64) with the MSVC toolchain (VS Build Tools).
rem   build.cmd           -> build\ams2-camera-recon.addon64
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
link /nologo /DLL /MACHINE:X64 /OUT:build\ams2-camera-recon.addon64 /PDB:build\ams2-camera-recon.pdb /DEBUG:FULL /OPT:REF /OPT:ICF ^
     build\recon.obj kernel32.lib user32.lib || exit /b 1
echo Built %CD%\build\ams2-camera-recon.addon64
