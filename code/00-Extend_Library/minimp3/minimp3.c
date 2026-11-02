/**
 ******************************************************************************
 * @file    minimp3.c
 * @brief   Compilation unit for the vendored minimp3 decoder.
 *
 *  minimp3 is a single-header, public-domain (CC0) MP3 decoder:
 *      https://github.com/lieff/minimp3
 *
 *  Build configuration
 *  -------------------
 *  MINIMP3_ONLY_MP3 : Layer I/II paths are dropped, which is all this player
 *                     ever needs and keeps the image smaller.
 *  MINIMP3_NO_SIMD  : the default build probes for SSE/NEON; the Cortex-M4 has
 *                     neither, so pinning it removes dead branches.
 *
 *  IMPORTANT - floating point
 *  --------------------------
 *  This decoder is float-based (MDCT / polyphase synthesis in single
 *  precision).  The rest of the project is compiled with -mfloat-abi=soft, so
 *  this one file is built with -mfloat-abi=softfp + -mfpu=fpv4-sp-d16 and -O2
 *  (see CMakeLists.txt).  softfp is call-compatible with soft and the
 *  interface only exchanges integers and pointers, so no float crosses the ABI
 *  boundary.  The FPU itself is enabled at runtime by the FreeRTOS ARM_CM4F
 *  port (vPortEnableVFP + lazy stacking in xPortStartScheduler).
 ******************************************************************************
 */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD

#include "minimp3.h"
