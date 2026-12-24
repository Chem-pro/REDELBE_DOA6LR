@echo off
setlocal
set PATH=C:\msys64\mingw64\bin;C:\msys64\usr\bin;%PATH%
pushd "%~dp0redelbe" || exit /b 1
make -j12 dinput8.dll || (popd & exit /b 1)
if not exist "%~dp0build" mkdir "%~dp0build"
copy /y dinput8.dll "%~dp0build\dinput8.dll" >nul || (popd & exit /b 1)
popd

if defined DOA6LR_DIR if exist "%DOA6LR_DIR%\DOA6LR.exe" (
    copy /y "%~dp0build\dinput8.dll" "%DOA6LR_DIR%\dinput8.dll" >nul || exit /b 1
    echo DEPLOYED: %DOA6LR_DIR%\dinput8.dll
)
echo BUILD_OK: %~dp0build\dinput8.dll
