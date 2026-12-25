@echo off
rem Builds and runs channels_adjust_test.cpp (Android's "Adjust channels" on the real engine) with MSVC.
rem Exit 0 passed, 1 a check failed, 3 not run (no CMake, or it did not build). HOSTTEST_OUT: an output folder (kept for the next build).
setlocal
set OUT=%~dp0..\..\out\builds\channels-adjust-test
if not "%HOSTTEST_OUT%"=="" set "OUT=%HOSTTEST_OUT%"
set "CM=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CM%" (echo NOT RUN: no CMake of the Visual Studio Build Tools & exit /b 3)
"%CM%" -S "%~dp0channels-adjust" -B "%OUT%" -A x64 >"%OUT%-configure.txt" 2>&1
if errorlevel 1 (echo NOT RUN: it could not be configured, see "%OUT%-configure.txt" & exit /b 3)
if exist "%OUT%\Release\channels-adjust-test.exe" del "%OUT%\Release\channels-adjust-test.exe"
"%CM%" --build "%OUT%" --config Release --target channels-adjust-test -- -m:2 -v:m -nologo >"%OUT%-build.txt" 2>&1
if errorlevel 1 (echo NOT RUN: it did not build, see "%OUT%-build.txt" & exit /b 3)
if not exist "%OUT%\Release\channels-adjust-test.exe" (echo NOT RUN: no program was built & exit /b 3)
"%OUT%\Release\channels-adjust-test.exe"
if errorlevel 1 exit /b 1
exit /b 0
