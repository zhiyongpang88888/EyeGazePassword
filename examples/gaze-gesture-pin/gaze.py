"""Camera-independent calibration and dwell selection."""

from dataclasses import dataclass, field
from math import hypot
from statistics import median

KEYS = ("1", "2", "3", "4", "5", "6", "7", "8", "9", "delete", "0", "enter")
CALIBRATION_SETTLE = 1.05
CALIBRATION_SAMPLE = 0.85
CALIBRATION_TARGET_TIMEOUT = 12.0
MAX_FRAME_GAP = 0.50
DWELL_SECONDS = 0.90
REPEAT_DWELL_SECONDS = 1.80
RELEASE_SECONDS = 0.25
FOCUS_CONFIRM_SECONDS = 0.10
FOCUS_HOLD_SECONDS = 0.38
KEY_CAPTURE_RADIUS = 0.80
ALIGNMENT_SECONDS = 0.8
ALIGNMENT_BOX = (0.09, 0.12, 0.91, 0.80)
HEAD_WEIGHT = 0.75
MIN_SIGNAL_SAMPLES = 4
KEY_GROUPS = (tuple(KEYS[col::3] for col in range(3)),
              tuple(KEYS[row:row + 3] for row in range(0, len(KEYS), 3)))

Point = tuple[float, float]
EyeCenters = tuple[Point, Point]


def median_point(points: list[Point]) -> Point:
    return median(x for x, _ in points), median(y for _, y in points)


def scaled_deltas(point: Point, center: Point, scale: Point) -> Point:
    sx, sy = scale
    return (abs(point[0] - center[0]) / sx if sx else 0.0,
            abs(point[1] - center[1]) / sy if sy else 0.0)


def sample_spread(points: list[Point], center: Point, scale: Point) -> float:
    distances = sorted(hypot(*scaled_deltas(point, center, scale)) for point in points)
    return distances[int(0.8 * (len(distances) - 1))]


class CalibrationError(ValueError):
    def __init__(self, message: str, keys: tuple[str, ...]):
        super().__init__(message)
        self.keys = keys


class PupilAlignment:
    def __init__(self):
        self.last_frame = None
        self.stable_since = None
        self.anchor = (0.0, 0.0)
        self.anchor_span = 0.0

    def update(self, now: float, eyes: EyeCenters | None, tracked: bool,
               *, head_tracked: bool = False) -> tuple[str, float]:
        gap = self.last_frame is not None and now - self.last_frame > MAX_FRAME_GAP
        self.last_frame = now
        if gap:
            self.stable_since = None

        left, top, right, bottom = ALIGNMENT_BOX
        if eyes is None:
            hint = "请面向摄像头，让双眼出现在框内"
        elif not all(left <= x <= right and top <= y <= bottom for x, y in eyes):
            hint = "请调整坐姿，让双眼进入框内"
        elif not (tracked or head_tracked):
            if abs(eyes[0][0] - eyes[1][0]) < 0.09:
                hint = "画面中的眼部细节不足，请试着稍微靠近"
            else:
                hint = "双眼跟踪不稳定，请检查眼镜反光或正面光线"
        else:
            hint = None
        if hint is not None:
            self.stable_since = None
            return hint, 0.0

        (ax, ay), (bx, by) = eyes
        center = ((ax + bx) / 2, (ay + by) / 2)
        span = abs(ax - bx)
        if (self.stable_since is None
                or hypot(center[0] - self.anchor[0], center[1] - self.anchor[1]) > 0.045
                or abs(span - self.anchor_span) > 0.035):
            self.stable_since = now
            self.anchor = center
            self.anchor_span = span
        hint = "已找到面部，请保持稳定" if head_tracked else "已找到双眼，请保持稳定"
        return hint, min((now - self.stable_since) / ALIGNMENT_SECONDS, 1.0)


@dataclass
class Calibration:
    centers: dict[str, Point] = field(default_factory=dict)
    scale: Point = (0.0, 0.0)
    noise: dict[str, float] = field(default_factory=dict)
    head_centers: dict[str, Point] = field(default_factory=dict)
    head_scale: Point = (0.0, 0.0)
    head_noise: dict[str, float] = field(default_factory=dict)
    eye_fallback_ready: bool = False

    @property
    def head_ready(self) -> bool:
        return all(self.head_scale)

    @classmethod
    def fit(cls, samples: dict[str, list[Point | None]],
            head_samples: dict[str, list[Point | None]] | None = None) -> "Calibration":
        calibration = cls()
        eye_points = {key: [point for point in samples[key] if point is not None] for key in KEYS}
        if all(len(points) >= MIN_SIGNAL_SAMPLES for points in eye_points.values()):
            calibration.fit_eyes(eye_points)
        head_samples = head_samples or {}
        head_points = {key: [point for point in head_samples.get(key, ()) if point is not None]
                       for key in KEYS}
        if all(len(points) >= MIN_SIGNAL_SAMPLES for points in head_points.values()):
            calibration.fit_head(head_points)
        if calibration.head_ready and calibration.centers:
            eye_only = cls(centers=calibration.centers, scale=calibration.scale, noise=calibration.noise)
            calibration.eye_fallback_ready = all(eye_only.validates_key(key, samples[key], []) for key in KEYS)
        if not calibration.centers and not calibration.head_ready:
            raise CalibrationError("动作幅度偏小。请随亮点轻转头，上排略抬头，下排略低头。", KEYS)
        unclear = tuple(key for key in KEYS if not calibration.validates_key(
            key, samples[key], head_samples.get(key, [])
        ))
        if unclear:
            raise CalibrationError("标出的键位动作相似或不稳定。请稍微拉开转头幅度。", unclear)
        return calibration

    def fit_eyes(self, samples: dict[str, list[Point]]):
        centers = {key: median_point(points) for key, points in samples.items()}
        columns, rows = (
            [median(centers[key][axis] for key in group) for group in groups]
            for axis, groups in enumerate(KEY_GROUPS)
        )
        scale = ((max(columns) - min(columns)) / 2, (max(rows) - min(rows)) / 3)
        if max(scale) < 0.0025:
            return
        self.centers = centers
        self.scale = (max(scale[0], 0.0025), max(scale[1], 0.0025))
        for key, center in centers.items():
            self.noise[key] = sample_spread(samples[key], center, self.scale)

    def validates_key(self, key: str, points: list[Point | None], heads: list[Point | None]) -> bool:
        if self.select(self.centers.get(key), self.head_centers.get(key)) != key:
            return False
        # Check different portions of the fixation for drift and overlap with adjacent keys.
        votes = 0
        count = max(len(points), len(heads))
        for part in range(3):
            start, end = count * part // 3, count * (part + 1) // 3
            eye_window = [point for point in points[start:end] if point is not None]
            head_window = [point for point in heads[start:end] if point is not None]
            eye = median_point(eye_window) if eye_window else None
            head = median_point(head_window) if head_window else None
            if self.select(eye, head) == key:
                votes += 1
        return votes >= 2

    def fit_head(self, samples: dict[str, list[Point]]):
        self.head_centers = {key: median_point(points) for key, points in samples.items()}
        scales = []
        for axis, groups in enumerate(KEY_GROUPS):
            centers = [median(self.head_centers[key][axis] for key in group) for group in groups]
            steps = [end - start for start, end in zip(centers, centers[1:])]
            typical_step = median(steps)
            noise = median(abs(point[axis] - self.head_centers[key][axis])
                           for key in KEYS for point in samples[key])
            # Use this axis only if the motion during calibration follows the keypad.
            if abs(typical_step) >= max(0.003, 3 * noise) and all(
                step * typical_step > 0 and abs(step) >= 0.35 * abs(typical_step) for step in steps
            ):
                scales.append(abs(typical_step))
            else:
                scales.append(0.0)
        self.head_scale = (scales[0], scales[1])
        for key, center in self.head_centers.items():
            self.head_noise[key] = sample_spread(samples[key], center, self.head_scale)

    def can_track(self, point: Point | None, head: Point | None) -> bool:
        if self.head_ready and head is not None:
            return True
        return point is not None and bool(self.centers) and (not self.head_ready or self.eye_fallback_ready)

    def select(self, point: Point | None, head: Point | None = None) -> str | None:
        if not self.can_track(point, head):
            return None
        key = self.rank_signals(point, head)
        if key is None and self.head_ready and head is not None and point is not None:
            key = self.rank_signals(None, head)
            if key is None and self.eye_fallback_ready:
                key = self.rank_signals(point, None)
        return key

    def rank_signals(self, point: Point | None, head: Point | None) -> str | None:
        ranked = []
        use_eyes = point is not None and bool(self.centers)
        use_head = head is not None and any(self.head_scale)
        for key in KEYS:
            iris = scaled_deltas(point, self.centers[key], self.scale) if use_eyes else (0.0, 0.0)
            pose = scaled_deltas(head, self.head_centers[key], self.head_scale) if use_head else (0.0, 0.0)
            if use_head and use_eyes:
                # Clamp large iris errors so glare cannot outweigh a clear head direction.
                score = hypot(*(HEAD_WEIGHT * h + (1 - HEAD_WEIGHT) * min(e, 1.0) if axis else e
                                for h, e, axis in zip(pose, iris, self.head_scale)))
            else:
                score = hypot(*(pose if use_head else iris))
            if use_head and self.head_ready:
                distance, noise = hypot(*pose), self.head_noise[key]
            else:
                distance, noise = score, self.noise[key]
            ranked.append((score, key, distance, noise))
        ranked.sort()
        score, key, distance, noise = ranked[0]
        second = ranked[1][0]
        if distance > max(KEY_CAPTURE_RADIUS, min(1.2, 2 * noise)):
            return None
        margin = max(0.08, min(0.18, 0.65 * noise))
        if second - score < margin:
            return None
        return key


class Calibrator:
    def __init__(self, now: float):
        self.target_started = now
        self.sample_started = None
        self.last_sample = None
        self.samples: list[Point | None] = []
        self.head_samples: list[Point | None] = []
        self.captured: dict[str, list[Point | None]] = {}
        self.head_captured: dict[str, list[Point | None]] = {}

    def retry(self, keys: tuple[str, ...], now: float):
        for key in keys:
            self.captured.pop(key, None)
            self.head_captured.pop(key, None)
        self.target_started = now
        self.last_sample = None
        self.sample_started = None
        self.samples.clear()
        self.head_samples.clear()

    @property
    def target(self) -> str:
        return next(key for key in KEYS if key not in self.captured)

    def timeout_error(self, now: float) -> CalibrationError | None:
        if now - self.target_started < CALIBRATION_TARGET_TIMEOUT:
            return None
        pending = tuple(key for key in KEYS if key not in self.captured)
        return CalibrationError("当前键位未采到足够的跟踪样本，校准已暂停。", pending)

    def update(self, now: float, point: Point | None,
               head: Point | None = None) -> tuple[float, Calibration | None]:
        timeout = self.timeout_error(now)
        if timeout is not None:
            raise timeout
        if now - self.target_started < CALIBRATION_SETTLE:
            return 0.0, None
        if self.last_sample is not None and now - self.last_sample > MAX_FRAME_GAP:
            self.samples.clear()
            self.head_samples.clear()
            self.sample_started = None
            self.last_sample = None
        if point is None and head is None:
            return 0.0, None
        self.last_sample = now
        if self.sample_started is None:
            self.sample_started = now
        self.samples.append(point)
        self.head_samples.append(head)
        progress = min((now - self.sample_started) / CALIBRATION_SAMPLE, 1.0)
        if progress < 1 or len(self.samples) < 6:
            return progress, None

        target = self.target
        self.captured[target] = self.samples
        self.head_captured[target] = self.head_samples
        self.samples = []
        self.head_samples = []
        self.sample_started = None
        self.last_sample = None
        self.target_started = now
        if len(self.captured) == len(KEYS):
            return 1.0, Calibration.fit(self.captured, self.head_captured)
        return 0.0, None


class FocusSelector:
    def __init__(self):
        self.key = None
        self.last_frame = None
        self.last_confirmed = None
        self.pending_key = None
        self.pending_since = None

    def update(self, now: float, candidate: str | None) -> tuple[str | None, bool]:
        if self.last_frame is not None and now - self.last_frame > MAX_FRAME_GAP:
            self.key = None
            self.pending_key = None
            self.last_confirmed = None
        self.last_frame = now

        if candidate is not None and candidate == self.key:
            self.pending_key = None
            self.last_confirmed = now
            return self.key, True
        if candidate is None:
            if self.pending_key is not None and now - self.pending_since > FOCUS_HOLD_SECONDS:
                self.pending_key = None
        elif candidate != self.pending_key or now - self.pending_since > MAX_FRAME_GAP:
            self.pending_key = candidate
            self.pending_since = now
        elif now - self.pending_since >= FOCUS_CONFIRM_SECONDS:
            self.key = candidate
            self.pending_key = None
            self.last_confirmed = now
            return self.key, True
        if self.last_confirmed is not None and now - self.last_confirmed > FOCUS_HOLD_SECONDS:
            self.key = None
        return self.key, False


class DwellSelector:
    def __init__(self):
        self.held_key = None
        self.last_frame = None
        self.reset_fixation()

    def reset_fixation(self):
        self.candidate = None
        self.candidate_since = None
        self.away_since = None
        self.paused_since = None

    def update(self, now: float, key: str | None, *, tracked: bool,
               confirmed: bool = True, repeat_digits: bool = False) -> tuple[float, str | None]:
        previous = self.last_frame
        if previous is not None and now - previous > MAX_FRAME_GAP:
            self.reset_fixation()
        self.last_frame = now
        if not tracked and self.candidate is not None and self.candidate == self.held_key:
            self.reset_fixation()
            return 0.0, None
        if not confirmed:
            if self.paused_since is None:
                self.paused_since = previous if previous is not None else now
            self.away_since = None
            if self.candidate_since is None:
                return 0.0, None
            duration = REPEAT_DWELL_SECONDS if self.candidate == self.held_key else DWELL_SECONDS
            progress = min((self.paused_since - self.candidate_since) / duration, 1.0)
            return progress, None
        if self.paused_since is not None:
            pause = now - self.paused_since
            if pause > FOCUS_HOLD_SECONDS:
                self.reset_fixation()
            elif self.candidate_since is not None:
                self.candidate_since += pause
            self.paused_since = None
        if not tracked:
            self.reset_fixation()
            return 0.0, None

        repeating = key is not None and key == self.held_key
        if repeating:
            if not repeat_digits or not key.isdecimal():
                self.reset_fixation()
                return 0.0, None
            self.away_since = None
        elif self.held_key is not None:
            # Tracking loss does not release the last key. Moving away does.
            if self.away_since is None:
                self.away_since = now
            if now - self.away_since >= RELEASE_SECONDS:
                self.held_key = None
                self.away_since = None

        if key != self.candidate:
            self.candidate = key
            self.candidate_since = now
        if key is None:
            return 0.0, None

        duration = REPEAT_DWELL_SECONDS if repeating else DWELL_SECONDS
        progress = min((now - self.candidate_since) / duration, 1.0)
        if progress == 1.0:
            self.held_key = key
            self.reset_fixation()
            return progress, key
        return progress, None
