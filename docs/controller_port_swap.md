# Controller Port Swap (Port 1 / Port 2)

Some games require plugging your controller into **Port 2** at a specific point—most famously the Psycho Mantis boss fight in *Metal Gear Solid*, where the boss reads your inputs on Port 1 until you switch to Port 2.

## Quick Menu (Live Switch)

1. Press **F1** (or hold **Select + Start** / press **Guide** on a controller) to open the Quick Menu.
2. Highlight **Controller port:  < Port 1 >**.
3. Press **Enter / Cross / Left / Right** (or click the row) to switch between **Port 1** and **Port 2**.
4. Resume the game.

When set to **Port 2**:
- Your physical controller and keyboard fallback route to **PS2 Port 2** (including rumble feedback).
- **PS2 Port 1** is left disconnected (unless a second physical controller is plugged in, in which case Port 1 and Port 2 are swapped).

Switching back to **Port 1** reconnects PS2 Port 1 and returns your primary controller and keyboard to it.

## `keys.ini` Configuration

The Quick Menu automatically persists your choice to `keys.ini` next to the memory card:

```ini
# Controller port: 1 (default) or 2
controller_port = 1
```

Accepted values: `1`, `port1`, `p1` (Port 1) and `2`, `port2`, `p2` (Port 2).

If the line is omitted, **Port 1** is used by default.
