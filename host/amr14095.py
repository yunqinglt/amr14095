#!/usr/bin/env python3
"""AMR14095 desktop settings for Linux."""

import threading

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gdk, Gio, GLib, Gtk

from device import (APPLY, GET, HORIZONTAL, NATURAL, SAVE, TAP_DRAG, TAP_LEFT,
                    TAP_RIGHT, DeviceError, Settings, query)


def label(text, *classes, xalign=0):
    widget = Gtk.Label(label=text, xalign=xalign, wrap=True)
    for name in classes:
        widget.add_css_class(name)
    return widget


class Practice:
    def __init__(self):
        self.widget = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.status = label("在下方点击、双击或拖动", "dim-label")
        self.widget.append(self.status)
        timing = Adw.PreferencesGroup()
        timing.add_css_class("preferences-page")
        self.timing_row = Adw.ActionRow(title="两次左键按下的间隔")
        self.interval = label("等待测试", "numeric", xalign=1)
        self.interval.set_wrap(False)
        self.timing_row.add_suffix(self.interval)
        timing.add(self.timing_row)
        self.widget.append(timing)
        self.pad = Gtk.DrawingArea(content_height=245, hexpand=True)
        self.pad.add_css_class("practice")
        self.pad.update_property([Gtk.AccessibleProperty.LABEL], ["点击和拖拽试用区"])
        self.pad.set_draw_func(self.draw)
        self.widget.append(self.pad)
        self.cursor = None
        self.trail = []
        self.down = False
        self.dragged = False
        self.presses = 0
        self.first_press_time = None
        self.pad.connect("map", self.update_desktop_time)
        click = Gtk.GestureClick(button=0)
        click.connect("pressed", self.press)
        click.connect("released", self.release)
        click.connect("cancel", self.cancel)
        self.pad.add_controller(click)
        motion = Gtk.EventControllerMotion()
        motion.connect("motion", self.move)
        motion.connect("leave", self.leave)
        self.pad.add_controller(motion)
        scroll = Gtk.EventControllerScroll.new(Gtk.EventControllerScrollFlags.BOTH_AXES)
        scroll.connect("scroll", self.scroll)
        self.pad.add_controller(scroll)

    def update_desktop_time(self, _widget):
        desktop_ms = self.pad.get_settings().get_property("gtk-double-click-time")
        self.timing_row.set_subtitle(f"GTK 双击时间上限 {desktop_ms} ms")

    def measure_interval(self, time):
        if time and self.first_press_time is not None:
            elapsed = (time - self.first_press_time) & 0xffffffff
            if elapsed <= 2000:
                self.interval.set_label(f"{elapsed} ms")
                self.first_press_time = None
                return
        self.first_press_time = time or None
        self.interval.set_label("等待第二次")

    def press(self, gesture, presses, x, y):
        button = gesture.get_current_button()
        self.down = button == 1
        self.dragged = False
        self.presses = presses
        self.cursor = (x, y)
        if button == 1:
            self.update_desktop_time(self.pad)
            self.measure_interval(gesture.get_current_event_time())
            self.trail = [self.cursor]
            self.status.set_label("收到双击" if presses == 2 else "收到左键按下")
        elif button == 3:
            self.first_press_time = None
            self.status.set_label("收到右键点击")
        self.pad.queue_draw()

    def release(self, _gesture, _presses, _x, _y):
        if self.down:
            if self.dragged:
                self.first_press_time = None
            self.status.set_label("拖拽完成" if self.dragged else
                                  "收到双击" if self.presses == 2 else "收到左键点击")
        self.down = False
        self.pad.queue_draw()

    def cancel(self, _gesture, _sequence):
        self.down = False
        self.pad.queue_draw()

    def leave(self, _controller):
        self.cursor = None
        self.pad.queue_draw()

    def move(self, _controller, x, y):
        self.cursor = (x, y)
        if self.down:
            start = self.trail[0]
            if self.dragged or abs(x - start[0]) + abs(y - start[1]) > 6:
                self.dragged = True
                self.trail.append(self.cursor)
                self.trail = self.trail[-256:]
                self.status.set_label("正在拖拽")
        self.pad.queue_draw()

    def scroll(self, _controller, dx, dy):
        if abs(dx) > abs(dy):
            self.status.set_label("收到向右滚动" if dx > 0 else "收到向左滚动")
        elif dy:
            self.status.set_label("收到向下滚动" if dy > 0 else "收到向上滚动")
        return True

    def draw(self, area, cr, width, height):
        context = area.get_style_context()
        found, accent = context.lookup_color("accent_color")
        if not found:
            accent = Gdk.RGBA()
            accent.parse("#3584e4")
        cr.set_source_rgba(accent.red, accent.green, accent.blue, 0.28)
        for x in range(22, width - 12, 24):
            for y in range(22, height - 12, 24):
                cr.arc(x, y, 1.1, 0, 6.284)
                cr.fill()
        cr.set_source_rgba(accent.red, accent.green, accent.blue, 0.86)
        if len(self.trail) > 1:
            cr.set_line_width(3)
            cr.move_to(*self.trail[0])
            for point in self.trail[1:]:
                cr.line_to(*point)
            cr.stroke()
        if self.cursor:
            cr.arc(*self.cursor, 8 if self.down else 5, 0, 6.284)
            cr.fill()


class Window(Adw.ApplicationWindow):
    def __init__(self, app):
        super().__init__(application=app, title="AMR14095 触控板",
                         default_width=740, default_height=655)
        self.snapshot = None
        self.running = False
        self.reading = False
        self.closed = False
        self.port_error = None
        self.sliders = {}
        self.switches = {}

        self.toasts = Adw.ToastOverlay()
        self.set_content(self.toasts)
        toolbar = Adw.ToolbarView()
        self.toasts.set_child(toolbar)
        header = Adw.HeaderBar()
        toolbar.add_top_bar(header)
        header.set_title_widget(Adw.WindowTitle(title="AMR14095", subtitle="触控板设置"))

        self.reload = Gtk.Button(icon_name="view-refresh-symbolic", tooltip_text="重新读取设备设置")
        self.reload.update_property([Gtk.AccessibleProperty.LABEL], ["重新读取设备设置"])
        self.reload.connect("clicked", lambda _button: self.exchange(GET, manual=True))
        header.pack_end(self.reload)

        scroller = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        toolbar.set_content(scroller)
        clamp = Adw.Clamp(maximum_size=680, tightening_threshold=620)
        scroller.set_child(clamp)
        content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=18,
                          margin_start=20, margin_end=20, margin_top=20, margin_bottom=18)
        clamp.set_child(content)

        device = Gtk.Box(spacing=14, css_classes=["device-card"])
        content.append(device)
        icon = Gtk.Image(icon_name="input-touchpad-symbolic", pixel_size=30,
                         css_classes=["device-icon"])
        device.append(icon)
        names = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=3, hexpand=True)
        names.append(label("AMR14095 触控板", "title-3"))
        self.connection_detail = label("正在查找 USB 设置接口…", "dim-label")
        names.append(self.connection_detail)
        device.append(names)
        self.connection = label("正在连接", "connection", xalign=0.5)
        self.connection.set_wrap(False)
        self.connection.set_valign(Gtk.Align.CENTER)
        device.append(self.connection)

        stack = Adw.ViewStack()
        switcher = Adw.ViewSwitcher(stack=stack, policy=Adw.ViewSwitcherPolicy.WIDE,
                                    halign=Gtk.Align.CENTER)
        content.append(switcher)
        content.append(stack)

        pointer = Adw.PreferencesGroup(title="指针与点击")
        self.settings_page(stack, pointer, "pointer", "指针", "input-mouse-symbolic")
        self.slider(pointer, "pointer", "指针增益", "调整整个速度范围内的指针灵敏度",
                    50, 200, 5, lambda value: f"{value}%")
        self.slider(pointer, "acceleration", "最高加速倍数", "设为 1.0× 可关闭速度加速",
                    10, 40, 1, lambda value: f"{value / 10:.1f}×")
        self.slider(pointer, "repeat_10ms", "连续轻触间隔",
                    "固件等待再次落指的时间，双击还受系统设置影响",
                    15, 80, 1, lambda value: f"{value * 10} ms")

        scrolling = Adw.PreferencesGroup(title="双指滚动")
        self.settings_page(stack, scrolling, "scroll", "滚动", "view-more-symbolic")
        self.slider(scrolling, "scroll", "滚动速度", "数值越大，同样的滑动距离滚动越远",
                    16, 100, 1, lambda value: f"{round((100 - value) * 100 / 84)}%",
                    reverse=True)
        self.switch(scrolling, NATURAL, "自然滚动", "让内容跟随手指滑动方向")
        self.switch(scrolling, HORIZONTAL, "横向滚动", "允许双指左右滑动滚动内容")

        gestures = Adw.PreferencesGroup(title="轻触手势")
        self.settings_page(stack, gestures, "gestures", "手势", "input-touchpad-symbolic")
        self.switch(gestures, TAP_LEFT, "单指轻触", "单次轻触为左键，连续两次可双击")
        self.switch(gestures, TAP_RIGHT, "双指轻触", "两指一起轻触为右键")
        self.switch(gestures, TAP_DRAG, "轻触拖拽", "轻触后再次触碰，移动手指可按住左键拖动")

        practice = Practice()
        trial = Adw.PreferencesGroup(title="手势试用")
        trial.add(practice.widget)
        self.settings_page(stack, trial, "practice", "试用", "media-playback-start-symbolic")

        footer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8,
                         margin_top=10, margin_bottom=12, margin_start=14, margin_end=14)
        footer_clamp = Adw.Clamp(maximum_size=680, tightening_threshold=620, child=footer)
        toolbar.add_bottom_bar(footer_clamp)
        self.changes = label("", "caption", "dim-label")
        footer.append(self.changes)
        actions = Gtk.Box(spacing=8)
        footer.append(actions)
        self.defaults = Gtk.Button(label="恢复默认值")
        self.defaults.connect("clicked", lambda _button: self.set_form(Settings()))
        actions.append(self.defaults)
        actions.append(Gtk.Box(hexpand=True))
        self.apply = Gtk.Button(label="应用预览", tooltip_text="立即生效，设备重启后恢复已保存设置")
        self.apply.connect("clicked", lambda _button: self.exchange(APPLY))
        actions.append(self.apply)
        self.save = Gtk.Button(label="保存到设备", css_classes=["suggested-action"])
        self.save.connect("clicked", lambda _button: self.exchange(SAVE))
        actions.append(self.save)
        self.set_form(Settings())
        self.timer = GLib.timeout_add_seconds(2, self.check_connection)
        self.connect("close-request", self.close_requested)
        self.exchange(GET)

    def settings_page(self, stack, group, name, title, icon):
        group.add_css_class("preferences-page")
        stack.add_titled_with_icon(group, name, title, icon)

    def slider(self, group, key, title, subtitle, minimum, maximum, step, show, reverse=False):
        row = Adw.ActionRow(title=title, subtitle=subtitle)
        scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, minimum, maximum, step)
        scale.set_inverted(reverse)
        scale.set_valign(Gtk.Align.CENTER)
        scale.set_size_request(140, -1)
        scale.update_property([Gtk.AccessibleProperty.LABEL], [title])
        value = label("", "numeric", xalign=1)
        value.set_width_chars(7)
        value.set_wrap(False)
        row.add_suffix(scale)
        row.add_suffix(value)
        row.set_activatable_widget(scale)
        group.add(row)
        self.sliders[key] = scale
        scale.connect("value-changed", self.slider_changed, show, value)

    def slider_changed(self, scale, show, value):
        value.set_label(show(round(scale.get_value())))
        self.form_changed()

    def switch(self, group, flag, title, subtitle):
        widget = Adw.SwitchRow(title=title, subtitle=subtitle)
        group.add(widget)
        self.switches[flag] = widget
        widget.connect("notify::active", lambda *_: self.form_changed())

    def form(self):
        return Settings(**{key: round(scale.get_value()) for key, scale in self.sliders.items()},
                        flags=sum(flag for flag, button in self.switches.items() if button.get_active()))

    def set_form(self, settings):
        self.reading = True
        for key, scale in self.sliders.items():
            scale.set_value(getattr(settings, key))
        for flag, button in self.switches.items():
            button.set_active(bool(settings.flags & flag))
        self.reading = False
        self.form_changed()

    def form_changed(self):
        if self.reading or not hasattr(self, "save"):
            return
        form = self.form()
        self.switches[TAP_DRAG].set_sensitive(bool(form.flags & TAP_LEFT) and not self.running)
        can_write = self.snapshot is not None and not self.port_error and not self.running
        for scale in self.sliders.values():
            scale.set_sensitive(not self.running)
        for flag, switch in self.switches.items():
            if flag != TAP_DRAG:
                switch.set_sensitive(not self.running)
        self.reload.set_sensitive(not self.running)
        self.defaults.set_sensitive(not self.running and form != Settings())
        self.apply.set_sensitive(can_write and form != self.snapshot.active)
        self.save.set_sensitive(can_write and
                                (form != self.snapshot.saved or form != self.snapshot.active))
        if self.running:
            message = "正在与设备通信…"
        elif self.port_error or not self.snapshot:
            message = "连接设备后即可应用或保存设置。"
        elif form != self.snapshot.active:
            message = "有改动尚未应用。可以先预览，也可以直接保存。"
        elif self.snapshot.active != self.snapshot.saved:
            message = "预览已生效。保存后，重启设备也会保留这些设置。"
        else:
            message = "当前设置已保存到设备。"
        self.changes.set_label(message)

    def exchange(self, operation, manual=False):
        if self.running:
            return
        settings = self.form()
        expected = self.snapshot.port if self.snapshot and operation != GET else None
        marked_busy = operation != GET or manual or self.snapshot is None
        self.running = True
        if marked_busy:
            self.form_changed()
        worker = threading.Thread(target=self._work,
                                  args=(operation, settings, expected, manual), daemon=True)
        worker.start()

    def _work(self, operation, settings, expected, manual):
        snapshot, error = None, None
        try:
            snapshot = query(operation, settings, expected)
        except (DeviceError, OSError) as exc:
            error = str(exc)
        GLib.idle_add(self.complete, operation, manual, snapshot, error)

    def complete(self, operation, manual, snapshot, error):
        if self.closed:
            return GLib.SOURCE_REMOVE
        previous = self.snapshot
        self.running = False
        self.port_error = error
        if error is None:
            self.snapshot = snapshot
        self.connection.remove_css_class("connected")
        if error:
            self.connection.set_label("连接异常")
            self.connection_detail.set_label(error)
            if operation != GET or manual:
                self.toasts.add_toast(Adw.Toast(title=error))
        elif not snapshot:
            self.connection.set_label("未连接")
            self.connection_detail.set_label("请连接开发板 Type-C，并使用支持设备设置的固件。")
        else:
            self.connection.add_css_class("connected")
            self.connection.set_label("已连接")
            self.connection_detail.set_label("USB · STM32F072")
            same_port = previous and previous.port == snapshot.port
            untouched = same_port and self.form() == previous.active
            if manual or operation != GET or not same_port or untouched:
                self.set_form(snapshot.active)
            if operation == APPLY:
                self.toasts.add_toast(Adw.Toast(title="预览已生效"))
            if operation == SAVE:
                self.toasts.add_toast(Adw.Toast(title="已保存到触控板"))
        self.form_changed()
        return GLib.SOURCE_REMOVE

    def check_connection(self):
        self.exchange(GET)
        return GLib.SOURCE_CONTINUE

    def close_requested(self, _window):
        self.closed = True
        GLib.source_remove(self.timer)
        return False


STYLE = b"""
.device-card {
  padding: 16px 18px;
  border-radius: 14px;
  background-color: alpha(@accent_color, .09);
  border: 1px solid alpha(@accent_color, .18);
}
.device-icon { color: @accent_color; }
.connection { padding: 5px 10px; border-radius: 100px;
              background-color: alpha(currentColor, .08); }
.connection.connected { color: @success_color; background-color: alpha(@success_color, .12); }
.preferences-page row { min-height: 56px; padding: 4px 12px; }
.practice { border-radius: 12px; background-color: alpha(@accent_color, .07);
            border: 1px solid alpha(@accent_color, .20); }
"""


def activate(app):
    if app.get_active_window():
        app.get_active_window().present()
        return
    css = Gtk.CssProvider()
    css.load_from_data(STYLE)
    Gtk.StyleContext.add_provider_for_display(Gdk.Display.get_default(), css,
                                              Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
    Window(app).present()


if __name__ == "__main__":
    app = Adw.Application(application_id="io.github.amr14095.Settings",
                          flags=Gio.ApplicationFlags.DEFAULT_FLAGS)
    app.connect("activate", activate)
    app.run()
