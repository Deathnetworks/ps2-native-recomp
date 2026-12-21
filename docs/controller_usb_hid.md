# USB HID Keyboard & Mouse Passthrough

This add-on branch (`feat/controller-addon-usb-hid`) implements the host-to-IOP USB HID Boot Protocol backend for **`InputMode::KmPassthrough`** (`input_mode = km_passthrough` in `keys.ini`).

## Components

- **`runtime/include/ps2/usb_hid.hpp`** — Public API for passthrough state, SDL-to-HID scancode mapping, thread-safe input feeders, boot-protocol report polling, and descriptor views.
- **`runtime/src/iop/usbd.cpp`** — Thread-safe state, 6-key rollover keyboard report builder, clamped/draining mouse report builder, standard USB HID Boot Protocol descriptors, and `poll_device_report()` dispatcher.
- **`host/window.cpp`** — Connects SDL keyboard/mouse events (`SDL_KEYDOWN`/`SDL_KEYUP`, `SDL_MOUSEMOTION`, `SDL_MOUSEBUTTONDOWN`/`SDL_MOUSEBUTTONUP`, `SDL_MOUSEWHEEL`) and relative pointer lock when `InputMode::KmPassthrough` is active and the Quick Menu is closed.
- **`tests/usb_hid_test.cpp`** — Unit test target `ps2usbhidtest` (no game or SDL2 required).

## Virtual Devices & Descriptors

| Root-Hub Port | Device | Protocol | Endpoint | Report Size |
|---|---|---|---|---|
| `kKeyboardPort` (`1`) | Boot-protocol Keyboard | `0x01` | `0x81` (Interrupt IN) | 8 bytes (`modifiers`, `reserved`, `key[6]`) |
| `kMousePort` (`2`) | Boot-protocol Mouse | `0x02` | `0x82` (Interrupt IN) | 4 bytes (`buttons`, `dx`, `dy`, `wheel`) |

### Descriptor Accessors

- `keyboard_device_descriptor()`, `keyboard_config_descriptor()`, `keyboard_report_descriptor()`
- `mouse_device_descriptor()`, `mouse_config_descriptor()`, `mouse_report_descriptor()`

Both configuration descriptors expose class `0x03` (HID), subclass `0x01` (Boot), and the exact report descriptor byte length in the embedded HID descriptor.

### Report Polling

- `poll_keyboard_report(uint8_t out[8])` — returns `true` when the report changed since the last poll (or on the first poll after `reset()`).
- `poll_mouse_report(uint8_t out[4])` — drains accumulated relative X/Y/wheel deltas clamped to `int8_t` (`-127..127`) and returns `true` when buttons or deltas changed.
- `poll_device_report(int port, uint8_t* out, size_t out_size)` — dispatches by `kKeyboardPort` / `kMousePort` with bounds checks.

## Host Wiring (`host/window.cpp`)

- `apply_mouse_mode()` enables `ps2::usb_hid::set_passthrough(true)` and requests relative mouse mode when `g_keys.input_mode == keymap::InputMode::KmPassthrough && !g_menu.is_open()`.
- `open_menu()` immediately disables passthrough (resetting held keys, buttons, and accumulated deltas) and releases the mouse cursor so `F1` always returns control to the Quick Menu.
- Reserved program hotkeys (`keymap::is_reserved(...)`: `F1`, `F2`, `F5`, `F8`, `F9`, `F11`) are never forwarded to USB HID.

## Remaining OHCI Register Hooks (`runtime/src/iop/hw.cpp`)

Upstream `runtime/src/iop/hw.cpp` currently implements only a minimal OHCI register stub at `0x1F801600..0x1F80165F` (`g_ohci[0x18]`):

- `0x00` (`HcRevision`): returns `0x110u` (OHCI 1.1)
- `0x02` (`HcCommandStatus`): clears bit 0 (`HostControllerReset`)
- `0x03` (`HcInterruptStatus`): write-1-to-clear
- `0x04` (`HcInterruptEnable`): write-1-to-set
- `0x05` (`HcInterruptDisable`): write-1-to-clear `HcInterruptEnable`
- `0x0E` (`HcFmNumber`): derived from `kernel::now() / 36864u`
- `0x12` (`HcRhDescriptorA`): returns `0x00000202u` (2 downstream ports)

To expose the virtual keyboard and mouse end-to-end to guest `USBD.IRX` / `USBKB.IRX` / `USBMOUSE.IRX` drivers, the following OHCI hooks remain to be added in a follow-up:

1. **Root-hub port status (`HcRhPortStatus1/2` at `0x1F801654` / `0x1F801658`)**: report CurrentConnectStatus (`CCS`), ConnectStatusChange (`CSC`), and port reset/enable transitions (`PRS` -> `PES`/`PRSC`) for ports 1 and 2 when `is_passthrough()` is active.
2. **OHCI frame/HCCA updates (`HcHCCA`, `HcControl`)**: write frame number and `HccaDoneHead` back to guest IOP RAM on each USB frame tick while `HcControl` is in `UsbOperational` state.
3. **ED/TD list traversal (`HcControlHeadED`, `HcPeriodCurrentED` / interrupt schedule)**:
   - Service `GET_DESCRIPTOR` / `SET_ADDRESS` / `SET_CONFIGURATION` / `SET_PROTOCOL` control transfers using the descriptor views in `ps2::usb_hid`.
   - Service interrupt-IN TDs on EP1 (`0x81`, port 1) and EP2 (`0x82`, port 2) using `poll_device_report()`.
4. **Interrupt delivery**: assert `HcInterruptStatus` (`WDH` / `RHSC` / `SF`) and raise IOP IRQ 22 when enabled in `HcInterruptEnable` and `MIE` (`0x80000000`) is set.

## Testing

Build and run the standalone unit tests (no game data or SDL2 required):

```bash
ninja ps2usbhidtest && ./ps2usbhidtest
```

`ps2usbhidtest` covers:
- SDL scancode to HID Usage Page `0x07` mapping and modifier bitmasks
- Keyboard and mouse USB HID Boot Protocol descriptors (lengths, class/subclass/protocol, endpoints, report descriptor sizes)
- 6-key rollover, duplicate suppression, modifier tracking, and key compaction
- Mouse button mapping (`Left`/`Right`/`Middle`), relative motion clamping (`-127..127`), wheel draining, and change detection
- `poll_device_report()` port dispatch and buffer bounds checks
- Passthrough disable resetting held state
