#include "ps2/usb_hid.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>

// Virtual USB HID Boot Protocol backend for PS2 K+M passthrough.
//
// This module owns the thread-safe SDL -> HID report buffers and the standard
// USB descriptors (device, configuration, HID, endpoint, and report) for:
//   - Port 1: Boot-protocol Keyboard (8-byte IN report on EP1 0x81)
//   - Port 2: Boot-protocol Mouse    (4-byte IN report on EP2 0x82)
//
// Note: Upstream runtime/src/iop/hw.cpp currently provides only a minimal OHCI
// register stub (0x1F801600..0x1F80165F) without HCCA/ED/TD DMA traversal or
// root-hub port attach/reset state machines. See docs/controller_usb_hid.md for
// the exact OHCI hooks needed to surface these descriptors and poll_device_report()
// directly to guest USBD.IRX / USBKB.IRX / USBMOUSE.IRX drivers.

namespace ps2::usb_hid {

namespace {

// USB 1.1 device descriptor: Boot-protocol HID keyboard (VID 0x1D6B, PID 0x0001).
constexpr std::uint8_t kKbdDeviceDescriptor[] = {
    0x12,        // bLength
    0x01,        // bDescriptorType (Device)
    0x10, 0x01,  // bcdUSB (1.10)
    0x00,        // bDeviceClass (defined at interface level)
    0x00,        // bDeviceSubClass
    0x00,        // bDeviceProtocol
    0x08,        // bMaxPacketSize0 (8 bytes)
    0x6B, 0x1D,  // idVendor
    0x01, 0x00,  // idProduct
    0x00, 0x01,  // bcdDevice (1.00)
    0x00,        // iManufacturer
    0x00,        // iProduct
    0x00,        // iSerialNumber
    0x01,        // bNumConfigurations
};

// Standard HID Boot Keyboard report descriptor (8-byte report: mod, reserved, 6 keys).
constexpr std::uint8_t kKbdReportDescriptor[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x06,        // Usage (Keyboard)
    0xA1, 0x01,        // Collection (Application)
    0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0,        //   Usage Minimum (Left Control)
    0x29, 0xE7,        //   Usage Maximum (Right GUI)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x08,        //   Report Count (8)
    0x81, 0x02,        //   Input (Data, Variable, Absolute)
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x08,        //   Report Size (8)
    0x81, 0x01,        //   Input (Constant) - reserved byte
    0x95, 0x06,        //   Report Count (6)
    0x75, 0x08,        //   Report Size (8)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x65,        //   Logical Maximum (101)
    0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
    0x19, 0x00,        //   Usage Minimum (0)
    0x29, 0x65,        //   Usage Maximum (101)
    0x81, 0x00,        //   Input (Data, Array)
    0xC0,              // End Collection
};

constexpr std::uint8_t kKbdConfigDescriptor[] = {
    // Configuration Descriptor (9 bytes)
    0x09, 0x02, 0x22, 0x00, 0x01, 0x01, 0x00, 0xA0, 0x32,
    // Interface Descriptor (9 bytes): HID / Boot / Keyboard
    0x09, 0x04, 0x00, 0x00, 0x01, kHidClass, kHidSubclassBoot, kHidProtocolKeyboard, 0x00,
    // HID Descriptor (9 bytes)
    0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22,
    static_cast<std::uint8_t>(sizeof(kKbdReportDescriptor) & 0xFFu),
    static_cast<std::uint8_t>((sizeof(kKbdReportDescriptor) >> 8) & 0xFFu),
    // Endpoint Descriptor (7 bytes): Interrupt IN, EP1, 8 bytes, 10ms
    0x07, 0x05, kKeyboardEndpoint, 0x03, 0x08, 0x00, 0x0A,
};

// USB 1.1 device descriptor: Boot-protocol HID mouse (VID 0x1D6B, PID 0x0002).
constexpr std::uint8_t kMouseDeviceDescriptor[] = {
    0x12,        // bLength
    0x01,        // bDescriptorType (Device)
    0x10, 0x01,  // bcdUSB (1.10)
    0x00,        // bDeviceClass (defined at interface level)
    0x00,        // bDeviceSubClass
    0x00,        // bDeviceProtocol
    0x08,        // bMaxPacketSize0 (8 bytes)
    0x6B, 0x1D,  // idVendor
    0x02, 0x00,  // idProduct
    0x00, 0x01,  // bcdDevice (1.00)
    0x00,        // iManufacturer
    0x00,        // iProduct
    0x00,        // iSerialNumber
    0x01,        // bNumConfigurations
};

// Standard HID Boot Mouse report descriptor (4-byte report: 5 buttons + pad, dx, dy, wheel).
constexpr std::uint8_t kMouseReportDescriptor[] = {
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x02,  // Usage (Mouse)
    0xA1, 0x01,  // Collection (Application)
    0x09, 0x01,  //   Usage (Pointer)
    0xA1, 0x00,  //   Collection (Physical)
    0x05, 0x09,  //     Usage Page (Buttons)
    0x19, 0x01,  //     Usage Minimum (Button 1)
    0x29, 0x05,  //     Usage Maximum (Button 5)
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x01,  //     Logical Maximum (1)
    0x95, 0x05,  //     Report Count (5)
    0x75, 0x01,  //     Report Size (1)
    0x81, 0x02,  //     Input (Data, Variable, Absolute)
    0x95, 0x01,  //     Report Count (1)
    0x75, 0x03,  //     Report Size (3)
    0x81, 0x01,  //     Input (Constant) - padding
    0x05, 0x01,  //     Usage Page (Generic Desktop)
    0x09, 0x30,  //     Usage (X)
    0x09, 0x31,  //     Usage (Y)
    0x09, 0x38,  //     Usage (Wheel)
    0x15, 0x81,  //     Logical Minimum (-127)
    0x25, 0x7F,  //     Logical Maximum (127)
    0x75, 0x08,  //     Report Size (8)
    0x95, 0x03,  //     Report Count (3)
    0x81, 0x06,  //     Input (Data, Variable, Relative)
    0xC0,        //   End Collection
    0xC0,        // End Collection
};

constexpr std::uint8_t kMouseConfigDescriptor[] = {
    // Configuration Descriptor (9 bytes)
    0x09, 0x02, 0x22, 0x00, 0x01, 0x01, 0x00, 0xA0, 0x32,
    // Interface Descriptor (9 bytes): HID / Boot / Mouse
    0x09, 0x04, 0x00, 0x00, 0x01, kHidClass, kHidSubclassBoot, kHidProtocolMouse, 0x00,
    // HID Descriptor (9 bytes)
    0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22,
    static_cast<std::uint8_t>(sizeof(kMouseReportDescriptor) & 0xFFu),
    static_cast<std::uint8_t>((sizeof(kMouseReportDescriptor) >> 8) & 0xFFu),
    // Endpoint Descriptor (7 bytes): Interrupt IN, EP2, 4 bytes, 10ms
    0x07, 0x05, kMouseEndpoint, 0x03, 0x04, 0x00, 0x0A,
};

struct HidState {
    std::mutex mu;
    std::uint8_t modifiers = 0;
    std::array<std::uint8_t, 6> keys{};
    std::array<std::uint8_t, 8> last_kbd_report{};
    bool kbd_polled = false;

    std::uint8_t mouse_buttons = 0;
    std::uint8_t last_mouse_buttons = 0;
    int mouse_dx = 0;
    int mouse_dy = 0;
    int mouse_wheel = 0;
    bool mouse_polled = false;
};

std::atomic<bool> g_passthrough{false};

HidState& state() {
    static HidState s;
    return s;
}

std::int8_t drain_clamped(int& accum) {
    const int clamped = std::clamp(accum, -127, 127);
    accum -= clamped;
    return static_cast<std::int8_t>(clamped);
}

std::uint8_t sdl_mouse_button_mask(int button) {
    switch (button) {
        case 1: return 0x01;  // SDL_BUTTON_LEFT   -> HID bit 0
        case 3: return 0x02;  // SDL_BUTTON_RIGHT  -> HID bit 1
        case 2: return 0x04;  // SDL_BUTTON_MIDDLE -> HID bit 2
        case 4: return 0x08;  // SDL_BUTTON_X1     -> HID bit 3
        case 5: return 0x10;  // SDL_BUTTON_X2     -> HID bit 4
        default: return 0x00;
    }
}

}  // namespace

DescriptorView keyboard_device_descriptor() {
    return {kKbdDeviceDescriptor, sizeof(kKbdDeviceDescriptor)};
}

DescriptorView keyboard_config_descriptor() {
    return {kKbdConfigDescriptor, sizeof(kKbdConfigDescriptor)};
}

DescriptorView keyboard_report_descriptor() {
    return {kKbdReportDescriptor, sizeof(kKbdReportDescriptor)};
}

DescriptorView mouse_device_descriptor() {
    return {kMouseDeviceDescriptor, sizeof(kMouseDeviceDescriptor)};
}

DescriptorView mouse_config_descriptor() {
    return {kMouseConfigDescriptor, sizeof(kMouseConfigDescriptor)};
}

DescriptorView mouse_report_descriptor() {
    return {kMouseReportDescriptor, sizeof(kMouseReportDescriptor)};
}

void set_passthrough(bool enabled) {
    g_passthrough.store(enabled, std::memory_order_release);
    if (!enabled) {
        reset();
    }
}

bool is_passthrough() {
    return g_passthrough.load(std::memory_order_acquire);
}

void reset() {
    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.modifiers = 0;
    s.keys.fill(0);
    s.last_kbd_report.fill(0);
    s.kbd_polled = false;
    s.mouse_buttons = 0;
    s.last_mouse_buttons = 0;
    s.mouse_dx = 0;
    s.mouse_dy = 0;
    s.mouse_wheel = 0;
    s.mouse_polled = false;
}

std::uint8_t sdl_scancode_to_hid_usage(int sdl_scancode) {
    // SDL2 scancodes are defined directly from USB HID Usage Page 0x07.
    if (sdl_scancode >= 0x04 && sdl_scancode <= 0x65) {
        return static_cast<std::uint8_t>(sdl_scancode);
    }
    if (sdl_scancode >= 0xE0 && sdl_scancode <= 0xE7) {
        return static_cast<std::uint8_t>(sdl_scancode);
    }
    return 0;
}

std::uint8_t hid_usage_to_modifier_mask(std::uint8_t usage) {
    if (usage >= 0xE0 && usage <= 0xE7) {
        return static_cast<std::uint8_t>(1u << (usage - 0xE0));
    }
    return 0;
}

void push_key(int sdl_scancode, bool down) {
    const std::uint8_t usage = sdl_scancode_to_hid_usage(sdl_scancode);
    if (usage == 0) {
        return;
    }

    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);

    const std::uint8_t mod_mask = hid_usage_to_modifier_mask(usage);
    if (mod_mask != 0) {
        if (down) {
            s.modifiers |= mod_mask;
        } else {
            s.modifiers &= static_cast<std::uint8_t>(~mod_mask);
        }
        return;
    }

    if (down) {
        // Ignore if already held.
        for (std::uint8_t k : s.keys) {
            if (k == usage) {
                return;
            }
        }
        // Place in first empty slot (6-key rollover).
        for (std::uint8_t& k : s.keys) {
            if (k == 0) {
                k = usage;
                return;
            }
        }
    } else {
        // Remove and compact.
        for (std::size_t i = 0; i < s.keys.size(); ++i) {
            if (s.keys[i] == usage) {
                for (std::size_t j = i + 1; j < s.keys.size(); ++j) {
                    s.keys[j - 1] = s.keys[j];
                }
                s.keys.back() = 0;
                return;
            }
        }
    }
}

void push_mouse_motion(int dx, int dy) {
    if (dx == 0 && dy == 0) {
        return;
    }
    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.mouse_dx += dx;
    s.mouse_dy += dy;
}

void push_mouse_button(int button, bool down) {
    const std::uint8_t mask = sdl_mouse_button_mask(button);
    if (mask == 0) {
        return;
    }
    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    if (down) {
        s.mouse_buttons |= mask;
    } else {
        s.mouse_buttons &= static_cast<std::uint8_t>(~mask);
    }
}

void push_mouse_wheel(int dy) {
    if (dy == 0) {
        return;
    }
    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.mouse_wheel += dy;
}

bool poll_keyboard_report(std::uint8_t out[8]) {
    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);

    std::array<std::uint8_t, 8> report{};
    report[0] = s.modifiers;
    report[1] = 0;
    for (std::size_t i = 0; i < s.keys.size(); ++i) {
        report[2 + i] = s.keys[i];
    }

    std::memcpy(out, report.data(), report.size());
    const bool changed = !s.kbd_polled || (report != s.last_kbd_report);
    s.last_kbd_report = report;
    s.kbd_polled = true;
    return changed;
}

bool poll_mouse_report(std::uint8_t out[4]) {
    HidState& s = state();
    std::lock_guard<std::mutex> lock(s.mu);

    const std::int8_t dx = drain_clamped(s.mouse_dx);
    const std::int8_t dy = drain_clamped(s.mouse_dy);
    const std::int8_t wheel = drain_clamped(s.mouse_wheel);

    out[0] = s.mouse_buttons;
    out[1] = static_cast<std::uint8_t>(dx);
    out[2] = static_cast<std::uint8_t>(dy);
    out[3] = static_cast<std::uint8_t>(wheel);

    const bool changed = !s.mouse_polled || (s.mouse_buttons != s.last_mouse_buttons) ||
                         (dx != 0) || (dy != 0) || (wheel != 0);
    s.last_mouse_buttons = s.mouse_buttons;
    s.mouse_polled = true;
    return changed;
}

bool poll_device_report(int port, std::uint8_t* out, std::size_t out_size) {
    if (!out) {
        return false;
    }
    if (port == kKeyboardPort && out_size >= 8) {
        return poll_keyboard_report(out);
    }
    if (port == kMousePort && out_size >= 4) {
        return poll_mouse_report(out);
    }
    return false;
}

}  // namespace ps2::usb_hid
