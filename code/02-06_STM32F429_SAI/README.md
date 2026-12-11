# 104.stm32f429_music — STM32F429 音乐播放器（精简版）

正点原子阿波罗 STM32F429IGT6（实验45 音乐播放实验）的 FreeRTOS 重构版，**只保留音频播放
与按键上/下一首**：

- 从 SD 卡 `0:/MUSIC` 读取 **WAV / MP3**，经 SAI + WM8978 播放；
- 屏幕用**纯点阵 ASCII 文字**显示曲名 / 播放状态 / 时间 / 列表位置，不依赖任何 GUI 库；
- 按键：KEY0 下一首、KEY2 上一首、KEY_UP 播放/暂停；
- 构建与调试走 **CMake + Ninja + arm-none-eabi-gcc + OpenOCD/ST-Link + GDB**，Keil MDK-ARM
  由脚本从同一份文件列表生成。

> 相比完整版**已移除**：LVGL 8.3 图形界面（含 GBK 字库/中文字形）、TinyUSB + 虚拟 U 盘
> （USB MSC 数据传输模式）。工程目录里的 `third_party/`（LVGL、TinyUSB、FatFs、
> FreeRTOS、minimp3 的本地拷贝）**已整体删除**，数值与结构以下文为准。
>
> **第三方库全部走仓库根的共享副本**（相对路径引用，仓库整体搬走仍可编译）：
> `../00-STM32F4xx_HAL_Driver`、`../00-Extend_Library/{dsp_lib,FreeRTOS,minimp3,ff15}`。
> 工程里**不存在** `third_party/` 目录。FatFs 的配置因此随共享
> `ff15/ffconf.h` 走（**LFN 关闭**、代码页 932）——见第 6 节。

---

## 1. 硬件与引脚

| 功能 | 引脚 | 说明 |
|---|---|---|
| LED0 / LED1 | PB1 / PB0 | 低电平点亮 |
| 调试串口 USART1 | PA9 (TX) / PA10 (RX) | 115200 8N1，AF7 |
| SAI1_A I2S | PE2 MCLK_A, PE3 SD_B, PE4 FS_A, PE5 SCK_A, PE6 SD_A | AF6，master TX（发送走 SD_A = PE6） |
| WM8978 控制 | PH4 (SCL) / PH5 (SDA) | 位操作 I2C，~250 kHz |
| SDIO microSD | PC8..PC11 D0..D3, PC12 CK, PD2 CMD | AF12，4-bit，**读走 DMA2 Stream6**，写轮询 |
| LCD NT35510 | FMC Bank1 NE1，16-bit 8080 | `LCD_BASE = 0x60000000 \| 0x0007FFFE`，`lcd_id = 0x8000` |
| SDRAM W9825G6KH | FMC Bank2 (SDNE0)，32 MB | `SDRAM_BASE = 0xC0000000` |
| KEY_UP | PA0 | 下拉输入，按下为高 → **播放 / 暂停** |
| KEY0 | PH3 | 上拉输入，按下为低 → **下一首** |
| KEY1 | PH2 | 上拉输入，按下为低 → **本版本未使用**（音量固定 3/5） |
| KEY2 | PC13 | 上拉输入，按下为低 → **上一首** |
| USB OTG FS | PA11 / PA12 | **本版本未使用**（虚拟 U 盘已移除） |

## 2. 时钟设计

```
HSE 25 MHz
  └─ PLL (M=25, N=336, P=2, Q=7)
       ├─ SYSCLK = 168 MHz ─┬─ AHB  = 168 MHz  (SDRAM / FMC / DMA)
       │                    └─ APB1 = 42 MHz / APB2 = 84 MHz
       └─ PLLQ   = 48 MHz  ──> SDIO
PLLI2S (N/Q/DIVQ 按采样率查表) ──> SAI_CK ──> MCLK = 256 × Fs
```

**为什么是 168 MHz 而不是 180 MHz**：180 MHz 时 `PLLQ` 只能取 7.5/8 → 45/48 MHz 不成立
（VCO = 360 MHz，Q 只能整数分频），不满足 SDIO 要求的 48 MHz；168 MHz 下 `VCO = 336 MHz`，
`Q=7` 正好 48 MHz。

**双时基**（关键设计）：

| 时基 | 归属 | 配置 |
|---|---|---|
| SysTick | FreeRTOS 调度器 | `configTICK_RATE_HZ 1000` |
| TIM12 | HAL `HAL_IncTick()` | `TIM8_BRK_TIM12_IRQn`，**抢占优先级 0（最高）** |

TIM12 的中断里只有 `HAL_IncTick()`，不调用任何 `...FromISR()` 接口，所以把它放到
`configMAX_SYSCALL_INTERRUPT_PRIORITY`(=5) 之上是安全的，且能保证 `HAL_Delay()`
在临界区里也不会丢拍。实现见 `app/stm32f4xx_hal_timebase_tim.c`。

## 3. 内存布局

| 区域 | 用途 |
|---|---|
| 内部 SRAM 192 KB | 主栈、普通变量、DMA 描述符、MP3 解码器静态状态（~26 KB） |
| CCM 64 KB | （本工程未使用） |
| SDRAM `0xC0000000` + 0 | **FreeRTOS heap_5 单区域 512 KB**（`ucHeap`） |
| SDRAM 剩余 | 空闲（去掉 LVGL 后不再需要显示缓冲和 GUI 堆） |

`vPortDefineHeapRegions()` 必须在 `bsp_sdram_init()` **之后**、任何
`xTaskCreate()/pvPortMalloc()` **之前**调用，否则 FreeRTOS 会拿到一段不存在的内存。

## 4. 初始化顺序（`app/main.c`）

```
HAL_Init()                      // 同时启动 TIM12 时基
system_clock_config()           // 168 MHz / PLLQ 48 MHz
bsp_led_init() -> bsp_uart_init()
bsp_sdram_init()                // 外部 SDRAM 必须先活
vPortDefineHeapRegions()        // 之后才能用 pvPortMalloc
fs_diskio_init()                // FatFs 互斥量
lcd_driver_init()               // FMC + NT35510 + 清屏 + 开背光
sd_card_init()                  // 挂载 0:（失败不致命，音频任务会重试）
bsp_wm8978_init() + 音量 + DAC/输出使能
bsp_key_init()
app_ui_init() -> audio_player_start() -> app_ui_start()
__set_BASEPRI(0); __enable_irq(); vTaskStartScheduler()
```

`__set_BASEPRI(0)` 不是装饰：port 只在 **SVC 启动第一个任务**时才把 BASEPRI 清零
（`vPortSVCHandler` 里那句 `msr basepri, r0`），所以 main() 阶段若留在临界区里，
TIM12 会一直被屏蔽、`HAL_GetTick()` 停走。这里显式清零，不去依赖那条副作用。

## 5. 数据通路

```
SD 卡 (SDIO 读=DMA2_Stream6 / 写轮询) -> FatFs -> track_decoder ─┬─ wav_decoder : 16/24 bit -> 16-bit stereo
                                             └─ mp3_decoder : minimp3   -> 16-bit stereo
                                             -> audio_player
                                             ├─ DMA2_Stream3 双缓冲 (M0AR/M1AR, CIRC)
                                             └─ SAI1_A_DR -> PE6 (SD_A) -> WM8978 -> 耳机/喇叭
显示器: app_ui (文字行) -> bsp_lcd: lcd_fill_rect() / lcd_text_draw() -> FMC 8080 -> NT35510
```

- **解码层与播放层解耦**：`track_decoder` 对外只暴露「16-bit 立体声 PCM + Fs」，
  播放引擎不知道源文件的格式；加格式只动 `track_decoder.c` 的分派，不动 `audio_player.c`。
- **音频缓冲**：每半缓冲 4096 B，DMA 传输完成中断 `DMA2_Stream3_IRQHandler` →
  `bsp_sai_dma_irq_handler()` → 应用回调释放信号量；实际填充在任务上下文做（FatFs 不可重入）。
- **暂停**：不停止 SAI/时钟链，而是向空闲半缓冲写 0 —— 恢复时无爆音、无重新同步开销。
- **上电静音 / 播放才打开**：`bsp_wm8978_init()` 结束时把信号链**全部关掉**
  （R3 的 DAC 位、R50/R51 混合器、R52~R55 音量全置静音）。原因很直接：SAI 要等到
  第一首曲子才配置，那时**没有 MCLK**，一个已使能的 DAC 会自由振荡、把噪声直接送进喇叭——
  这就是每次开机听到的那一下杂音。播放路径在 `bsp_sai_play()` 之后 20 ms
  （`AUDIO_UNMUTE_DELAY_MS`，先让输出级稳定在真正的 0 采样上）才调
  `bsp_wm8978_unmute()` 打开；每首结束先 `bsp_wm8978_mute()` 再 `bsp_sai_stop()`，
  避免下一首 `HAL_SAI_DeInit()` 抽掉时钟时又冒一下。R1 (VMIDSEL/BIASEN) 之后留
  50 ms 让 VMID 稳定再开输出级，压掉上电"啪"声。
- **单声道处理**：SAI 配置为 stereo master（2 slot/帧），单声道源会被复制到左右两个 slot，
  否则每帧吃掉 2 个源采样 → **2 倍速**。WAV 与 MP3 共用这条规则。
- **播完切歌**：读到 EOF 后先 `vTaskDelay` 让最后半缓冲播完，再切下一首（列表循环）。

### 5.1 MP3 支持要点

| 项目 | 取值 | 原因 |
|---|---|---|
| 解码器 | minimp3（单头文件，CC0） | 无动态内存、无系统调用，DCT 表全静态 |
| 配置 | `MINIMP3_ONLY_MP3` + `MINIMP3_NO_SIMD` | 省 ~40 KB 表；Cortex-M4 的 NEON 路径不适用 |
| 编译选项 | 仅该文件 `-mfloat-abi=softfp -mfpu=fpv4-sp-d16` | 解码是 float 实现；工程其余仍是 `soft` ABI，FPU 由 `vPortEnableVFP()` 使能 |
| 输出 | 16-bit stereo LE | 与 WAV 路径、SAI slot 配置统一 |
| 内存 | `s_mp3` ≈ 26 KB（`.bss`，内部 SRAM） | 见下两条 |

两处必须知道的实现细节：

1. **本地补丁**：上游 `mp3dec_decode_frame()` 在**栈上**放 `mp3dec_scratch_t`（16 256 B）。
   在 3 KB 的播放任务栈上点击 MP3 立刻 HardFault（栈溢出）——这就是「一点 MP3 就死机」
   的根因。本工程把它改成 `static`（进 `.bss`），并把 `AUDIO_TASK_STACK` 提到 6 KB 留余量。
2. **自己分帧，不要把整窗喂给解码器**：若一次传入的缓冲尾部截断了一个帧，minimp3 会
   `memset(dec, 0, ...)` 清掉 Layer III 的 **bit reservoir**，后续依赖它的帧会静默失败，
   表现为「只解出 76% 时长」。`mp3_decoder.c` 因此自己解析帧头、每次只喂完整一帧
   （`mp3_need()` → `mp3_parse_header()` → `mp3dec_decode_frame()` → `mp3_consume()`）。

每首 MP3 播完会打印解码开销，用来判断还剩多少实时余量：

```
[MP3 ] decoded 277 s in 41235 ms (14% of realtime)
```

## 6. 按键与文字界面

| 按键 | 动作 |
|---|---|
| KEY_UP (PA0) | 播放 / 暂停 |
| KEY0 (PH3) | 下一首（`audio_player_next()`） |
| KEY2 (PC13) | 上一首（`audio_player_prev()`） |
| 曲目结束 | 自动下一首（列表循环） |

按键为 `bsp_key_scan()` 轮询 + 2 次连续采样一致才生效（按下降沿触发，长按不重复），
由 UI 任务每 20 ms 扫一次；上/下一首是**请求**，由音频任务在 DMA 边界消费——
SAI 和打开的文件始终只有一个主人。

界面（`app/app_ui.c`，800×480，黑底浅灰字）：

```
MUSIC PLAYER
──────────────────────────────────────────────
FILE: 0001.A_New_Hobby.wav
STATE: PLAYING    00:41 / 00:37
TRACK: 1/12    FILES: 12    WAV 22050 Hz 16 bit
──────────────────────────────────────────────

KEY0: NEXT        KEY2: PREV
KEY_UP: PLAY / PAUSE
SD: 0:/MUSIC     .wav / .mp3
```

- 字体：`bsp/lcd_ascii_font.c` 里编译期点阵表（16×32 标题 / 12×24 正文 / 8×16 脚注），
  `lcd_text_draw()` 按行设光标后整行推像素。**没有 GUI 库、没有帧缓冲**。
- 增量刷新：每行保存"当前屏上文字"的缓存，只有文字变化才 `lcd_fill_rect()` + 重绘，
  所以平时每秒最多动一行，轮询 FMC 面板不会被刷屏拖慢。
- 曲名按字符串比较而不是按索引：第一首索引是 0，正好等于零初始化缓存，用索引比较会
  漏掉第一次绘制，开机曲名行就是空的。
- **只显示 ASCII**：非 ASCII 字节渲染成 `?`。FatFs 用的是共享 `ff15/ffconf.h`，其中
  `FF_USE_LFN = 0` + `FF_CODE_PAGE = 932`，即**长文件名是关的**：`f_readdir()` 只回
  8.3 短名（`A New Hobby.wav` → `ANEWHO~1.WAV`），显示层拿到的就是短名，不会再截断。
  想要长名得改共享那份 `ffconf.h`（`FF_USE_LFN = 2`）；它没有 `#ifndef` 守卫，
  工程侧 `-D` 覆盖不了，改配置只能动共享库。
  想显示中文还需要把 GBK 字库路径（`bsp/bsp_lcd_text.c` 一系）一起恢复，它已从本版本移除。
- `FILES n` 是目录里的**普通文件总数**，`TRACK i/n` 里的 n 是**可播数目**（`.wav` + `.mp3`），
  两者不等就说明有文件扩展名不支持（`.APE/.flac/.txt` 等）。
- 音量固定为默认 3/5，KEY1 不参与控制（`bsp_wm8978_volume_step()` 仍保留给以后用）。

## 7. 构建

依赖库**不拷进工程**，全部用相对路径引用（随仓库搬走照旧可用）：

```
../00-STM32F4xx_HAL_Driver             HAL Inc/ + Src/
../00-Extend_Library/dsp_lib/Include   CMSIS core（core_cm4.h、cmsis_gcc.h、cmsis_armclang.h …）
../00-Extend_Library/FreeRTOS/Source   内核 + portable/GCC/ARM_CM4F + MemMang/heap_5
../00-Extend_Library/minimp3           MP3 解码器（单头文件 + minimp3.c）
../00-Extend_Library/ff15              FatFs R0.15（连同它的 ffconf.h：LFN 关 / CP932）
```

共享 `ff15` 里**不参与编译**的两个文件：`diskio.c`（SD 传输改由
`app/fs_diskio.c` 实现）与 `disk_interface.c`（RAM/MMC 盘符示例，且它才是那个
`get_fattime()` 的提供者——本工程在 `fs_diskio.c` 里自带一份固定时间戳实现）。

```bash
# 依赖：arm-none-eabi-gcc >= 13、CMake >= 3.20、Ninja、OpenOCD、ST-Link 驱动
cmake -S . -B build     -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build

cmake -S . -B build_rel -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build_rel
```

- `-Wall -Wextra`，Debug / Release 双构**零警告**。
- `-DENABLE_PRINT_LOG=OFF` 可整体关掉 `PRINT_LOG()`（串口日志）。
- 一键脚本 `build_oneclick.bat`（configure / clean / build）。
- VSCode：`Ctrl+Shift+B` 构建，F5 选 `Debug (OpenOCD + ST-Link)`（`.vscode/launch.json`）。

当前占用（全量重编，双构零警告）：

```
Debug    FLASH: 82304 B / 1 MB (7.85%)    RAM: 69256 B / 192 KB (35.23%)
Release  FLASH: 91228 B / 1 MB (8.70%)    RAM: 69264 B / 192 KB (35.23%)
```

RAM 里 ~26 KB 是 MP3 解码器的静态状态（`s_mp3`：16 KB minimp3 scratch + 5 KB 输入窗 +
4.5 KB PCM 暂存），其余是音频任务栈（6 KB）、UI 任务栈（2 KB）与各驱动缓冲。
Flash 只用了 8% 左右：LVGL 与 TinyUSB 移除后不需要图形库与 USB 协议栈，字库只保留
编译期 ASCII 表；FatFs 改用共享 `ffconf.h`（LFN 关）后 `ffunicode.c` 的转换表被
`--gc-sections` 裁掉，又省了约 3 KB。Release 反而比 Debug 大，是 `-Os` 把
`lcd_driver_init` 的寄存器表内联所致，不是配置错。

### 7.1 MDK-ARM（Keil）

工程文件不手工维护，单一真值仍是 `CMakeLists.txt`：

```bash
python project/gen_uvision.py    # 重写 MDK-ARM/ 下的 .uvprojx / .uvoptx / .sct / startup
```

脚本先做一致性校验：`GROUPS` 里列的文件必须存在，`app/`（含 `app/ui/`，若存在）与
`bsp/` 下每个 `.c` 都必须进工程（唯一例外是 `syscalls.c`，见下表），否则直接报错退出。
**增删源文件后必须重跑一次**，否则 Keil 侧会与 GCC 侧悄悄漂移。

构建（GUI 打开 `MDK-ARM/stm32f429_music.uvprojx`，或命令行）：

```bash
"C:\Keil_v5\UV4\UV4.exe" -b MDK-ARM/stm32f429_music.uvprojx -j0 -o build.log
```

当前占用（AC6 6.14、全量重编、零错误零警告，60 个文件 / 8 个分组）：

```
Code=60072  RO-data=20992  RW-data=184  ZI-data=591864
FLASH 81280 B / 1 MB (7.8%)   RAM 67760 B / 192 KB (34.5%)   堆 512 KB 在 SDRAM
```

（ZI-data 含 SDRAM 里 512 KB 的 FreeRTOS 堆，不计入片内 RAM。）

工程里写死的 `PackID` 必须与本机安装的 DFP 一致（当前 2.14.0），否则 uVision 打开
target 就报缺失器件、`UV4 -b` 直接失败；SVD 名也随之是 `STM32F429x.svd`。

与 GCC 构建的差异（每条在脚本里都有注释）：

| 项 | GCC | MDK-ARM |
|---|---|---|
| 启动文件 | `sys_startup/gcc/startup_stm32f429xx.s` | 脚本复制 `sys_startup/arm/…`，**不改向量表** |
| 向量表指向 | `SVC_Handler` / `PendSV_Handler` / `SysTick_Handler` | 同左：`FreeRTOSConfig.h` 把 `vPortSVCHandler` 宏映射成 `SVC_Handler`，`port.o` 的强定义覆盖启动文件的 `[WEAK]` 桩 |
| 标准库 | newlib-nano + `app/syscalls.c` | MicroLIB + `project/mdk_target.c`（禁 semihosting、`fputc`→`uart_write`），`syscalls.c` 不入工程 |
| FLASH 驱动 | 只需 `hal_flash.c`（`-ffunction-sections --gc-sections` 丢掉未用函数） | 必须补 `hal_flash_ex.c`，否则 `FLASH_Erase_Sector` / `FLASH_FlushCaches` 未定义 |
| 分散加载 | `sys_startup/STM32F429IGTx_FLASH.ld` | `MDK-ARM/stm32f429_music.sct`（脚本生成，`umfTarg=0` 才不会被 uVision 自动生成的覆盖） |

`app/sdram_heap.c` 的堆段名按工具链分叉（`.freertos_heap` / `.bss.freertos_heap`），
两侧链接脚本同时兼容两个名字：

- **armclang** 只有看到 `.bss` 前缀才把段标成 ZI。否则生成 512 KB 的 PROGBITS 段，
  armlink 会给它一个 `LR_IROM1` 内的加载地址，`__main` 在 FMC 初始化之前就把它拷到
  `0xC0000000` → HardFault（`UNINIT` 只跳过 ZI 清零，拦不住 PROGBITS 拷贝）。
- **GCC** 反而不能用 `.bss` 前缀：链接脚本 `.bss` 输出段的 `*(.bss*)` 会抢先把它收走，
  实测 `region RAM overflowed by 406504 bytes`。

> 注意：`UV4.exe` 必须**前台**调用（`-b ... -o log`），后台/分离方式启动会在编译中途被
> 宿主回收，日志停在某个文件上、`.axf` 不更新——看起来像"编译卡住"。

## 8. 烧录与调试

```bash
# 命令行烧录（务必用 .elf，OpenOCD 会自己算校验）
openocd -f openocd.cfg -c "program build/stm32f429_music.elf verify" -c "reset halt" -c "shutdown"
```

**不要**用 `-c "init; reset run; shutdown"` 一次性跑完：实测这样之后 PC 可能停在
`0x1FFFxxxx`（ROM 引导区）、`USART1_CR1 = 0`，应用根本没启动。可靠做法是先
`program ... verify` + `reset halt`，再单独 `resume`。

串口：`COM12`，115200 8N1。正常启动日志：

```
=== STM32F429 music player ===
[SDRAM] init OK
[LCD ] controller ID = 0x8000
[LCD ] active GRAM window 800x480 (dir 1, MADCTL 0xA0)
[SD  ] SDIO init OK (30436 MB, block=512)
[SD  ] mounted 0:
[SD  ] card ready
[CODEC] WM8978 configured, output muted (volume 3/5)
[UI  ] text screen up (800x480)
[PLAY] 12/12 file(s) playable in 0:/MUSIC
[WAV ] 22050 Hz 1 ch 16 bit, 37 s
[SAI ] 22050 Hz / 16-bit ready (2048 items per half)
[PLAY] now playing: 0001.A_New_Hobby.wav
...
[MP3 ] 44100 Hz 2 ch 320 kbps, 277 s
[PLAY] now playing: 0002.mp3
```

正常播放期间串口是**静默**的（不逐帧打印），只在切歌 / 按键 / 出错时输出。

## 9. SD 卡目录要求

```
0:/MUSIC/*.wav              // PCM 16/24 bit，单/双声道，任意常用采样率
0:/MUSIC/*.mp3              // MPEG-1/2/2.5 Layer III，CBR/VBR 均可，ID3v2 自动跳过
```

扩展名大小写不敏感。播放列表在启动时扫描一次（最多 64 首，按名字排序）；换卡后需复位。
`FILES / TRACK` 就是「扫描到的文件数 / 其中可播数」。共享 `ffconf.h` 里 `FF_USE_LFN = 0`，
所以 `f_readdir()` 只能给出 8.3 短名（`A New Hobby.wav` 显示成 `ANEWHO~1.WAV`），
`FF_CODE_PAGE = 932` 也只在 OEM 转换时用到，中文名一律变 `?`（见第 6 节）。

## 10. 目录结构

```
app/     main.c  system clock  FreeRTOSConfig.h  UI(文字)  播放引擎  track_decoder
         WAV/MP3 解析  播放列表  FatFs 胶水  SD 挂载  日志
bsp/     SDRAM  SDIO  LCD(FMC + 文字点阵)  SAI  WM8978  IIC  KEY  LED  UART
cmake/   arm-none-eabi-gcc.cmake（工具链文件）
sys_startup/  GCC / ARM(Keil) / IAR 三套启动文件 + 链接脚本
project/  gen_uvision.py（生成 Keil 工程） mdk_target.c（MicroLIB 胶水）
MDK-ARM/  生成物：.uvprojx / .uvoptx / .sct / startup + Objects/（构建输出）
# 本目录之外（共享副本，相对路径引用）：
../00-STM32F4xx_HAL_Driver       HAL 驱动
../00-Extend_Library/dsp_lib     CMSIS core 头文件
../00-Extend_Library/FreeRTOS    FreeRTOS 内核 + 端口
../00-Extend_Library/minimp3     MP3 解码器
../00-Extend_Library/ff15        FatFs R0.15（含 ffconf.h）
```

## 11. 踩过的坑（值得记住）

1. **NT35510 是 480×800 面板**。横屏必须 `MADCTL(0x3600) = 0xA0`（MV=1 转置）
   且窗口设 800×480；若沿用 `MADCTL = 0x00` 又设 800 宽窗口，X 地址超过 479 会回卷，
   表现为「图形能显示但整体错乱」。`lcd_display_dir()` / `lcd_scan_dir()` 里按
   `dir` 做的镜像表 + bit5 交换宽高就是为此。
2. **单声道 WAV × stereo SAI = 2 倍速**。采样率对不代表速度对，帧率才是推流速率。
3. **FreeRTOS heap_5 + 外部 SDRAM** 的顺序是硬约束（见第 3 节）。
4. **`file(GLOB)` 收源文件时新增 `.c` 必须重新 `cmake -S -B` 配置**，否则链接报未定义。
5. **`MDK-ARM/` 是纯生成目录，别手工编辑**。这里曾被塞进另一套工程的 `.uvprojx`
   （含 LVGL / TinyUSB / USB MSC、`third_party/FatFs`、`heap_4.c`），文件列表指向本工程
   根本不存在的源，Keil 打开后满屏红叉。真值只有 `CMakeLists.txt` + `project/gen_uvision.py`。
5. **minimp3 的 16 KB scratch 在栈上**（上游实现），3 KB 播放栈一点 MP3 就栈溢出 HardFault；
   本工程改成 `static` 并把播放任务栈提到 6 KB。
6. **MP3 必须自己分帧**：整窗喂进 `mp3dec_decode_frame()` 时尾部截断会让它清空
   bit reservoir，后续帧静默丢失（表现为只播出约 76% 时长）。
7. **float 解码器要单独开 softfp**：`-mfloat-abi=softfp -mfpu=fpv4-sp-d16` 只加在
   `minimp3.c` 上；全工程改用 softfp 会牵动所有库的 ABI，FPU 也要靠 `vPortEnableVFP()` 打开。
8. **SDIO 传输被调试器打断会粘住 `FR_DISK_ERR`**：用 GDB 在播放中 `halt` 半途会
   让 FatFs 之后每次 `f_open()` 都返回 `rc=1`，整卷不可用直到重新挂载。
   `audio_task` 连续 3 首读失败就 `playlist_clear()` + `sd_card_invalidate()` 重挂载，
   不会再无限刷日志假装"死机"。
9. **`snprintf` 的目标缓冲区要按编译器可见的上界开**：`"FILE: %s"` 拼 96 字节的曲名时
   GCC 的 `-Wformat-truncation` 会报警（零警告是硬指标），改成 `"%.54s"` 明确截断即可。
10. **共享 FreeRTOS 树是混版的**：`tasks.c` / `port.c` 是 V10.3.1（按 `configUSE_16_BIT_TICKS`
   选 tick 宽度），而 `portable/GCC/ARM_CM4F/portmacro.h` 单独被换成了 V11 版（按
   `configTICK_TYPE_WIDTH_IN_BITS` 选）。V10.3.1 并不定义 `TICK_TYPE_WIDTH_*` 这三个常量，
   于是**所有标识符都是 0**，`#if ( 0 == 0 )` 静默命中 16 位分支：`TickType_t` 变成
   `uint16_t`、`portMAX_DELAY` 变 `0xFFFF`、tick 每 65 s 回绕，而 `tasks.c` 仍以为自己是
   32 位。唯一征兆是 `event_groups.c:58` 的 `-Woverflow`。本工程在 `FreeRTOSConfig.h`
   里同时定义 `TICK_TYPE_WIDTH_*` 与 `configTICK_TYPE_WIDTH_IN_BITS` 钉住 32 位分支。
11. **换 FatFs 版本后必须补 `get_fattime()`**：`ffconf.h` 是 `FF_FS_NORTC = 0`，
   `ff.c` 无条件引用 `GET_FATTIME()`，即便只读也会在链接期报未定义（`disk_interface.c`
   里那份没被编译）。`app/fs_diskio.c` 里自带固定时间戳实现。
12. **FatFs 配置改不动，除非动共享库**：`ff.c` 用 `#include "ffconf.h"`，GCC/ARMCLANG
   都先搜**被包含文件所在目录**，`-I` 顺序再靠前也抢不过；共享那份又没有 `#ifndef`
   守卫，`-DFF_USE_LFN=2` 只会被后面的 `#define` 盖掉。所以本工程跟着共享配置走：
   LFN 关（`FILINFO.fname` 只有 `char[13]`，`f_readdir()` 回 8.3 短名）、CP932、
   `FF_FS_NORTC 0`（见第 11 条）。要长文件名只有两条路——改
   `../00-Extend_Library/ff15/ffconf.h`（影响所有工程），或给那几个宏包上 `#ifndef`
   让工程侧能 `-D` 覆盖。曾经用 `third_party/ff15` 自带副本绕开，现已统一走共享库。
