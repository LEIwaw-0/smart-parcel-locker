@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

echo ============================================
echo   Locker 服务器 - 启动并检查
echo ============================================
echo.

rem ---- 1) 检查 8090 是否已在监听 ----
set FOUND=0
for /f "tokens=*" %%L in ('netstat -ano ^| findstr ":8090" ^| findstr "LISTENING"') do set FOUND=1

if "%FOUND%"=="1" (
    echo [OK] 8090 已在监听，服务器应该已经在跑。
    netstat -ano | findstr ":8090" | findstr "LISTENING"
    echo.
    echo 若板子仍连不上，检查防火墙是否放行 8090。
    goto :check8000
)

echo [..] 8090 没有监听，正在启动服务器...
start "locker-server" /min cmd /c "python server.py"

rem ---- 2) 等最多 15 秒，看端口起来没有 ----
set /a TRY=0
:wait
timeout /t 3 /nobreak >nul
set /a TRY+=1
set FOUND=0
for /f "tokens=*" %%L in ('netstat -ano ^| findstr ":8090" ^| findstr "LISTENING"') do set FOUND=1
if "%FOUND%"=="1" goto :ok
if %TRY% LSS 5 goto :wait

echo [ERR] 15 秒内没起来。请手动运行下面这行看报错：
echo        python server.py
echo     常见原因：缺依赖（pip install -r requirements.txt）、8000 被占用、locker.db 被锁。
goto :end

:ok
echo [OK] 服务器已启动：
netstat -ano | findstr ":8090" | findstr "LISTENING"
echo.
echo 板子那边等它自动重试，串口应出现：
echo     [ESP] RX: CONNECT
echo     [LINK] up

:check8000
echo.
echo ---- H5 管理端 ----
netstat -ano | findstr ":8000" | findstr "LISTENING" >nul 2>&1
if errorlevel 1 (
    echo [--] 8000 未监听（H5 页面打不开，但不影响板子通信）
) else (
    echo [OK] 8000 已监听  ^-^>  http://127.0.0.1:8000
)

:end
echo.
echo ============================================
pause
endlocal
