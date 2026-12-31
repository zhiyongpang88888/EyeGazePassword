"""Session-only gesture enrollment and held-gesture entry."""

from dataclasses import dataclass
from hmac import compare_digest
from typing import Literal

GESTURES = {
    "Closed_Fist": "握拳",
    "Open_Palm": "张开手掌",
    "Pointing_Up": "食指向上",
    "Thumb_Down": "拇指向下",
    "Thumb_Up": "拇指向上",
    "Victory": "剪刀手",
    "ILoveYou": "拇指、食指、小指伸出",
}
PASSWORD_LENGTH = 4
DWELL_SECONDS = 0.75
NEUTRAL_RELEASE_SECONDS = 0.32
MAX_FRAME_GAP = 0.50

_GESTURE_CODES = {gesture: index for index, gesture in enumerate(GESTURES, start=1)}
GestureMode = Literal["idle", "enroll", "confirm", "verify"]
GestureEvent = Literal["confirm_enrollment", "enrolled", "enrollment_mismatch", "verified", "wrong_password"]


@dataclass(frozen=True)
class GestureUpdate:
    gesture: str | None
    progress: float = 0.0
    waiting_for_neutral: bool = False
    event: GestureEvent | None = None


class GesturePassword:
    def __init__(self):
        self._password: bytes | None = None
        self._first_round: bytes | None = None
        self._entered = bytearray()
        self.mode: GestureMode = "idle"
        self._last_frame: float | None = None
        self._candidate: str | None = None
        self._candidate_since: float | None = None
        self._held_gesture: str | None = None
        self._neutral_since: float | None = None

    @property
    def has_password(self) -> bool:
        return self._password is not None

    @property
    def entered_count(self) -> int:
        return len(self._entered)

    def start_enrollment(self):
        self.cancel()
        self.mode = "enroll"

    def start_verification(self) -> bool:
        if self._password is None:
            return False
        self.cancel()
        self.mode = "verify"
        return True

    def cancel(self):
        self.mode = "idle"
        self._entered.clear()
        self._first_round = None
        self._last_frame = None
        self._held_gesture = None
        self._reset_timing()

    def _reset_timing(self):
        self._candidate = None
        self._candidate_since = None
        self._neutral_since = None

    def update(self, timestamp: float, gesture: str | None, *, neutral: bool = True) -> GestureUpdate:
        if gesture is not None and gesture not in GESTURES:
            gesture = None
            neutral = False
        if self.mode == "idle":
            return GestureUpdate(gesture)
        if self._last_frame is not None:
            if timestamp <= self._last_frame:
                return GestureUpdate(gesture)
            if timestamp - self._last_frame > MAX_FRAME_GAP:
                self._reset_timing()
        self._last_frame = timestamp

        if gesture is None:
            self._candidate = None
            self._candidate_since = None
            if not neutral:
                self._neutral_since = None
            elif self._held_gesture is not None:
                if self._neutral_since is None:
                    self._neutral_since = timestamp
                elif timestamp - self._neutral_since >= NEUTRAL_RELEASE_SECONDS:
                    self._held_gesture = None
            return GestureUpdate(None, waiting_for_neutral=self._held_gesture is not None)

        self._neutral_since = None
        if gesture == self._held_gesture:
            self._candidate = None
            self._candidate_since = None
            return GestureUpdate(gesture, waiting_for_neutral=True)
        if gesture != self._candidate or self._candidate_since is None:
            self._candidate = gesture
            self._candidate_since = timestamp

        progress = min((timestamp - self._candidate_since) / DWELL_SECONDS, 1.0)
        if progress < 1.0:
            return GestureUpdate(gesture, progress=progress)

        self._held_gesture = gesture
        self._reset_timing()
        event = self._commit(gesture)
        return GestureUpdate(gesture, progress=1.0, event=event)

    def _commit(self, gesture: str) -> GestureEvent | None:
        self._entered.append(_GESTURE_CODES[gesture])
        if len(self._entered) < PASSWORD_LENGTH:
            return None

        sequence = bytes(self._entered)
        self._entered.clear()
        if self.mode == "enroll":
            self._first_round = sequence
            self.mode = "confirm"
            return "confirm_enrollment"

        if self.mode == "confirm":
            first = self._first_round
            self._first_round = None
            if first is not None and compare_digest(first, sequence):
                self._password = sequence
                self.mode = "idle"
                return "enrolled"
            self.mode = "enroll"
            return "enrollment_mismatch"

        self.mode = "idle"
        return "verified" if self._password is not None and compare_digest(self._password, sequence) else "wrong_password"
