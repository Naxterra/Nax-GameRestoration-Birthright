// Unit tests for Birthright's framebuffer blitting, scaling, and mouse input helpers.
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

#include "games/birthright/framebuffer.h"
#include "games/birthright/input.h"

namespace {

struct Test {
    const char* name;
    std::function<bool()> run;
};

const std::vector<Test> kTests = {
    {"birthright_quick_click_survives_one_destructive_poll_without_repeating", [] {
         birthright::PendingPress pending;
         pending.record(1, 800, 900);
         auto quick = pending.sample(1);
         auto repeated = pending.sample(1);
         pending.record(2, 25, 30);
         auto handled = pending.sample(0);
         pending.record(2, 40, 50);
         auto right = pending.sample(2);
         return quick.button == 1 && quick.x == 800 && quick.y == 900 &&
                repeated.button == 0 && handled.button == 0 &&
                right.button == 2 && right.x == 40 && right.y == 50;
     }},
    {"birthright_cursor_readback_cannot_undo_new_movement_or_block_real_warps", [] {
         birthright::CursorEcho cursor;
         if (cursor.consume(10, 20)) return false;
         cursor.record(10, 20);
         if (!cursor.consume(10, 20) || cursor.consume(10, 20)) return false;
         cursor.record(10, 20);
         return !cursor.consume(100, 200) && !cursor.consume(10, 20);
     }},
    {"birthright_click_coordinates_are_ready_before_the_native_button_handler", [] {
         return birthright::logical_coordinate(425, 1280, 640) == 212 &&
                birthright::logical_coordinate(590, 960, 480) == 295 &&
                birthright::logical_coordinate(1279, 1280, 640) == 639 &&
                birthright::logical_coordinate(-1, 1280, 640) == -1 &&
                birthright::logical_coordinate(1280, 1280, 640) == -1 &&
                birthright::logical_coordinate(1, 0, 640) == -1;
     }},
    {"birthright_scaled_rectangles_cover_fractional_edges", [] {
         auto first = birthright::scale_rect({0, 0, 3440, 1440}, 3440, 1440, 640, 480);
         auto partial = birthright::scale_rect({-1, 3, 11, 5}, 100, 100, 33, 33);
         return first.x == 0 && first.y == 0 && first.width == 640 && first.height == 480 &&
                partial.x == -1 && partial.y == 0 && partial.width == 5 && partial.height == 3;
     }},
    {"birthright_partial_blits_preserve_dialog_pixels", [] {
         uint32_t palette[256]{};
         palette[1] = 0xff0000ff;
         palette[2] = 0xff00ff00;
         uint8_t source[16]{};
         uint32_t output[16]{};
         std::memset(source, 1, sizeof(source));
         birthright::blit(output, 4, 4, source, 4, 4, 4, true, palette, {0, 0, 4, 4}, {0, 0, 4, 4});
         source[5] = 2;
         birthright::blit(output, 4, 4, source, 4, 4, 4, true, palette, {1, 1, 1, 1}, {1, 1, 1, 1});
         source[5] = 1;  // The engine restores its source after drawing the dialog.
         birthright::blit(output, 4, 4, source, 4, 4, 4, true, palette, {3, 3, 1, 1}, {3, 3, 1, 1});
         return output[5] == palette[2] && output[0] == palette[1] && output[15] == palette[1];
     }},
    {"birthright_bitmap_orientation_and_guard_row_are_respected", [] {
         uint32_t palette[256]{};
         palette[1] = 1;
         palette[2] = 2;
         palette[3] = 3;
         const uint8_t source[] = {1, 1, 2, 2, 3, 3};
         uint32_t top[4]{}, bottom[4]{};
         birthright::blit(top, 2, 2, source, 2, 3, 2, true, palette, {0, 0, 2, 2}, {0, 0, 2, 2});
         birthright::blit(bottom, 2, 2, source, 2, 3, 2, false, palette, {0, 0, 2, 2}, {0, 0, 2, 2});
         return top[0] == 1 && top[2] == 2 && bottom[0] == 3 && bottom[2] == 2;
     }},
    {"birthright_scaled_blits_and_clipping_use_the_original_source_rectangle", [] {
         uint32_t palette[256]{};
         palette[1] = 1;
         palette[2] = 2;
         const uint8_t source[] = {1, 2};
         uint32_t output[8]{};
         birthright::blit(output, 4, 2, source, 2, 1, 2, true, palette, {0, 0, 2, 1}, {-1, 0, 4, 2});
         return output[0] == 1 && output[1] == 2 && output[2] == 2 && output[3] == 0 &&
                output[4] == 1 && output[5] == 2 && output[6] == 2 && output[7] == 0;
     }},
    {"birthright_mouse_mapping_accounts_for_letterboxing_and_edges", [] {
         return birthright::map_coordinate(240, 240, 1440, 1920) == 0 &&
                birthright::map_coordinate(960, 240, 1440, 1920) == 960 &&
                birthright::map_coordinate(1679, 240, 1440, 1920) == 1918 &&
                birthright::map_coordinate(1680, 240, 1440, 1920) == -1 &&
                birthright::map_coordinate(239, 240, 1440, 1920) == -1;
     }},
    {"birthright_picture_bounds_preserve_widescreen_and_4_3_aspects", [] {
         const auto classic = birthright::picture_bounds(1920, 1080, 640, 480);
         const auto wide = birthright::picture_bounds(1920, 1080, 1280, 720);
         const auto dos = birthright::picture_bounds(1920, 1080, 320, 200);
         return classic.x == 240 && classic.y == 0 && classic.width == 1440 && classic.height == 1080 &&
                wide.x == 0 && wide.y == 0 && wide.width == 1920 && wide.height == 1080 &&
                dos.x == 240 && dos.y == 0 && dos.width == 1440 && dos.height == 1080;
     }},
};

}  // namespace

int main() {
    int failed = 0;
    for (const auto& t : kTests) {
        const bool ok = t.run();
        std::printf("tests/cpp/test_birthright.cpp::%s %s\n", t.name, ok ? "PASS" : "FAIL");
        failed += ok ? 0 : 1;
    }
    return failed ? 1 : 0;
}
