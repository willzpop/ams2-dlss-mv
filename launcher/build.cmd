@echo off
rem Builds "AMS2 Launcher.exe" with the C# compiler that ships with Windows.
cd /d "%~dp0"
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /optimize+ /warn:4 /out:"AMS2 Launcher.exe" /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Core.dll Launcher.cs
