# sheng-bt-touchpad

Third-party Bluetooth keyboard/touchpad (VID `0x3151`, PID `0x1020`) support for the
Xiaomi Pad 6S Pro (`sheng`) on UniXNU macOS 27.3.

The device is a **classic Bluetooth HID** keyboard with an integrated touchpad.  Its
HID report descriptor has one keyboard collection and one touchpad collection in the
same top-level HID device.  macOS keeps both in a **single** `IOHIDInterface` (primary
usage `1/6`, keyboard); it does not expose the touchpad as a separate interface.  The
system's `AppleUserHIDEventDriver` therefore handles the keyboard, and the touchpad
report (report ID 6) is ignored: there is no trackpad panel and no pointer input.

This bundle adds:

- **Kernel patch** (`device.patch`, applies to the author's `UniXNU-sheng`
  `huanmeng/main` commit `367aba2101`):
  - a virtual Apple FIFO trackpad built from the existing `ShengTrackpadCover`
    class with a `btSurface` flag (so feature report `0xD9` is `12800 x 6300`),
    created at boot on `IOHIDResource`; reuse avoids a second class/metaclass and
    its class-name/constant data in the prelink text;
  - a writable `kern.unixnu_bt_touch` sysctl (root-only) that accepts one
    `MTCompactV7` frame and injects it into the virtual trackpad.
- **Prelink patch** (`prelink-eh-frame.patch`, applies to
  `UniXNU/kits/XnuPrelink/fileset_layout.py` and `fileset_segmented.py`): makes
  the prelink layout ignore the native `__TEXT,__eh_frame` tail (0x6b0 = 1,712
  bytes) when sizing the `__TEXT` segment, and clamps the final `__eh_frame`
  section size to the mapped segment end so Mach-O readers such as `llvm-nm`
  do not see a section extending past `__TEXT`.  With the `-Oz` build the native
  `__TEXT` is 0x1db4d8 against the 0x1db000 whole-page window; ignoring
  `__eh_frame` yields 0x1dae28, leaving 472 bytes of slack.  (llvm-objcopy cannot
  load the kernel's `LC_SEGMENT_SPLIT_INFO` load command, and segedit can only
  extract/replace sections, not remove them; the layout patch is the working
  approach.)
- **User-space reader** (`sheng-bt-trackpad.c` + `bt_touchpad.c`): matches the
  Bluetooth HID device by VID `0x3151` / PID `0x1020` with `IOHIDManager` (the
  device's primary usage is keyboard `1/6`), listens for report ID 6, translates
  the 17-byte report to `MTCompactV7` frames in user space, and writes each frame
  to `kern.unixnu_bt_touch`.  It does **not** seize the device and does not
  interfere with the keyboard's event driver.

The daemon runs as a root `LaunchDaemon` and is packaged by the build workflow's
`sheng-runtime-fix` runtime job.  It is signed with
`com.apple.hid.manager.user-access-keyboard` (see `sheng-bt-trackpad.entitlements`):
the IOHID user client marks a keyboard-class client invalid unless it is a privileged
console process or holds this entitlement.  The kernel virtual trackpad is independent
of the daemon; it appears as a built-in Apple trackpad at boot.  The daemon starts
feeding it once the Bluetooth keyboard is connected.

## Building

Put both directories at the root of the workspace repository
(`.github/workflows/`, `sheng-runtime-fix/`, `sheng-bt-touchpad/`) and run the updated
`build-macos.yml` with:

- `runtime_fixes = true` (the workflow default) — stages the reader binary and both
  LaunchDaemons;
- `device_ref = 367aba21016358c0ad2ce2d08fef32a514ab0136`,
  `core_ref = 716bf7aa7ca58e9b3483d4f2b3bf3841b6c5daaa` and
  `native_metal_ref = 075856095fb2deae8e5b3e92da80a7fcae8124ed` (the workflow
  defaults) — the patches are generated for these pins;
- `kernel_extra_cflags = -Oz` (the workflow default) — the pinned kernel size
  build; together with the class reuse, shorter probe logs and the prelink layout
  ignoring `__eh_frame` it keeps the native `__TEXT` inside the Apple kernelcache
  prelink window.

The workflow applies `sheng-bt-touchpad/device.patch` to the `device` checkout and
`sheng-bt-touchpad/prelink-eh-frame.patch` to the `UniXNU/kits/XnuPrelink` checkout
before building, then compiles/signs `sheng-bt-trackpad` (with `bt_touchpad.c`) on
the macOS runner.

## Verification on the tablet

After boot with the Bluetooth keyboard connected:

```sh
# daemon log
cat /var/log/sheng-bt-trackpad.log

# kernel probe log (the kernel log, not the unified log)
# expected: bt-touchpad up
dmesg | grep bt-touchpad      # or the boot log used by this port

# the sysctl must exist
sysctl kern.unixnu_bt_touch

# the virtual device is a FIFO trackpad (Apple Internal Keyboard / Trackpad)
ioreg -l -w0 -r -c IOHIDInterface | \
  grep -E 'IOHIDInterface|Transport|PrimaryUsage|VendorID|ProductID|AppleUserHIDEventDriver|Built-In'
```

`System Settings -> Trackpad` should then exist.  Touchpad movement/gestures are
native Apple multitouch; the physical keyboard remains with the system driver.

## Disable

- Boot argument `bt-touchpad=0` disables both the kernel virtual trackpad and the
  sysctl (the daemon logs one `ENOTSUP` and stays idle).
- Or build with `runtime_fixes = false` and do not apply `device.patch`.
- The kernel patch does not modify the keyboard path.

## Host test of the translator

The same `bt_touchpad.c` that is compiled into the user-space reader is included here
with its host test:

```sh
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I . bt_touchpad.c test_bt_touchpad.c -o test_bt_touchpad
./test_bt_touchpad
```

It covers first contact, touch continuation, lift plus empty frame, two contacts
with one lift, button frames, three contacts, a long-gap restart, a bad report ID
and coordinate clamping under ASan/UBSan.

## Notes

- The user-space reader is an additional `IOHIDDevice` client; it does not replace
  `AppleUserHIDEventDriver`.  If it cannot be opened, the daemon log says so.  On a
  stock macOS input-monitoring TCC can restrict reading keyboard-class devices; this
  image runs the daemon as root and does not have a TCC prompt.  If no reports reach
  the daemon, check `log show --predicate 'process == "sheng-bt-trackpad"'`.
- The virtual trackpad's D9 surface was derived from the HID physical units
  (`0x11`, exponent `-2`): logical X 0..1414 = 12.80 cm, Y 0..700 = 6.30 cm.
  The logical-to-MT mapping is in `bt_touchpad.c`.
- The first kernel build overflowed the Apple kernelcache `__PRELINK_TEXT` window
  by 0x7b8 bytes / 1,976 bytes (`No room for 0x1dbf08 bytes ... largest free run is 0x1db750`).
  The overflow is in native `__TEXT` (constants/strings), not in the 17-byte report
  translator: moving the translator to user space left the `__TEXT` size unchanged.
  After reusing `ShengTrackpadCover` and shortening the probe logs it was still
  0x710 bytes / 1,808 bytes over (`No room for 0x1dbe60 bytes ...`).  The `-Oz` size
  build reduces it to 0x1db4d8 against the 0x1db000 whole-page window (0x4d8 / 1,240
  over).  The 1,712-byte `__eh_frame` in `__TEXT` was not removed by
  `-fno-asynchronous-unwind-tables`.  `prelink-eh-frame.patch` makes the layout
  ignore that section when sizing `__TEXT`, so the prelink maps the 0x1db000 whole
  pages and truncates the tail; the used size is 0x1dae28, leaving 472 bytes of
  slack.  The final header clamps the `__eh_frame` section size to the mapped end
  (otherwise `llvm-nm` aborts on the section extending past `__TEXT`).  The section
  content is partial, but the kernel does not reference it at runtime; panic
  backtrace quality may be reduced.  The translator stays in the user-space reader.
- The kernel patch was written against the author's pinned `UniXNU-sheng` commit.
  If the workflow's `device_ref` moves, regenerate the patch from the current
  `KeyboardCover.cpp`/`KeyboardProbe.cpp`/`BootDiagExport.c`/`LegacyDisplayProbe.cpp`.
