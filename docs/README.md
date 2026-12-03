# BouffaloLab OpenVela 文档

- [openvela WebAssembly（WAMR）使用说明与教程](openvela-wamr-guide.md)：说明 openvela
  Wasm 的三层结构（WAMR 运行时、模块构建框架、原生模块注册）、sim:wamr 实测教程、
  使用说明/参考/排错，以及 BL616CL 实验性评估。
- [BL616CL 客户板级仓库接入](bl616cl-customer-board.md)：客户在自己的仓库维护板级代码，
  复用 SDK 公共代码的目录结构与 `bl616cl_board()`，客户 manifest 仓库、锁定 SDK 版本、
  跟随升级和 local_manifests 联调的写法。
- [BL616CL OpenVela 能力矩阵](bl616cl-openvela-capability-matrix.md)：查询
  BL616CL 当前覆盖、可直接开启、需要适配、延后和不支持的 OS/架构/外设能力。
- [BL616CL 堆分配归属与序号观测](bl616cl-mm-record.md)：配置和验证
  `MM_RECORD_PID`、`MM_RECORD_SEQNO`、`MM_RECORD_STACK`，并覆盖 realloc 失败
  保留调用栈记录、PID/sequence 和释放清除。
- [BL616CL Mutex 优先级继承](bl616cl-priority-inheritance.md)：配置和验证
  `PRIORITY_INHERITANCE`、参与继承的对象、`SEM_PREALLOCHOLDERS=0` 的原因、
  优先级反转对照测试和开销。
- [BL616CL 编译器栈保护与受控负测](bl616cl-stack-canary.md)：配置和验证
  `STACK_CANARIES`、编译器插桩、受控 canary 失败、恢复和外设回归。
- [BL616CL TRNG 随机设备适配与验证](bl616cl-trng.md)：配置和验证
  `/dev/random`、可选硬件 `/dev/urandom`、任意长度读取、基本数据检查、裁剪和
  外设回归。
- [BL616CL 硬件加密](bl616cl-crypto.md)：SEC_ENG AES/SHA 经 `/dev/crypto` 的注册
  算法与语义、Kconfig、bounce 与直连条件、超时行为、mbedTLS ALT 的限制（SHA clone、
  CFB/OFB）和实板结果。
- [BL616CL RISC-V Lazy FPU 配置与验证](bl616cl-lazy-fpu.md)：配置和验证
  `ARCH_LAZYFPU`、双任务与异步 signal FPU 状态隔离、裁剪、开销和外设回归。
- [BL616CL Syslog Coredump 配置与离线解码](bl616cl-syslog-coredump.md)：配置和
  验证单线程 coredump、受控 kernel panic、完整串口抓取、ELF core 和 GDB 回溯。
- [BL616CL Note RAM Trace](bl616cl-noteram-trace.md)：配置和验证 task/IRQ trace、
  过滤、overflow、裁剪和外设回归。
- [BL616CL Generic Heap KASAN](bl616cl-kasan.md)：配置和验证 heap 左右越界、
  use-after-free、启动边界、裁剪和外设回归。
- [BL616CL UBSAN](bl616cl-ubsan.md)：配置和验证局部未定义行为插桩、runtime
  闭包、裁剪和外设回归。
- [BL616CL SPI0/SPI1 Master](bl616cl-spi.md)：说明 polling master 最大能力交集、
  双实例裁剪、GPIO CS、构建和实物环回验收边界。
- [BL616CL PWM](bl616cl-pwm.md)：说明 PWM controller 与 OpenVela upper-half 的
  最大能力交集、CH0–CH3 多通道与互补输出、引脚 owner、频率和极性合同、裁剪及波形
  验收边界。
- [BL616CL Cache](bl616cl-cache.md)：说明 OpenVela cache 公共 ABI、地址域、partial
  ownership、运行时开关、裁剪和已确认的 cache geometry。
- [BL616CL Wi-Fi STA 移植调研](bl616cl-wifi-sta-porting-research.md)：冻结 wl80211、
  macsw、OpenVela netdev/IOB、shared RAM/cache、ABI 边界和分阶段验收路线。
- [BL616CL Wi-Fi STA 移植方案](bl616cl-wifi-sta-porting-solution.md)：整理本次 STA 移植的仓库修改、组件构建边界、平台 glue、shared RAM/TX ownership、NuttX 修复、配置和验收结果。
- [BL616CL Wi-Fi SoftAP 方案](bl616cl-wifi-softap-solution.md)：`wlan1` SoftAP 的结构、wapi 控制语义、AP 内部转发、dhcpd 配置、与 STA 同信道并存、已知限制和实板结果。
- [BL616CL BLE（controller 库 + zblue）](bl616cl-ble.md)：controller 库来源与 OS
  适配、HCI 传输、线程优先级、`ble` 配置中的 zblue 限制、`mible` 测试命令与
  miot_test 对测结果。
- [BL616CL 性能监视（perfmon）](bl616cl-perfmon.md)：E907 cache/分支计数、按 IRQ
  计时和 tick PC 采样，`perfmon` 命令与宿主汇总工具。
- [BL616CL Wi-Fi 热函数布局与回归](bl616cl-hot-code-layout.md)：热函数列表
  `bl616cl_wifi_hot.ld` 的构成、构建时检查，以及组件更新后重新确认收益的步骤。
- [BL616CL DMA0](bl616cl-dma.md)：说明 OpenVela generic DMA adapter、八通道
  mem2mem 与外设方向单次传输、共享 IRQ、cache ownership、裁剪、实板验证和 consumer
  边界。
- [BL616CL I2S0 与 ES8388 音频](bl616cl-i2s.md)：I2S0 master lower-half 的时钟与
  引脚规则、DMA 收发流程、Kconfig、NuttX ES8388 驱动修复，以及 AVE-V10 播放、录音
  实测和限制（44.1 kHz 偏快 1.2%），以及 ES8388 录音噪声、偶发数据错位的定位与修复。
- [BL616CL 显示（LCD）与触摸](bl616cl-display.md)：SDK 统一显示框架的移植与代码归属，
  DBI/SPI/软件 DBI 总线、DMA 通道与 LLI、`/dev/lcd0`、`/dev/fb0`、`/dev/input0`
  的语义，LVGL 版本（官方 9.6 加 BL 补丁）与升级、回退，AVE-V10 上 ST7796 屏与 GT911 触摸的
  画图、帧率、LVGL 实测和限制。
- [BL616CL GPADC（ADC）](bl616cl-adc.md)：`/dev/adc0` 的读数与 ioctl 合同、轮询与
  中断连续扫描两种方式、溢出处理、为 PWM 触发和 DMA 预留的分层、引脚检查和实板结果。
- [BL616CL 普通 Timer 与 TIMER1 验证](bl616cl-timer.md)：说明 TIMER0/TIMER1
  最大能力交集、oneshot owner 互斥、tick/poll/multi-fd 测试、
  五配置裁剪和 USB2 实测边界。
