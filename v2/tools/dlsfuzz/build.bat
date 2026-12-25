@echo off
rem builds the damage tests for Sonivox's DLS reader.   build.bat <work folder> [other v2 folder: another tree's reader]
rem asan.exe: 32-bit with the address sanitizer. ub.exe: 64-bit with the Android toolchain's compiler, undefined-behaviour checks and memory
rem blocks that end at an unreadable page. As ..\readfuzz\build.bat does it.
if "%~1"=="" (echo RESULT: ERROR usage: build.bat ^<work folder^> [v2 folder]& exit /b 2)
set VC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build
set NDK=D:\Android\Sdk\ndk\27.3.13750724\toolchains\llvm\prebuilt\windows-x86_64\bin
set H=%~dp0
set V=%~dp0..\..
if not "%~2"=="" set V=%~f2
set W=%~f1
for %%d in (a am u um as us) do if not exist "%W%\%%d" mkdir "%W%\%%d"
del /q "%W%\asan.exe" "%W%\ub.exe" "%W%\smallasan.exe" "%W%\smallub.exe" "%W%\us\*.obj" "%W%\u\*.obj" "%W%\um\*.obj" "%W%\u\build.log" 2>nul
if exist "%W%\sv64" rmdir /s /q "%W%\sv64"
set SV=%V%\android\third_party\sonivox
set S=%V%\platform\android\synth
set SHIM=%V%\synths\win-integrated\shim
node "%H%prep.js" "%SV%" "%W%\sv64" || exit /b 2
node "%H%prep.js" dll "%V%\platform\win32\kdmapi_midi_output.cpp" "%W%\dll_reader.h" || exit /b 2
set BRIDGE=%V%\synths\kdmapi-bridge
set D=/DUNIFIED_DEBUG_MESSAGES /DEAS_WT_SYNTH /DMAX_SYNTH_VOICES=65535 /D_16_BIT_SAMPLES /D_FILTER_ENABLED /DDLS_SYNTHESIZER /D_CRT_SECURE_NO_WARNINGS /DMIDIBN_SV_MULTI_RATE
set DS=/DNUM_OUTPUT_CHANNELS=2 /D_REVERB_ENABLED /DMIDIBN_SV_MONO_PATH
set DM=/DNUM_OUTPUT_CHANNELS=1 /DMIDIBN_SV_MONO_COPY
set CPP="%S%\dls_bank.cpp" "%S%\sf2_to_dls.cpp" "%H%dlsfuzz.cpp"
setlocal
call "%VC%\vcvarsamd64_x86.bat" >nul 2>nul || (echo RESULT: ERROR no 32-bit build tools& exit /b 2)
set F=/nologo /MP4 /O1 /Zi /MD /arch:SSE2 /fsanitize=address /w "/I%SV%\host_src" "/I%SV%\lib_src" "/I%SV%\stubs" "/I%SHIM%" "/I%S%" "/I%H%."
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
cl %F% /c %D% %DM% "/FI%H%sv_force.h" "/FI%SV%\lib_src\eas_monopath.h" "/Fo%W%\am\\" "/Fd%W%\am\f.pdb" "%SV%\lib_src\eas_wtsynth.c" "%SV%\lib_src\eas_wtengine.c" "%SV%\lib_src\eas_dlssynth.c" "%SV%\lib_src\eas_mixer.c" > "%W%\a\build.log" 2>&1 || goto bad32
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
cl %F% /c %D% %DS% "/FI%H%sv_force.h" "/Fo%W%\a\\" "/Fd%W%\a\f.pdb" "%SV%\lib_src\*.c" "%SV%\host_src\*.c" "%S%\sonivox_midi_stream.c" "%S%\sv_lib_table.c" >> "%W%\a\build.log" 2>&1 || goto bad32
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
cl %F% /c %D% %DS% /std:c++17 /utf-8 /EHsc /DNOMINMAX "/Fo%W%\a\\" "/Fd%W%\a\f.pdb" %CPP% >> "%W%\a\build.log" 2>&1 || goto bad32
link /nologo /debug /incremental:no "/out:%W%\asan.exe" "%W%\a\*.obj" "%W%\am\*.obj" dbghelp.lib >> "%W%\a\build.log" 2>&1 || goto bad32
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
cl %F% "/I%W%" "/I%BRIDGE%" /std:c++17 /utf-8 /EHsc /DNOMINMAX "/Fo%W%\as\\" "/Fd%W%\as\f.pdb" "/Fe%W%\smallasan.exe" "%H%small.cpp" dbghelp.lib >> "%W%\a\build.log" 2>&1 || goto bad32
copy /y "%VCToolsInstallDir%bin\Hostx64\x86\clang_rt.asan_dynamic-i386.dll" "%W%\" >nul || (echo RESULT: ERROR the sanitizer's library is missing& exit /b 2)
endlocal
setlocal
call "%VC%\vcvars64.bat" >nul 2>nul || (echo RESULT: ERROR no 64-bit build tools& exit /b 2)
if not exist "%NDK%\clang++.exe" (echo RESULT: ERROR the Android toolchain's compiler is missing& exit /b 2)
set D=%D:/D=-D%
set DS=%DS:/D=-D%
set DM=%DM:/D=-D%
set SV=%W%\sv64
set F=--target=x86_64-pc-windows-msvc -O1 -g -gcodeview -mavx2 -D_DLL -D_MT -DRF_GUARD=1 -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH -Xclang --dependent-lib=msvcrt -w "-I%SV%\host_src" "-I%SV%\lib_src" "-I%SV%\stubs" "-I%SHIM%" "-I%S%" "-I%H%."
set U=-Xclang -fsanitize-minimal-runtime
rem shift-base (a negative number shifted left) is left out: Sonivox does it by design and every compiler used here gives the same number
for %%k in (alignment array-bounds bool builtin enum float-cast-overflow integer-divide-by-zero nonnull-attribute null pointer-overflow returns-nonnull-attribute shift-exponent signed-integer-overflow vla-bound) do call set U=%%U%% -Xclang -fsanitize=%%k -Xclang -fsanitize-recover=%%k
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
for %%f in (eas_wtsynth eas_wtengine eas_dlssynth eas_mixer) do "%NDK%\clang.exe" %F% %U% %D% %DM% -include "%H%sv_force.h" -include "%SV%\lib_src\eas_monopath.h" -c "%SV%\lib_src\%%f.c" -o "%W%\um\%%f_m1.obj" >> "%W%\u\build.log" 2>&1 || goto bad64
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
for %%f in ("%SV%\lib_src\*.c" "%SV%\host_src\*.c" "%S%\sonivox_midi_stream.c" "%S%\sv_lib_table.c") do "%NDK%\clang.exe" %F% %U% %D% %DS% -include "%H%sv_force.h" -c "%%~f" -o "%W%\u\%%~nf.obj" >> "%W%\u\build.log" 2>&1 || goto bad64
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
for %%f in (%CPP%) do "%NDK%\clang++.exe" %F% %U% %D% %DS% -std=c++17 -DNOMINMAX -c "%%~f" -o "%W%\u\%%~nf.obj" >> "%W%\u\build.log" 2>&1 || goto bad64
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
"%NDK%\clang++.exe" %F% -std=c++17 -c "%H%ubsan_handlers.cpp" -o "%W%\u\ubsan_handlers.obj" >> "%W%\u\build.log" 2>&1 || goto bad64
rem scriptcheck-ok: BAT-UNQUOTED-PATH the variable holds several options; the paths inside it are quoted
"%NDK%\clang++.exe" %F% %U% "-I%W%" "-I%BRIDGE%" -std=c++17 -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -c "%H%small.cpp" -o "%W%\us\small.obj" >> "%W%\u\build.log" 2>&1 || goto bad64
link /nologo /debug /incremental:no "/out:%W%\smallub.exe" "%W%\us\small.obj" "%W%\u\ubsan_handlers.obj" dbghelp.lib oldnames.lib > "%W%\us\link.log" 2>&1 || (findstr /i "error" "%W%\us\link.log"& echo RESULT: ERROR the small 64-bit test did not link, see us\link.log& exit /b 2)
link /nologo /debug /incremental:no "/out:%W%\ub.exe" "%W%\u\*.obj" "%W%\um\*.obj" dbghelp.lib oldnames.lib > "%W%\u\link.log" 2>&1 || (findstr /i "error" "%W%\u\link.log"& echo RESULT: ERROR the 64-bit test did not link, see u\link.log& exit /b 2)
endlocal
echo RESULT: BUILT
exit /b 0
:bad32
findstr /i "error LNK" "%W%\a\build.log"
echo RESULT: ERROR the 32-bit test did not build, see a\build.log
exit /b 2
:bad64
findstr /i "error" "%W%\u\build.log"
echo RESULT: ERROR the 64-bit test did not build, see u\build.log
exit /b 2
