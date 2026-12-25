@echo off
rem Builds and runs aaudio_reopen_test.cpp with MSVC. Exit 0 passed, 1 a check failed, 3 not run (no compiler, or it did not build).
rem AAUDIO_SINK_DIR names another folder with aaudio_audio_sink.cpp (to try an older version); HOSTTEST_OUT an output folder.
setlocal
set HERE=%~dp0
set SINK=%HERE%..\..\platform\android\synth
if not "%AAUDIO_SINK_DIR%"=="" set "SINK=%AAUDIO_SINK_DIR%"
if not exist "%SINK%\aaudio_audio_sink.cpp" (echo NOT RUN: no aaudio_audio_sink.cpp in "%SINK%" & exit /b 3)
set OUT=%HERE%..\..\out\builds\aaudio-reopen-test
if not "%HOSTTEST_OUT%"=="" set "OUT=%HOSTTEST_OUT%"
if not exist "%OUT%" mkdir "%OUT%"
set VC=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VC%" (echo NOT RUN: no Visual Studio Build Tools & exit /b 3)
call "%VC%" >nul
del "%OUT%\aaudio_reopen_test.exe" 2>nul
cl /nologo /std:c++17 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /I "%SINK%" /I "%HERE%aaudio-stub" /I "%HERE%..\..\platform\android\synth" /Fo"%OUT%\\" /Fe"%OUT%\aaudio_reopen_test.exe" "%HERE%aaudio_reopen_test.cpp"
if errorlevel 1 (echo NOT RUN: it did not build & exit /b 3)
"%OUT%\aaudio_reopen_test.exe"
if errorlevel 1 exit /b 1
exit /b 0
