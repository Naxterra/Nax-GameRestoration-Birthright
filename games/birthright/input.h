// Coordinate conversion and redundant cursor-write handling for the native engine.
#pragma once
#include <cstdint>

namespace birthright {
struct MousePress { int button = 0, x = 0, y = 0; };

class PendingPress {
public:
    void record(int button, int x, int y) { pending_ = {button, x, y}; }
    MousePress sample(int native_button) {
        // A zero native flag means the UI already consumed this press. Only
        // carry an unhandled press across the engine's destructive button poll.
        const auto result = pending_.button == native_button ? pending_ : MousePress{};
        pending_ = {};
        return result;
    }
private:
    MousePress pending_;
};

class CursorEcho {
public:
    void record(int x, int y) { x_ = x; y_ = y; pending_ = true; }
    bool consume(int x, int y) {
        const bool redundant = pending_ && x == x_ && y == y_;
        pending_ = false;
        return redundant;
    }
private:
    int x_ = 0, y_ = 0;
    bool pending_ = false;
};
inline int logical_coordinate(int position, int client_extent, int logical_extent) {
    if (position < 0 || position >= client_extent || client_extent < 1 ||
        logical_extent < 1 || logical_extent > 8192) return -1;
    return int(int64_t(position) * logical_extent / client_extent);
}
} // namespace birthright
