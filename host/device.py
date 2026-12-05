"""Linux transport for the AMR14095 USB settings interface."""

from dataclasses import dataclass
import fcntl
import os
from pathlib import Path
from secrets import token_bytes
import select
import termios
import time

GET, APPLY, SAVE = 1, 2, 3
NATURAL, TAP_LEFT, TAP_RIGHT, HORIZONTAL, TAP_DRAG = (1 << bit for bit in range(5))
MAGIC = b"AMR\x02"
SETTINGS_SIZE = 5
HEADER_SIZE = 6
REPLY_SIZE = HEADER_SIZE + 2 * SETTINGS_SIZE


class DeviceError(Exception):
    pass


@dataclass(frozen=True)
class Settings:
    pointer: int = 100
    acceleration: int = 25
    scroll: int = 40
    flags: int = TAP_LEFT | TAP_RIGHT | HORIZONTAL | TAP_DRAG
    repeat_10ms: int = 45

    def pack(self):
        return bytes((self.pointer, self.acceleration, self.scroll, self.flags, self.repeat_10ms))

    @classmethod
    def unpack(cls, raw):
        settings = cls(*raw)
        if not (50 <= settings.pointer <= 200 and 10 <= settings.acceleration <= 40
                and 16 <= settings.scroll <= 100 and 0 <= settings.flags <= 0x1f
                and 15 <= settings.repeat_10ms <= 80):
            raise DeviceError("设备返回了无效的设置。")
        return settings


@dataclass(frozen=True)
class Port:
    name: str
    instance: str
    revision: str
    needs_probe: bool = False


@dataclass(frozen=True)
class Snapshot:
    port: Port
    active: Settings
    saved: Settings


def _usb_string(path):
    try:
        return path.read_text().strip()
    except FileNotFoundError:
        return ""


def _matches_settings_port(interface, parent, needs_probe):
    if not needs_probe:
        return True
    # 1209:0001 is a shared test ID. Without strings, look for the CDC
    # control interface of our composite device before probing the protocol.
    return all((path / key).read_text().strip() == value for path, key, value in (
        (parent, "bDeviceClass", "ef"), (parent, "bDeviceSubClass", "02"),
        (parent, "bDeviceProtocol", "01"), (parent, "bNumInterfaces", "3"),
        (interface, "bInterfaceNumber", "01"), (interface, "bInterfaceClass", "02"),
        (interface, "bInterfaceSubClass", "02"), (interface, "bInterfaceProtocol", "00"),
    ))


def find_port():
    ports = []
    for tty in Path("/sys/class/tty").glob("ttyACM*"):
        interface = (tty / "device").resolve()
        for parent in interface.parents:
            try:
                vendor = (parent / "idVendor").read_text().strip()
                if vendor != "1209" or (parent / "idProduct").read_text().strip() != "0001":
                    break
                manufacturer = _usb_string(parent / "manufacturer")
                product = _usb_string(parent / "product")
                if (manufacturer not in ("", "AMR14095") or
                        product not in ("", "AMR14095 Touchpad Mouse")):
                    break
                needs_probe = not (manufacturer and product)
                if _matches_settings_port(interface, parent, needs_probe):
                    instance = ":".join((str(parent), (parent / "busnum").read_text().strip(),
                                         (parent / "devnum").read_text().strip()))
                    ports.append(Port(f"/dev/{tty.name}", instance,
                                      (parent / "bcdDevice").read_text().strip(), needs_probe))
                break
            except (FileNotFoundError, NotADirectoryError):
                continue
    if len(ports) > 1:
        raise DeviceError("检测到多个 AMR14095，请只连接要调整的设备。")
    if ports:
        return ports[0]
    return None


def _exchange(fd, operation, settings):
    sequence = token_bytes(1)[0]
    request = memoryview(MAGIC + bytes((sequence, operation)) + settings.pack())
    reply = bytearray()
    deadline = time.monotonic() + 0.7
    while (remaining := deadline - time.monotonic()) > 0:
        readable, writable, _ = select.select([fd], [fd] if request else [], [], remaining)
        if writable:
            try:
                request = request[os.write(fd, request):]
            except BlockingIOError:
                pass
        if readable:
            try:
                data = os.read(fd, 256)
            except BlockingIOError:
                continue
            if not data:
                raise DeviceError("设备已断开。")
            reply.extend(data)
            while True:
                index = reply.find(MAGIC)
                if index < 0:
                    del reply[:-3]
                    break
                del reply[:index]
                if len(reply) < REPLY_SIZE:
                    break
                packet = reply[:REPLY_SIZE]
                del reply[:REPLY_SIZE]
                if packet[4] == sequence:
                    split = HEADER_SIZE + SETTINGS_SIZE
                    return (packet[5], Settings.unpack(packet[HEADER_SIZE:split]),
                            Settings.unpack(packet[split:]))
    raise TimeoutError("设备没有回应设置请求。")


def _read_settings(fd):
    try:
        return _exchange(fd, GET, Settings())
    except TimeoutError:
        return _exchange(fd, GET, Settings())


def query(operation=GET, settings=Settings(), expected=None):
    port = find_port()
    if port is None or (expected is not None and expected != port):
        if operation != GET:
            raise DeviceError("设备连接已改变，请重新读取设置。")
        return None
    if int(port.revision, 16) < 0x0103:
        raise DeviceError("触控板固件版本较旧，请烧录支持轻触间隔设置的固件。")
    try:
        fd = os.open(port.name, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK | os.O_CLOEXEC)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            if find_port() != port:
                raise DeviceError("设备连接已改变。")
            attr = termios.tcgetattr(fd)
            attr[:4] = [0, 0, termios.CS8 | termios.CREAD | termios.CLOCAL, 0]
            attr[4:6] = [termios.B115200, termios.B115200]
            attr[6][termios.VMIN] = attr[6][termios.VTIME] = 0
            termios.tcsetattr(fd, termios.TCSANOW, attr)
            termios.tcflush(fd, termios.TCIFLUSH)
            try:
                if operation == GET:
                    status, active, saved = _read_settings(fd)
                else:
                    if port.needs_probe and _read_settings(fd)[0] != 0:
                        raise DeviceError("无法确认这个串口是 AMR14095 设置接口。")
                    status, active, saved = _exchange(fd, operation, settings)
            except TimeoutError:
                termios.tcflush(fd, termios.TCOFLUSH)
                raise
        finally:
            os.close(fd)
    except TimeoutError as exc:
        raise DeviceError(str(exc)) from exc
    except PermissionError as exc:
        raise DeviceError(f"当前用户无法访问 {port.name}。请检查串口权限。") from exc
    except BlockingIOError as exc:
        raise DeviceError("设置接口正被另一个程序使用。") from exc
    except (OSError, termios.error) as exc:
        raise DeviceError("无法打开或读取触摸板设置接口。") from exc
    if status:
        message = {1: "设备拒绝了超出范围的参数。",
                   2: "设备未能写入闪存。", 3: "设备不支持这项设置命令。"}
        raise DeviceError(message.get(status, f"设备返回了错误 {status}。"))
    return Snapshot(port, active, saved)
