// Apply the engine's indexed GDI updates to a persistent presentation canvas.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace birthright {
struct BlitRect { int x, y, width, height; };

inline BlitRect picture_bounds(int client_width, int client_height, unsigned int picture_width, unsigned int picture_height) {
    const float w = float(client_width), h = float(client_height);
    const bool dos_4_3 = picture_width == 0 || picture_height == 0 || (picture_width == 320 && picture_height == 200);
    const float aspect_w = dos_4_3 ? 4.0f : float(picture_width);
    const float aspect_h = dos_4_3 ? 3.0f : float(picture_height);
    float pw = w, ph = w * aspect_h / aspect_w;
    if (ph > h) { ph = h; pw = h * aspect_w / aspect_h; }
    const int left = int((w - pw) / 2.0f);
    const int top = int((h - ph) / 2.0f);
    return {left, top, int(left + pw) - left, int(top + ph) - top};
}

inline int map_coordinate(int value, int origin, int picture_extent, int engine_extent) {
    if (picture_extent < 1 || engine_extent < 1 || value < origin ||
        int64_t(value) >= int64_t(origin) + picture_extent) return -1;
    return int((int64_t(value) - origin) * engine_extent / picture_extent);
}

inline BlitRect scale_rect(BlitRect rectangle, int from_width, int from_height, int to_width, int to_height) {
    auto floor_divide = [](int64_t a, int64_t b) { return a / b - (a % b < 0); };
    auto ceil_divide = [](int64_t a, int64_t b) { return a / b + (a % b > 0); };
    const int x = int(floor_divide(int64_t(rectangle.x) * to_width, from_width));
    const int y = int(floor_divide(int64_t(rectangle.y) * to_height, from_height));
    const int right = int(ceil_divide((int64_t(rectangle.x) + rectangle.width) * to_width, from_width));
    const int bottom = int(ceil_divide((int64_t(rectangle.y) + rectangle.height) * to_height, from_height));
    return {x, y, right - x, bottom - y};
}

inline bool blit(uint32_t* output, int output_width, int output_height,
                 const uint8_t* input, int input_width, int input_height, int stride,
                 bool top_down, const uint32_t* palette, BlitRect source, BlitRect target) {
    if (!output || !input || !palette || output_width < 1 || output_height < 1 ||
        input_width < 1 || input_height < 1 || stride < input_width ||
        source.width <= 0 || source.height <= 0 || target.width <= 0 || target.height <= 0)
        return false;
    const int left = std::max(0, target.x), top = std::max(0, target.y);
    const int right = int(std::min<int64_t>(output_width, int64_t(target.x) + target.width));
    const int bottom = int(std::min<int64_t>(output_height, int64_t(target.y) + target.height));
    for (int y = top; y < bottom; ++y) {
        const int64_t sy = int64_t(source.y) + (int64_t(y) - target.y) * source.height / target.height;
        if (sy < 0 || sy >= input_height) continue;
        const auto row = input + size_t(top_down ? sy : input_height - 1 - sy) * stride;
        for (int x = left; x < right; ++x) {
            const int64_t sx = int64_t(source.x) + (int64_t(x) - target.x) * source.width / target.width;
            if (sx >= 0 && sx < input_width)
                output[size_t(y) * output_width + x] = palette[row[sx]];
        }
    }
    return true;
}
} // namespace birthright
