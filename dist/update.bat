@echo off
setlocal
chcp 949 >nul
title FtpServer 업데이트
cd /d "%~dp0"

rem ===== 사용법 =====
rem  1) 새로 빌드한 FtpServer.exe 를 이 폴더의 new 폴더에 넣는다.
rem  2) update.bat 을 더블클릭 (관리자 확인 창에서 "예").
rem  서비스 정지 -> 관리 창 종료 -> FtpServer.exe.bak 백업 -> 교체 -> 서비스/관리 창 다시 시작
rem  FtpServer.ini, Greeting.txt, Logs 는 건드리지 않는다.  되돌리기: rollback.bat

set "SVC=PersonalFtpServer"
set "EXE=%~dp0FtpServer.exe"
set "NEWDIR=%~dp0new"
set "NEW=%~dp0new\FtpServer.exe"
set "BAK=%~dp0FtpServer.exe.bak"
set "MODE=update"
set "ARG=/update"
if /i "%~1"=="/rollback" set "MODE=rollback"
if /i "%~1"=="/rollback" set "ARG=/rollback"
set "SRC=%NEW%"
if "%MODE%"=="rollback" set "SRC=%BAK%"

net session >nul 2>&1
if errorlevel 1 goto :elevate
goto :checksrc

:elevate
echo 관리자 권한이 필요합니다. 나타나는 확인 창에서 "예"를 눌러 주세요...
powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -ArgumentList '%ARG%' -Verb RunAs"
exit /b

:checksrc
if not exist "%NEWDIR%" mkdir "%NEWDIR%" >nul 2>&1
if exist "%SRC%" goto :havesrc
echo.
if "%MODE%"=="rollback" echo 되돌릴 백업 파일 FtpServer.exe.bak 이 없습니다.
if "%MODE%"=="update" echo new 폴더에 새 FtpServer.exe 가 없습니다.
if "%MODE%"=="update" echo   새로 빌드한 FtpServer.exe 를 아래 폴더에 넣고 다시 실행하세요.
if "%MODE%"=="update" echo   %NEWDIR%
echo.
pause
exit /b 1

:havesrc
for %%A in ("%SRC%") do set "SZ=%%~zA"
if %SZ% LSS 100000 goto :badsrc
goto :version

:badsrc
echo.
echo 파일이 너무 작습니다 (%SZ% 바이트). 올바른 FtpServer.exe 가 아닌 것 같아 중단합니다.
pause
exit /b 1

:version
set "OLDVER=-"
set "NEWVER=-"
if exist "%EXE%" for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Item -LiteralPath '%EXE%').VersionInfo.FileVersion"`) do set "OLDVER=%%v"
for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Item -LiteralPath '%SRC%').VersionInfo.FileVersion"`) do set "NEWVER=%%v"
echo.
echo ==== FtpServer %MODE% ====
echo   현재: %OLDVER%
echo   교체: %NEWVER%
echo.

set "SVCREG=0"
set "WINRUN=0"
sc query %SVC% >nul 2>&1
if not errorlevel 1 set "SVCREG=1"

if "%SVCREG%"=="0" goto :killwin
echo [1/4] 서비스 정지...
sc stop %SVC% >nul 2>&1
set /a N=0
:waitstop
sc query %SVC% | find "STOPPED" >nul
if not errorlevel 1 goto :killwin
set /a N+=1
if %N% GEQ 30 goto :stopfail
timeout /t 1 /nobreak >nul
goto :waitstop

:stopfail
echo 서비스가 30초 안에 멈추지 않았습니다. 중단합니다.
pause
exit /b 1

:killwin
rem 이 폴더의 FtpServer.exe 로 실행 중인 관리 창만 종료 (다른 폴더의 것은 건드리지 않음)
set "WINRUN=0"
for /f "usebackq delims=" %%c in (`powershell -NoProfile -Command "@(Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'FtpServer.exe' -and $_.ExecutablePath -eq '%EXE%' }).Count"`) do set "WINRUN=%%c"
if not "%WINRUN%"=="0" echo [2/4] 실행 중인 관리 창 종료...
if not "%WINRUN%"=="0" powershell -NoProfile -Command "Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'FtpServer.exe' -and $_.ExecutablePath -eq '%EXE%' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }"
timeout /t 2 /nobreak >nul

echo [3/4] 파일 교체...
if "%MODE%"=="update" if exist "%EXE%" copy /y "%EXE%" "%BAK%" >nul
set /a N=0
:trycopy
copy /y "%SRC%" "%EXE%" >nul 2>&1
if not errorlevel 1 goto :copied
set /a N+=1
rem 실행 중인 exe 는 덮어쓸 수 없지만 이름은 바꿀 수 있으므로 한 번 비켜 놓고 다시 시도
if %N%==4 move /y "%EXE%" "%EXE%.old" >nul 2>&1
if %N% GEQ 12 goto :copyfail
timeout /t 1 /nobreak >nul
goto :trycopy

:copyfail
echo.
echo 파일을 교체하지 못했습니다. 이전 파일 그대로 다시 시작합니다.
if not exist "%EXE%" if exist "%EXE%.old" move /y "%EXE%.old" "%EXE%" >nul 2>&1
echo   FtpServer.exe 를 실행 중인 프로세스:
powershell -NoProfile -Command "Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'FtpServer.exe' } | ForEach-Object { '    PID ' + $_.ProcessId + '  ' + $_.ExecutablePath }"
echo   복사 오류 내용:
copy /y "%SRC%" "%EXE%"
goto :restart

:copied
if exist "%EXE%.old" del /f /q "%EXE%.old" >nul 2>&1
if "%MODE%"=="update" del /f /q "%NEW%" >nul 2>&1
echo   교체 완료.

:restart
echo [4/4] 다시 시작...
if "%SVCREG%"=="1" sc start %SVC% >nul 2>&1
if "%SVCREG%"=="1" timeout /t 2 /nobreak >nul
rem 관리 창은 일반 사용자 권한으로 (탐색기를 통해 실행)
if not "%WINRUN%"=="0" start "" explorer.exe "%EXE%"
if "%SVCREG%"=="1" sc query %SVC% | find "STATE"
echo.
echo 끝났습니다. (되돌리려면 rollback.bat)
timeout /t 8 >nul
exit /b 0
