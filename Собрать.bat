@echo off
chcp 65001 >nul
setlocal

rem --- Путь к MinGW (32-битный тулчейн) ---
set PATH=D:\Install\msys64\mingw32\bin;D:\Install\msys64\usr\bin;%PATH%

rem --- Заходим в папку, где лежит этот батник ---
cd /d "%~dp0"

echo.
echo  1 = собрать 32 бита (по умолчанию)
echo  2 = собрать 64 бита
echo  3 = собрать всё (32+64)
echo  4 = чистая пересборка 32 (clean + make)
echo  5 = просто make clean
echo.
choice /c 12345 /n /m "Выбери вариант: "

if errorlevel 5 ( make clean & goto end )
if errorlevel 4 ( make clean && make 32 & goto end )
if errorlevel 3 ( make all & goto end )
if errorlevel 2 ( make 64 & goto end )
if errorlevel 1 ( make 32 & goto end )

:end
echo.
pause
