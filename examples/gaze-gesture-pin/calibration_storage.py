"""Read and write the local eye calibration profile."""

import json
from dataclasses import asdict, dataclass
from math import isfinite
from pathlib import Path
from tempfile import NamedTemporaryFile

from gaze import KEYS, Calibration, EyeCenters, Point

CALIBRATION_PATH = Path(__file__).resolve().with_name("gaze_calibration.json")
PROFILE_VERSION = 1
MAX_PROFILE_BYTES = 64 * 1024


@dataclass(frozen=True)
class CalibrationProfile:
    calibration: Calibration
    camera_index: int
    frame_size: tuple[int, int]
    head_source: str | None
    key_positions: tuple[float, float, float, float]
    eye_reference: EyeCenters
    compact_keys: bool
    fullscreen: bool
    neutral_point: Point | None = None
    neutral_head: Point | None = None


def _array(value, size):
    if not isinstance(value, list) or len(value) != size:
        raise ValueError("Invalid calibration array")
    return value


def _number(value):
    if type(value) not in (int, float) or not isfinite(value):
        raise ValueError("Invalid calibration number")
    return float(value)


def _point(value) -> Point:
    x, y = _array(value, 2)
    return _number(x), _number(y)


def _optional_point(value) -> Point | None:
    return None if value is None else _point(value)


def _signal(centers, scale, noise):
    scales = _point(scale)
    if not isinstance(centers, dict) or not isinstance(noise, dict) or centers.keys() != noise.keys():
        raise ValueError("Invalid calibration signal")
    if min(scales) < 0 or (any(scales) and not centers):
        raise ValueError("Invalid calibration scale")
    if centers and centers.keys() != set(KEYS):
        raise ValueError("Missing calibration keys")
    radius = {key: _number(value) for key, value in noise.items()}
    if any(value < 0 for value in radius.values()):
        raise ValueError("Invalid calibration spread")
    return {key: _point(value) for key, value in centers.items()}, scales, radius


def _calibration(data) -> Calibration:
    centers, scale, noise = _signal(data["centers"], data["scale"], data["noise"])
    head_centers, head_scale, head_noise = _signal(data["head_centers"], data["head_scale"], data["head_noise"])
    eye_fallback = data["eye_fallback_ready"]
    if (type(eye_fallback) is not bool or (centers and not all(scale))
            or (eye_fallback and not (centers and all(head_scale)))
            or (not centers and not all(head_scale))):
        raise ValueError("Invalid calibration tracking mode")
    calibration = Calibration(centers, scale, noise, head_centers, head_scale, head_noise, eye_fallback)
    if any(calibration.select(centers.get(key), head_centers.get(key)) != key for key in KEYS):
        raise ValueError("Invalid calibration key mapping")
    if eye_fallback:
        eyes_only = Calibration(centers=centers, scale=scale, noise=noise)
        if any(eyes_only.select(centers[key]) != key for key in KEYS):
            raise ValueError("Invalid fallback key mapping")
    return calibration


def load_calibration_profile() -> CalibrationProfile | None:
    try:
        with CALIBRATION_PATH.open("rb") as stream:
            contents = stream.read(MAX_PROFILE_BYTES + 1)
        if len(contents) > MAX_PROFILE_BYTES:
            return None
        data = json.loads(contents)
        version = data["version"]
        if type(version) is not int or version != PROFILE_VERSION:
            return None
        camera_index = data["camera_index"]
        width, height = _array(data["frame_size"], 2)
        if (type(camera_index) is not int or camera_index < 0 or type(width) is not int
                or type(height) is not int or min(width, height) <= 0):
            return None
        head_source = data["head_source"]
        if head_source not in (None, "matrix", "landmarks"):
            return None
        key_x, key_y, last_x, last_y = map(_number, _array(data["key_positions"], 4))
        if key_x >= last_x or key_y >= last_y:
            return None
        first_eye, second_eye = map(_point, _array(data["eye_reference"], 2))
        if (first_eye[0] == second_eye[0]
                or not all(0 <= coordinate <= 1 for eye in (first_eye, second_eye) for coordinate in eye)):
            return None
        compact_keys, fullscreen = data["compact_keys"], data["fullscreen"]
        if type(compact_keys) is not bool or type(fullscreen) is not bool:
            return None
        calibration = _calibration(data["calibration"])
        if any(calibration.head_scale) and head_source is None:
            return None
        return CalibrationProfile(
            calibration, camera_index, (width, height), head_source, (key_x, key_y, last_x, last_y),
            (first_eye, second_eye), compact_keys, fullscreen, _optional_point(data.get("neutral_point")),
            _optional_point(data.get("neutral_head")),
        )
    except (OSError, ValueError, TypeError, KeyError, OverflowError, RecursionError):
        return None


def save_calibration_profile(profile: CalibrationProfile) -> None:
    temporary = None
    try:
        with NamedTemporaryFile(mode="w", encoding="utf-8", dir=CALIBRATION_PATH.parent,
                                prefix=".gaze-calibration-", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            json.dump({"version": PROFILE_VERSION, **asdict(profile)}, stream, allow_nan=False)
        temporary.replace(CALIBRATION_PATH)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
