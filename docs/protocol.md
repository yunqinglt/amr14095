# 设备协议与校准

实测模块使用 **HID over I²C**，7 位地址 `0x2C`，设备标识为 `0911:5288`。I²C 端读出的 VID/PID 和接到电脑上的 USB 鼠标 VID/PID 不同。

| HID over I²C 字段 | 实测值 |
| --- | --- |
| HID 描述符寄存器 | `0x0020`，30 字节，版本 `0x0100` |
| 报告描述符寄存器 | `0x0021`，475 字节 |
| 输入寄存器 | `0x0024`，最大 27 字节 |
| 输出寄存器 | `0x0011` |
| 命令和数据寄存器 | `0x0022`、`0x0023` |

报告 `0x01` 描述相对鼠标输入；正常触点采集使用 27 字节的 `0x04` 报告。多字节字段为小端，偏移从 I²C 报文第一个字节开始。

| 字节偏移 | 字段 |
| --- | --- |
| 0–1 | 长度，通常为 `1B 00` |
| 2 | 报告 ID `04` |
| 3、8、13、18 | 四组触点状态：bit 0 为 Confidence，bit 1 为 Tip Switch，bit 2–4 为 Contact ID |
| 状态字节后 1–2 | X，范围 0–1818，向右增加 |
| 状态字节后 3–4 | Y，范围 0–1234，向下增加 |
| 23–24 | 扫描时间，单位 100 µs |
| 25 | 触点计数 |
| 26 | bit 0 为共用实体按钮状态 |

此模块提供标准描述符。按实测描述符使用命令和数据寄存器后才能收到触点报告；以 8 位寄存器 `0x02` 起始的 CST128-A 参考驱动布局不适用。参考：[CST128-A 驱动一](https://github.com/baidxi/kernel_driver/blob/master/cst128a_ctp.c)、[驱动二](https://gitee.com/fengmoxi/tspi-d395c930uv0/blob/master/cst128a_cust/cst128a_ts.c)、[Linux I²C HID 复位兼容](https://github.com/torvalds/linux/commit/402946a8ef71ebfd1cbb19829db2da62906f0519)及[长度兼容](https://github.com/torvalds/linux/commit/58d97b45f3f43af0afd9c74e8480d22d36fd3f72)。

## 采集与复算

需要重采时，可以构建诊断固件并用 OpenOCD 读取最近 128 条报告。以下示例启用硬件 I²C 和主动轮询；生产鼠标固件使用 INT。

```sh
make -C firmware/stm32f072 probe
openocd -f interface/jlink.cfg -c 'transport select swd' -f target/stm32f0x.cfg \
  -c 'adapter speed 1000' \
  -c 'program firmware/stm32f072/build/probe.elf verify reset exit'

openocd -f interface/jlink.cfg -c 'transport select swd' -f target/stm32f0x.cfg \
  -c 'adapter speed 1000' \
  -c 'init; source firmware/stm32f072/probe.tcl; amr_bus 1; amr_start 3 7; shutdown'
```

采集动作完成后：

```sh
openocd -f interface/jlink.cfg -c 'transport select swd' -f target/stm32f0x.cfg \
  -c 'adapter speed 1000' \
  -c 'init; source firmware/stm32f072/probe.tcl; mww 0x2000005c 0; amr_snapshot 1; shutdown' \
  2>&1 | tee capture.log
python3 scripts/decode_touch.py --calibration calibration/amr14095.json --log capture.log
```

仓库也提供可直接复算的边缘、中心和左右按键样本：

```sh
python3 scripts/touch_calibration.py \
  --left calibration/samples/left.txt calibration/samples/left-repeat.txt \
  --right calibration/samples/right.txt --top calibration/samples/top.txt \
  --bottom calibration/samples/bottom.txt --center calibration/samples/center.txt
python3 scripts/button_calibration.py --coordinates calibration/amr14095.json \
  --left calibration/samples/timed-left.txt --right calibration/samples/timed-right.txt
```

当前样机的有效触摸范围是 X=6–1812、Y=0–1234。共用的实体按键信号通过原始坐标区分左右，分界为 X=923，中心 ±36 不判定为左右键，按钮区从 Y=935 开始。替换面板或改变装配方向后，应重采样校准。裸面滑动若出现断触或跳点，可用绝缘盖板对照测试，并检查接地和调试器供电。
