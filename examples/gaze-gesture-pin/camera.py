"""Local webcam capture and MediaPipe iris tracking."""

from dataclasses import dataclass
from math import atan2, hypot, isfinite
from pathlib import Path
from queue import Empty, Full, Queue
from threading import Event, Thread
from time import monotonic
from urllib.request import urlopen
from zipfile import ZipFile

from gaze import EyeCenters, Point

MODEL_PATH = Path(__file__).resolve().parent / "face_landmarker.task"
MODEL_URL = (
    "https://storage.googleapis.com/mediapipe-models/face_landmarker/"
    "face_landmarker/float16/1/face_landmarker.task"
)
PREVIEW_SIZE = (432, 270)
EYE_PREVIEW_SIZE = (432, 100)
EYE_PREVIEW_GAP = 4
CAPTURE_SIZES = ((1280, 720), (960, 720))
HEAD_POSE_PROBE_FRAMES = 3
# Outer and inner corners, upper and lower lid, iris center.
EYES = ((33, 133, 159, 145, 468), (362, 263, 386, 374, 473))


def download_model():
    if MODEL_PATH.is_file():
        return
    partial_path = MODEL_PATH.with_suffix(".tmp")
    try:
        with urlopen(MODEL_URL, timeout=30) as response:
            partial_path.write_bytes(response.read())
        with ZipFile(partial_path) as bundle:
            if bundle.testzip() is not None:
                raise ValueError("人脸模型文件校验失败。")
        partial_path.replace(MODEL_PATH)
    finally:
        partial_path.unlink(missing_ok=True)


def measure_eyes(landmarks, width: int, height: int) -> tuple[Point | None, EyeCenters | None]:
    if len(landmarks) < 478:
        return None, None

    def pixel(index: int) -> Point:
        return landmarks[index].x * width, landmarks[index].y * height

    def iris_center(iris_id: int) -> Point:
        iris = pixel(iris_id)
        ring = [pixel(index) for index in range(iris_id + 1, iris_id + 5)]
        return ((4 * iris[0] + sum(x for x, _ in ring)) / 8,
                (4 * iris[1] + sum(y for _, y in ring)) / 8)

    first_iris, second_iris = (iris_center(eye[-1]) for eye in EYES)
    centers = ((first_iris[0] / width, first_iris[1] / height),
               (second_iris[0] / width, second_iris[1] / height))
    offsets = []
    for eye, (iris_x, iris_y) in zip(EYES, (first_iris, second_iris)):
        corner_a, corner_b, upper_id, lower_id, _ = eye
        left, right = pixel(corner_a), pixel(corner_b)
        upper, lower = pixel(upper_id), pixel(lower_id)
        if left[0] > right[0]:
            left, right = right, left
        dx, dy = right[0] - left[0], right[1] - left[1]
        width_squared = dx * dx + dy * dy
        if width_squared < 15 ** 2:
            return None, centers
        opening = ((lower[1] - upper[1]) * dx - (lower[0] - upper[0]) * dy) / width_squared
        if opening < 0.095:
            return None, centers
        offset_x = iris_x - (left[0] + right[0]) / 2
        offset_y = iris_y - (left[1] + right[1]) / 2
        offsets.append(((offset_x * dx + offset_y * dy) / width_squared,
                        (offset_y * dx - offset_x * dy) / width_squared))
    first, second = offsets
    if hypot(first[0] - second[0], first[1] - second[1]) > 0.28:
        return None, centers
    return ((first[0] + second[0]) / 2, (first[1] + second[1]) / 2), centers


def measure_head(landmarks, width: int, height: int) -> Point | None:
    # The nose relative to the cheek axis changes with head direction.
    if len(landmarks) <= 454:
        return None
    left, right = sorted((landmarks[234], landmarks[454]), key=lambda point: point.x)
    nose = landmarks[1]
    if not all(isfinite(value) for point in (left, right, nose) for value in (point.x, point.y)):
        return None
    if not (0 <= nose.x <= 1 and 0 <= nose.y <= 1):
        return None
    dx, dy = (right.x - left.x) * width, (right.y - left.y) * height
    span_squared = dx * dx + dy * dy
    if span_squared < 35 ** 2:
        return None
    center_x, center_y = (left.x + right.x) / 2, (left.y + right.y) / 2
    x, y = (nose.x - center_x) * width, (nose.y - center_y) * height
    return ((x * dx + y * dy) / span_squared + 0.25 * (center_x - 0.5),
            (y * dx - x * dy) / span_squared + 0.25 * (center_y - 0.5))


def measure_head_rotation(matrix) -> Point | None:
    try:
        if len(matrix) != 4 or any(len(row) != 4 for row in matrix):
            return None
        if not all(isfinite(value) for row in matrix for value in row):
            return None
        # The third column rotates the canonical face's forward axis into camera space.
        x, y, z = (float(matrix[row][2]) for row in range(3))
    except (TypeError, ValueError, OverflowError):
        return None
    length = hypot(x, y, z)
    if length < 1e-6 or z / length < 0.15:
        return None
    # Screen direction in radians: right and down are positive.
    return atan2(x, z), atan2(-y, hypot(x, z))


def eye_corner_centers(landmarks) -> EyeCenters:
    first, second = (
        ((landmarks[a].x + landmarks[b].x) / 2, (landmarks[a].y + landmarks[b].y) / 2)
        for a, b, *_ in EYES
    )
    return first, second


def make_eye_preview(cv2, rgb, landmarks, eyes: EyeCenters) -> bytes:
    frame_height, frame_width = rgb.shape[:2]
    preview_width, preview_height = EYE_PREVIEW_SIZE
    pane_width = (preview_width - EYE_PREVIEW_GAP) // 2
    panes = []

    for (corner_a, corner_b, *_), (iris_x, iris_y) in zip(EYES, eyes):
        a, b = landmarks[corner_a], landmarks[corner_b]
        center_x = (a.x + b.x) * frame_width / 2
        center_y = (a.y + b.y) * frame_height / 2
        span = hypot((a.x - b.x) * frame_width, (a.y - b.y) * frame_height)
        crop_width = max(1, min(round(span * 2.2), frame_width, frame_height * pane_width // preview_height))
        crop_height = max(1, round(crop_width * preview_height / pane_width))
        left = min(max(0, round(center_x - crop_width / 2)), frame_width - crop_width)
        top = min(max(0, round(center_y - crop_height / 2)), frame_height - crop_height)
        crop = rgb[top:top + crop_height, left:left + crop_width]
        interpolation = cv2.INTER_LINEAR if crop_width < pane_width else cv2.INTER_AREA
        pane = cv2.resize(crop, (pane_width, preview_height), interpolation=interpolation)
        marker_x = round((iris_x * frame_width - left) * pane_width / crop_width)
        marker_y = round((iris_y * frame_height - top) * preview_height / crop_height)
        if 0 <= marker_x < pane_width and 0 <= marker_y < preview_height:
            cv2.circle(pane, (marker_x, marker_y), 5, (16, 23, 32), 3, cv2.LINE_AA)
            cv2.circle(pane, (marker_x, marker_y), 5, (95, 245, 204), 1, cv2.LINE_AA)
        panes.append((center_x, pane))

    panes.sort(key=lambda item: item[0])
    left_pane = cv2.copyMakeBorder(panes[0][1], 0, 0, 0, EYE_PREVIEW_GAP,
                                  cv2.BORDER_CONSTANT, value=(16, 23, 32))
    eye_preview = cv2.hconcat((left_pane, panes[1][1]))
    header = f"P6\n{preview_width} {preview_height}\n255\n".encode("ascii")
    return header + eye_preview.tobytes()


@dataclass
class Frame:
    timestamp: float
    preview: bytes | None
    point: Point | None
    eyes: EyeCenters | None = None
    head: Point | None = None
    eye_preview: bytes | None = None
    preview_bounds: tuple[int, int, int, int] = (0, 0, *PREVIEW_SIZE)
    frame_size: tuple[int, int] | None = None
    head_source: str | None = None


class Camera:
    def __init__(self, index: int, *, show_preview: bool = True):
        self.index = index
        self.messages: Queue[Frame | str] = Queue(maxsize=1)
        self.stop = Event()
        self.preview_enabled = Event()
        if show_preview:
            self.preview_enabled.set()
        self.thread = Thread(target=self.run, daemon=True)

    def publish(self, message: Frame | str):
        try:
            self.messages.put_nowait(message)
        except Full:
            try:
                self.messages.get_nowait()
            except Empty:
                pass
            self.messages.put_nowait(message)

    def latest(self) -> Frame | str | None:
        try:
            return self.messages.get_nowait()
        except Empty:
            return None

    def run(self):
        capture = None
        try:
            import cv2
            import mediapipe as mp

            if not MODEL_PATH.is_file():
                self.publish("缺少人脸模型，请先运行 setup.bat。")
                return
            options = mp.tasks.vision.FaceLandmarkerOptions(
                base_options=mp.tasks.BaseOptions(model_asset_buffer=MODEL_PATH.read_bytes()),
                running_mode=mp.tasks.vision.RunningMode.VIDEO,
                num_faces=1,
                output_facial_transformation_matrixes=True,
            )
            backends = (cv2.CAP_DSHOW, cv2.CAP_ANY)
            camera_frame = None
            for backend in backends:
                for requested_width, requested_height in CAPTURE_SIZES:
                    if self.stop.is_set():
                        return
                    capture = cv2.VideoCapture(self.index, backend)
                    if not capture.isOpened():
                        capture.release()
                        break
                    capture.set(cv2.CAP_PROP_FRAME_WIDTH, requested_width)
                    capture.set(cv2.CAP_PROP_FRAME_HEIGHT, requested_height)
                    ok, first_frame = capture.read()
                    if ok and first_frame is not None:
                        camera_frame = first_frame
                        break
                    capture.release()
                if camera_frame is not None:
                    break
            else:
                self.publish("无法读取摄像头。请检查相机权限、设备编号或其他占用相机的程序。")
                return

            preview_width, preview_height = PREVIEW_SIZE
            ppm_header = f"P6\n{preview_width} {preview_height}\n255\n".encode("ascii")
            last_timestamp_ms = -1
            # A calibration must use the same head representation through capture and entry.
            head_source = None
            faces_without_rotation = 0
            with mp.tasks.vision.FaceLandmarker.create_from_options(options) as tracker:
                while not self.stop.is_set():
                    timestamp = monotonic()
                    rgb = cv2.cvtColor(cv2.flip(camera_frame, 1), cv2.COLOR_BGR2RGB)
                    height, width = rgb.shape[:2]
                    timestamp_ms = max(last_timestamp_ms + 1, int(timestamp * 1000))
                    result = tracker.detect_for_video(mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb),
                                                      timestamp_ms)
                    last_timestamp_ms = timestamp_ms
                    point = None
                    eyes = None
                    irises = None
                    head = None
                    if result.face_landmarks:
                        landmarks = result.face_landmarks[0]
                        point, irises = measure_eyes(landmarks, width, height)
                        if head_source != "landmarks":
                            matrices = getattr(result, "facial_transformation_matrixes", None)
                            if matrices is not None and len(matrices):
                                head = measure_head_rotation(matrices[0])
                                if head is not None:
                                    head_source = "matrix"
                        if head_source != "matrix":
                            fallback = measure_head(landmarks, width, height)
                            if head_source is None and fallback is not None:
                                faces_without_rotation += 1
                                if faces_without_rotation >= HEAD_POSE_PROBE_FRAMES:
                                    head_source = "landmarks"
                            if head_source == "landmarks":
                                head = fallback
                        eyes = irises
                        if head is not None and len(landmarks) > 362:
                            eyes = eye_corner_centers(landmarks)
                    packet = Frame(timestamp, None, point, eyes, head,
                                   frame_size=(width, height), head_source=head_source)
                    if self.preview_enabled.is_set():
                        if point is not None:
                            packet.eye_preview = make_eye_preview(cv2, rgb, landmarks, irises)
                        scale = min(preview_width / width, preview_height / height)
                        view_width, view_height = max(1, round(width * scale)), max(1, round(height * scale))
                        left, top = (preview_width - view_width) // 2, (preview_height - view_height) // 2
                        preview = cv2.resize(rgb, (view_width, view_height), interpolation=cv2.INTER_AREA)
                        if point is not None:
                            for x, y in irises:
                                cv2.circle(preview, (int(x * view_width), int(y * view_height)),
                                           3, (95, 245, 204), -1)
                        preview = cv2.copyMakeBorder(
                            preview, top, preview_height - view_height - top,
                            left, preview_width - view_width - left, cv2.BORDER_CONSTANT, value=(12, 23, 36),
                        )
                        packet.preview = ppm_header + preview.tobytes()
                        packet.preview_bounds = (left, top, view_width, view_height)
                    self.publish(packet)
                    ok, camera_frame = capture.read()
                    if not ok or camera_frame is None:
                        self.publish("相机画面中断，请检查设备后重新开启摄像头。")
                        return
        except ImportError as error:
            self.publish(f"相机依赖未就绪，请运行 setup.bat。\n{error}")
        except Exception as error:
            self.publish(f"摄像头或模型启动失败。\n{error}")
        finally:
            if capture is not None:
                capture.release()


if __name__ == "__main__":
    download_model()
    print(f"Face landmark model ready: {MODEL_PATH.name}")
