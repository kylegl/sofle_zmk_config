# Optional USB command test build

From the root of an initialized ZMK west workspace with dependencies and toolchain installed, build the optional `usb-command` snippet for the central, left half:

```sh
west build -s app -d build-usb-command -b nice_nano@1.0.0//zmk -S studio-rpc-usb-uart -S usb-command -- -DZMK_CONFIG="$HOME/repos/sofle_zmk_config/config" -DZMK_EXTRA_MODULES="$HOME/repos/sofle_zmk_config" -DSHIELD=sofle_left
```

The output is `build-usb-command/zephyr/zmk.uf2`. Flash it only to the intended central, left half of the Sofle, not the right half or a different board. This command builds an image but does not flash it. For a left-half recovery build without the test interface, omit `-S usb-command` and use a separate build directory. Normal builds remain unchanged. Normal firmware does not accept these commands. No input is sent automatically. This test interface is a separate injected HID interface and does not change ZMK's shared key state. Hardware behavior has not yet been tested.

Locally built images are in `.dist/`: `sofle-left-usb-command.uf2`, `sofle-left-restore.uf2`, and `sofle-right-restore.uf2`. The restore images are rebuilt from this repository's normal configuration, not read-back backups of the installed firmware. Keep the right half on normal firmware for this test.

For rollback, prefer the saved pre-test images in `.dist/original-be684d3/`. Both halves were copied byte-for-byte from `C:\Users\LINK\Desktop\Sofle-F13-be684d3`, with matching copies also present in Downloads. Their SHA-256 hashes and application-only UF2 ranges were verified. The saved left image is `sofle_left-nice_nano@1.0.0__zmk-zmk.uf2`, and the right image uses `sofle_right` instead. These are existing firmware files, not new builds or a read-back of the currently running chip. Flash each only to its corresponding half.

On Windows PowerShell 5.1, identify the test device's COM port, then probe it before issuing an action:

```powershell
.\scripts\usb-command.ps1 -ListPorts
.\scripts\usb-command.ps1 -Port COM3
.\scripts\usb-command.ps1 -Port COM3 -Command 'MOVE 10 0' -Arm
```

The default is PING only. The helper verifies `PONG SOFLE_USB_V1` before arming, sends one requested action, then tries `RELEASE_ALL` and `DISARM` even if the action fails. The firmware's ARM lease expires after five seconds. `RELEASE_ALL` is accepted even after the lease expires and also disarms. There are no arbitrary holds, modifiers, or text macros. `TAP 4` sends the HID A usage, but physical modifiers and the host keyboard layout can affect emitted text. Game acceptance is not guaranteed. This helper never retries an action, flashes a board, or opens a network listener. Select the correct COM port before running it. A timed-out request can leave a stale reply, so a cleanup response mismatch does not establish device state. If cleanup fails, disconnect the test board or wait for the lease to expire before trying again.

Commands use ASCII with LF line endings at 115200 baud, 8N1. Replies also end in LF. `-Arm` is required for actions, and only one action can be requested per invocation:

| Action | Arguments | Reply |
| --- | --- | --- |
| `TAP` | Decimal HID usage 4 through 115, optional hold duration 1 through 1000 ms | `OK TAP` |
| `MOVE` | `dx dy`, each -127 through 127 | `OK MOVE` |
| `CLICK` | Button 1 through 3, optional hold duration 1 through 1000 ms | `OK CLICK` |
| `SCROLL` | `dy`, -127 through 127 | `OK SCROLL` |
| `RELEASE_ALL` | None | `OK RELEASE_ALL` |

The helper handles `ARM` and `DISARM` itself. Invalid commands and arguments are rejected before opening the COM port. The device can respond with `ERR reason` for rejected requests.

Timed presses require the timed left-half build. Omitting the duration retains the 15 ms default. A requested hold must fit inside the remaining arm lease. Dropping the command port or USB connection interrupts the hold; the firmware attempts a neutral report as soon as the HID interface is available. Durations specify the device's intended press interval, not a guarantee of the exact interval Windows observes.

Run the native protocol safety tests from this repository without connecting hardware:

```sh
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -Isrc src/usb_command_protocol.c tests/usb_command_protocol_test.c -o /tmp/sofle-usb-command-test
/tmp/sofle-usb-command-test
```
