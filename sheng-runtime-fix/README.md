# sheng-runtime-fix

Small post-boot repair job for the Xiaomi Pad 6S Pro (`sheng`) on UniXNU macOS 27.3. The build
workflow copies this directory into the device repository and asks `scripts/build-boot-runtime.py`
to stage it into the payload addon.

| File | Role |
| --- | --- |
| `jobs/org.unixnu.sheng-runtime-fix.plist` | LaunchDaemon definition (`/Library/LaunchDaemons`, RunAtLoad) |
| `state/sheng-runtime-fix.sh` | The job script (`/private/var/ngpu/bin/sheng-runtime-fix`) |
| `board-fix.toml` | Keys inserted into `board.toml` `[payload.runtime]` before packaging |
| `patches/runtime-jobs.patch` | Adds `build_runtime_job_runtime()` to `UniXNU/scripts/build-boot-runtime.py` and stages `bin/`, `Library/LaunchDaemons/` and `state/` (apply with `-p0` from the UniXNU root) |

## What it does at boot

1. **Dock heal** – restarts the Dock once per boot, 20 s after the desktop exists, unless a
   `SecurityAgent` prompt is on screen. Fixes a Dock that started before the session preferences
   and the stuck-Dock / "GUI components stopped working" state.
2. **Charging guard** – logs the battery level and `kern.unixnu_charge_limit`; when the battery is
   below 50% and a manual limit is set, it drops the limit back to 0. The normal `smart_chg`
   behaviour (hold at 80%/60% or above 80 °C) is untouched.
3. **Touch-pen pairing modal (opt-in)** – with `pen_modal=true` at build time the job disables the
   `com.apple.Multitouch.BluetoothPairing` suggestion that `touch-pen=1` can raise when no pen is
   paired. The Focus Pen driver itself is untouched.
4. **GUI authentication (opt-in)** – with `gui_auth=true` the job delegates the
   `system.install.software` authorization right to the admin group (the standard macOS "an admin
   must authorise" rule) and moves the seed login keychain aside so macOS rebuilds it. Reversible:

   ```sh
   sudo /private/var/ngpu/bin/sheng-runtime-fix --restore
   ```

   Without the opt-in nothing here touches the keychain or `authorizationdb`.

## State and logs

- State: `/var/db/sheng-runtime-fix/` (the payload's `state/` directory, i.e. `../state` from
  the binary, seeds opt-ins on first run).
- Log: `/var/log/sheng-runtime-fix.log`.

## Manual toggles

```sh
sudo /private/var/ngpu/bin/sheng-runtime-fix --gui-auth        # enable GUI auth delegation now
sudo /private/var/ngpu/bin/sheng-runtime-fix --restore         # undo it (restore original rule)
sudo /private/var/ngpu/bin/sheng-runtime-fix --no-pen-modal    # suppress the pen/trackpad suggestion
sudo /private/var/ngpu/bin/sheng-runtime-fix --pen-modal       # bring the suggestion back
```

## Limits

- The GUI authorization rule is an inference from the classic macOS layout
  (`Security.SystemPolicy` `authorization-rights-default.plist`, rule `class = "user,group"`,
  `group = "admin"`). If macOS 27.3 rejects the write, the log shows
  `gui-auth: authorizationdb write failed` and the dialog behaves as before; use the CLI paths
  (`sudo installer -pkg`, `sudo softwareupdate`, `sudo spctl`) meanwhile.
- For the third-party Bluetooth keyboard/trackpad (VID `0x3151`, PID `0x1020`), see
  `../sheng-bt-touchpad/`: it adds a kernel virtual Apple trackpad plus the user-space
  `sheng-bt-trackpad` reader. The reader is staged in this same runtime job by the updated
  workflow; the built-in keyboard-cover trackpad is unchanged.
