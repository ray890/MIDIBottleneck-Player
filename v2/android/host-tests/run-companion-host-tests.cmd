@echo off
rem host tests (plain Java, no Android classes): the connection-leak test with a fake device manager that counts opens and
rem closes, the MIDI In reconnect rule, the never-empty failure sentence. JDK from the Android kit (per process only).
setlocal
if "%ANDROID_KIT%"=="" set ANDROID_KIT=D:\Android
set JAVA=%ANDROID_KIT%\jdk-17\bin
set HERE=%~dp0
set CORE=%HERE%..\core\src\main\java\org\midibottleneck\core
set PLAYER=%HERE%..\player\src\main\java\org\midibottleneck\player
set "CLASSPATH=%HERE%..\words\src\main\java"
set OUT=%HERE%..\..\out\builds\android-companion-host-tests
if not "%HOSTTEST_OUT%"=="" set OUT=%HOSTTEST_OUT%
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%"
"%JAVA%\javac.exe" -d "%OUT%" "%CORE%\route\DeviceSlot.java" "%CORE%\route\BoundedCall.java" "%PLAYER%\MidiInKeeper.java" "%PLAYER%\MidiInPrep.java" "%HERE%org\midibottleneck\player\CompanionLinkHostTest.java"
if errorlevel 1 exit /b 1
"%JAVA%\java.exe" -cp "%OUT%" org.midibottleneck.player.CompanionLinkHostTest
exit /b %errorlevel%
