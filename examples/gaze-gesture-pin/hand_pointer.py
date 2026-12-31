"""Recognize an extended index finger and map its tip to the keypad."""

from math import dist, isfinite

# Leave more room below the fingertip so the camera can still see the palm on the bottom row.
POINTING_AREA = (0.16, 0.12, 0.84, 0.67)


def _finger_alignment(points, base: int) -> float:
    mcp, pip, tip = points[base], points[base + 1], points[base + 3]
    proximal = dist(mcp, pip)
    distal = dist(pip, tip)
    if min(proximal, distal) < 0.001:
        return -1.0
    reach = dist(mcp, tip)
    return (reach * reach - proximal * proximal - distal * distal) / (2 * proximal * distal)


def index_pointer(hand, *, frame_aspect: float = 1.0) -> tuple[float, float] | None:
    if len(hand) != 21 or not isfinite(frame_aspect) or frame_aspect <= 0:
        return None
    tip = (hand[8].x, hand[8].y)
    if not all(0 <= value <= 1 for value in tip):
        return None

    # MediaPipe expresses depth in the same scale as x. Convert y to match.
    points = [(landmark.x, landmark.y / frame_aspect, landmark.z) for landmark in hand]
    if not all(isfinite(value) for point in points for value in point):
        return None
    palm_length = dist(points[0], points[9])
    if palm_length < 0.008 or dist(points[5], points[8]) < 0.48 * palm_length:
        return None
    # A partially bent index can still point. Reject a folded finger that turns back toward the palm.
    if _finger_alignment(points, 5) < 0.25:
        return None
    if any(_finger_alignment(points, base) > 0.75 for base in (9, 13, 17)):
        return None
    return tip


def map_pointer(tip: tuple[float, float]) -> tuple[float, float]:
    left, top, right, bottom = POINTING_AREA
    x, y = tip
    return (
        min(1.0, max(0.0, (x - left) / (right - left))),
        min(1.0, max(0.0, (y - top) / (bottom - top))),
    )
