# 移植 AMR14095 驱动和手势库

`lib/amr14095/` 可用常规的 32 位 C99 工具链编译，不依赖 STM32 头文件、动态分配或 USB。也可只编译 `driver.c` 做触控采集，不链接手势部分。

| 文件 | 接口 |
| --- | --- |
| `driver.c` / `driver.h` | 封装触控板的 I²C 事务、启动步骤、读报告和输入长度检查。 |
| `gesture.c` / `gesture.h` | 根据固定格式的触点报告计算鼠标位移、滚轮、按钮和轻触拖拽。 |
| `settings.c` / `settings.h` | 默认参数与范围校验，存放方式由调用者决定。 |

1. 实现 `struct amr_bus` 的同步传输回调。它收到的是 7 位地址 `0x2C`。当写和读长度都非零时，在读阶段使用重复 START。传输成功返回 0；错误返回非零。控制器若一次最多只能读 255 字节，需在同一 I²C 读事务内处理读取 475 字节报告描述符的需求。
2. 用至少 `AMR_REPORT_DESCRIPTOR_SIZE` 字节的缓冲区调用 `amr_boot_step()`，从第 0 步到 `AMR_BOOT_STEPS - 1`。每步完成后等待 `amr_boot_delay_ms[step]`。任一步失败时，STM32 示例会延时后从第 0 步重试。
3. 当 INT 拉低时，调用 `amr_read_input()`，并用 `amr_classify_input()` 检查类型和长度。需要手势输出时，只将有效的触点报告（ID `0x04`）送入算法；如果长度被修复，请用返回的长度填标准报头。
4. 每个输入设备各自调用 `gesture_init()`，传入参数和实体键位置配置。用 `gesture_feed()` 获取位移、滚轮量和当前按钮位图。周期性调用 `gesture_idle()`，即使没有收到报告，也要处理确认后的轻触和超时松键。`gesture_idle()` 返回非零时，调用方应输出一次对应的按钮按下及松开；`gesture_buttons()` 返回持续按钮状态。时间戳用自然回绕的 `uint32_t`，单位为 8 MHz 计数，例如 `micros() * 8u`。
5. 使用 `gesture_set_settings()` 更新运行参数。设置保存在手势实例内；驱动不管理 USB、系统双击、时钟或非易失存储。

完整调用示例见 [STM32F072 端口](../firmware/stm32f072/probe.c)。它将手势结果送到 USB HID 鼠标接口，通过独立的 CDC 接口预览和保存参数。
