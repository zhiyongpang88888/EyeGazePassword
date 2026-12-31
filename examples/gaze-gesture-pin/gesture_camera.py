"""Capture a webcam preview and classify hand poses locally."""

from dataclasses import dataclass
from pathlib import Path
from queue import Empty, Full, Queue
from shutil import copyfileobj
from threading import Event, Thread
from time import monotonic
from urllib.request import urlopen
from zipfile import ZipFile

from camera import CAPTURE_SIZES, PREVIEW_SIZE
from gesture_password import GESTURES
from hand_pointer import POINTING_AREA, index_pointer

GESTURE_MODEL_PATH = Path(__file__).resolve().parent / "gesture_recognizer.task"
GESTURE_MODEL_URL = (
    "https://storage.googleapis.com/mediapipe-models/gesture_recognizer/"
    "gesture_recognizer/float16/1/gesture_recognizer.task"
)
MIN_GESTURE_SCORE = 0.60


def download_gesture_model():
    if GESTURE_MODEL_PATH.is_file():
        return
    partial = GESTURE_MODEL_PATH.with_suffix(".task.download")
    try:
        with urlopen(GESTURE_MODEL_URL, timeout=30) as source, partial.open("wb") as target:
            copyfileobj(source, target)
        with ZipFile(partial) as bundle:
            if bundle.testzip() is not None:
                raise ValueError("Incomplete hand gesture model")
        partial.replace(GESTURE_MODEL_PATH)
    finally:
        partial.unlink(missing_ok=True)


@dataclass
class GestureFrame:
    timestamp: float
    preview: bytes
    gesture: str | None
    hand_present: bool
    neutral: bool = False
    pointer: tuple[float, float] | None = None
    single_hand: bool = False


def recognize_pose(result) -> tuple[str | None, bool, bool]:
    hands = result.hand_landmarks
    if not hands:
        return None, False, True
    if len(hands) != 1 or not result.gestures or not result.gestures[0]:
        return None, True, False
    best = max(result.gestures[0], key=lambda category: category.score)
    if best.score < MIN_GESTURE_SCORE:
        return None, True, False
    name = best.category_name
    return (name if name in GESTURES else None), True, name == "None"


def draw_preview(cv2, rgb, hand, *, pointing=False, pointer=None) -> bytes:
    width, height = PREVIEW_SIZE
    frame_height, frame_width = rgb.shape[:2]
    scale = min(width / frame_width, height / frame_height)
    view_width, view_height = max(1, round(frame_width * scale)), max(1, round(frame_height * scale))
    left, top = (width - view_width) // 2, (height - view_height) // 2
    view = cv2.resize(rgb, (view_width, view_height), interpolation=cv2.INTER_AREA)
    if hand:
        x1 = max(0, int(min(point.x for point in hand) * view_width) - 8)
        x2 = min(view_width - 1, int(max(point.x for point in hand) * view_width) + 8)
        y1 = max(0, int(min(point.y for point in hand) * view_height) - 8)
        y2 = min(view_height - 1, int(max(point.y for point in hand) * view_height) + 8)
        if x1 < x2 and y1 < y2:
            cv2.rectangle(view, (x1, y1), (x2, y2), (95, 245, 204), 2)
    if pointing:
        x1, y1, x2, y2 = POINTING_AREA
        cv2.rectangle(view, (int(x1 * view_width), int(y1 * view_height)),
                      (int(x2 * view_width), int(y2 * view_height)), (220, 220, 220), 1)
        if pointer is not None:
            x, y = pointer
            center = (int(x * view_width), int(y * view_height))
            cv2.circle(view, center, 12, (12, 23, 36), -1)
            cv2.circle(view, center, 8, (95, 245, 204), -1)
    preview = cv2.copyMakeBorder(view, top, height - view_height - top, left, width - view_width - left,
                                 cv2.BORDER_CONSTANT, value=(12, 23, 36))
    return f"P6\n{width} {height}\n255\n".encode("ascii") + preview.tobytes()


class GestureCamera:
    def __init__(self, index: int, *, pointing=False):
        self.index = index
        self.pointing = pointing
        self.messages: Queue[GestureFrame | str] = Queue(maxsize=1)
        self.stop = Event()
        self.thread = Thread(target=self.run, daemon=True)

    def publish(self, message: GestureFrame | str):
        try:
            self.messages.put_nowait(message)
        except Full:
            self.latest()
            self.messages.put_nowait(message)

    def latest(self) -> GestureFrame | str | None:
        try:
            return self.messages.get_nowait()
        except Empty:
            return None

    def open_camera(self, cv2):
        for backend in (cv2.CAP_DSHOW, cv2.CAP_ANY):
            for width, height in CAPTURE_SIZES:
                if self.stop.is_set():
                    return None, None
                capture = cv2.VideoCapture(self.index, backend)
                keep_open = False
                try:
                    if not capture.isOpened():
                        break
                    capture.set(cv2.CAP_PROP_FRAME_WIDTH, width)
                    capture.set(cv2.CAP_PROP_FRAME_HEIGHT, height)
                    ok, frame = capture.read()
                    if ok and frame is not None:
                        keep_open = True
                        return capture, frame
                finally:
                    if not keep_open:
                        capture.release()
        return None, None

    def run(self):
        capture = None
        try:
            if not GESTURE_MODEL_PATH.is_file():
                self.publish("缺少手势模型，请先运行 setup.bat。")
                return
            import cv2
            import mediapipe as mp

            capture, frame = self.open_camera(cv2)
            if capture is None:
                if not self.stop.is_set():
                    self.publish("无法打开手势摄像头，请检查相机权限或占用情况。")
                return
            options = mp.tasks.vision.GestureRecognizerOptions(
                base_options=mp.tasks.BaseOptions(model_asset_buffer=GESTURE_MODEL_PATH.read_bytes()),
                running_mode=mp.tasks.vision.RunningMode.VIDEO,
                num_hands=2,
            )
            last_timestamp_ms = -1
            with mp.tasks.vision.GestureRecognizer.create_from_options(options) as recognizer:
                while not self.stop.is_set():
                    timestamp = monotonic()
                    stamp_ms = max(last_timestamp_ms + 1, int(timestamp * 1000))
                    last_timestamp_ms = stamp_ms
                    rgb = cv2.cvtColor(cv2.flip(frame, 1), cv2.COLOR_BGR2RGB)
                    result = recognizer.recognize_for_video(
                        mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb), stamp_ms,
                    )
                    name, hand_present, neutral = recognize_pose(result)
                    hand = result.hand_landmarks[0] if len(result.hand_landmarks) == 1 else None
                    frame_height, frame_width = rgb.shape[:2]
                    pointer = index_pointer(hand, frame_aspect=frame_width / frame_height) if self.pointing and hand else None
                    preview = draw_preview(cv2, rgb, hand, pointing=self.pointing, pointer=pointer)
                    self.publish(GestureFrame(timestamp, preview, name, hand_present, neutral, pointer, hand is not None))
                    ok, frame = capture.read()
                    if not ok or frame is None:
                        if not self.stop.is_set():
                            self.publish("手势摄像头画面中断，请重新开启。")
                        return
        except ImportError:
            self.publish("手势摄像头依赖未就绪，请运行 setup.bat。")
        except Exception as error:
            self.publish(f"手势摄像头或模型启动失败。\n{error}")
        finally:
            if capture is not None:
                capture.release()


if __name__ == "__main__":
    download_gesture_model()
    print(f"Gesture model ready: {GESTURE_MODEL_PATH.name}")
