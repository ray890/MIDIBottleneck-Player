@echo off
rem Compiles the pure-Java parts of the routes and runs the plain-Java test (no JUnit, no Android classes).
rem JDK from the Android kit (per process only).
setlocal
rem Every test runs; exit 1: a test failed, 2: none failed but some checks could not run, 0: all passed.
set RC=0
if "%ANDROID_KIT%"=="" set ANDROID_KIT=D:\Android
set JAVA=%ANDROID_KIT%\jdk-17\bin
set HERE=%~dp0
set ROUTE=%HERE%..\core\src\main\java\org\midibottleneck\core
set OUT=%HERE%..\..\out\builds\android-host-tests
if not "%HOSTTEST_OUT%"=="" set OUT=%HOSTTEST_OUT%
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%"
for %%I in ("%OUT%") do set "OUT=%%~fI"
rem Work from this folder with short relative paths: with a long checkout path the expanded javac line passed cmd's 8191-character limit.
pushd "%~dp0"
set HERE=.\
set ROUTE=%HERE%..\core\src\main\java\org\midibottleneck\core
rem Player classes that a listed test uses but that are not listed below (the Channels page's ChannelPalette, ChannelGroups and
rem ChannelSheetModel) are found and compiled from the player source folder by javac itself; the java commands below pass -cp.
set "CLASSPATH=%HERE%..\player\src\main\java;%HERE%..\words\src\main\java;%HERE%..\core\src\main\java;%HERE%."
"%JAVA%\javac.exe" -d "%OUT%" "%ROUTE%\NativeCore.java" "%ROUTE%\route\SessionAnnouncer.java" "%ROUTE%\route\MidiRoute.java" "%ROUTE%\route\BoundedCall.java" "%ROUTE%\route\MidiCodec.java" "%ROUTE%\route\ByteSink.java" "%ROUTE%\route\MidiBatcher.java" "%ROUTE%\route\RouteDevice.java" "%ROUTE%\route\FakeMidiRoute.java" "%ROUTE%\route\RouteBench.java" "%ROUTE%\route\RouteNative.java" "%ROUTE%\PlayerBridge.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\RouteCatalog.java" "%HERE%CatalogHostTest.java" "%HERE%PacingHostTest.java" "%HERE%RouteHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\Palette.java" "%HERE%PaletteHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\Prefs.java" "%HERE%PrefsHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SliderCurve.java" "%HERE%..\words\src\main\java\org\midibottleneck\words\NumberScrub.java" "%HERE%TouchHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\LaneRows.java" "%HERE%LaneRowsHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\GraphOps.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\GraphColors.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\GraphGestures.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\AnalysisText.java" "%HERE%AnalysisHostTest.java" "%ROUTE%\route\SynthMidiRoute.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\FastFormat.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ClipLight.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthStatsText.java" "%HERE%SynthStatsHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelText.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelColors.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelGridLayout.java" "%HERE%ChannelsHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\MidiTypes.java" "%HERE%org\midibottleneck\player\FilePickerHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\PagesModel.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\TabModel.java" "%HERE%org\midibottleneck\player\LayoutHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\MeterColors.java" "%HERE%org\midibottleneck\player\MeterHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\MidiInModel.java" "%HERE%org\midibottleneck\player\MidiInHostTest.java" "%HERE%org\midibottleneck\player\PickerHostTest.java" "%HERE%..\companion-bass\src\main\java\org\midibottleneck\bassynth\CompanionStatus.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\CompanionStatus.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\CompanionStatusStream.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\CompanionStatusState.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\CompanionStatsText.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\CompanionSynthModel.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\BusyHold.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SendGateControl.java" "%HERE%org\midibottleneck\player\SendGateHostTest.java" "%HERE%org\midibottleneck\player\CompanionStatusHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\LevelText.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthTab.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthTabModel.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthTabText.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthCompactPlan.java" "%HERE%org\midibottleneck\player\SynthTabHostTest.java" "%HERE%org\midibottleneck\player\SynthCompactPlanHostTest.java" "%HERE%org\midibottleneck\player\CommonValuesHostTest.java" "%HERE%org\midibottleneck\player\ExtremeValuesHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\UsbSendTexts.java" "%HERE%org\midibottleneck\player\HelpBlocksHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\StatUnits.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\DisplayHold.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\PlaybackSummary.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelActivityMark.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\FairShare.java" "%HERE%org\midibottleneck\player\StableTextHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\LowLatencyLive.java" "%HERE%org\midibottleneck\player\LowLatencyHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\IconOverlayGeometry.java" "%HERE%org\midibottleneck\player\IconOverlayHostTest.java" "%HERE%../player/src/main/java/org/midibottleneck/player/OutputChoice.java" "%HERE%org/midibottleneck/player/OutputPlaceholderHostTest.java" "%HERE%../player/src/main/java/org/midibottleneck/player/LiveSkipsQueue.java" "%HERE%org/midibottleneck/player/LiveSkipsQueueHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ServiceGate.java" "%HERE%org\midibottleneck\player\ServiceGateHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthStatusLine.java" "%HERE%org\midibottleneck\player\SynthStatusLineHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\TestSwitches.java" "%HERE%org\midibottleneck\player\TestSwitchesHostTest.java"
if errorlevel 1 exit /b 1
rem Bluetooth MIDI (the version plan, the manifests, the connection holder, the source checks)
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%ROUTE%\route\DeviceSlot.java" "%ROUTE%\route\BluetoothMidiPlan.java" "%ROUTE%\route\BluetoothLinks.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\BluetoothTexts.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\BluetoothPending.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\OutputReturn.java" "%HERE%org\midibottleneck\player\BluetoothHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\OutputMark.java" "%HERE%org\midibottleneck\player\OutputMarkHostTest.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\DialogGuards.java" "%HERE%org\midibottleneck\player\DialogGuardsHostTest.java"
if errorlevel 1 exit /b 1
rem the FM page's level meter
"%JAVA%\javac.exe" -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%org\midibottleneck\player\FmMeterHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.FmMeterHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player" "%HERE%..\core\src\main\cpp" "%HERE%..\..\frontends\win32\fm_settings_page.inc"
call :ran %errorlevel%
rem the FM page's Statistics tab
"%JAVA%\javac.exe" -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\FmStats.java" "%HERE%org\midibottleneck\player\FmStatsHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.FmStatsHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
rem the FM page's sound list and a bank of FM sounds from a file
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\FmBankStore.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\FmSoundList.java" "%HERE%org\midibottleneck\player\FmBankFileHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.FmBankFileHostTest "%HERE%..\..\synths\fm-common\tests\data\dmxopl.op2" "%HERE%..\..\frontends\win32\fm_settings_page.inc" "%OUT%\fmbank"
call :ran %errorlevel%
rem a soundfont chosen during a load, and the titles of the figure boxes
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\WaitingBank.java" "%HERE%org\midibottleneck\player\WaitingBankHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.WaitingBankHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthTabView.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" PaletteHostTest "%HERE%..\player\src\main\res"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.PrefsHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.TouchHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.LaneRowsHostTest "%HERE%..\core\src\main\cpp\player_jni.cpp"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.AnalysisHostTest "%HERE%..\core\src\main\cpp\player_jni.cpp"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.ChannelsHostTest "%HERE%..\core\src\main\cpp\player_jni.cpp" "%HERE%..\..\core\src\app\channel_grid.cpp" "%HERE%..\..\core\include\midibn\app\channel_navigation.h" "%HERE%..\..\core\src\app\analysis_summary.cpp"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SynthStatsHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.FilePickerHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\FilePicker.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\MainActivity.java" "%HERE%..\..\core\src\app\help_text.cpp"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.LayoutHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\MainActivity.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthSettingsActivity.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\Remembered.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\Prefs.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\PagesSheet.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.MeterHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.MidiInHostTest "%HERE%..\core\src\main\cpp\player_jni.cpp" "%ROUTE%\PlayerBridge.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.PickerHostTest "%HERE%..\player\src\main\AndroidManifest.xml" "%HERE%..\player\src\main\java\org\midibottleneck\player\picker" "%HERE%..\player\src\main\java\org\midibottleneck\player" "%HERE%..\player\src\main\java\org\midibottleneck\player\MainActivity.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.StableTextHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\MainActivity.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelGridView.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\Look.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.CompanionStatusHostTest "%HERE%..\core\src\main\cpp\routed_output.h" "%HERE%..\core\src\main\cpp\route_jni.cpp" "%ROUTE%\route\RouteNative.java" "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SendGateHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\PlayerHost.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\CompanionStatusReader.java" "%ROUTE%\route\SynthMidiRoute.java" "%HERE%..\..\platform\android\synth\sonivox_synth.cpp" "%HERE%..\..\platform\android\route\route_output.cpp" "%HERE%..\core\src\main\cpp\route_jni.cpp"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SynthTabHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SynthCompactPlanHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.CommonValuesHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.ExtremeValuesHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.IconOverlayHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.LowLatencyHostTest
call :ran %errorlevel%
rem a live value that keeps its box skips the window's layout pass
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\QuietText.java" "%HERE%org\midibottleneck\player\QuietTextHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.QuietTextHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\StableValueText.java"
call :ran %errorlevel%
rem widths of live texts shared by digit pattern only when measured equal
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\DigitWidths.java" "%HERE%org\midibottleneck\player\DigitWidthsHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.DigitWidthsHostTest
call :ran %errorlevel%
rem what "Show details" opens is scrolled into view
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\Reveal.java" "%HERE%org\midibottleneck\player\RevealHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.RevealHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.LiveSkipsQueueHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.ServiceGateHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\PlayerService.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\PlayerHost.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.HelpBlocksHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.OutputPlaceholderHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\MainActivity.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SynthStatusLineHostTest
call :ran %errorlevel%
rem the desktop players' copy of the status line rules (core header) keeps Android's words, hold and thresholds
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%org\midibottleneck\player\SynthStatusLineMatchHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SynthStatusLineMatchHostTest "%HERE%..\..\core\include\midibn\app\synth_status_line.h" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthStatusLine.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.TestSwitchesHostTest "%HERE%..\..\platform\android\synth\sonivox_synth.cpp" "%HERE%..\..\platform\android\synth\test_switch_override.h" "%HERE%..\core\src\main\cpp\synth_jni.cpp" "%ROUTE%\route\SynthMidiRoute.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\PagesSheet.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthRestore.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.BluetoothHostTest "%HERE%.."
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.OutputMarkHostTest "%HERE%.."
call :ran %errorlevel%
rem the remembered menu options and the preset export that survives a rotation (P3-2)
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\RememberedToggles.java" "%HERE%org\midibottleneck\player\RememberedHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.RememberedHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelPresetDialogs.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelsActivity.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\MainActivity.java"
call :ran %errorlevel%
rem the time rules of the screens that follow the display (LiveRules), and that they use the one pacer
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\LiveRules.java" "%HERE%org\midibottleneck\player\LiveRulesHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.LiveRulesHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.DialogGuardsHostTest "%HERE%.."
call :ran %errorlevel%
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\BackModel.java" "%HERE%org\midibottleneck\player\BackHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.BackHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\HoldMath.java" "%HERE%org\midibottleneck\player\HoldFillHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.HoldFillHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\ScrollFit.java" "%HERE%org\midibottleneck\player\ScrollFitHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.ScrollFitHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
rem the Synth app lost, and a soundfont that did not fit staying in the recent list
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%ROUTE%\route\LostMessages.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\LoadFailure.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelPresetStore.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\LoadCopies.java" "%HERE%org\midibottleneck\player\ProviderFilesHostTest.java" "%HERE%org\midibottleneck\player\SynthLossHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.SynthLossHostTest "%ROUTE%\route\JavaMidiRoute.java" "%HERE%..\..\platform\android\route\amidi_route_target.cpp" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthTabView.java" "%HERE%..\player\src\main\java\org\midibottleneck\player\SynthRestore.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" RouteHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.ProviderFilesHostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
rem the parts list by keys, MIDI In's ticks, the peak's text, counts after a reopened synth
"%JAVA%\javac.exe" -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%org\midibottleneck\player\Review17HostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.Review17HostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
rem spoken values in the Pages sheet, two Bluetooth devices of one name, the status line's size, kept places
"%JAVA%\javac.exe" -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%org\midibottleneck\player\Review16HostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.Review16HostTest "%HERE%..\player\src\main\java\org\midibottleneck\player"
call :ran %errorlevel%
rem number boxes say their number, the Channels slider takes keys (needs the Android classes of the SDK)
set "AJAR="
for /d %%P in ("%ANDROID_KIT%\Sdk\platforms\android-*") do set "AJAR=%%P\android.jar"
"%JAVA%\javac.exe" -cp "%OUT%;%AJAR%;%CLASSPATH%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\ValueSlider.java" "%HERE%org\midibottleneck\player\Review15HostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%;%AJAR%" org.midibottleneck.player.Review15HostTest "%HERE%.."
call :ran %errorlevel%
rem figures and channel cells in words, keys on Android 6 and 7, three texts
"%JAVA%\javac.exe" -encoding UTF-8 -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%..\player\src\main\java\org\midibottleneck\player\ChannelText.java" "%HERE%org\midibottleneck\player\Review18HostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.Review18HostTest "%HERE%.."
call :ran %errorlevel%
rem the hex text of the debug MIDI In probe
"%JAVA%\javac.exe" -cp "%OUT%" -d "%OUT%" "%HERE%..\player\src\debug\java\org\midibottleneck\player\ProbeBytes.java" "%HERE%org\midibottleneck\player\ProbeBytesHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.ProbeBytesHostTest
call :ran %errorlevel%
rem half-typed text over a turn, dark mode or a text size change
"%JAVA%\javac.exe" -encoding UTF-8 -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%..\words\src\main\java\org\midibottleneck\words\TypedPlace.java" "%HERE%org\midibottleneck\player\HalfTypedHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.HalfTypedHostTest "%HERE%.."
call :ran %errorlevel%
rem "Pause when headphones are pulled out" is the Player's alone
"%JAVA%\javac.exe" -encoding UTF-8 -cp "%OUT%;%CLASSPATH%" -d "%OUT%" "%HERE%..\words\src\main\java\org\midibottleneck\words\HeadphonesPause.java" "%HERE%org\midibottleneck\player\HeadphonesPauseHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.HeadphonesPauseHostTest "%HERE%.."
call :ran %errorlevel%
exit /b %RC%

:ran
if "%1"=="0" exit /b 0
if "%1"=="2" (if "%RC%"=="0" set RC=2) else set RC=1
exit /b 0
