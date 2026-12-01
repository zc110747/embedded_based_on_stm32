cmake_minimum_required(VERSION 3.20)

set(CMAKE_TOOLCHAIN_FILE ${CMAKE_SOURCE_DIR}/cmake/arm-none-eabi-gcc.cmake CACHE FILEPATH "" FORCE)
project(stm32f429_music C ASM)

# ------------------------------------------------------------------
# MCU / toolchain flags
# ------------------------------------------------------------------
# soft-float ABI, but allow FPU instructions: the FreeRTOS ARM_CM4F port
# contains unconditional vstmdbeq/vldmiaeq {s16-s31} which the assembler
# rejects with plain -mfloat-abi=soft.  The C code stays float-free.
set(MCU_FLAGS "-mcpu=cortex-m4 -mthumb -mfloat-abi=soft -mfpu=fpv4-sp-d16")

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)   # -> -std=gnu99

# Zero-warning is a hard requirement.  Debug keeps -Og, Release uses -Os.
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set(OPT_LEVEL "-Os")
else()
  set(OPT_LEVEL "-Og")
endif()

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${MCU_FLAGS} -Wall -Wextra -Wno-unused-parameter -fdata-sections -ffunction-sections -g ${OPT_LEVEL}")

set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} ${MCU_FLAGS} -x assembler-with-cpp -g -Og")

set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/sys_startup/STM32F429IGTx_FLASH.ld)
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${MCU_FLAGS} -T${LINKER_SCRIPT} -Wl,-Map=${CMAKE_BINARY_DIR}/${PROJECT_NAME}.map -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--print-memory-usage -specs=nano.specs -lc -lm -lgcc")

# ------------------------------------------------------------------
# Shared libraries at the repository root (this project keeps no local
# Drivers/ copy, and no local copy of HAL / CMSIS / FreeRTOS / minimp3):
#   ../00-STM32F4xx_HAL_Driver            HAL Inc/ + Src/
#   ../00-Extend_Library/dsp_lib/Include  CMSIS core (core_cm4.h, cmsis_gcc.h)
#   ../00-Extend_Library/FreeRTOS/Source  FreeRTOS kernel + portable ports
#   ../00-Extend_Library/minimp3          MP3 decoder (single header + .c)
#   ../00-Extend_Library/ff15             FatFs R0.15
# Paths stay relative so the tree works on any machine / checkout location.
#
# No local copy of any third-party tree is used: FatFs is the shared ff15 as
# well.  FatFs resolves "ffconf.h" from the directory of ff.c (quoted include),
# so a shared ff.c means the shared configuration: LFN off (FF_USE_LFN 0),
# code page 932, FF_FS_NORTC 0 (get_fattime() is provided by app/fs_diskio.c).
# That ffconf.h has no #ifndef guards, so a -D override from this file is not
# possible - changing FatFs options means editing the shared copy.
# ------------------------------------------------------------------
set(HAL_ROOT ${CMAKE_SOURCE_DIR}/../00-STM32F4xx_HAL_Driver)
set(EXT_LIB ${CMAKE_SOURCE_DIR}/../00-Extend_Library)
set(CMSIS_CORE_INC ${EXT_LIB}/dsp_lib/Include)
set(FF15_ROOT ${EXT_LIB}/ff15)
set(FREERTOS_ROOT ${EXT_LIB}/FreeRTOS/Source)
set(MINIMP3_ROOT ${EXT_LIB}/minimp3)

# ------------------------------------------------------------------
# Include paths
# ------------------------------------------------------------------
include_directories(
  app
  bsp
  sys_startup
  ${CMSIS_CORE_INC}
  ${HAL_ROOT}/Inc
  ${FREERTOS_ROOT}/include
  ${FREERTOS_ROOT}/portable/GCC/ARM_CM4F
  ${FF15_ROOT}
  ${MINIMP3_ROOT}
)

add_compile_definitions(
  STM32F429xx
  USE_HAL_DRIVER
)

# ------------------------------------------------------------------
# Logging switch (app/log.h)
# ------------------------------------------------------------------
#   ENABLE_PRINT_LOG=ON  -> PRINT_LOG() formats into a stack buffer and pushes
#                           it to USART3
#   ENABLE_PRINT_LOG=OFF -> every PRINT_LOG() compiles to nothing
option(ENABLE_PRINT_LOG "Compile in PRINT_LOG() application logging" ON)
if(ENABLE_PRINT_LOG)
  add_compile_definitions(PRINT_LOG_ENABLE=1)
  message(STATUS "PRINT_LOG: enabled (PRINT_LOG_ENABLE=1)")
else()
  add_compile_definitions(PRINT_LOG_ENABLE=0)
  message(STATUS "PRINT_LOG: compiled out (PRINT_LOG_ENABLE=0)")
endif()

# ------------------------------------------------------------------
# Sources
# ------------------------------------------------------------------
file(GLOB APP_SOURCES app/*.c)
file(GLOB BSP_SOURCES bsp/*.c)

set(CMSIS_SOURCES
  sys_startup/system_stm32f4xx.c
  sys_startup/gcc/startup_stm32f429xx.s
)

# Only the HAL modules this project uses (their HAL_*_MODULE_ENABLED flags are
# set in app/stm32f4xx_hal_conf.h so each file compiles cleanly).
set(HAL_SOURCES
  ${HAL_ROOT}/Src/stm32f4xx_hal.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_cortex.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_rcc.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_rcc_ex.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_gpio.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_dma.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_dma_ex.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_pwr.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_pwr_ex.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_flash.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_tim.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_tim_ex.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_uart.c
  # SAI1 block A: I2S master TX to the WM8978
  ${HAL_ROOT}/Src/stm32f4xx_hal_sai.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_sai_ex.c
  # microSD over SDIO (4-bit, polled)
  ${HAL_ROOT}/Src/stm32f4xx_hal_sd.c
  ${HAL_ROOT}/Src/stm32f4xx_ll_sdmmc.c
  # FMC: LCD (Bank1 NE1) and SDRAM (Bank2)
  ${HAL_ROOT}/Src/stm32f4xx_hal_sram.c
  ${HAL_ROOT}/Src/stm32f4xx_hal_sdram.c
  ${HAL_ROOT}/Src/stm32f4xx_ll_fmc.c
)

# FreeRTOS kernel (native API): core + ARM_CM4F port + heap_5 (SDRAM) from the
# shared copy at ../00-Extend_Library/FreeRTOS/Source.
set(FREERTOS_SOURCES
  ${FREERTOS_ROOT}/tasks.c
  ${FREERTOS_ROOT}/queue.c
  ${FREERTOS_ROOT}/list.c
  ${FREERTOS_ROOT}/timers.c
  ${FREERTOS_ROOT}/event_groups.c
  ${FREERTOS_ROOT}/stream_buffer.c
  ${FREERTOS_ROOT}/portable/GCC/ARM_CM4F/port.c
  ${FREERTOS_ROOT}/portable/MemMang/heap_5.c
)

# ChaN FatFs R0.15 from the shared tree at ../00-Extend_Library/ff15 (see the
# FF15_ROOT note above).  Neither diskio.c nor disk_interface.c is compiled: the
# SD transport glue lives in app/fs_diskio.c.  ff.c still needs get_fattime()
# because the shared ffconf.h keeps FF_FS_NORTC 0 - app/fs_diskio.c provides it.
set(FATFS_SOURCES
  ${FF15_ROOT}/ff.c
  ${FF15_ROOT}/ffunicode.c
  ${FF15_ROOT}/ffsystem.c
)

# minimp3: single-file, public-domain MP3 decoder (shared copy).
set(MINIMP3_SOURCES ${MINIMP3_ROOT}/minimp3.c)

# ------------------------------------------------------------------
# Executable
# ------------------------------------------------------------------
set(CMAKE_EXECUTABLE_SUFFIX .elf)

add_executable(${PROJECT_NAME}.elf
  ${APP_SOURCES}
  ${BSP_SOURCES}
  ${CMSIS_SOURCES}
  ${HAL_SOURCES}
  ${FREERTOS_SOURCES}
  ${FATFS_SOURCES}
  ${MINIMP3_SOURCES}
)

# The FreeRTOS ARM_CM4F port has unconditional vstmdbeq/vldmiaeq {s16-s31} in
# its naked PendSV handler; with -mfloat-abi=soft the assembler disables the FPU
# instruction set, so compile just this file with softfp.
set_source_files_properties(
  ${FREERTOS_ROOT}/portable/GCC/ARM_CM4F/port.c
  PROPERTIES COMPILE_OPTIONS "-mfloat-abi=softfp;-mfpu=fpv4-sp-d16"
)

# minimp3 is float-heavy (MDCT + polyphase synthesis).  Built with soft-float
# it would spend all its time in the software floating point routines, so this
# one translation unit gets softfp (VFP instructions, same calling convention
# as soft) plus -O2/-w.  No float crosses the ABI boundary: the interface in
# app/mp3_decoder.h is integers and pointers only.
set_source_files_properties(
  ${MINIMP3_SOURCES}
  PROPERTIES COMPILE_OPTIONS "-mfloat-abi=softfp;-mfpu=fpv4-sp-d16;-O2;-w"
)

set_target_properties(${PROJECT_NAME}.elf PROPERTIES
  OUTPUT_NAME ${PROJECT_NAME}
  LINK_DEPENDS ${LINKER_SCRIPT}
)

add_custom_command(TARGET ${PROJECT_NAME}.elf POST_BUILD
  COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${PROJECT_NAME}.elf>
  COMMAND ${CMAKE_OBJCOPY} -O ihex  $<TARGET_FILE:${PROJECT_NAME}.elf> ${PROJECT_NAME}.hex
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${PROJECT_NAME}.elf> ${PROJECT_NAME}.bin
  COMMENT "Generating ${PROJECT_NAME}.hex / ${PROJECT_NAME}.bin"
)
