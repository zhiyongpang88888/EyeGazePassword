#pragma once
// Map calibrated, normalized eye offsets into nine directions.
inline int eyeDirectionCell(float x, float y)
{
    const int col = x < -0.18f ? 0 : (x > 0.18f ? 2 : 1);
    // The supplied downward-looking example is around y=0.26.
    const int row = y < -0.35f ? 0 : (y > 0.22f ? 2 : 1);
    return row * 3 + col + 1;
}
