#include "ps2/usb_hid.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

void test_scancode_mapping() {
    using namespace ps2::usb_hid;
    CHECK(sdl_scancode_to_hid_usage(0x04) == 0x04);  // A
    CHECK(sdl_scancode_to_hid_usage(0x1D) == 0x1D);  // Z
    CHECK(sdl_scancode_to_hid_usage(0x28) == 0x28);  // Return
    CHECK(sdl_scancode_to_hid_usage(0x29) == 0x29);  // Escape
    CHECK(sdl_scancode_to_hid_usage(0x65) == 0x65);  // Application
    CHECK(sdl_scancode_to_hid_usage(0xE0) == 0xE0);  // LCtrl
    CHECK(sdl_scancode_to_hid_usage(0xE7) == 0xE7);  // RGUI

    // Out-of-range scancodes map to 0.
    CHECK(sdl_scancode_to_hid_usage(-1) == 0);
    CHECK(sdl_scancode_to_hid_usage(0) == 0);
    CHECK(sdl_scancode_to_hid_usage(3) == 0);
    CHECK(sdl_scancode_to_hid_usage(0x66) == 0);
    CHECK(sdl_scancode_to_hid_usage(0xDF) == 0);
    CHECK(sdl_scancode_to_hid_usage(0xE8) == 0);

    // Modifier bitmasks.
    CHECK(hid_usage_to_modifier_mask(0xE0) == 0x01);
    CHECK(hid_usage_to_modifier_mask(0xE1) == 0x02);
    CHECK(hid_usage_to_modifier_mask(0xE2) == 0x04);
    CHECK(hid_usage_to_modifier_mask(0xE3) == 0x08);
    CHECK(hid_usage_to_modifier_mask(0xE4) == 0x10);
    CHECK(hid_usage_to_modifier_mask(0xE5) == 0x20);
    CHECK(hid_usage_to_modifier_mask(0xE6) == 0x40);
    CHECK(hid_usage_to_modifier_mask(0xE7) == 0x80);
    CHECK(hid_usage_to_modifier_mask(0x04) == 0x00);
}

void test_descriptors() {
    using namespace ps2::usb_hid;
    const DescriptorView kbd_dev = keyboard_device_descriptor();
    const DescriptorView kbd_cfg = keyboard_config_descriptor();
    const DescriptorView kbd_rep = keyboard_report_descriptor();
    CHECK(kbd_dev.data != nullptr && kbd_dev.size == 18);
    CHECK(kbd_dev.data[0] == 18 && kbd_dev.data[1] == 0x01);
    CHECK(kbd_cfg.data != nullptr && kbd_cfg.size == 34);
    CHECK(kbd_cfg.data[14] == kHidClass && kbd_cfg.data[15] == kHidSubclassBoot);
    CHECK(kbd_cfg.data[16] == kHidProtocolKeyboard);
    CHECK(kbd_cfg.data[29] == kKeyboardEndpoint);
    CHECK(kbd_rep.data != nullptr && kbd_rep.size > 0);
    CHECK(static_cast<std::size_t>(kbd_cfg.data[25] | (kbd_cfg.data[26] << 8)) == kbd_rep.size);

    const DescriptorView mouse_dev = mouse_device_descriptor();
    const DescriptorView mouse_cfg = mouse_config_descriptor();
    const DescriptorView mouse_rep = mouse_report_descriptor();
    CHECK(mouse_dev.data != nullptr && mouse_dev.size == 18);
    CHECK(mouse_dev.data[0] == 18 && mouse_dev.data[1] == 0x01);
    CHECK(mouse_cfg.data != nullptr && mouse_cfg.size == 34);
    CHECK(mouse_cfg.data[14] == kHidClass && mouse_cfg.data[15] == kHidSubclassBoot);
    CHECK(mouse_cfg.data[16] == kHidProtocolMouse);
    CHECK(mouse_cfg.data[29] == kMouseEndpoint);
    CHECK(mouse_rep.data != nullptr && mouse_rep.size > 0);
    CHECK(static_cast<std::size_t>(mouse_cfg.data[25] | (mouse_cfg.data[26] << 8)) == mouse_rep.size);
}

void test_keyboard_reports() {
    using namespace ps2::usb_hid;
    reset();

    std::uint8_t rep[8]{};
    // First poll after reset returns true with all zeros.
    CHECK(poll_keyboard_report(rep));
    for (int i = 0; i < 8; ++i) {
        CHECK(rep[i] == 0);
    }
    // Second poll with no changes returns false.
    CHECK(!poll_keyboard_report(rep));

    // Press LCtrl + LShift + W (0x1A) + A (0x04).
    push_key(0xE0, true);
    push_key(0xE1, true);
    push_key(0x1A, true);
    push_key(0x1A, true);  // duplicate ignored
    push_key(0x04, true);

    CHECK(poll_keyboard_report(rep));
    CHECK(rep[0] == (0x01 | 0x02));
    CHECK(rep[1] == 0x00);
    CHECK(rep[2] == 0x1A);
    CHECK(rep[3] == 0x04);
    CHECK(rep[4] == 0x00);

    // Fill remaining 4 slots and verify 7th key is ignored (6KRO).
    push_key(0x05, true);
    push_key(0x06, true);
    push_key(0x07, true);
    push_key(0x08, true);
    push_key(0x09, true);  // 7th key -> ignored
    CHECK(poll_keyboard_report(rep));
    CHECK(rep[2] == 0x1A);
    CHECK(rep[3] == 0x04);
    CHECK(rep[4] == 0x05);
    CHECK(rep[5] == 0x06);
    CHECK(rep[6] == 0x07);
    CHECK(rep[7] == 0x08);

    // Release W (0x1A) and LShift (0xE1): remaining keys shift left.
    push_key(0x1A, false);
    push_key(0xE1, false);
    CHECK(poll_keyboard_report(rep));
    CHECK(rep[0] == 0x01);
    CHECK(rep[2] == 0x04);
    CHECK(rep[3] == 0x05);
    CHECK(rep[4] == 0x06);
    CHECK(rep[5] == 0x07);
    CHECK(rep[6] == 0x08);
    CHECK(rep[7] == 0x00);
}

void test_mouse_reports() {
    using namespace ps2::usb_hid;
    reset();

    std::uint8_t rep[4]{};
    CHECK(poll_mouse_report(rep));
    CHECK(rep[0] == 0 && rep[1] == 0 && rep[2] == 0 && rep[3] == 0);
    CHECK(!poll_mouse_report(rep));

    // SDL button 1=Left(0x01), 3=Right(0x02), 2=Middle(0x04).
    push_mouse_button(1, true);
    push_mouse_button(3, true);
    push_mouse_button(2, true);
    CHECK(poll_mouse_report(rep));
    CHECK(rep[0] == (0x01 | 0x02 | 0x04));

    push_mouse_button(3, false);
    CHECK(poll_mouse_report(rep));
    CHECK(rep[0] == (0x01 | 0x04));

    // Motion clamping & draining: dx = +200, dy = -300, wheel = +2.
    push_mouse_motion(150, -100);
    push_mouse_motion(50, -200);
    push_mouse_wheel(2);

    CHECK(poll_mouse_report(rep));
    CHECK(static_cast<std::int8_t>(rep[1]) == 127);
    CHECK(static_cast<std::int8_t>(rep[2]) == -127);
    CHECK(static_cast<std::int8_t>(rep[3]) == 2);

    CHECK(poll_mouse_report(rep));
    CHECK(static_cast<std::int8_t>(rep[1]) == 73);
    CHECK(static_cast<std::int8_t>(rep[2]) == -127);
    CHECK(static_cast<std::int8_t>(rep[3]) == 0);

    CHECK(poll_mouse_report(rep));
    CHECK(static_cast<std::int8_t>(rep[1]) == 0);
    CHECK(static_cast<std::int8_t>(rep[2]) == -46);
    CHECK(static_cast<std::int8_t>(rep[3]) == 0);

    // Drained completely.
    CHECK(!poll_mouse_report(rep));
    CHECK(static_cast<std::int8_t>(rep[1]) == 0);
    CHECK(static_cast<std::int8_t>(rep[2]) == 0);
}

void test_poll_device_report() {
    using namespace ps2::usb_hid;
    reset();

    std::uint8_t buf[8]{};
    // Invalid port / null / undersized buffers return false.
    CHECK(!poll_device_report(0, buf, sizeof(buf)));
    CHECK(!poll_device_report(3, buf, sizeof(buf)));
    CHECK(!poll_device_report(kKeyboardPort, nullptr, sizeof(buf)));
    CHECK(!poll_device_report(kKeyboardPort, buf, 7));
    CHECK(!poll_device_report(kMousePort, buf, 3));

    CHECK(poll_device_report(kKeyboardPort, buf, 8));
    CHECK(!poll_device_report(kKeyboardPort, buf, 8));
    push_key(0x04, true);
    CHECK(poll_device_report(kKeyboardPort, buf, 8));
    CHECK(buf[2] == 0x04);

    CHECK(poll_device_report(kMousePort, buf, 4));
    CHECK(!poll_device_report(kMousePort, buf, 4));
    push_mouse_motion(5, -3);
    CHECK(poll_device_report(kMousePort, buf, 4));
    CHECK(static_cast<std::int8_t>(buf[1]) == 5);
    CHECK(static_cast<std::int8_t>(buf[2]) == -3);
}

void test_passthrough_toggle_resets() {
    using namespace ps2::usb_hid;
    set_passthrough(true);
    CHECK(is_passthrough());

    push_key(0x04, true);
    push_mouse_button(1, true);
    push_mouse_motion(20, 30);

    set_passthrough(false);
    CHECK(!is_passthrough());

    std::uint8_t kbd[8]{};
    std::uint8_t mouse[4]{};
    poll_keyboard_report(kbd);
    poll_mouse_report(mouse);
    for (int i = 0; i < 8; ++i) {
        CHECK(kbd[i] == 0);
    }
    for (int i = 0; i < 4; ++i) {
        CHECK(mouse[i] == 0);
    }
}

}  // namespace

int main() {
    test_scancode_mapping();
    test_descriptors();
    test_keyboard_reports();
    test_mouse_reports();
    test_poll_device_report();
    test_passthrough_toggle_resets();
    std::printf("ps2usbhidtest: all checks passed\n");
    return 0;
}
