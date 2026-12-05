# AMR14095 USB 触控板

将 **AMR14095-G4-X6-6WB-1OWS-190809**（CST128-A）接到 **STM32F072**，把拆机触控板变成标准 USB HID 鼠标。固件支持单指移动和加速、双指纵向和横向滚动、实体左右键、单指和双指轻触、双击及轻触拖拽。Linux GTK 面板可通过同一根 USB 线调整手感，并把设置保存到板上。

## 接线

断电后，按触控板 PTP 排线标注接线。以下接法用于带 64 KiB Flash 的 STM32F072x8；板载 Type-C 必须连接到 MCU 的原生 USB。

| 触控板 PTP | STM32F072 |
| --- | --- |
| VCC | 3V3 |
| SCL | PB6（I²C1 SCL） |
| SDA | PB7（I²C1 SDA） |
| INT | PB5（低有效，固件启用内部上拉） |
| NC | 悬空 |
| GND | GND |

原生 USB 为 PA11（D−）和 PA12（D+）。固件需要 INT 读报告；若 I²C 边沿不稳，可在 SDA 和 SCL 上分别加 4.7 kΩ 上拉到 3V3。

## 构建与烧录

安装 ARM GNU 工具链（含 Newlib）、Make、Python 3、curl 和 OpenOCD。在仓库根目录运行：

```sh
make -C firmware/stm32f072 hid
openocd -f interface/jlink.cfg -c 'transport select swd' -f target/stm32f0x.cfg \
  -c 'adapter speed 1000' \
  -c 'program firmware/stm32f072/build/amr14095-hid.elf verify reset exit'
```

首次构建会下载固定版本的 libopencm3。已有相同版本源码时，可给 Make 传入 `LIBOPENCM3=/path/to/libopencm3`。使用非隔离调试器时，若两路供电相互影响，可先断开板载 USB，用 SWD 单独完成烧录，再接回板载 USB。烧录后，电脑应识别到 **AMR14095 Touchpad Mouse**；Linux 还会出现一个 `/dev/ttyACM*` 设置接口。USB VID:PID `1209:0001` 是原型测试标识。

固件在闪存最后两个 2 KiB 页交替保存配置。常规 ELF 烧录会保留这两页；全片擦除会清掉保存值。

## GTK 设置面板

Linux 需要 Python 3、PyGObject、PyCairo、GTK 4 和 libadwaita 1.4 或更新版本。例如在 Arch Linux：

```sh
sudo pacman -S --needed python-gobject python-cairo gtk4 libadwaita
/usr/bin/python3 host/amr14095.py
```

使用当前桌面用户运行；如果串口权限不足，检查发行版的 `uucp` 或 `dialout` 组。面板会自动识别原生 USB 上的 AMR14095 设置接口。

| 页面 | 功能 |
| --- | --- |
| 指针 | 调整基础增益、最高加速倍数和连续轻触间隔。加速设为 1.0× 时关闭。 |
| 滚动 | 调整双指滚动速度，切换自然滚动和横向滚动。 |
| 手势 | 分别开关单指轻触、双指轻触和轻触拖拽。 |
| 试用 | 显示点击、双击、拖动、滚动，以及两次左键按下的间隔和 GTK 的双击时间上限。 |

「应用预览」即时生效；「保存到设备」将参数写入闪存；「恢复默认值」先填入默认参数，应用或保存后才会发送。预览未保存时，重启会恢复上次保存的值。

- **双击**：在同一位置连续轻触两次。系统根据收到的两次点击以及光标位置判定双击。
- **轻触拖拽**：轻触一下，抬手后在附近再次落指并滑动，抬手松开。连续轻触间隔指定第一次抬手到再次落指的固件上限，默认 450 ms，可调 150–800 ms。

## 项目结构

| 目录 | 内容 |
| --- | --- |
| [`lib/amr14095/`](lib/amr14095/) | 可移植的 C 库：I²C HID 设备驱动、手势算法和参数校验。 |
| [`firmware/stm32f072/`](firmware/stm32f072/) | STM32 端口：GPIO、I²C、计时、USB HID/CDC、闪存和 OpenOCD 诊断。 |
| [`host/`](host/) | Linux 的 GTK 设置面板和 CDC 通信。 |
| [`scripts/`](scripts/) · [`calibration/`](calibration/) | 触点解码和校准工具、配置及可复算的样本。 |
| [`tests/`](tests/) | 可在电脑上运行的驱动和手势回归测试：`make -C tests check`。 |

移植说明见 [C 库接口](docs/porting.md)。触点报告格式、诊断和复算步骤见 [协议与校准](docs/protocol.md)。

项目源码以 [MIT](LICENSE) 许可证发布。构建时引入的 [libopencm3](https://github.com/libopencm3/libopencm3/tree/a3977e14519e4cff8d1feb96445655465797908b) 仍遵循上游的 LGPL-3.0-or-later；发布包提供源码，由使用者在本地构建固件。
