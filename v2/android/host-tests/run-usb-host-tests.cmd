@echo off
rem (USB sending modes) host tests (plain Java, no Android classes): never-freeze (fake routes that block on open, write, close),
rem USB-MIDI packet encoding, the USB sender thread, the write trace. JDK from the Android kit (per process only).
rem Never add -XX:+ForceTimeHighResolution: with Java 17 it makes every short wait last 15.6 ms; org\midibottleneck\hosttest\BusyPc.java asks for the finer timer.
setlocal
rem Every test runs; exit 1: a test failed, 2: none failed but some checks could not run, 0: all passed.
set RC=0
if "%ANDROID_KIT%"=="" set ANDROID_KIT=D:\Android
set JAVA=%ANDROID_KIT%\jdk-17\bin
set HERE=%~dp0
set CORE=%HERE%..\core\src\main\java\org\midibottleneck\core
set PLAYER=%HERE%..\player\src\main\java\org\midibottleneck\player
set OUT=%HERE%..\..\out\builds\android-usb-host-tests
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%"
"%JAVA%\javac.exe" -d "%OUT%" "%CORE%\NativeCore.java" "%CORE%\PlayerBridge.java" "%CORE%\route\MidiRoute.java" "%CORE%\route\RouteDevice.java" "%CORE%\route\RouteNative.java" "%CORE%\route\BoundedCall.java" "%CORE%\route\RouteTrace.java" "%CORE%\route\UsbMidiPackets.java" "%CORE%\route\UsbTransport.java" "%CORE%\route\UsbSendMode.java" "%CORE%\route\UsbAdaptivePacer.java" "%CORE%\route\UsbSendChoice.java" "%CORE%\route\UsbDeviceNotes.java" "%PLAYER%\MidiInDuplicates.java" "%PLAYER%\UsbSendTexts.java" "%HERE%org\midibottleneck\player\UsbSendChoiceHostTest.java" "%CORE%\route\UsbMidiSender.java" "%CORE%\route\UsbSendStats.java" "%CORE%\route\UsbMidiPacketParser.java" "%CORE%\route\UsbInTransport.java" "%CORE%\route\UsbMidiReader.java" "%CORE%\route\UsbUnplugCheck.java" "%CORE%\route\UsbConnections.java" "%CORE%\route\BluetoothMidiPlan.java" "%PLAYER%\RouteCatalog.java" "%CORE%\route\FmMidiRoute.java" "%PLAYER%\OutputOpener.java" "%PLAYER%\PlayWaitRules.java" "%PLAYER%\UsbPermissionFlow.java" "%PLAYER%\OutputReturn.java" "%PLAYER%\OutputChoice.java" "%PLAYER%\MidiInPrep.java" "%PLAYER%\MidiInModel.java" "%CORE%\route\FakeMidiRoute.java" "%CORE%\route\MidiBatcher.java" "%CORE%\route\ByteSink.java" "%CORE%\route\MidiCodec.java" "%HERE%org\midibottleneck\player\OutputReturnHostTest.java" "%HERE%org\midibottleneck\player\OutputSupersededHostTest.java" "%HERE%org\midibottleneck\player\OutputChoiceHostTest.java" "%HERE%org\midibottleneck\player\MidiInPrepHostTest.java" "%HERE%org\midibottleneck\player\UsbPermissionHostTest.java" "%HERE%org\midibottleneck\player\OutputOpenerTestAccess.java" "%HERE%org\midibottleneck\hosttest\BusyPc.java" "%HERE%NeverFreezeHostTest.java" "%HERE%UsbHostTest.java" "%HERE%UsbSendModesHostTest.java" "%HERE%UsbDirectHostTest.java" "%HERE%UsbClassicHostTest.java" "%HERE%UsbPauseHostTest.java" "%HERE%org\midibottleneck\core\route\UsbPacerHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" NeverFreezeHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" UsbHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" UsbSendModesHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" UsbDirectHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" UsbClassicHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" UsbPauseHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.UsbSendChoiceHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.core.route.UsbPacerHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" "-DplayerHost=%PLAYER%\PlayerHost.java" org.midibottleneck.player.UsbPermissionHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.OutputReturnHostTest "%PLAYER%\PlayerHost.java"
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.OutputSupersededHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.OutputChoiceHostTest
call :ran %errorlevel%
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.MidiInPrepHostTest
call :ran %errorlevel%
exit /b %RC%

:ran
if "%1"=="0" exit /b 0
if "%1"=="2" (if "%RC%"=="0" set RC=2) else set RC=1
exit /b 0
