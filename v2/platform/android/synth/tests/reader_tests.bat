@echo off
rem builds and runs reader_limits_tests.cpp, shed_order_test.c and dls_bank_load_tests.cpp, 32-bit.   reader_tests.bat WORKFOLDER [other v2 folder: that tree's code]
rem exit 0 passed, 1 a test failed, 2 could not build or start
if "%~1"=="" (echo RESULT: ERROR usage: reader_tests.bat WORKFOLDER [v2 folder]& exit /b 2)
set "H=%~dp0"
set "V=%~dp0..\..\..\.."
if not "%~2"=="" set "V=%~f2"
if not exist "%V%\platform\android\synth\sfz_to_sf2.cpp" (echo RESULT: ERROR no source in "%V%"& exit /b 2)
set "W=%~f1"
if not exist "%W%\o" mkdir "%W%\o"
del /q "%W%\*.exe" "%W%\o\*.obj" 2>nul
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsamd64_x86.bat" >nul 2>nul || (echo RESULT: ERROR no 32-bit build tools& exit /b 2)
set "SV=%V%\android\third_party\sonivox"
set "S=%V%\platform\android\synth"
if not exist "%W%\src\p\synth\tests" mkdir "%W%\src\p\synth\tests"
if not exist "%W%\third_party\dr_libs" mkdir "%W%\third_party\dr_libs"
copy /y "%H%reader_limits_tests.cpp" "%W%\src\p\synth\tests\" >nul || exit /b 2
for %%f in (sfz_to_sf2.cpp sfz_to_sf2.h sf2_to_dls.h timed_event_queue.h) do copy /y "%S%\%%f" "%W%\src\p\synth\" >nul || exit /b 2
copy /y "%V%\third_party\dr_libs\dr_flac.h" "%W%\third_party\dr_libs\" >nul || exit /b 2
rem dr_flac.h is included as ..\..\..\third_party from the synth folder
cl /nologo /O1 /MD /EHsc /std:c++17 /utf-8 /w /DNOMINMAX "/Fo%W%\o\\" "/Fe%W%\readers.exe" "%W%\src\p\synth\tests\reader_limits_tests.cpp" "%W%\src\p\synth\sfz_to_sf2.cpp" > "%W%\b1.log" 2>&1 || (echo RESULT: ERROR build, see "%W%\b1.log"& exit /b 2)
del /q "%W%\o\*.obj"
cl /nologo /MP2 /O1 /MD /w /DUNIFIED_DEBUG_MESSAGES /DEAS_WT_SYNTH /DMAX_SYNTH_VOICES=65535 /D_16_BIT_SAMPLES /D_FILTER_ENABLED /DDLS_SYNTHESIZER /D_CRT_SECURE_NO_WARNINGS /DNUM_OUTPUT_CHANNELS=2 /D_REVERB_ENABLED /DMIDIBN_SV_MULTI_RATE /FIc_compat.h "/I%SV%\host_src" "/I%SV%\lib_src" "/I%SV%\stubs" "/I%V%\synths\win-integrated\shim" "/I%S%" "/Fo%W%\o\\" "/Fe%W%\shed.exe" "%H%shed_order_test.c" "%S%\sonivox_midi_stream.c" "%SV%\lib_src\*.c" "%SV%\host_src\*.c" > "%W%\b2.log" 2>&1 || (echo RESULT: ERROR build, see "%W%\b2.log"& exit /b 2)
rem the library's own files with C++ callers: DlsBank and the DLS reader
if not exist "%W%\o3" mkdir "%W%\o3"
del /q "%W%\o3\*.obj" 2>nul
set "D3=/DUNIFIED_DEBUG_MESSAGES /DEAS_WT_SYNTH /DMAX_SYNTH_VOICES=65535 /D_16_BIT_SAMPLES /D_FILTER_ENABLED /DDLS_SYNTHESIZER /D_CRT_SECURE_NO_WARNINGS /DNUM_OUTPUT_CHANNELS=2 /D_REVERB_ENABLED /DMIDIBN_SV_MULTI_RATE"
cl /nologo /c /MP2 /O2 /MD /w %D3% /FIc_compat.h "/I%SV%\host_src" "/I%SV%\lib_src" "/I%SV%\stubs" "/I%V%\synths\win-integrated\shim" "/I%S%" "/Fo%W%\o3\\" "%S%\sonivox_midi_stream.c" "%S%\sv_lib_table.c" "%SV%\lib_src\*.c" "%SV%\host_src\*.c" > "%W%\b3.log" 2>&1 || (echo RESULT: ERROR build, see "%W%\b3.log"& exit /b 2)
cl /nologo /MP2 /O2 /MD /EHsc /std:c++17 /utf-8 /w %D3% /DNOMINMAX /DWIN32_LEAN_AND_MEAN "/I%SV%\host_src" "/I%SV%\lib_src" "/I%SV%\stubs" "/I%V%\synths\win-integrated\shim" "/I%S%" "/Fo%W%\o3\\" "/Fe%W%\dlsload.exe" "%H%dls_bank_load_tests.cpp" "%S%\dls_bank.cpp" "%S%\sf2_to_dls.cpp" "%W%\o3\*.obj" psapi.lib > "%W%\b4.log" 2>&1 || (echo RESULT: ERROR build, see "%W%\b4.log"& exit /b 2)
node "%H%..\..\..\..\tools\make-multi-sf2.js" "%W%\multi.sf2" 0 2000 >nul || (echo RESULT: ERROR no test soundfont& exit /b 2)
set R=0
"%W%\readers.exe" || set R=1
"%W%\shed.exe" || set R=1
"%W%\dlsload.exe" "%W%\multi.sf2" || set R=1
exit /b %R%
