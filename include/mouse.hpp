#pragma once
#include <stdint.h>

namespace nova {

struct MouseState {
    int x;          /* virtual pixel coordinates, 0..639 */
    int y;          /* 0..399 */
    bool left;
    bool middle;
    bool right;
};

/* PS/2 mouse on IRQ12.  The pointer is drawn as a block over the VGA text
 * grid for now; the coordinate space is already pixel-based so a real
 * framebuffer backend can replace the drawing part later. */
class Mouse {
public:
    bool init();
    void on_irq();
    void poll();       /* drain the aux port even if the IRQ got lost */
    const MouseState& state() const { return state_; }
    uint32_t packets() const { return packets_; }
    uint32_t irqs() const { return irqs_; }
    bool ready() const { return ready_; }
    uint8_t init_stage() const { return init_stage_; }
    void move_to(int x, int y);
    void redraw();
    void hide() { restore(); }

private:
    static const int kWidth = 640;
    static const int kHeight = 480;      /* framebuffer height; text mode clamps */

    MouseState state_ = {kWidth / 2, kHeight / 2, false, false, false};
    uint8_t packet_[3] = {};
    uint8_t index_ = 0;
    uint32_t packets_ = 0;
    uint32_t irqs_ = 0;
    bool ready_ = false;
    uint8_t init_stage_ = 0;   /* 0 = ok, otherwise the step that failed */

    int cursor_col_ = -1, cursor_row_ = -1;
    uint16_t saved_cell_ = 0;

    /* graphics-mode pointer: 8x12 arrow, saved background kept around */
    static const int kPtrW = 8, kPtrH = 12;
    uint32_t saved_pixels_[kPtrW * kPtrH] = {};
    int ptr_x_ = -1, ptr_y_ = -1;
    bool ptr_valid_ = false;

    void process(uint8_t byte);
    void draw();
    void restore();
};

extern Mouse mouse;

}  // namespace nova
