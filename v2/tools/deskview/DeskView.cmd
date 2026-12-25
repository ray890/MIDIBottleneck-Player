@echo off
rem DeskView starter: builds DeskView.exe next to this file on first run (uses the .NET csc already in Windows), then starts it.
cd /d "%~dp0"
if not exist DeskView.exe (
  "%windir%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /out:DeskView.exe /r:System.Windows.Forms.dll /r:System.Drawing.dll DeskView.cs
  if errorlevel 1 ( echo Build failed. & pause & exit /b 1 )
)
start "" DeskView.exe %*
