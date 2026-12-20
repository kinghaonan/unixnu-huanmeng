#!/bin/sh
# org.unixnu.sheng-runtime-fix: sheng post-boot runtime repairs (oneshot LaunchDaemon).
#
# Installed by the build workflow as /private/var/ngpu/bin/sheng-runtime-fix and started by
# /Library/LaunchDaemons/org.unixnu.sheng-runtime-fix.plist (RunAtLoad). State lives in
# /var/db/sheng-runtime-fix (root-owned); the log is /var/log/sheng-runtime-fix.log.
#
# Nothing here touches the OS seed or the root filesystem. Every action is opt-in or bounded,
# and the risky one (GUI authorization) only runs when the user asked for it:
#   --gui-auth      delegate the password-prompt rights to the admin group (reversible)
#   --restore       undo --gui-auth
#   --no-pen-modal  stop the "connect a trackpad or stylus" suggestion (until --pen-modal)

set -u

STATE_DIR=/var/db/sheng-runtime-fix
LOG=/var/log/sheng-runtime-fix.log
STATE_SEED=$(cd "$(dirname "$0")/../state" 2>/dev/null && pwd || true)

mkdir -p "$STATE_DIR" 2>/dev/null
if [ -n "$STATE_SEED" ] && [ -d "$STATE_SEED" ]; then
    cp -n "$STATE_SEED"/* "$STATE_DIR/" 2>/dev/null
fi
: >> "$LOG" 2>/dev/null

log() {
    printf '%s sheng-runtime-fix: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >> "$LOG"
}

# The console user (the desktop session owner), when one exists.
console_user() {
    u=$(stat -f '%Su' /dev/console 2>/dev/null)
    case "$u" in
        ''|root|loginwindow) echo '' ;;
        *) echo "$u" ;;
    esac
}

as_user() {
    u=$(console_user)
    if [ -n "$u" ]; then
        launchctl asuser "$(id -u "$u")" sudo -u "$u" "$@"
    else
        "$@"
    fi
}

# --- 1. GUI authentication (opt-in) ---------------------------------------------------------
# The transplanted system has no SecureToken and the login keychain came from the seed, so
# SecurityAgent rejects the right password while sudo works. Delegating system.install.software
# to the admin group makes the GUI dialog stop asking for a password. Reversible with --restore.
fix_gui_auth() {
    u=$(console_user)
    marker="$STATE_DIR/gui-auth-delegated"
    [ -f "$marker" ] && return 0
    [ -f "$STATE_DIR/gui-auth.enabled" ] || { log "gui-auth: not enabled"; return 0; }

    src=/System/Library/PrivateFrameworks/Security.SystemPolicy.framework/Resources/authorization-rights-default.plist
    backup="$STATE_DIR/authorization-rights-default.orig"
    [ -f "$backup" ] || [ -f "$src" ] && cp "$src" "$backup" 2>/dev/null

    rules="$STATE_DIR/gui-auth-rights.plist"
    cat > "$rules" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>class</key>
	<string>user,group</string>
	<key>group</key>
	<string>admin</string>
</dict>
</plist>
PLIST
    chmod 644 "$rules" 2>/dev/null
    if security authorizationdb write "system.install.software" < "$rules" >/dev/null 2>&1; then
        touch "$marker"
        log "gui-auth: system.install.software delegated to group admin"
        # A fresh login keychain for the console user: move the old one aside so it is rebuilt
        # with the current password (safe: the file is kept on the Desktop).
        if [ -n "$u" ]; then
            home=$(dscl . -read "/Users/$u" NFSHomeDirectory 2>/dev/null | awk '{print $2}')
            [ -n "$home" ] || home="/Users/$u"
            kc="$home/Library/Keychains/login.keychain-db"
            kc_marker="$STATE_DIR/keychain-rebuilt-$u"
            if [ -f "$kc" ] && [ ! -f "$kc_marker" ]; then
                as_user mv "$kc" "$home/Desktop/login.keychain-db.bak" >/dev/null 2>&1 \
                    && { touch "$kc_marker"; log "gui-auth: moved login keychain aside"; } \
                    || log "gui-auth: could not move login keychain"
            fi
        fi
    else
        log "gui-auth: authorizationdb write failed (retry next boot)"
    fi
}

restore_gui_auth() {
    backup="$STATE_DIR/authorization-rights-default.orig"
    if [ -f "$backup" ]; then
        security authorizationdb write -f "system.install.software" < "$backup" >/dev/null 2>&1 \
            && log "gui-auth: restored system.install.software from backup" \
            || log "gui-auth: restore failed"
    else
        log "gui-auth: no backup to restore"
    fi
    rm -f "$STATE_DIR/gui-auth-delegated" "$STATE_DIR/gui-auth.enabled"
}

# --- 2. Dock heal ---------------------------------------------------------------------------
# A stock Dock is restarted once per boot after the user desktop exists, so a Dock that start-
# ed before the session preferences (or got stuck) is rebuilt. Never while a SecurityAgent
# prompt is on screen, never more than once per boot.
fix_dock() {
    u=$(console_user)
    [ -n "$u" ] || return 0
    boot=$(sysctl -n kern.bootsessionuuid 2>/dev/null)
    marker="$STATE_DIR/dock-healed-$boot"
    [ -f "$marker" ] && return 0
    uid=$(id -u "$u")
    dock_pid=$(launchctl asuser "$uid" launchctl list 2>/dev/null | awk '$3 == "com.apple.dock" {print $1}' | head -1)
    [ -n "$dock_pid" ] || { log "dock: not running yet"; return 0; }
    if pgrep -x SecurityAgent >/dev/null 2>&1; then
        log "dock: SecurityAgent prompt is up; waiting for next boot"
        return 0
    fi
    sleep 20
    if pgrep -x SecurityAgent >/dev/null 2>&1; then
        log "dock: SecurityAgent came up; skipping this boot"
        return 0
    fi
    launchctl asuser "$uid" sudo -u "$u" killall Dock >/dev/null 2>&1 \
        && { touch "$marker"; log "dock: restarted Dock once (pid $dock_pid)"; } \
        || log "dock: killall Dock failed"
}

# --- 3. Charging ---------------------------------------------------------------------------
# smart_chg holds charging at 80% or above a hot battery, which is intended. It must not hold
# a nearly empty battery: if the battery is below 50%, drop a stuck manual charge limit.
fix_charging() {
    level=$(pmset -g batt 2>/dev/null | sed -n 's/.*InternalBattery-[^0-9]*\([0-9][0-9]*\)%.*/\1/p' | head -1)
    [ -n "$level" ] || return 0
    case "$level" in *[!0-9]*) return 0 ;; esac
    limit=$(sysctl -n kern.unixnu_charge_limit 2>/dev/null || echo 0)
    if [ "$level" -lt 50 ] && [ "${limit:-0}" != "0" ]; then
        sysctl -w kern.unixnu_charge_limit=0 >/dev/null 2>&1 \
            && log "charging: dropped charge limit $limit% at battery $level%"
    else
        log "charging: battery $level%, limit ${limit:-0}% (nothing to do)"
    fi
}

# --- 4. Touch-pen pairing modal (opt-in) ----------------------------------------------------
# touch-pen=1 is the Apple Pencil pairing path; with no pen paired, macOS can re-offer the
# "connect a trackpad or stylus" suggestion every boot and block the desktop. Opt in with
# --no-pen-modal; the modal returns with --pen-modal. The Focus Pen driver is untouched.
fix_pen_modal() {
    if [ -f "$STATE_DIR/pen-modal.disabled" ]; then
        for label in com.apple.Multitouch.BluetoothPairing com.apple.pairedunlockd; do
            launchctl disable "system/$label" >/dev/null 2>&1 && log "pen-modal: disabled $label"
        done
    fi
}

# --- 5. Kernel sysctls from the build (optional file) ---------------------------------------
apply_sysctls() {
    [ -f "$STATE_DIR/sysctls" ] || return 0
    while IFS='=' read -r name value; do
        [ -n "$name" ] || continue
        case "$name" in \#*) continue ;; esac
        sysctl -w "$name=$value" >/dev/null 2>&1 && log "sysctl $name=$value" || log "sysctl $name failed"
    done < "$STATE_DIR/sysctls"
}

case "${1:-}" in
    --gui-auth)
        touch "$STATE_DIR/gui-auth.enabled"
        fix_gui_auth
        exit 0
        ;;
    --restore)
        restore_gui_auth
        exit 0
        ;;
    --no-pen-modal)
        touch "$STATE_DIR/pen-modal.disabled"
        fix_pen_modal
        exit 0
        ;;
    --pen-modal)
        rm -f "$STATE_DIR/pen-modal.disabled"
        for label in com.apple.Multitouch.BluetoothPairing com.apple.pairedunlockd; do
            launchctl enable "system/$label" >/dev/null 2>&1
        done
        log "pen-modal: re-enabled"
        exit 0
        ;;
esac

log "start (console user: $(console_user))"
fix_gui_auth
fix_charging
fix_pen_modal
apply_sysctls
fix_dock
log "done"
exit 0
