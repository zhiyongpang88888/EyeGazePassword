"""Windows desktop demo for eye-controlled and hand-controlled PIN entry."""

import argparse
from hmac import compare_digest
from math import ceil, hypot
from time import monotonic
import tkinter as tk
from tkinter import simpledialog

from calibration_storage import CalibrationProfile, load_calibration_profile, save_calibration_profile
from camera import Camera, EYE_PREVIEW_SIZE, Frame, PREVIEW_SIZE
from gaze import ALIGNMENT_BOX, CALIBRATION_SETTLE, DWELL_SECONDS, KEYS, MAX_FRAME_GAP, REPEAT_DWELL_SECONDS
from gaze import Calibration, CalibrationError, Calibrator, DwellSelector, FocusSelector, PupilAlignment
from gesture_camera import GestureCamera, GestureFrame
from gesture_password import DWELL_SECONDS as GESTURE_DWELL_SECONDS
from gesture_password import GESTURES, PASSWORD_LENGTH, GesturePassword
from hand_pointer import map_pointer
from pin_storage import load_pin, save_pin, valid_pin

BG = "#0A111C"
PANEL = "#131F2E"
WELL = "#0C1724"
KEY_BG = "#1C3043"
KEY_BORDER = "#2D4960"
TEXT = "#EDF6FC"
MUTED = "#A9BDD0"
ACCENT = "#6DEBD0"
ACCENT_BG = "#164440"
ERROR = "#FFB3AC"
FONT = "Microsoft YaHei UI"
NUMBER_FONT = "Segoe UI"
KEY_LABELS = {"delete": "退格", "enter": "确认"}
DEFAULT_PIN = "1234"
WIDE_KEYS = (154, 80, 90, 28)
COMPACT_KEYS = (140, 66, 10, 10)
PAD_WIDTH, PAD_HEIGHT = 804, 490
KEY_LAYOUT_HEIGHT = 424
KEY_POSITION_TOLERANCE = 8
SMALL_FACE_EYE_SPAN = 0.10
SMALL_FACE_HINT_SECONDS = 0.35


def label(parent, text="", *, size=11, color=TEXT, bg=BG, bold=False, **options):
    return tk.Label(parent, text=text, bg=bg, fg=color, font=(FONT, size, "bold" if bold else "normal"),
                    **options)


def button(parent, text, command, *, primary=False):
    return tk.Button(
        parent, text=text, command=command, relief="flat", borderwidth=0, cursor="hand2",
        padx=14, pady=8, font=(FONT, 10, "bold" if primary else "normal"),
        bg=ACCENT if primary else KEY_BG, fg=BG if primary else TEXT,
        activebackground="#A3F7E6" if primary else KEY_BORDER,
        activeforeground=BG if primary else TEXT, disabledforeground="#647D91",
    )


def rounded_box(canvas, x, y, w, h, radius, *, fill, outline):
    right, bottom = x + w, y + h
    return canvas.create_polygon(
        x + radius, y, x + radius, y, right - radius, y, right - radius, y, right, y,
        right, y + radius, right, y + radius, right, bottom - radius, right, bottom - radius,
        right, bottom, right - radius, bottom, right - radius, bottom,
        x + radius, bottom, x + radius, bottom, x, bottom,
        x, bottom - radius, x, bottom - radius, x, y + radius, x, y + radius, x, y,
        smooth=True, splinesteps=12, fill=fill, outline=outline, width=2,
    )


def smooth_point(previous, current, weight, elapsed):
    if previous is None or current is None:
        return current
    weight = 1 - (1 - weight) ** max(1, elapsed / 0.10)
    x, y = current
    old_x, old_y = previous
    return old_x + weight * (x - old_x), old_y + weight * (y - old_y)


class GesturePanel(tk.Frame):
    MARKS = {
        "Closed_Fist": "✊", "Open_Palm": "✋", "Pointing_Up": "☝", "Thumb_Down": "👎",
        "Thumb_Up": "👍", "Victory": "✌", "ILoveYou": "🤟",
    }

    def __init__(self, parent):
        super().__init__(parent, bg=PANEL, padx=18, pady=14, highlightthickness=1,
                         highlightbackground=KEY_BORDER)
        self.password = GesturePassword()
        self.camera_ready = False
        self.photo = None

        top = tk.Frame(self, bg=PANEL)
        top.pack(fill="x", pady=(0, 12))
        label(top, "手势密码", size=20, bg=PANEL, bold=True).pack(side="left")
        self.cancel_button = button(top, "取消本轮", self.cancel)
        self.cancel_button.pack(side="right")
        self.verify_button = button(top, "验证手势密码", self.start_verification, primary=True)
        self.verify_button.pack(side="right", padx=8)
        self.enroll_button = button(top, "录入手势密码", self.start_enrollment)
        self.enroll_button.pack(side="right")

        self.status = label(self, size=16, bg=WELL, bold=True, height=2, wraplength=740)
        self.status.pack(fill="x", pady=(0, 12))

        content = tk.Frame(self, bg=PANEL)
        content.pack(expand=True)
        capture = tk.Frame(content, bg=WELL, padx=10, pady=10)
        capture.pack(side="left", anchor="n", padx=(0, 16))
        width, height = PREVIEW_SIZE
        self.preview = tk.Canvas(capture, width=width, height=height, bg=BG, highlightthickness=0)
        self.preview.pack()
        self.image = self.preview.create_image(0, 0, anchor="nw")
        self.placeholder = self.preview.create_text(width / 2, height / 2, text="正在连接摄像头…",
                                                    fill=MUTED, font=(FONT, 12))
        self.progress = tk.Canvas(capture, width=width, height=6, bg=KEY_BG, highlightthickness=0)
        self.progress.pack(pady=(8, 2))
        self.progress_bar = self.progress.create_rectangle(0, 0, 0, 6, fill=ACCENT, outline="")
        self.hint = label(capture, bg=WELL, color=MUTED, height=2)
        self.hint.pack(fill="x")
        self.mask = label(capture, bg=WELL, color=ACCENT, size=21)
        self.mask.pack()

        guide = tk.Frame(content, bg=PANEL)
        guide.pack(side="left", anchor="n")
        label(guide, "可用手势", size=13, bg=PANEL, bold=True).pack(anchor="w", pady=(0, 8))
        for gesture, name in GESTURES.items():
            row = tk.Frame(guide, bg=PANEL)
            row.pack(fill="x", pady=2)
            mark = tk.Label(row, text=self.MARKS[gesture], width=3, bg=KEY_BG, fg=ACCENT,
                            font=("Segoe UI Emoji", 13))
            mark.pack(side="left", padx=(0, 8))
            label(row, name, size=10, bg=PANEL).pack(side="left")
        label(guide, f"每个手势保持约 {GESTURE_DWELL_SECONDS:.2g} 秒。\n重复同一个手势时，先放下手再举起。",
              bg=PANEL, color=MUTED, justify="left", wraplength=235).pack(anchor="w", pady=(10, 0))

        self.wait_for_camera()

    def set_status(self, text, color=TEXT):
        self.status.configure(text=text, fg=color)

    def refresh_controls(self):
        idle = self.password.mode == "idle"
        self.enroll_button.configure(state="normal" if self.camera_ready and idle else "disabled")
        self.verify_button.configure(
            state="normal" if self.camera_ready and idle and self.password.has_password else "disabled",
        )
        self.cancel_button.configure(state="disabled" if idle else "normal")
        count = self.password.entered_count
        self.mask.configure(text=" ".join("●" * count + "○" * (PASSWORD_LENGTH - count)))

    def update_progress(self, progress=0.0):
        self.progress.coords(self.progress_bar, 0, 0, round(PREVIEW_SIZE[0] * progress), 6)

    def wait_for_camera(self):
        self.password.cancel()
        self.camera_ready = False
        self.preview.itemconfigure(self.image, image="")
        self.preview.itemconfigure(self.placeholder, state="normal", text="正在连接摄像头…")
        self.photo = None
        self.hint.configure(text="")
        self.update_progress()
        self.set_status("正在准备手势输入")
        self.refresh_controls()

    def camera_error(self, message):
        self.wait_for_camera()
        self.preview.itemconfigure(self.placeholder, text="摄像头未就绪")
        self.set_status(message, ERROR)
        self.hint.configure(text="处理后点击顶部「手势密码」重试")

    def cancel(self):
        if self.password.mode != "idle":
            self.password.cancel()
            self.update_progress()
            self.set_status("已取消本轮")
            self.refresh_controls()

    def start_enrollment(self):
        if self.camera_ready and self.password.mode == "idle":
            self.password.start_enrollment()
            self.update_progress()
            self.set_status(f"依次做 {PASSWORD_LENGTH} 个手势")
            self.refresh_controls()

    def start_verification(self):
        if self.camera_ready and self.password.mode == "idle" and self.password.start_verification():
            self.update_progress()
            self.set_status("依次做出已录入的手势")
            self.refresh_controls()

    def show_frame(self, frame: GestureFrame):
        self.photo = tk.PhotoImage(data=frame.preview, format="ppm")
        self.preview.itemconfigure(self.image, image=self.photo)
        self.preview.itemconfigure(self.placeholder, state="hidden")
        if not self.camera_ready:
            self.camera_ready = True
            self.set_status("请选择录入或验证" if self.password.has_password else "请先录入手势密码")
            self.refresh_controls()

        idle = self.password.mode == "idle"
        update = self.password.update(frame.timestamp, frame.gesture, neutral=frame.neutral or not frame.hand_present)
        self.update_progress(update.progress)
        if update.waiting_for_neutral and update.gesture is not None:
            hint = "已录入，换一个手势或先放下手"
        elif not frame.hand_present:
            hint = "请把一只手举到摄像头画面内"
        elif update.gesture is None:
            hint = "请把手势摆清楚并保持稳定"
        elif idle:
            hint = f"识别到{GESTURES[update.gesture]}"
        else:
            hint = "请保持手势"
        self.hint.configure(text=hint)
        if update.event == "confirm_enrollment":
            self.set_status("请按相同顺序再做一遍")
        elif update.event == "enrolled":
            self.set_status("手势密码已录入", ACCENT)
        elif update.event == "enrollment_mismatch":
            self.set_status("两遍手势不一致，请重新录入", ERROR)
        elif update.event == "verified":
            self.set_status("手势密码正确", ACCENT)
        elif update.event == "wrong_password":
            self.set_status("手势密码错误，请重新验证", ERROR)
        if update.progress == 1.0 or update.event is not None:
            self.refresh_controls()


class EyePassword:
    def __init__(self, root: tk.Tk, camera_index: int):
        self.root = root
        self.camera_index = camera_index
        self.pin_verifier = None
        self.pin_load_failed = False
        try:
            self.pin_verifier = load_pin()
        except (ValueError, OSError):
            self.pin_load_failed = True
        self.buffer = ""
        self.mode = "keyboard"
        self.input_active = False
        self.success_visible = False
        self.camera = None
        self.pending_camera = None
        self.resume_pin = False
        self.pointing_ready = False
        self.pointing_photo = None
        self.pointer = None
        self.pointer_time = None
        self.calibration = None
        self.saved_calibration = load_calibration_profile()
        self.try_saved_calibration = False
        self.calibration_reference = None
        self.calibrator = None
        self.failed_keys = ()
        self.calibration_initial_count = 0
        self.calibration_positions = None
        self.alignment = None
        self.small_face_since = None
        self.last_distance_frame = None
        self.dwell = DwellSelector()
        self.focus = FocusSelector()
        self.focus_tentative = False
        self.smoothed = None
        self.smoothed_head = None
        self.last_valid = None
        self.photo = None
        self.eye_photo = None
        self.calibration_photo = None
        self.alignment_divisor = 1
        self.editing = False
        self.compact_keys = (self.saved_calibration is not None and self.saved_calibration.camera_index == camera_index
                             and self.saved_calibration.compact_keys)
        self.fullscreen = True
        self.pad_size = (PAD_WIDTH, PAD_HEIGHT)
        self.highlight = None
        self.progress = 0.0

        root.title("眼控密码")
        root.configure(bg=BG)
        root.resizable(False, False)
        root.protocol("WM_DELETE_WINDOW", self.close)

        header = tk.Frame(root, bg=BG)
        header.pack(fill="x", padx=24, pady=(17, 14))
        brand = tk.Canvas(header, width=42, height=42, bg=BG, highlightthickness=0)
        brand.pack(side="left", padx=(0, 10))
        brand.create_oval(1, 1, 41, 41, fill=ACCENT_BG, outline="")
        brand.create_line(9, 21, 14, 14, 21, 12, 28, 14, 33, 21, 28, 28, 21, 30,
                          14, 28, 9, 21, fill=ACCENT, width=2, smooth=True)
        brand.create_oval(17, 17, 25, 25, fill=ACCENT, outline="")
        label(header, "眼控密码", size=21, bold=True).pack(side="left")
        button(header, "关闭", self.close).pack(side="right", padx=(8, 0))
        self.fullscreen_button = button(header, "退出全屏", self.toggle_fullscreen)
        self.fullscreen_button.pack(side="right", padx=(8, 0))
        self.pin_button = button(header, "设置密码", self.set_pin)
        self.pin_button.pack(side="right", padx=(8, 0))
        button(header, "键盘演示", self.keyboard_mode).pack(side="right", padx=(8, 0))
        self.gesture_button = button(header, "手势密码", self.open_gesture_input)
        self.gesture_button.pack(side="right", padx=(8, 0))
        self.pointing_button = button(header, "手势选数字", self.open_pointing_input)
        self.pointing_button.pack(side="right", padx=(8, 0))
        self.eye_button = button(header, "眼控输入", self.open_eye_input, primary=True)
        self.eye_button.pack(side="right")

        body = tk.Frame(root, bg=BG)
        body.pack(fill="both", expand=True, padx=24, pady=(0, 20))
        keypad = tk.Frame(body, bg=PANEL, padx=15, pady=12, highlightthickness=1,
                          highlightbackground=KEY_BORDER)
        keypad.pack(fill="both", expand=True)
        self.keypad = keypad
        self.gesture_panel = GesturePanel(body)

        workflow = tk.Frame(keypad, bg=PANEL)
        workflow.pack(fill="x", pady=(0, 9))
        self.stage_labels = []
        for index, stage in enumerate(("面部取景", "键位校准", "密码输入")):
            if index:
                label(workflow, "›", size=12, color=MUTED, bg=PANEL).pack(side="left", padx=5)
            step = label(workflow, stage, size=10, bold=True, bg=WELL, color=MUTED, padx=11, pady=5)
            step.pack(side="left")
            self.stage_labels.append(step)
        self.pin_hint = label(workflow, bg=PANEL, color=MUTED, size=10)
        self.pin_hint.pack(side="right", padx=4)
        self.update_pin_hint()

        pin_row = tk.Frame(keypad, bg=WELL, highlightthickness=1, highlightbackground=KEY_BORDER)
        pin_row.pack(fill="x", pady=(0, 8))
        label(pin_row, "密码", bg=WELL, color=MUTED, bold=True).pack(side="left", padx=(13, 12))
        self.mask = label(pin_row, size=19, bg=WELL, color=ACCENT)
        self.mask.pack(side="left", pady=5)
        self.clear_button = button(pin_row, "清空", self.clear)
        self.clear_button.pack(side="right", padx=8, pady=5)
        self.session_button = button(pin_row, "进入密码输入", self.toggle_input, primary=True)
        self.session_button.pack(side="right", pady=5)

        self.calibration_hint = label(keypad, bg=PANEL, color=ACCENT, size=15, bold=True,
                                     width=1, height=1, padx=12, pady=7)
        self.pad_area = tk.Frame(keypad, bg=PANEL)
        self.pad_area.pack(fill="both", expand=True)
        self.pad = tk.Canvas(self.pad_area, width=PAD_WIDTH, height=PAD_HEIGHT, bg=PANEL, highlightthickness=0)
        self.pad.pack(fill="both", expand=True)
        self.pad.bind("<Button-1>", self.click_key)
        self.pad.bind("<Configure>", self.resize_pad)
        self.pointing_preview = tk.Frame(self.pad_area, bg=WELL, padx=8, pady=8, highlightthickness=1,
                                          highlightbackground=KEY_BORDER)
        label(self.pointing_preview, "手部取景", bg=WELL, size=11, bold=True).pack(anchor="w", pady=(0, 6))
        preview_width, preview_height = (ceil(dim / 2) for dim in PREVIEW_SIZE)
        self.pointing_video = tk.Canvas(self.pointing_preview, width=preview_width, height=preview_height,
                                        bg=BG, highlightthickness=0)
        self.pointing_video.pack()
        self.pointing_image = self.pointing_video.create_image(0, 0, anchor="nw")
        self.pointing_placeholder = self.pointing_video.create_text(
            preview_width // 2, preview_height // 2, text="正在连接摄像头…", fill=MUTED, font=(FONT, 10),
        )
        label(self.pointing_preview, "绿点标出食指指尖", bg=WELL, color=MUTED, size=10).pack(anchor="w", pady=(6, 0))
        status = tk.Frame(keypad, bg=WELL, padx=12, pady=2)
        status.pack(fill="x", pady=(8, 0))
        self.tracking = label(status, size=10, bg=WELL, color=ACCENT, width=30, height=2, wraplength=235,
                              justify="right", anchor="e")
        self.tracking.pack(side="right", padx=(8, 0))
        self.result = label(status, size=11, anchor="w", justify="left", wraplength=PAD_WIDTH - 275,
                            height=2, bg=WELL)
        self.result.pack(side="left", fill="x", expand=True)

        help_row = tk.Frame(keypad, bg=PANEL)
        help_row.pack(fill="x", pady=(7, 0))
        self.spacing_button = button(help_row, "键距：紧凑" if self.compact_keys else "键距：宽距", self.toggle_spacing)
        self.spacing_button.pack(side="right")
        self.recalibrate_button = button(help_row, "重新校准", self.recalibrate)
        retry_slot = tk.Frame(help_row, bg=PANEL)
        retry_slot.pack(side="right", padx=8)
        self.retry_button = button(retry_slot, "只重测标记键", lambda: self.start_calibration(retry=True))
        retry_slot.configure(width=self.retry_button.winfo_reqwidth(), height=self.retry_button.winfo_reqheight())
        retry_slot.pack_propagate(False)
        self.instructions = label(help_row, bg=PANEL, color=MUTED, wraplength=PAD_WIDTH - 280,
                                  justify="left", anchor="w", height=2)
        self.instructions.pack(side="left", fill="x", expand=True, padx=(4, 0))

        width, height = PREVIEW_SIZE
        self.alignment_panel = tk.Frame(self.pad, bg=WELL, padx=14, pady=10, highlightthickness=1,
                                        highlightbackground=KEY_BORDER)
        label(self.alignment_panel, "面部对准", size=13, bold=True, bg=WELL).pack(pady=(0, 8))
        self.alignment_guide = label(self.alignment_panel, bg=WELL, color=TEXT, size=11, justify="center", height=2)
        self.alignment_guide.pack(pady=(0, 8))
        camera_well = tk.Frame(self.alignment_panel, bg=KEY_BORDER, padx=1, pady=1)
        camera_well.pack()
        self.preview = tk.Canvas(camera_well, width=width, height=height, bg=WELL, highlightthickness=0)
        self.preview.pack()
        self.preview_image = self.preview.create_image(0, 0, anchor="nw")
        self.preview_placeholder = self.preview.create_text(
            width // 2, height // 2, text="正在获取画面…", font=(FONT, 11), fill=MUTED,
        )
        left_edge, top_edge, right_edge, bottom_edge = ALIGNMENT_BOX
        self.preview_bounds = (0, 0, width, height)
        self.alignment_box = self.preview.create_rectangle(
            left_edge * width, top_edge * height, right_edge * width, bottom_edge * height,
            outline=ACCENT, width=2, state="hidden",
        )
        self.alignment_bar = self.preview.create_rectangle(
            0, 0, 0, 0, fill=ACCENT, outline="", state="hidden",
        )
        label(self.alignment_panel, "双眼特写", size=10, bold=True, bg=WELL).pack(anchor="w", pady=(8, 4))
        eye_width, eye_height = EYE_PREVIEW_SIZE
        eye_well = tk.Frame(self.alignment_panel, bg=KEY_BORDER, padx=1, pady=1)
        eye_well.pack()
        self.eye_preview = tk.Canvas(eye_well, width=eye_width, height=eye_height, bg=WELL,
                                     highlightthickness=0)
        self.eye_preview.pack()
        self.eye_preview_image = self.eye_preview.create_image(0, 0, anchor="nw")
        self.eye_preview_hint = self.eye_preview.create_text(
            eye_width // 2, eye_height // 2, text="识别到双眼后自动放大",
            font=(FONT, 10), fill=MUTED,
        )
        self.calibration_preview = tk.Canvas(self.pad, bg=WELL, highlightthickness=1,
                                             highlightbackground=KEY_BORDER)
        self.calibration_image = self.calibration_preview.create_image(0, 0, anchor="nw")

        root.bind("<KeyPress>", self.handle_key)
        self.keyboard_mode()
        if self.pin_load_failed:
            self.set_status("无法读取上次保存的密码，请点击「设置密码」。", ERROR)
        root.attributes("-fullscreen", True)
        self.poll_camera()

    def set_status(self, message: str, color: str = MUTED):
        self.result.configure(text=message, fg=color)

    def update_stage(self):
        stages = ("手部取景", "食指选键", "密码输入") if self.mode == "pointing" else (
            "面部取景", "键位校准", "密码输入",
        )
        phase = None
        if self.input_active or self.success_visible:
            phase = 2
        elif self.mode == "pointing":
            phase = 1 if self.pointing_ready else 0
        elif self.mode == "starting" or self.alignment is not None:
            phase = 0
        elif self.mode in ("calibrating", "waiting", "gaze"):
            phase = 1
        for index, step in enumerate(self.stage_labels):
            step.configure(text=stages[index])
            if index == phase:
                step.configure(bg=ACCENT_BG, fg=ACCENT)
            elif self.mode == "gaze" and phase is not None and index < phase:
                step.configure(bg=KEY_BG, fg=TEXT)
            else:
                step.configure(bg=WELL, fg=MUTED)
        calibrating = self.mode == "calibrating"
        self.calibration_hint.configure(
            text="朝亮点摆一下头，让不同键位更容易区分。" if calibrating else "",
            bg=ACCENT_BG if calibrating else PANEL,
        )

    def update_mask(self):
        self.mask.configure(text=" ".join("●" * len(self.buffer) + "○" * (self.pin_length - len(self.buffer))))

    @property
    def pin_length(self):
        return self.pin_verifier.length if self.pin_verifier is not None else len(DEFAULT_PIN)

    def update_pin_hint(self):
        if self.pin_load_failed:
            text = "请重新设置密码"
        elif self.pin_verifier is None:
            text = f"演示密码 {DEFAULT_PIN}"
        else:
            text = "使用已保存的密码"
        self.pin_hint.configure(text=text)

    def clear(self):
        self.buffer = ""
        self.update_mask()
        if self.input_active:
            self.set_status("密码输入中")
        elif self.mode in ("keyboard", "gaze", "pointing"):
            self.set_status("待机 · 点击「进入密码输入」或按 F2")

    def set_input(self, active: bool, *, preserve_pin=False):
        input_ready = self.mode in ("keyboard", "gaze") or self.mode == "pointing" and self.pointing_ready
        if active and (not input_ready or self.editing):
            return
        was_overlay = self.success_visible or self.alignment is not None
        self.success_visible = False
        self.alignment = None
        self.hide_camera_preview()
        self.input_active = active
        self.dwell = DwellSelector()
        self.focus = FocusSelector()
        self.focus_tentative = False
        self.update_stage()
        self.session_button.configure(
            text="退出密码输入" if active else "进入密码输入",
            state="normal" if input_ready else "disabled",
            bg=ACCENT if input_ready else KEY_BG,
        )
        self.clear_button.configure(state="normal" if active else "disabled")
        if not preserve_pin:
            self.resume_pin = False
            self.clear()
        elif active:
            self.set_status("继续输入密码")
        if self.mode == "keyboard":
            self.instructions.configure(text=(
                "点击数字或使用键盘输入。\nEnter 确认，Backspace 退格，Esc 退出。"
                if active else "点击「进入密码输入」或按 F2 开始键盘演示。"
            ))
        elif self.mode == "gaze":
            horizontal, vertical = self.calibration.head_scale
            if horizontal and vertical:
                action = "让鼻尖和目光一起朝向目标键"
            elif horizontal:
                action = "左右可转头，上下用目光选键"
            elif vertical:
                action = "选上、下排时抬头或低头"
            else:
                action = "用目光看准目标键"
            self.instructions.configure(text=(
                f"尽量加大目光移动幅度。绿准星出现后停约 {DWELL_SECONDS:.1f} 秒。\n"
                f"连续输同一数字时，继续看约 {REPEAT_DWELL_SECONDS:.1f} 秒。"
                if active else f"{action}。\n先在待机页练习，看看绿色准星是否跟到目标键。"
            ))
        elif self.mode == "pointing":
            self.pointer = None
            self.pointer_time = None
            self.instructions.configure(text=(
                f"自然伸出食指，让准星对到数字并停稳约 {DWELL_SECONDS:.1f} 秒。\n"
                "重复同一键时，先移到键缝或收起食指稍停。"
                if active else "伸出食指，移动手调整准星。准备好后点击「进入密码输入」。"
            ))
        if was_overlay:
            self.draw_pad()

    def toggle_input(self):
        if self.input_active or self.alignment is not None:
            self.set_input(False)
        else:
            self.request_input()

    def request_input(self):
        if (self.mode == "keyboard" and self.pending_camera is None
                or self.mode == "pointing" and self.pointing_ready):
            self.set_input(True)
        elif self.mode == "gaze" and not self.editing and self.alignment is None:
            self.success_visible = False
            self.session_button.configure(text="取消识别")
            self.start_alignment()

    def start_alignment(self):
        self.alignment = PupilAlignment()
        self.update_stage()
        starting = self.mode == "starting"
        if starting and self.try_saved_calibration:
            guide = "正对屏幕，尽量坐回上次校准的位置。\n双眼对准后会检查能否沿用上次校准。"
        elif starting:
            guide = "尽量坐近一点，让双眼留在取景框内。\n校准时朝亮点的动作稍明显些，可随目光转头。"
        else:
            guide = "坐近一点，让双眼留在取景框内。\n选键时尽量加大目光移动幅度。"
        self.alignment_guide.configure(text=guide)
        self.resize_alignment_preview()
        self.alignment_panel.place(relx=0.5, rely=0.5, anchor="center")
        self.preview.itemconfigure(self.alignment_box, state="normal", outline=MUTED)
        if self.camera is not None:
            self.camera.preview_enabled.set()
        self.tracking.configure(text="正在对准面部")
        self.instructions.configure(text=(
            "在双眼留在取景框内的前提下，尽量坐近一点。"
            if starting else "让双眼进入预览框。跟踪稳定后开始输入密码。"
        ))
        self.set_status("正在对准 · 请看中央取景框")
        self.draw_pad()

    def hide_camera_preview(self):
        if isinstance(self.camera, Camera):
            self.camera.preview_enabled.clear()
        self.alignment_panel.place_forget()
        self.calibration_preview.place_forget()
        self.preview.itemconfigure(self.preview_image, image="")
        self.preview.itemconfigure(self.preview_placeholder, state="normal")
        self.preview.itemconfigure(self.alignment_box, state="hidden")
        self.preview.itemconfigure(self.alignment_bar, state="hidden")
        self.calibration_preview.itemconfigure(self.calibration_image, image="")
        self.photo = None
        self.calibration_photo = None
        self.small_face_since = None
        self.last_distance_frame = None
        self.show_eye_preview(None)

    def enter(self, key: str):
        if not self.input_active:
            return
        if key == "enter":
            if self.pin_load_failed:
                self.set_status("无法读取上次保存的密码，请点击「设置密码」。", ERROR)
                return
            if len(self.buffer) != self.pin_length:
                self.set_status(f"请输入 {self.pin_length} 位数字后确认", ERROR)
                return
            matches = (self.pin_verifier.matches(self.buffer) if self.pin_verifier is not None
                       else compare_digest(self.buffer, DEFAULT_PIN))
            if matches:
                self.show_success()
            else:
                self.buffer = ""
                self.update_mask()
                self.set_status("密码错误，请重试", ERROR)
        elif key == "delete":
            self.buffer = self.buffer[:-1]
            self.update_mask()
            self.set_status("请输入密码")
        elif len(self.buffer) == self.pin_length:
            self.set_status("密码位数已满，请确认或退格")
        else:
            self.buffer += key
            self.update_mask()
            self.set_status("请选择确认" if len(self.buffer) == self.pin_length else "请输入密码")

    def show_success(self):
        self.set_input(False)
        self.success_visible = True
        self.update_stage()
        self.session_button.configure(text="再次输入")
        self.instructions.configure(text="本次验证已完成。\n按 Esc 返回待机。")
        self.set_status("验证通过", ACCENT)
        self.draw_pad()

    def set_pin(self):
        self.editing = True
        self.dwell.reset_fixation()
        try:
            pin = simpledialog.askstring(
                "设置密码", "输入 4 到 8 位数字，之后打开程序仍使用这个密码", parent=self.root, show="●",
            )
            if pin is None:
                return
            if not valid_pin(pin):
                self.set_status("密码须为 4 到 8 位数字。", ERROR)
                return
            confirmation = simpledialog.askstring("设置密码", "再输入一次新密码", parent=self.root, show="●")
            if confirmation is None:
                return
            if pin != confirmation:
                self.set_status("两次输入不同，请重新设置。", ERROR)
                return
            try:
                self.pin_verifier = save_pin(pin)
            except OSError:
                self.set_status("无法保存密码，请检查程序所在文件夹的写入权限。", ERROR)
                return
            self.pin_load_failed = False
            self.update_pin_hint()
            if self.success_visible:
                self.set_input(False)
            else:
                self.clear()
            self.set_status("密码已保存，下次打开仍可使用。", ACCENT)
        finally:
            self.editing = False

    def click_key(self, event):
        if self.mode != "keyboard" or not self.input_active or self.editing:
            return
        key = self.key_at(event.x, event.y)
        if key is not None:
            self.enter(key)

    def key_at(self, x, y):
        width, height, gap_x, gap_y, offset_x, offset_y = self.key_geometry()
        column, x = divmod(x - offset_x, width + gap_x)
        row, y = divmod(y - offset_y, height + gap_y)
        if 0 <= column < 3 and 0 <= row < 4 and x < width and y < height:
            return KEYS[int(row * 3 + column)]

    def handle_key(self, event):
        if self.editing:
            return
        if event.keysym == "F11":
            self.toggle_fullscreen()
            return "break"
        if self.mode == "gesture":
            if event.keysym == "F2":
                self.gesture_panel.start_verification()
                return "break"
            if event.keysym == "Escape":
                self.gesture_panel.cancel()
                return "break"
            return
        if event.keysym == "F2" and not self.input_active:
            self.request_input()
            return "break"
        if event.keysym == "Escape" and (self.input_active or self.alignment is not None
                                         or self.success_visible or self.resume_pin):
            if self.mode == "starting":
                self.keyboard_mode()
            else:
                self.set_input(False)
            return "break"
        if self.mode != "keyboard" or not self.input_active:
            return
        special = {"BackSpace": "delete", "Return": "enter", "KP_Enter": "enter"}
        if event.keysym in special:
            self.enter(special[event.keysym])
        elif event.char and event.char in "0123456789":
            self.enter(event.char)
        elif event.keysym == "Delete":
            self.clear()

    def keyboard_mode(self, *, keep_pin=False):
        self.pending_camera = None
        if self.camera is not None:
            self.camera.stop.set()
        if self.mode == "gesture":
            self.gesture_panel.wait_for_camera()
            self.gesture_panel.pack_forget()
            self.keypad.pack(fill="both", expand=True)
            self.gesture_button.configure(bg=KEY_BG, fg=TEXT)
            self.pin_button.configure(state="normal")
        self.mode = "keyboard"
        self.pointing_ready = False
        self.calibration_hint.pack_forget()
        self.pointing_preview.pack_forget()
        self.reset_pointing_preview("正在连接摄像头…")
        self.pointing_button.configure(bg=KEY_BG, fg=TEXT)
        self.calibrator = None
        self.calibration = None
        self.calibration_positions = None
        self.calibration_reference = None
        self.try_saved_calibration = False
        self.failed_keys = ()
        self.retry_button.pack_forget()
        self.recalibrate_button.pack_forget()
        self.eye_button.configure(bg=ACCENT, fg=BG)
        self.tracking.configure(text="键盘演示")
        self.set_input(False, preserve_pin=keep_pin)
        self.draw_pad()

    def pause_pin_for_switch(self):
        keep_pin = self.resume_pin or self.input_active and self.mode in ("gaze", "pointing")
        self.keyboard_mode(keep_pin=keep_pin)
        self.resume_pin = keep_pin

    def open_eye_input(self):
        if self.mode not in ("keyboard", "gesture", "pointing") or self.pending_camera == "eye":
            return
        if self.mode in ("gesture", "pointing"):
            self.pause_pin_for_switch()
        if self.camera is not None and self.camera.thread.is_alive():
            self.pending_camera = "eye"
            self.session_button.configure(state="disabled")
            self.instructions.configure(text="请让双眼进入取景框，准备校准。")
            self.set_status("正在切换到眼控输入…")
            return
        self.start_camera()

    def start_camera(self):
        self.mode = "starting"
        self.try_saved_calibration = (self.saved_calibration is not None
                                      and self.saved_calibration.camera_index == self.camera_index)
        # Reserve the hint row before calibration so showing it cannot move the keys.
        self.calibration_hint.pack(before=self.pad_area, fill="x")
        self.camera = Camera(self.camera_index, show_preview=False)
        self.camera.thread.start()
        self.set_input(False, preserve_pin=self.resume_pin)
        self.start_alignment()

    def open_pointing_input(self):
        if self.mode == "pointing" and (self.pending_camera == "pointing" or self.pointing_ready):
            return
        self.pause_pin_for_switch()
        self.mode = "pointing"
        self.pointing_preview.pack(side="right", anchor="n", padx=(12, 0), before=self.pad)
        self.eye_button.configure(bg=KEY_BG, fg=TEXT)
        self.pointing_button.configure(bg=ACCENT, fg=BG)
        self.set_input(False, preserve_pin=self.resume_pin)
        self.tracking.configure(text="手部摄像头连接中")
        self.set_status("正在切换到手势选数字…")
        self.pending_camera = "pointing"

    def open_gesture_input(self):
        if self.mode != "gesture":
            self.keyboard_mode()
            self.keypad.pack_forget()
            self.gesture_panel.pack(fill="both", expand=True)
            self.mode = "gesture"
            self.gesture_button.configure(bg=ACCENT, fg=BG)
            self.eye_button.configure(bg=KEY_BG, fg=TEXT)
            self.pin_button.configure(state="disabled")
        elif self.pending_camera == "gesture" or (
            self.camera is not None and self.camera.thread.is_alive() and not self.camera.stop.is_set()
        ):
            return
        self.gesture_panel.wait_for_camera()
        self.pending_camera = "gesture"

    def recalibrate(self):
        self.mode = "starting"
        self.try_saved_calibration = False
        self.calibration = None
        self.calibration_positions = None
        self.calibrator = None
        self.failed_keys = ()
        self.retry_button.pack_forget()
        self.set_input(False, preserve_pin=self.resume_pin)
        self.start_alignment()

    def start_calibration(self, now: float | None = None, *, retry=False):
        now = monotonic() if now is None else now
        if retry and self.mode == "waiting" and self.failed_keys:
            self.calibrator.retry(self.failed_keys, now)
        else:
            self.calibrator = Calibrator(now)
        self.mode = "calibrating"
        self.calibration_positions = self.key_positions()
        self.calibration_initial_count = len(self.calibrator.captured)
        self.failed_keys = ()
        self.retry_button.pack_forget()
        self.calibration = None
        if not self.recalibrate_button.winfo_manager():
            self.recalibrate_button.pack(side="right", padx=(0, 8))
        self.instructions.configure(text="让鼻尖和目光一起朝向亮点。\n对准后停稳，等亮点跳格再移动。")
        self.set_input(False, preserve_pin=self.resume_pin)
        if self.camera is not None:
            self.camera.preview_enabled.set()
        self.set_status(f"校准 1/{len(KEYS) - self.calibration_initial_count}   鼻尖朝向亮点")
        self.draw_pad(self.calibrator.target, 0)

    def can_restore_calibration(self, profile: CalibrationProfile, frame: Frame) -> bool:
        if (profile.camera_index != self.camera_index or profile.frame_size != frame.frame_size
                or profile.head_source != frame.head_source or profile.compact_keys != self.compact_keys
                or profile.fullscreen != self.fullscreen or frame.eyes is None):
            return False
        if any(abs(old - new) > KEY_POSITION_TOLERANCE
               for old, new in zip(profile.key_positions, self.key_positions())):
            return False
        if not profile.calibration.can_track(frame.point, frame.head):
            return False

        ref_span = abs(profile.eye_reference[0][0] - profile.eye_reference[1][0])
        span = abs(frame.eyes[0][0] - frame.eyes[1][0])
        if not 0.75 * ref_span <= span <= 1.35 * ref_span:
            return False
        if any(hypot(x - ref_x, y - ref_y) > 0.10
               for (x, y), (ref_x, ref_y) in zip(frame.eyes, profile.eye_reference)):
            return False

        # Check the neutral pose in the same units as the calibration used for key separation.
        if frame.head is not None and any(profile.calibration.head_scale):
            neutral, current = profile.neutral_head, frame.head
            scale, tolerance = profile.calibration.head_scale, 0.04
        else:
            neutral, current = profile.neutral_point, frame.point
            scale, tolerance = profile.calibration.scale, 0.025
        return neutral is None or current is None or all(
            abs(old - new) <= max(tolerance, 1.5 * step)
            for old, new, step in zip(neutral, current, scale) if step
        )

    def remember_calibration(self, calibration: Calibration, frame: Frame) -> str:
        if self.calibration_reference is None or self.calibration_positions is None or frame.frame_size is None:
            return "校准完成"
        if any(calibration.head_scale) and frame.head_source is None:
            return "校准完成"
        eyes, point, head = self.calibration_reference
        profile = CalibrationProfile(
            calibration=calibration, camera_index=self.camera_index, frame_size=frame.frame_size,
            head_source=frame.head_source, key_positions=self.calibration_positions, eye_reference=eyes,
            compact_keys=self.compact_keys, fullscreen=self.fullscreen, neutral_point=point, neutral_head=head,
        )
        self.saved_calibration = profile
        try:
            save_calibration_profile(profile)
        except (OSError, ValueError):
            return "校准完成，本次无法写入校准文件"
        return "校准完成，已保存"

    def finish_calibration(self, calibration: Calibration, message: str, *, reused=False):
        self.calibration = calibration
        self.calibrator = None
        self.mode = "gaze"
        self.smoothed = None
        self.smoothed_head = None
        self.last_valid = None
        if not self.recalibrate_button.winfo_manager():
            self.recalibrate_button.pack(side="right", padx=(0, 8))
        if reused and self.resume_pin:
            self.set_input(True, preserve_pin=True)
            self.resume_pin = False
            self.set_status(f"{message} · 继续输入密码", ACCENT)
        else:
            self.set_input(False, preserve_pin=self.resume_pin)
            if self.resume_pin:
                self.request_input()
            else:
                self.set_status(f"{message} · 点击「进入密码输入」或按 F2", ACCENT)
        self.draw_pad()

    def key_geometry(self):
        canvas_width, canvas_height = self.pad_size
        base_width, base_height, base_gap_x, base_gap_y = COMPACT_KEYS if self.compact_keys else WIDE_KEYS
        # Keep an outer gutter for a small preview in every phase.
        width_limit = max(1, canvas_width - 2 * min(80, canvas_width // 8))
        scale = min(width_limit / (3 * WIDE_KEYS[0] + 2 * WIDE_KEYS[2]), canvas_height / KEY_LAYOUT_HEIGHT, 2.0)
        width, height = max(1, int(base_width * scale)), max(1, int(base_height * scale))
        gap_x, gap_y = int(base_gap_x * scale), int(base_gap_y * scale)
        offset_x = (canvas_width - 3 * width - 2 * gap_x) // 2
        offset_y = (canvas_height - 4 * height - 3 * gap_y) // 2
        return width, height, gap_x, gap_y, offset_x, offset_y

    def key_positions(self):
        width, height, gap_x, gap_y, offset_x, offset_y = self.key_geometry()
        first_x = self.pad.winfo_rootx() + offset_x + width / 2
        first_y = self.pad.winfo_rooty() + offset_y + height / 2
        return first_x, first_y, first_x + 2 * (width + gap_x), first_y + 3 * (height + gap_y)

    def toggle_fullscreen(self):
        self.fullscreen = not self.fullscreen
        self.root.attributes("-fullscreen", self.fullscreen)
        self.fullscreen_button.configure(text="退出全屏" if self.fullscreen else "全屏")
        self.invalidate_calibration()

    def resize_pad(self, event):
        size = (event.width, event.height)
        if size == self.pad_size or min(size) < 32:
            return
        self.pad_size = size
        if self.mode == "pointing" or self.calibration_positions is not None and any(
            abs(old - new) > KEY_POSITION_TOLERANCE
            for old, new in zip(self.calibration_positions, self.key_positions())
        ):
            self.invalidate_calibration()
        else:
            if self.alignment is not None:
                self.resize_alignment_preview()
            self.draw_pad(self.highlight, self.progress)

    def toggle_spacing(self):
        self.compact_keys = not self.compact_keys
        self.spacing_button.configure(text="键距：紧凑" if self.compact_keys else "键距：宽距")
        self.invalidate_calibration()

    def invalidate_calibration(self):
        if self.mode == "pointing":
            self.pointer = None
            self.pointer_time = None
            self.dwell.reset_fixation()
            self.draw_pad()
            return
        if self.calibration_positions is not None:
            self.mode = "waiting"
            self.calibration = None
            self.calibrator = None
            self.calibration_positions = None
            self.failed_keys = ()
            self.retry_button.pack_forget()
            self.set_input(False)
            self.instructions.configure(text="键位布局已改变。准备好后，点击「重新校准」。")
            self.set_status("请按新的键位重新校准")
        self.draw_pad()

    def pause_calibration(self, error: CalibrationError):
        self.mode = "waiting"
        self.hide_camera_preview()
        self.update_stage()
        if len(error.keys) < len(KEYS):
            self.failed_keys = error.keys
            self.retry_button.pack(side="left", padx=(8, 0))
            self.instructions.configure(text="坐姿和键位布局都合适时，可只重测标记键。"
                                             "如果要调整坐姿，请选择「重新校准」。")
        else:
            self.calibrator = None
            self.calibration_positions = None
            self.instructions.configure(text="校准已暂停。准备好后，点击「重新校准」再试。")
        self.set_status(str(error), ERROR)
        self.draw_pad()

    def draw_pad(self, highlight=None, progress=0.0):
        self.highlight, self.progress = highlight, progress
        self.pad.delete("all")
        if self.success_visible:
            self.draw_success_panel()
            return
        if self.alignment is not None:
            return
        width, height, gap_x, gap_y, offset_x, offset_y = self.key_geometry()
        scale = height / (COMPACT_KEYS[1] if self.compact_keys else WIDE_KEYS[1])
        dot_radius = max(5, round(7 * scale))
        radius = min(width // 4, height // 4, max(5, round(13 * scale)))
        bar_inset = max(8, round(12 * scale))
        for index, key in enumerate(KEYS):
            row, column = divmod(index, 3)
            x = offset_x + column * (width + gap_x)
            y = offset_y + row * (height + gap_y)
            active = key == highlight
            border = ACCENT if active else ERROR if key in self.failed_keys else KEY_BORDER
            fill = ACCENT_BG if active or key == "enter" else WELL if key == "delete" else KEY_BG
            rounded_box(self.pad, x + 1, y + 1, width - 2, height - 2, radius,
                        fill=fill, outline=border)
            if self.mode == "calibrating" and active:
                cx, cy = x + width / 2, y + height / 2
                self.pad.create_oval(cx - dot_radius, cy - dot_radius, cx + dot_radius, cy + dot_radius,
                                     fill=ACCENT, outline="")
            else:
                font_size = max(10, round((15 if key in KEY_LABELS else 24) * scale))
                font = FONT if key in KEY_LABELS else NUMBER_FONT
                color = ACCENT if active or key == "enter" else MUTED if key == "delete" else TEXT
                self.pad.create_text(x + width / 2, y + height / 2,
                                     text=KEY_LABELS.get(key, key), fill=color, font=(font, font_size, "bold"))
                if active and self.mode == "gaze":
                    self.draw_focus_cursor(x, y, width, height, scale)
            if active and progress > 0:
                self.pad.create_line(
                    x + bar_inset, y + height - bar_inset,
                    x + bar_inset + (width - 2 * bar_inset) * progress, y + height - bar_inset,
                    fill=ACCENT, width=max(3, round(3 * scale)), capstyle="round",
                )
        if self.mode == "pointing":
            self.draw_pointing_cursor()

    def pointing_coordinates(self):
        x, y = self.pointer
        width, height, gap_x, gap_y, left, top = self.key_geometry()
        return left + x * (3 * width + 2 * gap_x - 1), top + y * (4 * height + 3 * gap_y - 1)

    def draw_pointing_cursor(self):
        self.pad.delete("pointing_cursor")
        if self.pointer is None:
            return
        x, y = self.pointing_coordinates()
        for color, thickness in ((BG, 4), (ACCENT, 2)):
            self.pad.create_oval(x - 9, y - 9, x + 9, y + 9, outline=color, width=thickness,
                                 tags=("pointing_cursor",))
        self.pad.create_oval(x - 2, y - 2, x + 2, y + 2, fill=ACCENT, outline="", tags=("pointing_cursor",))

    def draw_success_panel(self):
        canvas_width, canvas_height = self.pad_size
        cx, cy = canvas_width / 2, canvas_height / 2
        scale = min(canvas_width / 540, canvas_height / 300, 1.5)
        width, height = 510 * scale, 246 * scale
        left, top = cx - width / 2, cy - height / 2
        surface, rim, detail = "#12282C", "#4B887E", "#34565B"
        rounded_box(self.pad, left, top + 6 * scale, width, height, 18 * scale,
                    fill=BG, outline=BG)
        rounded_box(self.pad, left, top, width, height, 18 * scale, fill=surface, outline=rim)
        inset = 10 * scale
        rounded_box(self.pad, left + inset, top + inset, width - 2 * inset, height - 2 * inset,
                    12 * scale, fill=surface, outline=detail)
        for side in (-1, 1):
            for row in (-1, 1):
                self.draw_border_eye(cx + side * (width / 2 - 45 * scale),
                                     cy + row * (height / 2 - 36 * scale), scale, rim, surface)

        badge_y = cy - 54 * scale
        for radius, fill in ((35, detail), (28, ACCENT_BG)):
            r = radius * scale
            self.pad.create_oval(cx - r, badge_y - r, cx + r, badge_y + r, fill=fill, outline="")
        self.pad.create_line(cx - 12 * scale, badge_y, cx - 4 * scale, badge_y + 8 * scale,
                             cx + 14 * scale, badge_y - 10 * scale, fill=ACCENT,
                             width=max(2, round(4 * scale)), capstyle="round", joinstyle="round")
        self.pad.create_text(cx, cy + 16 * scale, text="密码正确", fill=TEXT,
                             font=(FONT, max(12, round(34 * scale)), "bold"), tags=("success_title",))
        self.pad.create_text(cx, cy + 65 * scale, text="按 F2 或点击「再次输入」", fill=MUTED,
                             font=(FONT, max(9, round(11 * scale))))

    def draw_border_eye(self, x, y, scale, color, surface):
        w, h = 18 * scale, 7 * scale
        self.pad.create_polygon(
            x - w, y, x - w, y, x - w / 2, y - h, x + w / 2, y - h, x + w, y,
            x + w, y, x + w / 2, y + h, x - w / 2, y + h,
            smooth=True, splinesteps=10, fill=surface, outline=color, width=1, tags=("border_eye",),
        )
        pupil = 3.3 * scale
        self.pad.create_oval(x - pupil, y - pupil, x + pupil, y + pupil, fill=color, outline="")

    def draw_focus_cursor(self, x, y, width, height, scale):
        radius = max(5, round(9 * scale))
        inset = max(radius + 4, round(19 * scale))
        cx, cy = x + width - inset, y + min(inset, height // 3)
        line_width = max(2, round(1.5 * scale))
        color = MUTED if self.focus_tentative else ACCENT
        self.pad.create_oval(cx - radius, cy - radius, cx + radius, cy + radius,
                             outline=color, fill=WELL, width=line_width, tags=("focus_cursor",))
        dot = max(2, round(2.4 * scale))
        self.pad.create_oval(cx - dot, cy - dot, cx + dot, cy + dot,
                             outline="", fill=color, tags=("focus_cursor",))
        tick = max(3, round(3 * scale))
        self.pad.create_line(cx - radius - tick, cy, cx - radius + tick, cy,
                             fill=color, width=line_width, tags=("focus_cursor",))
        self.pad.create_line(cx + radius - tick, cy, cx + radius + tick, cy,
                             fill=color, width=line_width, tags=("focus_cursor",))
        self.pad.create_line(cx, cy - radius - tick, cx, cy - radius + tick,
                             fill=color, width=line_width, tags=("focus_cursor",))
        self.pad.create_line(cx, cy + radius - tick, cx, cy + radius + tick,
                             fill=color, width=line_width, tags=("focus_cursor",))

    def show_eye_preview(self, data: bytes | None):
        if data is not None:
            self.eye_photo = tk.PhotoImage(data=data, format="ppm")
            if self.alignment_divisor > 1:
                self.eye_photo = self.eye_photo.subsample(self.alignment_divisor)
            self.eye_preview.itemconfigure(self.eye_preview_image, image=self.eye_photo)
            self.eye_preview.itemconfigure(self.eye_preview_hint, state="hidden")
        elif self.eye_photo is not None:
            self.eye_preview.itemconfigure(self.eye_preview_image, image="")
            self.eye_preview.itemconfigure(self.eye_preview_hint, state="normal")
            self.eye_photo = None

    def resize_alignment_preview(self):
        width, height = PREVIEW_SIZE
        eye_width, eye_height = EYE_PREVIEW_SIZE
        panel_padding = (self.alignment_panel.winfo_reqheight() - self.preview.winfo_reqheight()
                         - self.eye_preview.winfo_reqheight())
        available_width = max(1, self.pad_size[0] - 48)
        available_height = max(1, self.pad_size[1] - max(0, panel_padding) - 12)
        divisor = max(1, ceil(max(width, eye_width) / available_width),
                      ceil((height + eye_height) / available_height))
        if divisor == self.alignment_divisor:
            return
        self.alignment_divisor = divisor
        view_width, view_height = ceil(width / divisor), ceil(height / divisor)
        detail_width, detail_height = ceil(eye_width / divisor), ceil(eye_height / divisor)
        self.preview.configure(width=view_width, height=view_height)
        self.eye_preview.configure(width=detail_width, height=detail_height)
        self.preview.coords(self.preview_placeholder, view_width // 2, view_height // 2)
        self.eye_preview.coords(self.eye_preview_hint, detail_width // 2, detail_height // 2)
        self.position_alignment_box()

    def position_alignment_box(self):
        x, y, width, height = self.preview_bounds
        left, top, right, bottom = ALIGNMENT_BOX
        divisor = self.alignment_divisor
        self.preview.coords(self.alignment_box, (x + left * width) / divisor, (y + top * height) / divisor,
                            (x + right * width) / divisor, (y + bottom * height) / divisor)

    def show_alignment_preview(self, frame: Frame):
        if frame.preview is None:
            return
        self.photo = tk.PhotoImage(data=frame.preview, format="ppm")
        if self.alignment_divisor > 1:
            self.photo = self.photo.subsample(self.alignment_divisor)
        self.preview.itemconfigure(self.preview_image, image=self.photo)
        self.preview.itemconfigure(self.preview_placeholder, state="hidden")
        self.show_eye_preview(frame.eye_preview)
        if frame.preview_bounds != self.preview_bounds:
            self.preview_bounds = frame.preview_bounds
            self.position_alignment_box()

    def show_side_preview(self, preview: bytes | None):
        if preview is None:
            return
        _, _, _, _, gutter_width, _ = self.key_geometry()
        width, height = PREVIEW_SIZE
        available_width = max(1, gutter_width - 16)
        available_height = max(1, self.pad_size[1] - 16)
        divisor = max(2, ceil(width / available_width), ceil(height / available_height))
        photo = tk.PhotoImage(data=preview, format="ppm")
        self.calibration_photo = photo.subsample(divisor)
        self.calibration_preview.configure(width=self.calibration_photo.width(),
                                           height=self.calibration_photo.height())
        self.calibration_preview.itemconfigure(self.calibration_image, image=self.calibration_photo)
        self.calibration_preview.place(relx=1, x=-8, y=8, anchor="ne")

    def reset_pointing_preview(self, message):
        self.pointing_video.itemconfigure(self.pointing_image, image="")
        self.pointing_video.itemconfigure(self.pointing_placeholder, text=message, state="normal")
        self.pointing_photo = None

    def show_pointing_frame(self, frame: GestureFrame):
        self.pointing_photo = tk.PhotoImage(data=frame.preview, format="ppm").subsample(2)
        self.pointing_video.itemconfigure(self.pointing_image, image=self.pointing_photo)
        self.pointing_video.itemconfigure(self.pointing_placeholder, state="hidden")
        if self.editing or self.success_visible:
            return
        if not self.pointing_ready:
            self.pointing_ready = True
            resume = self.resume_pin
            self.set_input(resume, preserve_pin=resume)
            self.resume_pin = False
        now = frame.timestamp
        point = map_pointer(frame.pointer) if frame.pointer is not None else None
        if point is None or self.pointer_time is None or now - self.pointer_time > MAX_FRAME_GAP:
            self.pointer = point
        else:
            self.pointer = smooth_point(self.pointer, point, 0.65, now - self.pointer_time)
        self.pointer_time = now if point is not None else None
        self.tracking.configure(text=(
            "食指已识别" if point is not None else "伸出食指，移动手来控制准星"
        ))
        key = self.key_at(*self.pointing_coordinates()) if self.pointer is not None else None
        progress, selected = 0.0, None
        if self.input_active:
            progress, selected = self.dwell.update(now, key, tracked=frame.single_hand)
        if (key, progress) != (self.highlight, self.progress):
            self.draw_pad(key, progress)
        else:
            self.draw_pointing_cursor()
        if selected is not None:
            self.enter(selected)

    def face_looks_small(self, frame: Frame) -> bool:
        now = frame.timestamp
        if self.last_distance_frame is not None and now - self.last_distance_frame > MAX_FRAME_GAP:
            self.small_face_since = None
        self.last_distance_frame = now
        left, top, right, bottom = ALIGNMENT_BOX
        if frame.eyes is None or not all(left <= x <= right and top <= y <= bottom for x, y in frame.eyes):
            self.small_face_since = None
            return False
        (ax, ay), (bx, by) = frame.eyes
        _, _, width, height = frame.preview_bounds
        span = hypot(ax - bx, (ay - by) * height / max(1, width))
        if span >= SMALL_FACE_EYE_SPAN:
            self.small_face_since = None
            return False
        if self.small_face_since is None:
            self.small_face_since = now
        return now - self.small_face_since >= SMALL_FACE_HINT_SECONDS

    def show_frame(self, frame: Frame):
        if self.editing or self.success_visible:
            return

        now, point = frame.timestamp, frame.point
        if self.alignment is not None:
            self.show_alignment_preview(frame)
            starting = self.mode == "starting"
            eyes_tracked = point is not None if starting else self.calibration.can_track(point, None)
            head_tracked = frame.head is not None and (starting or self.calibration.head_ready)
            hint, progress = self.alignment.update(
                now, frame.eyes, eyes_tracked, head_tracked=head_tracked,
            )
            if starting and self.face_looks_small(frame):
                hint = "画面里的脸偏小，请稍微坐近"
            self.tracking.configure(text=hint)
            left, _, right, bottom = self.preview.coords(self.alignment_box)
            self.preview.itemconfigure(self.alignment_box, outline=ACCENT if progress else MUTED)
            self.preview.coords(self.alignment_bar, left, bottom + 6,
                                left + progress * (right - left), bottom + 10)
            self.preview.itemconfigure(self.alignment_bar, state="normal" if progress else "hidden")
            if progress >= 1:
                if starting:
                    self.calibration_reference = (frame.eyes, point, frame.head)
                    profile = self.saved_calibration if self.try_saved_calibration else None
                    self.try_saved_calibration = False
                    if profile is not None and self.can_restore_calibration(profile, frame):
                        self.calibration_positions = self.key_positions()
                        self.finish_calibration(profile.calibration, "已沿用上次校准", reused=True)
                    else:
                        self.start_calibration(now)
                else:
                    self.set_input(True, preserve_pin=self.resume_pin)
                    self.resume_pin = False
                    self.smoothed = None
                    self.smoothed_head = None
                    self.last_valid = None
                    self.set_status("对准完成，请开始输入密码", ACCENT)
            return
        if self.mode == "calibrating" and self.face_looks_small(frame):
            hint = "画面里的脸偏小，坐近后请重新校准"
        elif point is not None:
            hint = "双眼已识别"
        elif frame.head is not None:
            hint = "面部已识别"
        else:
            hint = "请面向摄像头"
        self.tracking.configure(text=hint)
        if self.mode == "calibrating":
            self.show_side_preview(frame.preview)
            try:
                progress, calibration = self.calibrator.update(now, point, frame.head)
            except CalibrationError as error:
                self.pause_calibration(error)
                return
            if calibration is None:
                step = len(self.calibrator.captured) - self.calibration_initial_count + 1
                total = len(KEYS) - self.calibration_initial_count
                if point is None and frame.head is None:
                    hint = "等待识别面部"
                elif now - self.calibrator.target_started < CALIBRATION_SETTLE:
                    hint = "鼻尖朝向亮点"
                else:
                    hint = "保持这个朝向"
                self.set_status(f"校准 {step}/{total}   {hint}")
                self.draw_pad(self.calibrator.target, progress)
                return
            self.finish_calibration(calibration, self.remember_calibration(calibration, frame))
            return
        if self.mode != "gaze":
            return
        tracked = self.calibration.can_track(point, frame.head)
        if not tracked:
            self.smoothed = None
            self.smoothed_head = None
            self.last_valid = None
        elif self.last_valid is None or now - self.last_valid > MAX_FRAME_GAP:
            self.smoothed = point
            self.smoothed_head = frame.head
        else:
            elapsed = now - self.last_valid
            self.smoothed = smooth_point(self.smoothed, point, 0.60, elapsed)
            self.smoothed_head = smooth_point(self.smoothed_head, frame.head, 0.45, elapsed)
        if tracked:
            self.last_valid = now
        candidate = self.calibration.select(self.smoothed, self.smoothed_head)
        key, confirmed = self.focus.update(now, candidate)
        tentative = key is not None and not confirmed
        style_changed = tentative != self.focus_tentative
        self.focus_tentative = tentative
        if not self.input_active:
            if style_changed or (key, 0.0) != (self.highlight, self.progress):
                self.draw_pad(key)
            return
        if not tracked:
            self.tracking.configure(text="跟踪中断，请让面部回到画面")
        elif not confirmed:
            self.tracking.configure(text="已识别，请朝向一个键并停稳")
        repeat_digit = key == self.buffer[-1:] and len(self.buffer) < self.pin_length
        progress, selected = self.dwell.update(now, key, tracked=tracked, confirmed=not tentative,
                                               repeat_digits=repeat_digit)
        if style_changed or (key, progress) != (self.highlight, self.progress):
            self.draw_pad(key, progress)
        if selected is not None:
            self.enter(selected)

    def poll_camera(self):
        if self.pending_camera is not None:
            if self.camera is None or not self.camera.thread.is_alive():
                requested = self.pending_camera
                self.pending_camera = None
                if requested in ("gesture", "pointing"):
                    self.camera = GestureCamera(self.camera_index, pointing=requested == "pointing")
                    self.camera.thread.start()
                else:
                    self.start_camera()
        elif self.camera is not None:
            if self.mode == "keyboard":
                if not self.camera.thread.is_alive():
                    self.camera = None
            elif self.mode == "gesture":
                message = self.camera.latest()
                if isinstance(message, str):
                    self.camera.stop.set()
                    self.gesture_panel.camera_error(message)
                elif isinstance(message, GestureFrame):
                    self.gesture_panel.show_frame(message)
            elif self.mode == "pointing":
                message = self.camera.latest()
                if isinstance(message, str):
                    self.camera.stop.set()
                    self.pointing_ready = False
                    self.resume_pin = self.resume_pin or self.input_active
                    self.set_input(False, preserve_pin=self.resume_pin)
                    self.reset_pointing_preview("摄像头未就绪")
                    self.tracking.configure(text="点击「手势选数字」重试")
                    self.set_status(message, ERROR)
                    self.draw_pad()
                elif isinstance(message, GestureFrame):
                    self.show_pointing_frame(message)
            else:
                message = self.camera.latest()
                if isinstance(message, str):
                    self.pause_pin_for_switch()
                    self.instructions.configure(text=message)
                    self.set_status("眼控摄像头不可用，可切换到「手势选数字」。", ERROR)
                elif isinstance(message, Frame):
                    self.show_frame(message)
                elif self.mode == "calibrating" and not self.editing:
                    timeout = self.calibrator.timeout_error(monotonic())
                    if timeout is not None:
                        self.pause_calibration(timeout)
        self.root.after(30, self.poll_camera)

    def close(self):
        if self.camera is not None:
            self.camera.stop.set()
        self.root.destroy()


def main():
    parser = argparse.ArgumentParser(description="Eye and hand controlled PIN entry demo")
    parser.add_argument("--camera", type=int, default=0, help="camera index (default: 0)")
    args = parser.parse_args()
    if args.camera < 0:
        parser.error("--camera must be 0 or greater")
    root = tk.Tk()
    EyePassword(root, args.camera)
    root.mainloop()


if __name__ == "__main__":
    main()
