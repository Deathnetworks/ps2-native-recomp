#pragma once

#include <cstddef>
#include <cstdint>

namespace ps2::usb_hid {

// Standard USB HID Boot Protocol interface constants (PS2 USBD.IRX).
inline constexpr std::uint8_t kHidClass = 0x03;
inline constexpr std::uint8_t kHidSubclassBoot = 0x01;
inline constexpr std::uint8_t kHidProtocolKeyboard = 0x01;
inline constexpr std::uint8_t kHidProtocolMouse = 0x02;

inline constexpr int kKeyboardPort = 1;
inline constexpr int kMousePort = 2;

inline constexpr std::uint8_t kKeyboardEndpoint = 0x81;  // Interrupt IN, EP1
inline constexpr std::uint8_t kMouseEndpoint = 0x82;     // Interrupt IN, EP2

struct DescriptorView {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
};

// Standard USB HID Boot Protocol descriptors for the virtual keyboard (port 1)
// and mouse (port 2). Intended for USBD/OHCI control transfer responses.
DescriptorView keyboard_device_descriptor();
DescriptorView keyboard_config_descriptor();
DescriptorView keyboard_report_descriptor();
DescriptorView mouse_device_descriptor();
DescriptorView mouse_config_descriptor();
DescriptorView mouse_report_descriptor();

// Enable or disable K+M passthrough mode. Disabling resets held keys, buttons,
// and accumulated mouse deltas so no stuck inputs remain.
void set_passthrough(bool enabled);
bool is_passthrough();

// Reset all held keys, modifiers, mouse buttons, and accumulated deltas.
void reset();

// Map an SDL_Scancode integer to a USB HID Usage Page 0x07 usage ID:
//   - Standard keys: 0x04..0x65
//   - Modifiers:     0xE0..0xE7 (LCtrl..RGUI)
// Returns 0 for unmapped scancodes.
std::uint8_t sdl_scancode_to_hid_usage(int sdl_scancode);

// Convert a modifier HID usage (0xE0..0xE7) to its boot-protocol bitmask
// (bit 0 = LCtrl .. bit 7 = RGUI). Returns 0 for non-modifier usages.
std::uint8_t hid_usage_to_modifier_mask(std::uint8_t usage);

// Thread-safe host input feeders (called from the SDL event thread).
void push_key(int sdl_scancode, bool down);
void push_mouse_motion(int dx, int dy);
// SDL mouse button indices: 1=Left, 2=Middle, 3=Right, 4=X1, 5=X2.
void push_mouse_button(int button, bool down);
void push_mouse_wheel(int dy);

// Boot-protocol report builders (called from the IOP/USBD thread).
//
// Keyboard report (8 bytes):
//   out[0]    = modifier bitmask (0xE0..0xE7 -> bits 0..7)
//   out[1]    = reserved (0x00)
//   out[2..7] = up to 6 active key usages (0x04..0x65), 0-padded
// Returns true if the report changed since the previous poll.
bool poll_keyboard_report(std::uint8_t out[8]);

// Mouse report (4 bytes):
//   out[0] = button bitmask (bit 0=Left, bit 1=Right, bit 2=Middle, bit 3=X1, bit 4=X2)
//   out[1] = relative X delta clamped to int8_t (-127..127), drained from accumulator
//   out[2] = relative Y delta clamped to int8_t (-127..127), drained from accumulator
//   out[3] = wheel Y delta clamped to int8_t (-127..127), drained from accumulator
// Returns true if any motion/wheel occurred or button state changed since the previous poll.
bool poll_mouse_report(std::uint8_t out[4]);

// Convenience dispatcher for USBD/OHCI interrupt-IN polling by root-hub port.
// Writes 8 bytes for kKeyboardPort (1) or 4 bytes for kMousePort (2).
// Returns true if a report was changed and written; returns false for unknown
// ports, undersized buffers, or unchanged state.
bool poll_device_report(int port, std::uint8_t* out, std::size_t out_size);

}  // namespace ps2::usb_hid
