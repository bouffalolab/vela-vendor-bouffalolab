# BL616CL 显示（LCD）与触摸适配与验证

本文说明 Bouffalo SDK 统一显示框架和触摸芯片驱动在 BL616CL openvela 上的移植：能力
范围、代码归属、DMA 与时序、Kconfig、NuttX LCD 与 touchscreen 接口语义，以及在
BL616CL-AVE-V10 上的实测和限制。板级接线与上板命令见
`boards/bl616cl/bl616cl-ave-v10/README.md` 的“屏与触摸”，测试命令见
`apps/mcu_peripheral_tests/display/README.md`，代码来源与 SDK 同步方法见
`components/display/README.md`。

## 背景

Bouffalo SDK 的 `bsp/common/display` 把显示分成四层：总线（DBI、SPI、软件 DBI type C
等）、端点（一块屏在总线上的接口、片选和时钟）、屏（DCS 命令集的通用驱动加各款屏的
初始化描述）、显示对象（GRAM 屏用 `display_draw()` 推像素）。`bsp/common/touch` 有
GT911、FT6x36 两款 I2C 触摸芯片驱动。此前 openvela 上 BL616CL 没有显示和触摸支持。

本次把框架原样带入 `components/display`，BL616CL 的总线实现放在 chips，板级代码定义
总线、屏和控制脚，上层接 NuttX 的 LCD 字符设备（`/dev/lcd0`）、可选的 framebuffer
（`/dev/fb0`）和 touchscreen（`/dev/input0`），LVGL 用这些节点运行。逻辑照 SDK，只在
openvela 结构要求的地方改动（见 `components/display/README.md` 的“与 SDK 的结构差异”）。

## 能力范围

| 能力 | 结论 | 边界 |
|---|---|---|
| DBI type B（8080 8 位） | 纳入，已实测 | AVE-V10 U10；命令和参数 CPU 写 FIFO，像素默认 DMA0；WR 时钟上限 54 MHz |
| DBI type C 3/4 线、QSPI | 纳入，只构建 | 与 type B 同一个总线实现；板上没有对应的屏 |
| SPI 显示总线（type C 4 线） | 纳入，只构建 | SPI0 或 SPI1，由显示独占；RGB565 按 16 位帧、XRGB8888 按 24 位帧发送；时钟上限 40 MHz |
| 软件 DBI type C（GPIO） | 纳入，只构建 | 3 线；有 DC 脚时 4 线；同步、慢，用于 RGB 屏的命令口或小屏 |
| 屏描述 | 24 款全部可编译链接；ST7796 320x480 已实测 | 每款一个组件选项，只编译板级选中的 |
| 像素格式 | RGB565 已实测；RGB888、XRGB8888 只构建 | 由总线和屏共同决定 |
| `/dev/lcd0` | 纳入，已实测 | `PUTAREA`、`PUTRUN`、视频/plane/对齐查询、背光；读回不支持 |
| `/dev/fb0` | 选项；AVE-V10 `lvgl` 配置用双缓冲 | 二选一：NuttX `lcd_framebuffer` 前端（单缓冲，`FBIO_UPDATE` 时同步刷到屏）；`nuttx/display_fbdev.c`（双缓冲，芯片选项 `BL616CL_DISPLAY_FB`，目前只实现 GRAM 屏，`FBIOPAN_DISPLAY` 后异步发送） |
| 旋转 | 纳入 | 0/90/180/270，由框架按屏的 MADCTL 实现；实测只用了 0 |
| GT911 触摸 | 纳入，已实测 | 轮询，芯片原始坐标；`/dev/input0` 默认单点，可选多点（最多 5 点） |
| FT6x36 触摸 | 纳入，只构建 | 同上，多点最多 2 点 |
| TE 同步、读屏 ID | 不支持 | AVE-V10 没有引出 TE、RD |
| 硬件 DPI/RGB 视频输出 | 不支持 | BL616CL 没有 DPU；框架的 scanout 核心只为编译需要带入，video 屏接 `/dev/fb0` 的要求见“新芯片接 video 屏” |

## 代码归属与调用链

```text
应用 / LVGL
  │ open/ioctl /dev/lcd0                    │ read /dev/input0
  ▼                                          ▼
NuttX lcd_dev.c（可选 lcd_framebuffer.c）    NuttX touchscreen upper half
  │ struct lcd_dev_s                         │ touch_event()
  ▼                                          ▼
components/display/nuttx/display_lcddev.c    components/display/touch/touch_poll.c
  │ display_draw()                           │ LPWORK 定时读
  ▼                                          ▼
components/display（SDK 原样：display、      touch_gt911.c / touch_ft6x36.c
  bus core、DCS 屏驱动、屏描述）               │ I2C_TRANSFER()
  │ display_bus_ops_t                        ▼
  ▼                                        NuttX I2C（bl616cl_i2c.c）
chips/bl616cl：bl616cl_dbi.c、
  bl616cl_display_spi.c、soft_dbi_c（SDK 文件）、
  bl616cl_display.c（GPIO）
  │ LHAL bflb_dbi/bflb_spi、NuttX DMA API
  ▼
DBI0 / SPI0/1 / GPIO，DMA0
```

双缓冲的 `/dev/fb0` 不经过 `lcd_dev.c`：NuttX `fb.c` 调 `components/display/nuttx/display_fbdev.c`，
它用 `display_draw_async()` 发帧，其余路径相同。

板级代码（`boards/bl616cl/bl616cl-ave-v10/src/bl616cl_ave_v10_display.c`、
`_touch.c`）静态定义总线、端点和屏，实现 `board_lcd_initialize()`、
`board_lcd_getdev()`（双缓冲 fb 另实现 `up_fbinitialize()`、`up_fbgetvplane()`），在板级
初始化里注册 `/dev/lcd0`、`/dev/fb0` 和 `/dev/input0`。

用到 LHAL 的代码都在 chips，先包含 `bl616cl_lhal.h`：LHAL 头文件会引入工具链 newlib 的
`errno` 定义，与 NuttX 不同的值（例如 `ENOTSUP`、`ETIMEDOUT`）会在同一个编译单元里
静默覆盖 NuttX 的值。软件 DBI type C 是 SDK 文件，不改，由 chips 的 CMake 强制预包含
`bl616cl_lhal.h` 后编进 arch。

## DMA 与时序

**通道**：DBI 和 SPI 显示总线各用一个固定的 DMA0 通道，在 `DMA0 channel assignment`
里分配（默认 DBI TX CH2、Display SPI TX CH3），总线初始化时取得后一直持有，重复分配
编译失败（见 [bl616cl-dma.md](bl616cl-dma.md) 的“通道分配”）。SDK 用 `dma_mgr` 动态
分配，openvela 不做动态分配。

**单次刷新的长度**：一次 `display_draw()` 由一个 DMA 传输发出，超过 4095 个单位时由
DMA 适配层拆成每段 4064 个单位、用 LLI 节点串起来。`BL616CL_DBI_DMA_LLI_COUNT`（默认 40）
决定一次刷新最多多少字节：DBI 每节点 16256 字节，40 个节点 650240 字节，够两帧 320x480
RGB565；SPI 按 16 位单位计，每节点 8128 字节。LLI 节点来自 DMA0 的共享池
`BL616CL_DMA0_LLI_NODES`：传输开始时取、结束时还，所有 DMA0 用户共用。一次刷新用
“节点数减一”个，320x480 RGB565 整帧在 DBI 上用 18 个，到上限 40 时用 39 个；池子小于
39 时编译失败。默认值按同时进行的传输合计：只开 DBI 或 SPI 显示 DMA 时 56（一路显示
刷新到上限，加 16 个给其它用户），两路都开时 96，保证两路同时刷到上限也够。改小池子或
调大每次刷新节点数时按同样的合计核算，不够时这次 `DMA_START()` 失败、刷新返回错误。
超过单次上限的刷新由 `display_lcddev.c` 按行拆小，应用不用关心。

**burst**：按所选 DMA0 通道的 FIFO 大小选，与 SDK 相同。CH0、CH1 的通道 FIFO 为 64 字节，
CH2、CH3 为 32 字节，DBI 在这四个通道用 INCR8（8 个 32 位字，32 字节）、FIFO 门限 7；
CH4–CH7 只有 16 字节，DBI 用 INCR4、门限 3。SPI 用 INCR4、FIFO 门限 7。burst 经
`dma_config_s.option` 传给 DMA 适配层，其它 DMA 用户不受影响。AVE-V10 整屏绘制测试没有测出
通道之间的差异：DBI 用 CH0、CH2（INCR8）和 CH4（INCR4），WR 时钟 27 MHz 时都是 80 fps，
53 MHz 时都是 149 fps（只算画图）。53 MHz 超出屏的规格，只用于测总线吞吐，不是验证过的屏
工作频率。

**完成**：DBI 在 TC 中断里断开 DMA 请求、清并屏蔽 TC、停通道，通知框架；SPI 在 DMA
完成回调里等 SPI 空闲后断开 DMA 请求、清 RX FIFO、恢复 8 位帧，通知框架。框架发 DMA
前清 cache（端点 `dcache_dis` 为 0 时），同步刷新等完成信号量。

**出错与超时**：照 SDK，同步刷新一直等完成，不设超时；某次传输出错时框架忘掉当前
端点，下一次传输重新配置控制器。DBI 等不到 TC（例如 DMA 出错）会一直阻塞，与 SDK
相同。SPI 的完成来自 NuttX DMA 回调，DMA 出错时回调带错误码并结束这次传输；和 SDK
一样，只有异步刷新的回调拿得到这个错误，同步刷新（`/dev/lcd0` 走的路径）仍返回 0。

**命令与参数**：DBI 命令和最多 255 字节参数由 CPU 写 FIFO；SPI 命令和参数轮询发送。
关掉 `BL616CL_DBI_DMA` 时像素也由 CPU 写 FIFO（SDK 无 DMA 时的路径，用于点屏调试）。

## Kconfig 与裁剪

| 选项 | 默认 | 作用 |
|---|---|---|
| `BL616CL_DISPLAY` | n | 显示框架（select `BL_COMPONENT_DISPLAY`），编译 chips 的显示 GPIO |
| `BL616CL_DBI` | y | DBI 控制器总线 |
| `BL616CL_DBI_CLK_MODE` | 1 | type C、QSPI 的时钟极性和相位（SDK 默认值） |
| `BL616CL_DBI_DMA` | y | 像素经 DMA0（依赖 `BL616CL_DMA0`） |
| `BL616CL_DBI_DMA_LLI_COUNT` | 40 | 一次刷新最多的 LLI 节点数 |
| `BL616CL_DISPLAY_SPI` | n | SPI 显示总线；控制器在 SPI0/SPI1 里选，所选控制器不能同时打开 `BL616CL_SPI0/1` |
| `BL616CL_DISPLAY_SPI_MODE` | 0 | SPI 模式 |
| `BL616CL_DISPLAY_SPI_DMA` | y | 像素经 DMA0 |
| `BL616CL_DISPLAY_SPI_DMA_LLI_COUNT` | 40 | 同上 |
| `BL616CL_DISPLAY_SOFT_DBI_C` | n | 软件 DBI type C 总线 |
| `BL616CL_DBI_TX_DMA_CHANNEL`、`BL616CL_DISPLAY_SPI_TX_DMA_CHANNEL` | 2、3 | 在 `DMA0 channel assignment` 里 |
| `BL616CL_DISPLAY_FB` | n | 双缓冲 `/dev/fb0`（select `BL_COMPONENT_DISPLAY_FBDEV`；依赖 `VIDEO_FB`、不选 `LCD_FRAMEBUFFER`、像素经 DMA） |
| `BL616CL_DISPLAY_FB_DIRTY` | n | GRAM 屏只发 `FBIO_UPDATE` 报过的行（select `FB_UPDATE`） |
| `BL616CL_TOUCH` | n | 触摸芯片驱动（select `BL_COMPONENT_TOUCH`、`INPUT_TOUCHSCREEN`、`SCHED_LPWORK`） |
| `BL_COMPONENT_DISPLAY_FBDEV` | — | 无菜单，由 `BL616CL_DISPLAY_FB` select，编译 `nuttx/display_fbdev.c` |
| `BL_COMPONENT_DISPLAY_PANEL_<IC>` | — | 无菜单，由板级屏模组选项 select，只编译选中的屏 |
| `BL_COMPONENT_TOUCH_GT911/FT6X36` | — | 无菜单，由板级触摸芯片选项 select |

AVE-V10 的板级选项（`BL616CL_AVE_V10_DISPLAY`、屏模组、WR 时钟、旋转、
`BL616CL_AVE_V10_TOUCH`、触摸芯片、轮询周期、多点）见板级 README。上层选项：`LCD_DEV` 注册
`/dev/lcd0`；`VIDEO_FB` 加 `LCD_FRAMEBUFFER` 注册 `/dev/fb0`。不选 `LCD_FRAMEBUFFER` 时可以
打开 `BL616CL_DISPLAY_FB`，板级用 `display_fbdev.c` 注册双缓冲的 `/dev/fb0`；子项
`BL616CL_DISPLAY_FB_DIRTY` 只发更新过的行。`VIDEO_FB` 在 `DRIVERS_VIDEO` 菜单下，两项都要
打开。fb 前端与板无关，组件符号不带菜单，所以开关放在芯片的显示菜单里，板级只负责注册。
AVE-V10 的 `lvgl` 配置打开了 `BL616CL_DISPLAY_FB`（发整帧），`/dev/lcd0` 仍然注册，但
LVGL 只经 `/dev/fb0` 写屏。

关闭 `BL616CL_DISPLAY`、`BL616CL_TOUCH` 时，组件、chips 显示代码、板级显示与触摸代码
都不编译，不开 DBI 时钟、不占 DMA 通道、不注册设备节点。`bl_lhal` 库里原有的
`bflb_dbi.o` 不链接进最终镜像。

## NuttX 接口语义

**`/dev/lcd0`**（`nuttx/display_lcddev.c`）：

- `PUTAREA`：行连续（stride 等于行宽字节数）且缓冲按总线要求对齐（DBI、SPI 为 4 字节）
  时，缓冲直接交给框架发 DMA，PSRAM、SRAM 都可以；超过一次刷新上限时按行拆分，每段
  起点保持对齐。stride 不连续、缓冲未对齐或奇数宽度导致段起点不对齐时，逐行拷到约
  4 KiB 的暂存缓冲再发。
- `PUTRUN` 等同于一行的 `PUTAREA`。
- `GETRUN`、`GETAREA` 返回 `-ENOTSUP`：GRAM 屏不读回。
- `GETVIDEOINFO`、`GETPLANEINFO`：分辨率为旋转后的；RGB565 报 `FB_FMT_RGB16_565`、
  16 bpp，RGB888 报 `FB_FMT_RGB24`，XRGB8888 报 `FB_FMT_RGB32`。
- `GETAREAALIGN`：屏要求的行列对齐和缓冲对齐；ST7796 行列为 1，缓冲 4 字节。
- `SETPOWER`：按 `LCD_MAXPOWER` 比例设背光，板级没有背光控制脚时返回 `-ENOTSUP`
  （AVE-V10 即如此）。`SETCONTRAST` 返回 `-ENOTSUP`。

**`/dev/fb0`，双缓冲**（`nuttx/display_fbdev.c`，目前只实现 GRAM 屏）：

- 两个整帧缓冲连续放在堆里（320x480 RGB565 共 600 KiB，AVE-V10 上在 PSRAM）。
  `GETPLANEINFO` 报 `yres_virtual = 2 × yres`，LVGL 的 fbdev 后端据此进入 DIRECT 双缓冲。
  RGB565、RGB888、XRGB8888 报 `FB_FMT_RGB16_565`、`FB_FMT_RGB24`、`FB_FMT_RGB32`。
- `FBIOPAN_DISPLAY`：先等上一帧发完，再用 `display_draw_async()` 开始发送 `yoffset` 指向的
  缓冲，不等本帧发完就返回，应用接着画另一个缓冲。上一帧的 pan 队列项在这时移除：上半部在
  `pandisplay()` 返回后才把本帧入队（被拒绝的 pan 也入队），很短的传输可能在入队前就结束。
- 使用约定：只有一个写者，一次提交一帧；只发脏行时按“`FBIO_UPDATE` → `FBIOPAN_DISPLAY`”
  的顺序，发整帧时只需 `FBIOPAN_DISPLAY`。这样
  队列最多只有最近一次 pan，`poll` 总是可写；可写不表示哪一页已经发完，节流靠下一次 pan
  里的等待。多个线程同时 pan 时不保证这一点。
- `FBIOPAN_DISPLAY` 返回 0 只表示 pan 已入队，不表示已经送到屏上。传输启动失败、完成时报错，
  或 `yoffset` 不合法时，驱动用 `gerr` 记一条（要打开 `DEBUG_GRAPHICS_ERROR` 才打印），之后的
  pan 发整帧，直到有一整帧发完，再恢复只发脏行，避免屏上留下没发出去的旧行。
- 不 pan，屏就不更新：只写缓冲、只调 `FBIO_UPDATE` 的程序（如 NuttX `fb` 示例）要用
  `lcd_framebuffer`。
- 打开 `_DIRTY` 时，`FBIO_UPDATE` 只记下区域，下一次 pan 发这些行（整行宽，像素在缓冲里
  连续）；没有记录时发整帧。其余行保留在屏的 GRAM 里。不开 `_DIRTY` 时每次 pan 都发整帧，
  别的选项打开 `FB_UPDATE` 也不改变这一点。
- 屏所在的总线必须用 DMA 发像素，否则 pan 要等自己的传输做完：初始化时按屏实际所在的总线检查，
  不满足就不注册 `/dev/fb0`。`BL616CL_DISPLAY_FB` 在 Kconfig 里只要求至少一条显示总线开了 DMA
  （`BL616CL_DBI_DMA` 或 `BL616CL_DISPLAY_SPI_DMA`）。
- 一帧必须一次发完：不超过 `BL616CL_DBI_DMA_LLI_COUNT` 决定的单次上限，行字节数是 4 的
  倍数；否则初始化失败，不注册 `/dev/fb0`。
- 传输一直不结束时 pan 一直等，与同步刷新一样不设超时。
- video 屏的路径还没有实现，遇到 video 屏初始化报错，不注册 `/dev/fb0`；接入要求见“新芯片接
  video 屏”。

**`/dev/input0`**（`touch/touch_poll.c`）：LPWORK 每个周期读一次芯片，默认取一个点
（`TSIOC_GETMAXPOINTS` 为 1）；新接触报 `TOUCH_DOWN`，位置变化报 `TOUCH_MOVE`，接触消失报
`TOUCH_UP`，位置不变不报。坐标是芯片原始坐标，不随屏的旋转变换（与 SDK 相同）。芯片读写照 SDK：GT911 不改写配置，
读状态寄存器后读点、清状态；FT6x36 读 `TD_STATUS` 和最多两个点。I2C 用 100 kHz（SDK
为 200 kHz，BL616CL I2C 驱动只支持 100、400 kHz）。GT911 探测时读 Product ID 的传输失败会
等 10 ms 再读一次（SDK 只读一次）：芯片不随 MCU 复位，偶尔第一次传输不应答、下一次正常；
读到的 ID 不对不重读。开机时 SDA 被拉低的情况由 I2C 驱动先恢复总线（见 `bl616cl-i2c.md`）。

**多点**（板级选项，AVE-V10 为 `BL616CL_AVE_V10_TOUCH_MULTI`，默认关）：仍是 `/dev/input0`，
改为读芯片报的全部触点（GT911 最多 5 个，FT6x36 最多 2 个），按芯片给的触点 ID（GT911 track
ID、FT6x36 touch ID）与上一次的触点对应。做法与 openvela 的 `drivers/input/goldfish_events.c`
相同：一个节点，样本固定长度。

- `TSIOC_GETMAXPOINTS` 返回芯片的最大点数。每个样本都是 `SIZEOF_TOUCH_SAMPLE_S(最大点数)` 字节，
  `npoints` 固定为最大点数，没用到的槽 `flags` 为 0。NuttX 上半部按写入长度存、按读取长度取，
  缓冲积压或溢出时按字节丢，样本长短不一就会读错位，所以不按实际点数写。
- 一个样本先按芯片给的顺序放当前全部触点（新 ID 报 `TOUCH_DOWN`，已有的报 `TOUCH_MOVE`），
  再放本次消失的触点（`TOUCH_UP`，坐标为最后位置）；触点和位置都没变时不发。消失的和当前的
  合起来超过最大点数时拆成两个样本：先发留下的和消失的，再发当前全部。
- 读的一方先查 `TSIOC_GETMAXPOINTS`，再按 `SIZEOF_TOUCH_SAMPLE_S(最大点数)` 读；只要一个点时取
  `point[0]`，它是芯片列出的第一个触点。例外是拆成两个样本时，第一个样本里只有留下的和消失的
  触点，`point[0]` 可能是 `TOUCH_UP`，新触点在第二个样本里。`mcu_display_test`、NuttX `getevent`
  按最大点数读，开不开多点都能读。按 `sizeof(struct touch_sample_s)` 读的程序（如 apps 的
  `examples/touchscreen`）在打开多点后会把一个样本切成几段读，不能用。

## 新芯片接 video 屏

`display_fbdev.c` 目前只实现了 GRAM 屏的路径。video 屏的路径等有 scanout 的芯片接屏时按本节
补上，在那之前遇到 video 屏（`DISPLAY_FB`）初始化报错，不注册 `/dev/fb0`。GRAM 屏的做法对 video 屏不成立：video 屏的旧页要等 scanout 换到新页（RETIRED）
后才能重写，而 NuttX `fb.c` 丢弃 `pandisplay()` 的返回值，LVGL 的 fbdev 后端 pan 之后不管
成败都换到另一页去画，所以 pan 返回错误挡不住写入。

有 scanout（DPU、DPI/RGB、MIPI DSI 视频模式等）的芯片接 video 屏时，scanout 核心和
`panel/video_*` 屏描述已经在 `components/display` 里，还要做：

1. chips：实现 scanout 后端 `display_scanout_ops_t`（`scanout/display_scanout_driver.h`）的
   `init`、`config`、`flip`、`deinit`；`init` 里填 caps：`DISPLAY_SCANOUT_CAP_FLIP`、支持的格式、
   `addr_align`、`size_align`。帧边界中断里调用 `display_scanout_on_event()`：新帧生效报 FIRST
   或 RETIRED，屏幕层关闭后报 LAST，没有完成操作的边界报 VSYNC。换页只在帧边界生效，一次只
   接受一个未完成的操作（否则 `-EBUSY`）。
2. chips：帧缓冲在堆里分配，所在内存要能被 scanout 读到，带宽要够持续扫描（缓冲在 PSRAM 时按
   分辨率、帧率和 CPU 渲染同时访问核算）。后端自己清 cache 时设 `dcache_dis`。
3. `nuttx/display_fbdev.c` 加 video 路径，要满足：
   - 一页在 scanout 确认释放（换页后的 RETIRED、关屏后的 LAST）之前，写者不能再写它，只靠
     pan 的返回值做不到。可选做法：pan 一直等到确认才返回（确认丢失时写者永久阻塞）；或者在
     释放前让 pan 队列保持满、`poll` 不报可写（LVGL 的 fbdev 后端没有 POLLOUT 就跳过这次刷新，
     确认迟到时自动恢复）。后一种只约束检查 POLLOUT 的写者，不检查就写缓冲的程序挡不住。
   - 确认迟到和确认丢失分开处理：迟到的确认只算到它对应的操作上；丢失后也不能让写者写正在
     扫描的页。
   - pan 和 `FBIOSET_POWER` 可能来自不同任务：提交、等待和状态更新在任务侧串行，中断只通知。
     分开记录已请求和已确认的页与电源状态；对已经停扫的层关屏不会收到 LAST，按成功处理。
   - ARGB8888 报 `FB_FMT_RGBA32`；缓冲按 scanout 的 `addr_align`、`size_align` 分配。
4. chips Kconfig：仿照 `BL616CL_DISPLAY_FB` 加本芯片的 `<CHIP>_DISPLAY_FB`，依赖
   `VIDEO_FB && !LCD_FRAMEBUFFER`，select `BL_COMPONENT_DISPLAY_FBDEV`。video 屏不需要“像素经
   DMA”的检查和 `_DIRTY`。
5. 板级：用 `DISPLAY_FB(&panel, &scanout)` 定义显示，`up_fbinitialize()` 里调用
   `display_fbdev_initialize(&display, false)`，`up_fbgetvplane()` 返回它，写法参考 AVE-V10 的
   `bl616cl_ave_v10_display.c`。
6. 实物验收：
   - 页时间线：在 pan 进入、换页确认、写者开始写某页处打点，写之前该页已释放，提前复用 0 次；
     第一帧以 FIRST 作为上屏确认，普通 VSYNC 不归还任何页。
   - 换页被拒绝、RETIRED 迟到、RETIRED 丢失：写者都不写正在扫描的页，之后恢复或明确停住。
   - 关屏后 LAST 迟到：之后再关屏、再开屏都正常。
   - pan 与关屏在两个任务里重叠：两者都完成，不白等超时。
   - LVGL 不重启板子退出再启动：fbdev 后端退出时只解映射、关 fd，不等 LAST，要说明旧页何时
     停扫、交还；重新启动后第一次写某页之前，该页已经释放。
   - LVGL widgets、benchmark 跑完，monkey 长跑不复位、堆不增长，人工确认画面。

## LVGL 版本

开发清单里 `apps/graphics/lvgl/lvgl` 跟 `bouffalolab/vela-lvgl` 的 `trunk`：官方 LVGL v9.6.0
（`80ca777e37`）加下面的补丁，每个补丁一个提交。此前跟 openvela 的 LVGL 9.1 fork。

| 补丁 | 来源 | 什么时候去掉 |
|---|---|---|
| `lv_nuttx_image_cache.c` 包含 `<unistd.h>`（用到 `gettid()`），否则链接失败 | openvela LVGL fork `e03ed8aa19` | 官方 `fb226c6b3d` 是同一修复，换到含它的 tag 时去掉 |
| memdump 不再用 `MM_BACKTRACE_SEQNO` 宏和多余的初始化值，去掉 3 个 warning | openvela LVGL fork `14f19f7708` | 官方改掉之后 |
| NuttX 触摸按整样本读：打开设备时查 `TSIOC_GETMAXPOINTS`，每次读 `SIZEOF_TOUCH_SAMPLE_S(最大点数)`，取第一个点；官方按一个点的长度读，遇到多点设备会把样本切开 | 本 SDK，照 openvela LVGL fork 的读法 | 官方改掉之后 |
| NuttX 触摸读多点，见下 | 本 SDK | — |
| 旋转识别的阈值默认值：识别器自己分配配置时没有设 `rotation_angle_rad_threshold`（为 0），双指一抖就判成旋转，捏合和双指滑动被它挤掉；改为设成 `LV_INDEV_DEF_GESTURE_ROTATION_THRESHOLD`（默认 200 mrad），和捏合识别器的做法一样 | 本 SDK | 官方修复之后（截至 2026-12-03 官方 master 未改） |
| libuv 刷新请求不丢：fb 可写回调原来在刷新结束后才清 `polling`，刷新进行中产生的请求（如 `REFR_READY` 回调里改控件）被丢掉，要等下一个无关的请求；改为刷新前清，请求如果在区域画完之前产生（布局更新）且已无待画区域，就不再多刷一次 | 本 SDK（openvela fork 相同） | 官方修复之后 |
| 事件模式下多点触摸不预读：libuv 只在 fd 可读时读，`continue_reading` 不起作用，预读进驱动内存的最后一个样本（如捏合的抬手）要等下一次触摸；事件模式下每次只读一个样本，fd 里还有数据时 poll 会再触发 | 本 SDK | 官方修复之后 |
| `LV_USE_NUTTX_LIBUV` 只在打开 `LIBUV` 时可选（写成 prompt 条件：写成 `depends on` 生成的 `lv_conf_internal.h` 会 `#error`） | openvela fork `a8ef751dab` | 官方加上之后 |
| libuv vsync 备份定时器：有 vsync 订阅者而 fb 不报 vsync 时，每 `LV_NUTTX_VSYNC_TIMER_PERIOD`（默认 33 ms）发一次；真 vsync 到来时重置计时（fork 不重置，两者会在同一周期都发） | openvela fork `12c005c923`，改了重置 | — |
| libuv 读 uinput（`/dev/utouch`，monkey 用）和鼠标；官方开 libuv 再开 `UINPUT_TOUCH` 编不过 | openvela fork `a3efb1d7fc`、`86339ebb73` | — |
| argparse（cofyc/argparse，MIT）、profiler 清缓冲、重绘区域高亮的运行时开关、remote_ctrl（不含 `perf` 子命令）、libuv 控制管道：`lvctl` 用 | openvela fork（作者与来源 SHA 见各提交） | — |

apps 里对应改了两处：`graphics/lvgl/CMakeLists.txt` 只在 LVGL 树里有 `tests/cmake_nuttx` 时才加
（官方树没有这个目录，Makefile 原本就是 `-include`）；`lvgldemo gestures` 运行 LVGL 的双指手势示例
`lv_example_gestures()`（要打开 `LV_BUILD_EXAMPLES` 和 `LV_USE_GESTURE_RECOGNITION`）。另外
`LV_ASSERT_HANDLER_INCLUDE` 为空或未设时不再加 `ASSERT(0)`（CMake 原来把未定义的变量名当字符串比较，
和 Makefile 不一致）。lvgldemo 的 libuv 分支和 `graphics/lvctl` 不用改。

**多点触摸**（`src/drivers/nuttx/lv_nuttx_touchscreen.c`，在 `LV_USE_GESTURE_RECOGNITION` 下）：
最大点数大于 1 时，每次读一个整样本，字节数或 `npoints` 不对就丢掉这次读；带
`TOUCH_ID_VALID` 和 `TOUCH_POS_VALID` 的点交给 LVGL 的手势识别（捏合、旋转、双指滑动）。手势识别
只跟踪前两个手指，第三个起忽略。只有一个手指时指针跟着它走，与单点设备相同。第二根手指按下后，
到所有手指抬起为止，LVGL 看不到按压：第一根手指按下的控件收到 `PRESS_LOST`（与手指滑出控件时
相同，滑块停止拖动），不发 `RELEASED`、`CLICKED`，所以不会点击或切换控件；手势事件由驱动通过输入
设备的事件回调转发给它，它被删除后不再转发。设备要在每个样本里列出全部当前触点（`touch_poll.c`
如此）：上一样本还按着、这一样本里没有的触点，说明它的 `TOUCH_UP` 随设备缓冲丢掉的样本没了（读得
太慢），驱动按抬起处理，识别器不会卡住；按着的触点全部换成新 ID 时，先结束旧手势，再按新手指找
控件：读到了旧手指的抬起就照常抬起；抬起随丢掉的样本没了时，旧手指按着的控件按 `PRESS_LOST` 放开，
不算点击。这部分不改 LVGL 核心。不开手势识别或最大点数为 1 时走单点路径（按整样本读、取第一个点）。

**AVE-V10 `lvgl` 配置**：

- LVGL 读 `/dev/input0`，打开板级 `BL616CL_AVE_V10_TOUCH_MULTI`，报全部触点。
- LPWORK 优先级 150、lvgldemo 100：GT911 轮询在 LPWORK 里，渲染时不用等 lvgldemo 让出 CPU（见
  “实板验证”的“触摸读点”）。
- 用 libuv 事件模式（`LIBUV`、`LV_USE_NUTTX_LIBUV`、`PIPES`、`TLS_TASK_NELEM=1`），见下。
- 只开板级多点、不开 `LV_USE_GESTURE_RECOGNITION` 时，LVGL 按整样本读、只用第一个点，单指照常，
  没有双指手势；只开手势识别时驱动查到最大点数为 1，走单点路径，手势不可用。
- 打开 `LV_USE_GESTURE_RECOGNITION`（会 select `LV_USE_FLOAT`）和 `LV_BUILD_EXAMPLES`；链接时
  只留下用到的示例。
- 关掉 9.6 默认打开的 `LV_USE_CHECK_ARG`（公共 API 参数检查）和用不到的颜色格式
  （RGB565_SWAPPED、I1、ARGB8888_PREMULTIPLIED、AL88、L8）。不再打开 FreeType：9.6 的 benchmark
  没有 FreeType 场景。benchmark 自己 select 它要的 Montserrat 20、26 号字体。
- 打开 `LV_USE_ASSERT_NULL`、`LV_USE_ASSERT_MALLOC`，断言失败走 NuttX `ASSERT`：apps 在
  `LV_ASSERT_HANDLER_INCLUDE` 非空时把 `LV_ASSERT_HANDLER` 定义为 `ASSERT(0);`，9.6 把这个选项的
  默认值改成了空串，所以配置里设为 `"assert.h"`（openvela fork 的默认值），并打开
  `LV_DISABLE_ASSERT_HANDLER_INCLUDE_WARNING` 关掉 9.6 对这个旧选项的弃用提示。

**升级 LVGL**：把 BL 补丁 rebase 到新的官方 tag，去掉官方已经带上的；用新 Kconfig 重新
`vela savedefconfig`，核对 `.config`（9.6 的 savedefconfig 会去掉被 benchmark select 的字体、sysmon
等，属正常）；检查新增的弃用提示；AVE `lvgl` 构建 0 warning，跑 benchmark、widgets、monkey 和
双指手势。

**回退到 openvela LVGL 9.1 fork**：先回退 vendor 里 AVE `lvgl` defconfig 的修改（选项是按 9.6
设的，例如 9.1 benchmark 的 Span text 场景要 FreeType；9.1 fork 的触摸驱动本来就按
`TSIOC_GETMAXPOINTS` 整样本读，板级多点开着也能读），再把开发清单这个 project 改回
`apps_graphics_lvgl`。清单里同一路径换了 name，已有工作区直接 `repo sync` 会在这个 project
上失败，要 `repo sync --force-sync apps/graphics/lvgl/lvgl`；它会删掉并重建该目录，本地分支和
未提交的修改会丢，先备份（例如 `git bundle`）。

**libuv 事件模式**：lvgldemo 在 libuv 循环里跑 LVGL。刷新定时器被删掉，只有出现刷新请求时才等
fb 可写再刷新，画面和对象都不变时不刷新；触摸 fd 可读时才读，按住期间 LVGL 仍按
`LV_DEF_REFR_PERIOD` 读（长按计时要用，9.6 的行为）。刷新请求来自失效区，也来自布局变化：label
改文本这类布局变化即使对象不可见也发请求，这时刷新是空的，而且每个请求各刷一次，不像定时器模式
每 20 ms 合并一次（数据见实板验证）。GT911 仍由 `touch_poll` 在 LPWORK 上每 20 ms
读，所以 LPWORK 优先级在两种模式下都起作用。

- 打开：`LIBUV`、`LV_USE_NUTTX_LIBUV`、`PIPES`（uv loop 初始化要建 pipe）、`TLS_TASK_NELEM=1`（flat
  build 下 libuv 要求不为 0）。和定时器模式相比，AVE `lvgl` 的 `nuttx.bin` 910224 → 940816 字节
  （+30592，`.text` +24572、`.rodata` +6016）；静态 RAM（`.data` + `.bss`）+128 字节；堆在 widgets 页
  716592 → 721588 字节、benchmark 结束后 679956 → 684972 字节，都多约 5 KB；lvgldemo 栈峰值
  5.8 → 6.6 KB，栈大小不用改。
- 回到定时器模式：从 `lvgl` 的 defconfig 去掉这四项，`vela clean` 后重建。
- `lvctl`（remote_ctrl 的命令行客户端）只用于诊断：另开 `LV_USE_ARGPARSE`、`LV_USE_REMOTE_CTRL`、
  `GRAPHICS_LVCTL`、`LV_USE_LOG`（命令结果打在 LVGL 日志里）、`NET`、`NET_LOCAL`（本地 socket
  `LV_NUTTX_CONTROL_PIPE_NAME`，默认 `/tmp/lvgl-control`）和 `NETDEV_LATEINIT`（开 `NET` 后 NuttX
  开机会调芯片层的 `riscv_netinitialize()`，BL616CL 没有，网卡由 bringup 自己注册）；存截图另开
  `LV_USE_SNAPSHOT`、`FS_TMPFS`。这样 `nuttx.bin` 约 1084 KB（不开 `LV_USE_LOG` 约 1026 KB）。9.6 的状态、事件码等数值和 fork 9.1
  不同，脚本里写死的数字要按 9.6 改。
- `snapshot save`、`obj --snapshot-path` 写文件要有 LVGL 文件系统驱动，例如 `LV_USE_FS_POSIX` 加
  `LV_FS_POSIX_LETTER=65`；再设 `LV_FS_DEFAULT_DRIVER_LETTER=65`，路径就可以不带 `A:`。`profiler`
  子命令要 `LV_USE_PROFILER_BUILTIN`，`LV_PROFILER_INCLUDE` 用默认值即可。开机就记录会在缓冲满时自动刷出、
  刷屏，关掉 `LV_PROFILER_BUILTIN_DEFAULT_ENABLE`，用 `lvctl profiler --enable 1` 再开。`obj` 的长
  命令超过 NSH 默认的 80 字符、7 个参数，诊断配置里调大 `NSH_LINELEN`、`NSH_MAXARGUMENTS`。
- 对外清单还跟 openvela LVGL fork，AVE `lvgl` 配置要用开发清单。

## 实板验证

环境：BL616CL-AVE-V10，U10 接随附的 ST7796 320x480 屏（RGB565）与 GT911 触摸，WR 时钟
约 26.7 MHz。除“LVGL 9.6”一段外，本节 LVGL 的数据都是 openvela LVGL 9.1 fork 时期测的。

**画图与帧率**（`nsh-peripherals`，`mcu_display_test`）：

| 项目 | 像素经 DMA0 | CPU 写 FIFO |
|---|---|---|
| `info`、`bars`、`area` | PASS | PASS |
| 整屏一次刷新（缓冲在 PSRAM），只算画图 | 81 fps（约 12.2 ms，理论 11.5 ms） | 约 11 fps（含填缓冲） |
| 每次 40 行（缓冲在 SRAM），只算画图 | 57 fps | 约 21 fps（含填缓冲） |
| 每次 1 行 | 3 fps（每次约 0.56 ms） | — |
| 同时放音（`mcu_i2s_test tone`） | 整屏 77 fps、40 行 47 fps，I2S PASS | — |

`nsh-peripherals` 带 KASAN 等诊断项，CPU 侧的数字偏慢。

**触摸**：GT911 读到 Product ID `0x00313139`、固件 `0x1060`、分辨率 320x480；`idle`
空闲 10 s 与 20 s 都没有事件。

**画面与触摸的人工确认**（人在板旁看屏、按屏）：色条顺序、四角方块和 `area` 各块的
位置、颜色都正确，模组复位后和 CPU 写 FIFO 时画面相同。`fill` 整屏红绿蓝快速轮换时，
屏幕中部能看到横向撕裂（没有 TE，见“限制”）。`touch` 两轮共 10 次点按，抬手位置离
十字中心 5–14 像素（约 0.15 mm/像素），方向和四角映射正确；两次拖动各有 18、13 个
MOVE，横坐标连续增大。LVGL 演示可以正常操作，但跟手一般：帧率不高，拖动后松手，惯性
滚动会先顿一下再继续滑行。

**LVGL**（LVGL 9 widgets 演示，`LV_USE_NUTTX_LCD` 经 `/dev/lcd0`，`/dev/input0` 触摸，
monkey 经 `/dev/utouch` 注入点击、长按和拖动）：

| 配置 | 结果 |
|---|---|
| `nsh-peripherals` + LVGL + monkey（`-t 0x11 -s 320x480 --running-minutes 30`） | 30 分钟跑完，时间戳 0→1817 s 连续（没有复位），无错误日志；堆从 421308 到 422196 字节（峰值 425432），没有持续增长；结束后 sysmon 仍每 0.3 s 输出；单帧 render 平均 288 ms（KASAN、非全优化），flush 平均 12.7 ms、最大 15 ms |
| `lvgl` 演示配置（全优化、无 KASAN）+ monkey 1 分钟 | render 平均 37 ms、最大 65 ms，flush 平均 12 ms、最大 13 ms，CPU 平均 41%，堆约 407 KB |

LVGL 9.1 时期，`lvgl` 配置的 widgets 演示需要 Montserrat 12、18 号字体，benchmark 演示还需要
Montserrat 24 和 FreeType（`LIB_FREETYPE` 依赖 `ARCH_SETJMP_H`），lvgldemo 的栈加到 36 KiB（有字体
文件时 FreeType 场景用到约 20 KiB），镜像 953888 字节（双缓冲 fb）；镜像不带 benchmark 的字体和
图片文件，FreeType、BIN 图片场景的结果无效。9.6 的配置和大小见“LVGL 9.6”。

**framebuffer**（`VIDEO_FB` + `LCD_FRAMEBUFFER`）：注册 `/dev/fb0`，整帧缓冲 307200
字节；NuttX `fb` 示例画完 6 层矩形正常退出，LVGL 改用 fbdev（关 `LV_USE_NUTTX_LCD`）
后正常运行，一次整帧刷新约 17 ms。

**双缓冲 framebuffer**（`BL616CL_DISPLAY_FB`）：两块缓冲共 614400 字节，在 PSRAM；
LVGL fbdev 后端认出连续的第二块缓冲（`yoffset = 480`），benchmark、widgets 都能跑完；
打开 `_DIRTY` 时 widgets 加 monkey 随机点击、拖动 30 分钟，没有复位，堆用量稳定在
约 720 KB。AVE-V10 `lvgl` 配置（发整帧、刷新周期 20 ms）加 monkey 30 分钟：时间戳 0→1830 s
连续，没有错误日志，堆从 widgets 启动后的 715480 字节到结束时 716228 字节（峰值 732152），
没有持续增长。人工看屏（发整帧）：widgets 画面完整，没有错位、花屏、残影或半帧旧内容；
benchmark 只看了部分场景，多块小色块快速刷新和整屏换色时有横向撕裂（没有 TE，见“限制”）。
只发脏行时其余行是否保留还没有人工确认。

**LVGL 帧率对照**（ST7796 320x480 RGB565，WR 约 26.7 MHz）：`lvgl` 配置加 sysmon 日志
模式，benchmark 放进字体和 BIN 图片后取 22 个有效场景的平均（两个 FreeType outline 场景
没有矢量绘制，画不出）；widgets 用 monkey 回放滑动和随机点击。每种跑两轮，两轮 benchmark
平均帧率相差都不到 1%。LVGL 默认刷新周期 33 ms，帧率最高约 29 fps，所以主要比每帧耗时：
表中的“每帧 ms”是 LVGL benchmark 统计的 render 加 flush，不是帧间隔，也不是传输完成的
延迟。各行绘制缓冲所在的内存不同（SRAM 或 PSRAM），差距里含有内存速度的影响；双缓冲 fb
`_DIRTY` 一行的画面还没有人工确认。

| LVGL 后端与模式 | 绘制缓冲（位置） | 送屏 | benchmark 每帧 ms（render/flush） | widgets fps |
|---|---|---|---|---|
| `/dev/lcd0` FULL | 1 × 300 KiB（PSRAM） | 同步，整屏 | 36.7（25.3/11.3） | 18.2 |
| `/dev/lcd0` FULL | 2 × 300 KiB（PSRAM） | 同步，整屏 | 36.7（25.3/11.4） | 18.9 |
| `/dev/lcd0` PARTIAL 30 行 | 19 KiB（SRAM） | 同步，脏区 | 41.7（31.5/10.2） | 15.3 |
| `/dev/lcd0` PARTIAL 60 行 | 38 KiB（SRAM） | 同步，脏区 | 31.1（23.6/7.5） | 17.2 |
| `/dev/lcd0` PARTIAL 120 行 | 75 KiB（SRAM） | 同步，脏区 | 26.1（19.0/7.1） | 20.4 |
| `/dev/lcd0` PARTIAL 160 行 | 100 KiB（SRAM） | 同步，脏区 | 25.5（18.4/7.1） | 20.9 |
| `/dev/lcd0` PARTIAL 240 行 | 150 KiB（SRAM） | 同步，脏区 | 24.5（17.4/7.1） | 22.9 |
| `/dev/fb0` DIRECT，`lcd_framebuffer` | 1 × 300 KiB（SRAM） | 同步，脏区 | 29.0（20.3/8.6） | 23.4 |
| `/dev/fb0` DIRECT，双缓冲 fb | 2 × 300 KiB（PSRAM） | 异步，整屏 | 21.5（21.5/0） | 24.3 |
| `/dev/fb0` DIRECT，双缓冲 fb `_DIRTY` | 2 × 300 KiB（PSRAM） | 异步，脏行 | 22.6（22.6/0） | 24.6 |

- `/dev/lcd0` 送屏是同步的，FULL 用两块缓冲和一块一样。
- PARTIAL 行数越少越慢，240 行（半屏）最快。
- 双缓冲 fb 的每帧耗时最低，flush 记为 0（benchmark 汇总取整毫秒，sysmon 里偶有 1 ms）。
  LVGL 的 flush 计的是 flush 回调和等待：回调里有 `FBIO_UPDATE`（开 `FB_UPDATE` 时）、pan 里
  等上一帧、开窗、cache clean 和启动 DMA，不含本帧的传输。没有同一条时间线，不能从这一列
  推断每次 pan 都没等，也没有量化传输和绘制的重叠。它的 render 比 PARTIAL 240 行多约 4 ms，
  原因没有拆开（缓冲在 PSRAM，模式也不同）。只发脏行和发整帧差不多。
- LVGL 用 `-O2`（`LV_OPTLEVEL`）编译时，PARTIAL 240 行为 23.8 ms，双缓冲 fb 为 19.9 ms，
  镜像增加约 40 KB。刷新周期改成 20 ms 时，两者的 benchmark 平均帧率为 34.4、36.4 fps，widgets
  仍在 23–26 fps（它的 render 本身超过 20 ms）。
- 内存：双缓冲 fb 占 600 KiB PSRAM，比 FULL 单缓冲多 300 KiB；PARTIAL 240 行占 150 KiB SRAM。

**帧间隔与双缓冲 fb 的页时间线**（临时 noteram 打点，widgets 上下滑动回放，每种两次开机）：

| 后端与模式 | 刷新周期 | 帧间隔 P50 / P95 ms | 单帧 P50 ms |
|---|---|---|---|
| `/dev/lcd0` FULL | 33 ms | 49.4 / 54.7 | 45.7 |
| `/dev/lcd0` PARTIAL 240 行 | 33 ms | 42.2 / 47.0 | 38.4 |
| 双缓冲 fb | 33 ms | 35.3 / 38.0 | 31.4 |
| 双缓冲 fb | 20 ms | 34.9 / 41.8 | 31.0 |
| 双缓冲 fb `_DIRTY` | 20 ms | 34.2 / 40.5 | 30.2 |

- 双缓冲 fb 三组共 364 帧，没有一页在上一次传输结束前被再次写入：传输结束到该页下一次开始
  渲染最少还有 25.4 ms。pan 里等上一帧 P95 0.0 ms、最大 0.1 ms，一帧 DMA 11.6 ms（只发脏行
  10.5 ms），传输藏在渲染后面。
- 这个场景每帧渲染约 31 ms，刷新周期 33 ms 和 20 ms 的帧间隔相同；20 ms 让 benchmark 里轻的
  场景到约 47 fps。

**绘制缓冲放 SRAM 还是 PSRAM**（临时测试程序，同样大小的 320x240 RGB565 缓冲分别放两处）：
memset 213 / 62 MB/s，memcpy 134 / 43 MB/s，LVGL 渲染同一场景 15.9 / 20.5 ms（PSRAM 慢约
29%）；cache clean 和 DMA 送屏两处一样快（8080 总线是瓶颈）。双缓冲 fb 的两页共 600 KiB，SRAM
放不下。

**触摸读点**：GT911 轮询在 LPWORK 里。LPWORK 原来是 100，与 lvgldemo 相同，渲染时要排队。以下
是 LVGL 9.1 时的数据。渲染期间读点间隔 P50 / P95：`/dev/lcd0` FULL 49.4 / 57.3 ms，双缓冲 fb（20 ms）35.0 / 42.6 ms；把
LPWORK 提到 150 或 lvgldemo 降到 99 都是 21.0 / 21.1 ms，单帧多 0.7–1.2 ms。monkey 经
`/dev/utouch` 注入，不经过 GT911 轮询，测不到这一项。人工上下滑动（每种 35–74 次抬手）：渲染
期间读点间隔 P95 默认 76.1 ms，LPWORK 150、lvgldemo 99 都是 23.0 ms；从驱动报抬手到 LVGL 读到
的 P50 分别为 2.6、18.5、12.8 ms（默认时轮询正好排在 LVGL 读之前）。盲测手感后两者略好于默认，
差别不明显。

LVGL 9.6 上同一个测量镜像运行时切换 LPWORK 优先级（各 2 次开机，交替测）：benchmark 渲染期间读点
间隔 P50 / P95 在 100 时为 47.5 / 56.5 ms，150 时为 21.0 / 21.1 ms；widgets 回放滑动时为
42.3 / 46.0 ms 和 21.0 / 21.1 ms。150 的代价是读点（一次 0.6–0.7 ms）抢在渲染前面：回放时显示帧
间隔 P50 42.5 → 44.2 ms，benchmark 帧间隔 P95 51.8 → 53.3 ms。运行时 LPWORK 只执行
`touch_poll` 的读点。`lvgl` 配置因此把 LPWORK 提到 150（与 M64P `wifi` 相同），lvgldemo 保持
100；只降 lvgldemo 到 99 也能达到同样的读点间隔，但只对这一个应用有效。

**LVGL 9.6**（`lvgl` 配置；benchmark 和 monkey 的测量镜像另开 `LV_USE_LOG`，monkey 镜像再开
`GRAPHICS_INPUT_MONKEY`；这两项测于多点触摸驱动最后几处修改之前的镜像，benchmark 不读触摸，monkey
走单点路径，都不经过这部分代码）：

- 构建 0 warning，`nuttx.bin` 910032 字节（9.1 时 953888）。LVGL 链入约 615 KB，9.1 时约 503 KB，
  另有 FreeType 约 153 KB；其中多点触摸、手势识别和 gestures 示例共约 5 KB。
- benchmark：同一块板、同一时段按 9.1 → 9.6 → 9.6 → 9.1 各跑一次。两版同名的 16 个场景平均，
  9.1 两次都是 33.1 fps（每帧 24.9 ms），9.6 两次都是 39.9 fps（15.4、15.8 ms）。差别主要在
  Rotated ARGB images（12 → 46–47 fps）、Containers with opa_layer（15 → 40 fps）、Containers、
  Containers with opa 和 Multiple ARGB images；两版 benchmark 的同名场景内容不完全相同，只能说明
  方向。benchmark 结束时堆 used 680036 字节（峰值约 727 KB），9.1 为约 679 KB（峰值约 734 KB）。
- widgets 加 monkey 30 分钟（经 `/dev/utouch` 注入，走单点路径）：时间戳 0→1831 s 连续，没有错误
  日志。冷启动堆 used 628408 字节，widgets 启动后 718176；之后每 5 分钟一次，在 723860–729948
  之间，结束时 723928，峰值 734548，没有持续增长。

**libuv 事件模式与 LPWORK**（LVGL 9.6，一个测量镜像，开机时用环境变量选定时器或 libuv、用命令改
LPWORK 优先级，三种模式按 A B C C B A 各开机 2 次；A = LPWORK 100 + 定时器，B = 150 + 定时器，
C = 150 + libuv；单独镜像之间代码布局不同，渲染时间可差 5–10%，所以不跨镜像比）：

| | A | B | C |
|---|---|---|---|
| benchmark 渲染期间读点间隔 P50 / P95 | 47.5 / 56.5 ms | 21.0 / 21.1 ms | 21.0 / 21.2 ms |
| 回放滑动读点间隔 P50 / P95 | 42.3 / 46.0 ms | 21.0 / 21.1 ms | 21.0 / 21.1 ms |
| 回放滑动显示帧间隔 P50 / P95 | 42.5 / 54.0–65.4 ms | 44.2 / 53.7–54.2 ms | 41.1 / 45.9–46.0 ms |
| benchmark 16 个场景平均送屏帧率 | 37.1 fps | 36.7 fps | 37.1 fps |
| benchmark 结束页（无动画）系统 CPU | 14.0% | 14.0% | 9.8% |
| widgets 页（隐藏 tab 有动画）刷新次数 / 系统 CPU | 未测 | 48 次/s / 14.4% | 55 次/s / 17.5% |

- benchmark 结果表的 FPS 按每次刷新计数。定时器模式开着 sysmon 性能监视时刷新定时器不暂停，每
  20 ms 刷新一次，没东西画也算一帧，所以 Containers 一类场景在定时器模式下显示约 46 fps，实际送屏
  约 27 fps；libuv 只在有变化时刷新，两者相同。两种模式比较要看实际送屏帧数（上表用
  `LV_USE_PERF_MONITOR_LOG_MODE` 的 `redraw_cnt`）。
- 逐场景送屏帧率 C 比 B 在 −2.6%（Rotated ARGB images）到 +11.1%（Moving wallpaper）之间；B 比 A
  在 Moving wallpaper、Containers with opa_layer、Containers with scrolling、Widgets demo 上低
  3.2–9.3%（读点抢在渲染前面，帧错过 20 ms 节拍），C 把这几项拉回到 A 的水平。
- benchmark 结束页没有动画：libuv 不刷新、不读触摸，定时器模式每 20 ms 空刷新一次，libuv 的
  CPU 低约 4 个百分点。widgets 页隐藏 tab 里的动画每 20 ms 改 label 文本，看不见但会发刷新请求：
  libuv 逐个请求刷新（约 55 次/s，全是空刷新），定时器模式 20 ms 合并一次（48 次/s），libuv 的 CPU
  反而高约 3 个百分点。这是 libuv 按请求刷新的固有表现。CPU 是 `/proc/cpuload`，widgets 页两种模式
  各开机 4 次（定时器模式 12.6–16.8%，开机之间波动较大）。
- 回放走 monkey 经 `/dev/utouch` 注入（libuv 下由 uinput 读），不经过 GT911，抬手到首帧只能用手指
  实测。

**构建与裁剪**：Ai-M64P-32S-Kit `nsh`、`nsh-peripherals`、`wifi`、`ble`，AVE-V10 `nsh`、
`nsh-peripherals`、`lvgl`，以及 AVE 上显示/触摸只开一个、都不开的三种组合全部构建通过，
显示和触摸代码没有新增 warning（`wifi`、`ble` 全量构建里已有的 83 条 warning 都在
wl80211、lhal、rfparam、supplicant、zblue 里）。显示关闭的配置里最终镜像没有
`bflb_dbi`、`display_`、`lcddev` 符号，不生成 `libbl_display.a`，arch、board 库里没有
显示对象；触摸关闭同理。8 款可选的 8080 屏模组各构建一次，镜像里只有所选屏的描述。
SPI 显示总线（DMA 与轮询、SPI0 与 SPI1）、软件 DBI type C、24 款屏的全部 30 个模组
描述和 FT6x36 用临时配置编译链接通过。

**回归**：两板 `nsh-peripherals` 现役外设测试全部 PASS（AVE：crypto、trng、psram、rtc、
timer、wdt、i2s、i2c、dma、display；M64P：39 项）。

## 限制

- 同步刷新不设超时：DBI 等不到 TC 会一直阻塞，与 SDK 相同。
- SPI 显示总线、DBI type C/QSPI、软件 DBI type C 和除 ST7796 外的屏只做了编译链接，
  没有实物验证；SPI 的 MOSI/MISO 交换照 SDK 板级初始化固定为不交换。
- 读不回画面。AVE-V10 没有引出 TE，框架的 8080/SPI 屏路径也不等 TE，整屏快速换色
  （如 `fill`）时能看到横向撕裂。
- AVE-V10 `lvgl` 配置用双缓冲 fb、刷新周期 20 ms，LVGL 9.1 时 widgets 滑动帧间隔 P50 34.9 ms（约
  29 fps），瓶颈是渲染；拖动松手后惯性滚动先顿一下的问题尚未处理。
- `/dev/input0` 默认只报一个点，打开多点后要按 `TSIOC_GETMAXPOINTS` 整样本读；坐标不随旋转；没有中断线，靠轮询（默认
  20 ms）。
- 单点读法（关多点；或开多点、LVGL 不开手势识别）只看第一个点，多指按住时第一个点可能换成另一根
  手指（录到的多点样本里按住期间换过 5 次，跳 69–235 像素），LVGL 会把这一跳当成拖动。实测关掉
  手势识别时三指按住，页面偶尔滚回顶部，推测是这个原因。AVE `lvgl` 配置开了手势识别，第二根手指
  按下后 LVGL 不再按压，不受影响。
- libuv 事件模式下，旧手指抬起和新手指落下出现在同一次 20 ms 轮询里、之后新手指不动时，驱动保留的
  那个样本要等下一个样本才转换，新手指的按下晚到（定时器模式没有这个问题）；需要的条件很少见，
  没有处理。
- libuv 初始化中途失败或 `lv_nuttx_uv_deinit()` 之后，已注册的显示事件回调和定时器恢复回调不撤销，
  同一个显示和输入设备不能再初始化一次（9.6 和 fork 都如此）；lvgldemo 不退出，不受影响。
- remote_ctrl 拒绝删除 LVGL 自己持有的屏、层、sysmon 标签和刷新、输入、动画、sysmon 定时器；应用、
  驱动或控件（gif、monkey 等）持有的对象和定时器删掉后会留下它们手里的悬空指针，由使用者负责。
  控制管道接受本机任意进程的连接。
- AVE-V10 没有 TE，订阅 vsync 时只有备份定时器在发；鼠标只编译过，没有实物验证。
- DMA 通道固定分配，不支持运行时借还。
