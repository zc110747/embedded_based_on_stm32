@echo off
REM ============================================================
REM  One-click build script
REM  Project : 104.stm32f429_music
REM  Type    : STM32 plain CMake
REM  Flow    : configure -  clean -  build cmake -S . -B build; build
REM  Notes   : English output only; every exit pauses.
REM ============================================================
setlocal
set "ERR=0"
cd /d "%~dp0"

echo ============================================================
echo [Build] 104.stm32f429_music
echo [Path ] %CD%
echo ============================================================

REM --- Step 1: check required tools ---
set "TOOLMISS=0"
for %%T in (cmake ninja openocd arm-none-eabi-gcc) do (
    where %%T >nul 2>&1
    if errorlevel 1 (
        echo [ERROR] Required tool not found: %%T
        set "TOOLMISS=1"
    )
)
if not "%TOOLMISS%"=="0" (
    echo         See README.md section 7 for the toolchain setup.
    set "ERR=1"
    goto END
)

REM --- Step 2: check required shared libraries (no local third_party\) ---
REM HAL, CMSIS, FatFs, FreeRTOS and minimp3 are all shared copies at the
REM repository root (..\00-STM32F4xx_HAL_Driver, ..\00-Extend_Library).
if not exist "..\00-STM32F4xx_HAL_Driver\Inc" (
    echo [ERROR] ..\00-STM32F4xx_HAL_Driver not found.
    echo         This project uses the shared HAL copy at the repository root.
    set "ERR=1"
    goto END
)
if not exist "..\00-Extend_Library\dsp_lib\Include\core_cm4.h" (
    echo [ERROR] ..\00-Extend_Library\dsp_lib\Include not found.
    echo         This project uses the shared CMSIS core headers at the repository root.
    set "ERR=1"
    goto END
)
if not exist "third_party\ff15\ff.c" (
    echo [ERROR] third_party\ff15 not found.
    echo         This project keeps a local FatFs copy: shared ff15 with LFN enabled.
    echo         Re-copy it from ..\00-Extend_Library\ff15 and re-apply ffconf.h.
    set "ERR=1"
    goto END
)
if not exist "..\00-Extend_Library\FreeRTOS\Source\tasks.c" (
    echo [ERROR] ..\00-Extend_Library\FreeRTOS\Source not found.
    echo         This project uses the shared FreeRTOS kernel at the repository root.
    set "ERR=1"
    goto END
)
if not exist "..\00-Extend_Library\minimp3\minimp3.c" (
    echo [ERROR] ..\00-Extend_Library\minimp3 not found.
    echo         This project uses the shared minimp3 decoder at the repository root.
    set "ERR=1"
    goto END
)

REM --- Step 3: build ---
echo [STEP] Configure...
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
if errorlevel 1 (
    echo [ERROR] Configure failed.
    set "ERR=1"
    goto END
)
echo [STEP] Clean...
cmake --build build --target clean
if errorlevel 1 (
    echo [ERROR] Clean failed.
    set "ERR=1"
    goto END
)
echo [STEP] Build...
cmake --build build
if errorlevel 1 (
    echo [ERROR] Build failed.
    set "ERR=1"
    goto END
)

echo.
if %ERR%==0 ( echo [DONE] Build succeeded. ) else ( echo [DONE] Build FAILED - see errors above. )
:END
pause
exit /b %ERR%
