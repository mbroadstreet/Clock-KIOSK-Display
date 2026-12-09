#!/usr/bin/env bash
# Attended Chromium kiosk control for the existing Raspberry Pi X11 desktop.
# Run as user pi over SSH. No boot service or display configuration changes.
set -euo pipefail
umask 077

readonly TARGET_USER=pi
readonly TARGET_UID="$(id -u "$TARGET_USER" 2>/dev/null || true)"
readonly UNCLUTTER=/usr/bin/unclutter
readonly DEFAULT_URL=file:///home/pi/Documents/index.html
readonly DISPLAY_TARGET=:0

# These overrides are optional; do not inherit DISPLAY from SSH/X forwarding.
PROFILE="${CLOCK_PROFILE:-/home/pi/.config/chromium-clock-kiosk}"
LOG_DIR="${CLOCK_LOG_DIR:-/home/pi/clock-kiosk-logs}"
CHROMIUM_LOG="$LOG_DIR/chromium.log"
UNCLUTTER_LOG="$LOG_DIR/unclutter.log"
CHROMIUM=""
AUTH_FILE=""
LOCK_DIRECTORY=""

usage() {
    cat <<'USAGE'
Usage: clock-kiosk.sh {start|stop|restart|status} [URL]

  start [URL]    Launch Chromium on the physical X11 desktop (:0).
  stop           Stop ALL Chromium owned by pi, then unclutter on :0.
  restart [URL]  Stop ALL Chromium processes owned by pi, then start a fresh kiosk.
  status         Inspect Chromium kiosk processes and unclutter (exit 0).
  status --is-active  Silent probe: 0 active, 3 stopped, 1 error.

URL priority: command-line URL, CLOCK_URL, then
              file:///home/pi/Documents/index.html.
Optional variables: CLOCK_PROFILE, CLOCK_LOG_DIR, CLOCK_XAUTHORITY.
XAUTHORITY comes from the Openbox :0 process unless CLOCK_XAUTHORITY
is explicitly set. A different URL requires restart, not start.
The URL argument applies only to start and restart.
Mutating commands wait up to 15 seconds for the controller lock.
USAGE
}

fail() {
    printf 'ERROR: %s\n' "$*" >&2
    exit 1
}

require_pi() {
    [[ "$(id -un)" == "$TARGET_USER" ]] || fail "Run as $TARGET_USER (not sudo/root)."
    [[ -n "$TARGET_UID" ]] || fail "Cannot find the $TARGET_USER account."
}

safe_state_directory() {
    local path="$1" mode canonical
    [[ ! -L "$path" && -d "$path" && -O "$path" && -w "$path" && -x "$path" ]] || return 1
    canonical="$(realpath -e -- "$path" 2>/dev/null)" || return 1
    [[ "$canonical" == "$path" ]] || return 1
    mode="$(stat -c '%a' -- "$path" 2>/dev/null)" || return 1
    [[ "$mode" =~ ^[0-7]*[0145][0145]$ ]]
}

fallback_directory() {
    local path resolved
    [[ "$LOG_DIR" == /* ]] || return 1
    path="$(realpath -ms -- "$LOG_DIR")" || return 1
    resolved="$(realpath -m -- "$path")" || return 1
    [[ "$path" == "$resolved" && ! -L "$path" ]] || return 1
    printf '%s\n' "$path"
}

# Readers never create a fallback. Mutators pin the directory under their lock.
state_directory() {
    local runtime="/run/user/$TARGET_UID" fallback
    if [[ -n "$LOCK_DIRECTORY" ]]; then
        safe_state_directory "$LOCK_DIRECTORY" || return 1
        printf '%s\n' "$LOCK_DIRECTORY"
        return 0
    fi
    if safe_state_directory "$runtime"; then
        printf '%s\n' "$runtime"
        return 0
    fi
    fallback="$(fallback_directory)" || return 1
    safe_state_directory "$fallback" || return 1
    printf '%s\n' "$fallback"
}

# Keep a fallback launch visible if the preferred runtime directory appears.
state_candidates() {
    local primary fallback runtime="/run/user/$TARGET_UID"
    primary="$(state_directory)" && printf '%s\0' "$primary"
    if [[ "$runtime" != "$primary" ]] && safe_state_directory "$runtime"; then
        printf '%s\0' "$runtime"
    fi
    if fallback="$(fallback_directory)" && [[ "$fallback" != "$primary" && "$fallback" != "$runtime" ]] && safe_state_directory "$fallback"; then
        printf '%s\0' "$fallback"
    fi
}

check_lock_path() {
    local lock="$1"
    if [[ -L "$lock" || -e "$lock" && ( ! -f "$lock" || ! -O "$lock" ) ]]; then
        fail "Refusing unsafe controller lock: $lock"
    fi
}

# Always acquire the fallback lock first, so runtime-directory appearance
# cannot split a lifecycle operation across two independent lock inodes.
# FD 8 (runtime, when present) and FD 9 (fallback) never reach detached children.
lock_lifecycle() {
    local fallback runtime="/run/user/$TARGET_UID" lock remaining started=$SECONDS
    command -v flock >/dev/null 2>&1 || fail 'flock is unavailable.'
    fallback="$(fallback_directory)" || fail "Unsafe fallback controller directory: $LOG_DIR"
    mkdir -p -- "$fallback" || fail "Cannot create controller directory: $fallback"
    safe_state_directory "$fallback" || fail "Unsafe controller directory: $fallback"
    LOCK_DIRECTORY="$fallback"
    lock="$fallback/clock-kiosk.lock"
    check_lock_path "$lock"
    exec 9>"$lock" || fail "Cannot open controller lock: $lock"
    flock -x -w 15 9 || fail "Cannot acquire controller lock within 15 seconds: $lock"
    if [[ "$runtime" != "$fallback" ]] && safe_state_directory "$runtime"; then
        remaining=$((15 - (SECONDS - started)))
        (( remaining >= 0 )) || remaining=0
        lock="$runtime/clock-kiosk.lock"
        check_lock_path "$lock"
        exec 8>"$lock" || fail "Cannot open controller lock: $lock"
        flock -x -w "$remaining" 8 || fail "Cannot acquire controller lock within 15 seconds: $lock"
        LOCK_DIRECTORY="$runtime"
    fi
}

# Preserve the producer's exit status; mapfile < <(producer) alone loses it.
collect_pids() {
    local destination="$1" output
    shift
    output="$("$@")" || return 1
    mapfile -t "$destination" < <(printf '%s' "$output")
}

# Verify the actual executable, not a substring in /proc/PID/cmdline.
# Linux truncates the 'comm' name; do not use pgrep -x chromium-browser.
# Include Chromium's crashpad helper when installed under its directory.
is_chromium_pid() {
    local pid="$1" exe identity rc=0
    [[ "$pid" =~ ^[0-9]+$ && -O "/proc/$pid" && -L "/proc/$pid/exe" ]] || return 1
    if ! IFS= read -r -d '' exe < <(readlink -z -- "/proc/$pid/exe" 2>/dev/null); then
        identity="$(proc_identity "$pid")" || rc=$?
        if (( rc == 3 )) || [[ ! -L "/proc/$pid/exe" ]]; then return 1; fi
        if (( rc == 0 )) && unrelated_without_exe "$pid" "$identity"; then return 1; fi
        return 2 # live/unresolved candidate is not evidence of absence
    fi
    exe="${exe% (deleted)}"
    case "$exe" in
        */chromium|*/chromium-browser|\
        */chromium-browser/chromium-browser-v[0-9]*|\
        */chromium/chrome|*/chromium-browser/chrome)
            return 0 ;;
        */chromium/chrome_crashpad_handler|*/chromium-browser/chrome_crashpad_handler)
            [[ "${2:-}" != browser ]] ;;
        *)  return 1 ;;
    esac
}

is_browser_pid() {
    is_chromium_pid "$1" browser
}

chromium_pids() {
    local proc pid rc
    [[ -r /proc/self/status ]] || return 1
    command -v readlink >/dev/null 2>&1 || return 1
    for proc in /proc/[0-9]*; do
        [[ -d "$proc" ]] || continue
        pid="${proc##*/}"
        if is_chromium_pid "$pid"; then
            printf '%s\n' "$pid"
        else
            rc=$?
            (( rc == 1 )) || return 1
        fi
    done
}

# Parse PPID (field 4) and start ticks (22) after the last ')' in comm.
proc_identity() {
    local pid="$1" row suffix
    local -a fields=()
    [[ "$pid" =~ ^[1-9][0-9]*$ ]] || return 1
    row="$(< "/proc/$pid/stat")" 2>/dev/null || return 1
    [[ "$row" == "$pid ("*') '* ]] || return 1
    suffix="${row##*) }"
    IFS=' ' read -r -a fields <<< "$suffix"
    (( ${#fields[@]} >= 20 )) || return 1
    [[ "${fields[1]}" =~ ^[0-9]+$ && "${fields[19]}" =~ ^[0-9]+$ ]] || return 1
    if [[ "${fields[0]}" == Z || "${fields[0]}" == X ]]; then return 3; fi
    printf '%s %s\n' "${fields[1]}" "${fields[19]}"
}

# Negative evidence only: never use comm or argv to validate/signal Chromium.
unrelated_without_exe() {
    local pid="$1" identity="$2" row comm arg
    local -a args=()
    row="$(< "/proc/$pid/stat")" 2>/dev/null || return 1
    [[ "$row" == "$pid ("*') '* ]] || return 1
    comm="${row#*(}"
    comm="${comm%)*}"
    [[ -n "$comm" ]] || return 1
    case "${comm,,}" in chrom*|*chrome*|*chromium*|*crashpad*) return 1 ;; esac

    # Inspect complete leading arguments as strings; no space splitting even
    # if the process overwrote argv with one collapsed argument.
    [[ -r "/proc/$pid/cmdline" ]] || return 1
    mapfile -d '' -n 2 -t args 2>/dev/null < "/proc/$pid/cmdline" || return 1
    [[ -n "${args[0]:-}" ]] || return 1
    for arg in "${args[@]}"; do
        case "${arg,,}" in *chromium*|*chrome*|*crashpad*) return 1 ;; esac
    done
    state_allows_excluding_pid "$pid" || return 1
    [[ -O "/proc/$pid" && -L "/proc/$pid/exe" && "$(proc_identity "$pid")" == "$identity" ]]
}

has_chromium_child_type() {
    local arg
    # Negative evidence only. A rewritten single argument is never split.
    while IFS= read -r -d '' arg; do
        [[ "$arg" == --type=* ]] && return 0
    done 2>/dev/null < "/proc/$1/cmdline"
    return 1
}

# Capture the live browser's PPID, start ticks, executable device and inode.
# Bracket the executable classification with inode observations: exec preserves
# start ticks, so unchanged proc stat alone would not detect an image change.
browser_identity() {
    local pid="$1" identity parent ticks image final_image rc=0
    identity="$(proc_identity "$pid")" || return 1
    read -r parent ticks <<< "$identity"
    image="$(stat -Lc '%d:%i' -- "/proc/$pid/exe" 2>/dev/null)" || return 2
    [[ "$image" =~ ^[0-9]+:[1-9][0-9]*$ ]] || return 2
    is_browser_pid "$pid" || return $?
    if has_chromium_child_type "$pid"; then return 1; fi
    is_chromium_pid "$parent" || rc=$?
    if (( rc == 2 )); then return 2; fi
    (( rc == 1 )) || return 1
    final_image="$(stat -Lc '%d:%i' -- "/proc/$pid/exe" 2>/dev/null)" || return 2
    [[ "$final_image" =~ ^[0-9]+:[1-9][0-9]*$ ]] || return 2
    [[ "$final_image" == "$image" && "$(proc_identity "$pid")" == "$identity" ]] || return 1
    printf '%s %s %s\n' "$parent" "$ticks" "${image/:/ }"
}

# Never adopt an orphan after the original launcher dies.
within_launch_tree() {
    local pid="$1" launcher="$2" identity depth
    for ((depth=0; depth<32; depth++)); do
        [[ "$pid" == "$launcher" ]] && return 0
        [[ "$pid" != 0 && "$pid" != 1 ]] || return 1
        identity="$(proc_identity "$pid")" || return 1
        pid="${identity%% *}"
    done
    return 1
}

launch_root() {
    local launcher="$1" launcher_ticks="$2" all pid live parent ticks dev ino anchor root=""
    all="$(chromium_pids)" || return 1
    while IFS= read -r pid; do
        [[ -n "$pid" ]] || continue
        live="$(browser_identity "$pid")" || continue
        read -r parent ticks dev ino <<< "$live"
        if [[ "$pid" == "$launcher" ]]; then
            [[ "$ticks" == "$launcher_ticks" ]] || continue
        else
            anchor="$(proc_identity "$launcher")" || continue
            [[ "${anchor#* }" == "$launcher_ticks" ]] || continue
            within_launch_tree "$pid" "$launcher" || continue
            anchor="$(proc_identity "$launcher")" || continue
            [[ "${anchor#* }" == "$launcher_ticks" ]] || continue
        fi
        [[ "$(proc_identity "$pid")" == "$parent $ticks" ]] || continue
        [[ -z "$root" ]] || return 1  # ambiguous; do not guess
        root="$pid $ticks $dev $ino"
    done <<< "$all"
    [[ -n "$root" ]] && printf '%s\n' "$root"
}

private_state_file() {
    local path="$1" metadata
    [[ ! -L "$path" && -f "$path" && -O "$path" ]] || return 1
    metadata="$(stat -c '%u:%a:%h' -- "$path" 2>/dev/null)" || return 1
    [[ "$metadata" == "$TARGET_UID:600:1" ]]
}

# A record can veto exclusion even when it no longer validates as a kiosk.
# Never follow an unsafe record or infer a nonmatch from an unreadable PID field.
state_allows_excluding_pid() {
    local pid="$1" directory path recorded
    while IFS= read -r -d '' directory; do
        path="$directory/clock-kiosk.state"
        [[ -e "$path" || -L "$path" ]] || continue
        private_state_file "$path" || return 1
        IFS= read -r -d '' recorded 2>/dev/null < "$path" || return 1
        [[ "$recorded" =~ ^[1-9][0-9]*$ && "$recorded" != "$pid" ]] || return 1
    done < <(state_candidates)
    return 0
}

# Six NUL fields preserve literal URL/profile bytes; never source the record.
# Outputs are caller-local record_pid and record_url; do not use on failure.
# 1 = invalid/stale/nonmatching record; 2 = incomplete live verification.
verify_state_file() {
    local path="$1" saved_ticks saved_dev saved_ino saved_profile extra live parent ticks dev ino anchor rc=0
    private_state_file "$path" || return 1
    {
        IFS= read -r -d '' record_pid && IFS= read -r -d '' saved_ticks &&
        IFS= read -r -d '' saved_dev && IFS= read -r -d '' saved_ino &&
        IFS= read -r -d '' saved_profile &&
        IFS= read -r -d '' record_url || return 1
        if IFS= read -r -d '' extra || [[ -n "$extra" ]]; then return 1; fi
    } 2>/dev/null < "$path" || return 1
    [[ "$record_pid" =~ ^[1-9][0-9]*$ && "$saved_ticks" =~ ^[0-9]+$ &&
       "$saved_dev" =~ ^[0-9]+$ && "$saved_ino" =~ ^[1-9][0-9]*$ && "$saved_profile" == "$PROFILE" &&
       -n "$record_url" && "$record_url" != -* ]] || return 1
    # A reused or departed PID is stale, not an inspection error. Only a
    # record whose birth still matches can veto fallback on a failed exe read.
    anchor="$(proc_identity "$record_pid")" || return 1
    [[ "${anchor#* }" == "$saved_ticks" ]] || return 1
    live="$(browser_identity "$record_pid")" || rc=$?
    if (( rc != 0 )); then
        (( rc == 2 )) || return 1
        anchor="$(proc_identity "$record_pid")" || return 1
        [[ "${anchor#* }" == "$saved_ticks" ]] || return 1
        return 2
    fi
    read -r parent ticks dev ino <<< "$live"
    [[ "$ticks" == "$saved_ticks" && "$dev" == "$saved_dev" && "$ino" == "$saved_ino" ]]
}

verify_state() {
    local directory rc
    while IFS= read -r -d '' directory; do
        if verify_state_file "$directory/clock-kiosk.state"; then
            return 0
        else
            rc=$?
            (( rc == 1 )) || return 2
        fi
    done < <(state_candidates)
    return 1
}

publish_state() {
    local path="$1" pid="$2" ticks="$3" dev="$4" ino="$5" url="$6" tmp
    if [[ -e "$path" || -L "$path" ]]; then private_state_file "$path" || return 1; fi
    tmp="$(mktemp -- "$path.tmp.XXXXXXXX")" || return 1
    if ! private_state_file "$tmp" ||
       ! printf '%s\0' "$pid" "$ticks" "$dev" "$ino" "$PROFILE" "$url" > "$tmp" ||
       ! mv -fT -- "$tmp" "$path"; then
        rm -f -- "$tmp"
        return 1
    fi
}

remove_state() {
    local directory path rc=0
    state_directory >/dev/null || return 1
    while IFS= read -r -d '' directory; do
        path="$directory/clock-kiosk.state"
        [[ -e "$path" || -L "$path" ]] || continue
        if ! private_state_file "$path" || ! rm -- "$path"; then rc=1; fi
    done < <(state_candidates)
    return "$rc"
}

# Legacy discovery requires exact, NUL-terminated tokens. Never split on spaces.
is_kiosk_pid() {
    local pid="$1" arg has_profile=0 has_kiosk=0 child=0
    is_browser_pid "$pid" || return 1
    while IFS= read -r -d '' arg; do
        case "$arg" in
            "--user-data-dir=$PROFILE") has_profile=1 ;;
            --kiosk) has_kiosk=1 ;;
            --type=*) child=1 ;;
        esac
    done 2>/dev/null < "/proc/$pid/cmdline" || return 1
    (( has_profile && has_kiosk && ! child ))
}

kiosk_pids() {
    local pid all record_pid record_url rc
    all="$(chromium_pids)" || return 1
    if verify_state; then
        printf '%s\n' "$record_pid"
        return 0
    else
        rc=$?
        (( rc == 1 )) || return 1
    fi
    while IFS= read -r pid; do
        if is_kiosk_pid "$pid"; then printf '%s\n' "$pid"; fi
    done <<< "$all"
}

# This is the launch URL, not necessarily the page displayed after navigation.
kiosk_was_started_with_url() {
    local pid="$1" requested_url="$2" arg record_pid record_url rc
    if verify_state; then
        if [[ "$record_pid" == "$pid" ]]; then
            [[ "$record_url" == "$requested_url" ]]
            return
        fi
    else
        rc=$?
        (( rc == 1 )) || return 1
    fi
    is_kiosk_pid "$pid" || return 1
    while IFS= read -r -d '' arg; do
        [[ "$arg" == "$requested_url" ]] && return 0
    done 2>/dev/null < "/proc/$pid/cmdline"
    return 1
}

# Select the running Openbox belonging to the physical :0 X11 session.
openbox_pid() {
    local pid entry session_display
    while IFS= read -r pid; do
        [[ "$pid" =~ ^[0-9]+$ && -r "/proc/$pid/environ" ]] || continue
        session_display=""
        while IFS= read -r -d '' entry; do
            case "$entry" in
                DISPLAY=*) session_display="${entry#DISPLAY=}" ;;
            esac
        done < "/proc/$pid/environ"
        if [[ "$session_display" == "$DISPLAY_TARGET" ]]; then
            printf '%s\n' "$pid"
            return 0
        fi
    done < <(pgrep -u "$TARGET_UID" -x openbox 2>/dev/null || true)
    return 1
}

resolve_xauthority() {
    local openbox="$1" entry found=0 path="" origin=""
    if [[ ${CLOCK_XAUTHORITY+x} ]]; then
        path="$CLOCK_XAUTHORITY"
        origin="CLOCK_XAUTHORITY"
    else
        origin="Openbox PID $openbox (/proc/$openbox/environ)"
        [[ -r "/proc/$openbox/environ" ]] ||
            fail "Cannot read Openbox environment at /proc/$openbox/environ; XAUTHORITY unresolved."
        while IFS= read -r -d '' entry; do
            case "$entry" in
                XAUTHORITY=*) path="${entry#XAUTHORITY=}"; found=1; break ;;
            esac
        done < "/proc/$openbox/environ"
        (( found )) || fail "$origin has no XAUTHORITY entry (path: <unset>); set CLOCK_XAUTHORITY explicitly."
    fi
    [[ "$path" == /* ]] || fail "X11 authority path from $origin is not absolute: ${path:-<empty>}"
    [[ -f "$path" && -r "$path" ]] || fail "X11 authority file from $origin missing or unreadable: $path"
    AUTH_FILE="$path"
}

check_x11() {
    local openbox
    openbox="$(openbox_pid)" || fail 'No readable Openbox process on DISPLAY=:0 for pi; is LXDE running?'
    resolve_xauthority "$openbox"
    export DISPLAY="$DISPLAY_TARGET" XAUTHORITY="$AUTH_FILE"
    command -v xset >/dev/null 2>&1 || fail 'xset is unavailable.'
    xset q >/dev/null 2>&1 ||
        fail "Cannot access physical X11 display $DISPLAY_TARGET with XAUTHORITY=$AUTH_FILE"
}

resolve_chromium_launcher() {
    if [[ -x /usr/bin/chromium-browser ]]; then
        CHROMIUM=/usr/bin/chromium-browser
    else
        CHROMIUM="$(type -P chromium || true)"
        [[ -n "$CHROMIUM" && -x "$CHROMIUM" ]] ||
            fail 'Neither /usr/bin/chromium-browser nor chromium on PATH is executable.'
    fi
}

is_unclutter_pid() {
    local pid="$1" exe canonical links closing literal_suffix=0
    [[ "$pid" =~ ^[0-9]+$ && -O "/proc/$pid" && -L "/proc/$pid/exe" ]] || return 1
    # Keep literal trailing newlines; a near-match must never become a signal target.
    IFS= read -r -d '' exe < <(readlink -z -- "/proc/$pid/exe" 2>/dev/null) || return 1
    if [[ "$exe" == *' (deleted)' ]]; then
        # The suffix is also a valid filename. Corroborate an unlinked inode
        # before normalizing it; retain the literal path for a live file.
        links="$(stat -Lc '%h' -- "/proc/$pid/exe" 2>/dev/null)" || return 1
        IFS= read -r -d '' closing < <(readlink -z -- "/proc/$pid/exe" 2>/dev/null) || return 1
        [[ "$closing" == "$exe" && "$links" =~ ^[0-9]+$ ]] || return 1
        if [[ "$links" == 0 ]]; then
            exe="${exe% (deleted)}"
        else
            literal_suffix=1
        fi
    fi
    case "$exe" in
        */unclutter|*/unclutter-classic|*/unclutter-xfixes) return 0 ;;
    esac
    [[ -x "$UNCLUTTER" ]] || return 1
    IFS= read -r -d '' canonical < <(readlink -fz -- "$UNCLUTTER" 2>/dev/null) || return 1
    [[ -n "$canonical" && "$exe" == "$canonical" ]] || return 1
    (( ! literal_suffix )) || [[ "/proc/$pid/exe" -ef "$UNCLUTTER" ]]
}

unclutter_pids() {
    local proc pid
    [[ -r /proc/self/status ]] || return 1
    # An unavailable NUL-delimited read must not look like an empty scan.
    readlink -z -- /proc/self/exe >/dev/null 2>&1 || return 1
    for proc in /proc/[0-9]*; do
        [[ -d "$proc" ]] || continue
        pid="${proc##*/}"
        if is_unclutter_pid "$pid"; then
            printf '%s\n' "$pid"
        fi
    done
}

# Prefer the explicit -display argument over DISPLAY in the process environment.
# If neither supplies evidence for :0, do not assume the process targets :0.
is_unclutter_on_target() {
    local pid="$1" arg entry selected="" next=0 explicit=0
    is_unclutter_pid "$pid" || return 1
    [[ -r "/proc/$pid/cmdline" ]] || return 1
    while IFS= read -r -d '' arg; do
        if (( next )); then
            selected="$arg"
            next=0
            continue
        fi
        case "$arg" in
            -display|--display) explicit=1; next=1 ;;
            -display=*|--display=*) explicit=1; selected="${arg#*=}" ;;
        esac
    done < "/proc/$pid/cmdline"
    (( next == 0 )) || return 1
    if (( explicit )); then
        [[ "$selected" == "$DISPLAY_TARGET" ]]
        return
    fi
    [[ -r "/proc/$pid/environ" ]] || return 1
    while IFS= read -r -d '' entry; do
        case "$entry" in
            DISPLAY=*) [[ "${entry#DISPLAY=}" == "$DISPLAY_TARGET" ]]; return ;;
        esac
    done < "/proc/$pid/environ"
    return 1
}

unclutter_target_pids() {
    local pid all
    all="$(unclutter_pids)" || return 1
    while IFS= read -r pid; do
        if is_unclutter_on_target "$pid"; then
            printf '%s\n' "$pid"
        fi
    done <<< "$all"
}

check_local_url() {
    local url="$1" file
    case "$url" in
        file:///*)
            # The documented path is literal; percent-encoded URLs are not decoded.
            file="${url#file://}"
            [[ -f "$file" && -r "$file" ]] ||
                fail "Local HTML file missing or unreadable: $file"
            ;;
        file://*) fail 'Only absolute local file URLs (file:///...) are supported.' ;;
    esac
}

start_unclutter() {
    local -a running=()
    collect_pids running unclutter_target_pids || fail 'Cannot inspect unclutter processes.'
    if (( ${#running[@]} > 0 )); then
        printf 'unclutter already active on %s (PID(s): %s).\n' "$DISPLAY_TARGET" "${running[*]}"
        return 0
    fi
    if [[ ! -x "$UNCLUTTER" ]]; then
        printf 'WARNING: unclutter is not installed; cursor will remain visible.\n' >&2
        return 0
    fi
    : > "$UNCLUTTER_LOG"
    nohup "$UNCLUTTER" -display "$DISPLAY_TARGET" -idle 1 -root \
        8>&- 9>&- </dev/null >"$UNCLUTTER_LOG" 2>&1 &
    printf 'Launched unclutter on %s (PID %s); cursor hiding needs visual confirmation.\n' "$DISPLAY_TARGET" "$!"
}

start_kiosk() {
    local url="$1" launcher_pid launcher_identity launcher_ticks pid tick root ticks dev ino directory state record_pid record_url
    local -a existing=() other=()
    [[ "$PROFILE" == /* && "$LOG_DIR" == /* ]] ||
        fail 'CLOCK_PROFILE and CLOCK_LOG_DIR must be absolute paths.'
    check_local_url "$url"

    collect_pids existing kiosk_pids || fail 'Cannot inspect kiosk processes.'
    if (( ${#existing[@]} > 0 )); then
        for pid in "${existing[@]}"; do
            if ! kiosk_was_started_with_url "$pid" "$url"; then
                printf 'ERROR: Existing kiosk PID(s): %s; left running.\n' "${existing[*]}" >&2
                printf 'Requested URL was NOT applied: %s\n' "$url" >&2
                printf 'Run ~/clock-kiosk.sh restart [URL] to replace it.\n' >&2
                return 1
            fi
        done
        printf 'Kiosk already started with this URL (PID(s): %s); no new launch.\n' "${existing[*]}"
        printf 'This does not verify the currently displayed URL or screen rendering.\n'
        return 0
    fi

    collect_pids other chromium_pids || fail 'Cannot inspect Chromium processes.'
    if (( ${#other[@]} > 0 )); then
        printf 'ERROR: Other Chromium process(es) owned by pi already running (PID(s): %s).\n' "${other[*]}" >&2
        printf 'No second browser launched. Run ~/clock-kiosk.sh stop first.\n' >&2
        return 1
    fi

    directory="$(state_directory)" || fail 'No safe directory for kiosk launch identity.'
    state="$directory/clock-kiosk.state"
    if [[ -e "$state" || -L "$state" ]]; then
        private_state_file "$state" || fail "Refusing unsafe kiosk state: $state"
    fi
    resolve_chromium_launcher
    check_x11
    mkdir -p "$PROFILE" "$LOG_DIR"
    start_unclutter
    : > "$CHROMIUM_LOG"
    printf 'Starting Chromium (%s) on DISPLAY=%s with profile %s\n' "$CHROMIUM" "$DISPLAY" "$PROFILE"
    printf 'URL: %s\n' "$url"
    nohup "$CHROMIUM" \
        --kiosk \
        "--user-data-dir=$PROFILE" \
        --disable-extensions \
        --no-first-run \
        --no-default-browser-check \
        --disable-session-crashed-bubble \
        --noerrdialogs \
        --password-store=basic \
        --disable-sync \
        --disable-background-networking \
        --disable-component-update \
        "$url" \
        8>&- 9>&- </dev/null >"$CHROMIUM_LOG" 2>&1 &
    launcher_pid=$!
    launcher_identity="$(proc_identity "$launcher_pid")" ||
        fail "Cannot capture Chromium launcher PID $launcher_pid identity; inspect $CHROMIUM_LOG. No process was terminated."
    launcher_ticks="${launcher_identity#* }"

    # Poll for the browser anchored to this launch, independent of argv/environ.
    for ((tick=0; tick<=15; tick++)); do
        if root="$(launch_root "$launcher_pid" "$launcher_ticks")"; then break; fi
        (( tick == 15 )) || sleep 1
    done
    if [[ -z "$root" ]]; then
        printf 'ERROR: No matching Chromium kiosk process confirmed within 15 seconds.\n' >&2
        printf 'Launcher PID: %s; inspect %s\n' "$launcher_pid" "$CHROMIUM_LOG" >&2
        printf 'Browser may still be running; no process was terminated.\n' >&2
        return 1
    fi
    read -r pid ticks dev ino <<< "$root"
    if ! publish_state "$state" "$pid" "$ticks" "$dev" "$ino" "$url" ||
       ! verify_state || [[ "$record_pid" != "$pid" || "$record_url" != "$url" ]]; then
        printf 'ERROR: Cannot publish and verify kiosk launch identity: %s\n' "$state" >&2
        printf 'Browser PID %s was not terminated; inspect %s\n' "$pid" "$CHROMIUM_LOG" >&2
        return 1
    fi
    printf 'Chromium kiosk process confirmed (PID: %s).\n' "$pid"
    printf 'This confirms process startup only; check the attached screen.\n'
    printf 'Log: %s\n' "$CHROMIUM_LOG"
}

# Rescan before signaling, minimizing the risk from PID reuse.
signal_chromium() {
    local signal="$1" pid
    shift
    for pid in "$@"; do
        if is_chromium_pid "$pid"; then
            kill "-$signal" "$pid" 2>/dev/null || true
        fi
    done
}

stop_chromium() {
    local tick
    local -a found=() remaining=()
    collect_pids found chromium_pids || fail 'Cannot inspect Chromium processes.'
    if (( ${#found[@]} == 0 )); then
        printf 'No Chromium processes owned by pi remain.\n'
        return 0
    fi
    printf 'Stopping ALL %s Chromium process(es) owned by pi on this Pi.\n' "${#found[@]}"
    signal_chromium TERM "${found[@]}"
    for ((tick=0; tick<5; tick++)); do
        sleep 1
        collect_pids remaining chromium_pids || fail 'Cannot verify Chromium stop.'
        if (( ${#remaining[@]} == 0 )); then
            printf 'Stop confirmed: no matching Chromium processes remain.\n'
            return 0
        fi
    done

    printf 'Chromium remains after SIGTERM; escalating to SIGKILL.\n' >&2
    signal_chromium KILL "${remaining[@]}"
    for ((tick=0; tick<3; tick++)); do
        sleep 1
        collect_pids remaining chromium_pids || fail 'Cannot verify Chromium stop.'
        if (( ${#remaining[@]} == 0 )); then
            printf 'Stop confirmed after escalation.\n'
            return 0
        fi
        signal_chromium KILL "${remaining[@]}"
    done
    printf 'ERROR: Chromium still present (PID(s): %s).\n' "${remaining[*]}" >&2
    return 1
}

signal_unclutter() {
    local signal="$1" pid
    shift
    for pid in "$@"; do
        if is_unclutter_on_target "$pid"; then
            kill "-$signal" "$pid" 2>/dev/null || true
        fi
    done
}

stop_unclutter() {
    local tick
    local -a remaining=()
    collect_pids remaining unclutter_target_pids || fail 'Cannot inspect unclutter processes.'
    (( ${#remaining[@]} > 0 )) || return 0
    signal_unclutter TERM "${remaining[@]}"
    for ((tick=0; tick<5; tick++)); do
        sleep 1
        collect_pids remaining unclutter_target_pids || fail 'Cannot verify unclutter stop.'
        (( ${#remaining[@]} > 0 )) || return 0
    done
    printf 'unclutter on :0 remains after SIGTERM; escalating to SIGKILL.\n' >&2
    for ((tick=0; tick<3; tick++)); do
        signal_unclutter KILL "${remaining[@]}"
        sleep 1
        collect_pids remaining unclutter_target_pids || fail 'Cannot verify unclutter stop.'
        (( ${#remaining[@]} > 0 )) || return 0
    done
    printf 'ERROR: unclutter on :0 still present (PID(s): %s).\n' "${remaining[*]}" >&2
    return 1
}

stop_kiosk() {
    local state_error=0
    stop_chromium || return 1
    if ! remove_state; then
        printf 'ERROR: Cannot safely remove the kiosk state record.\n' >&2
        state_error=1
    fi
    stop_unclutter || return 1
    return "$state_error"
}

kiosk_is_active() {
    local -a found=()
    collect_pids found kiosk_pids || return 1
    (( ${#found[@]} > 0 )) && return 0
    return 3
}

show_status() {
    local pid
    local -a all=() kiosk=() cursor=() cursor_target=()
    collect_pids all chromium_pids || fail 'Cannot inspect Chromium processes.'
    collect_pids kiosk kiosk_pids || fail 'Cannot inspect kiosk processes.'
    mapfile -t cursor < <(unclutter_pids)
    mapfile -t cursor_target < <(unclutter_target_pids)
    printf 'Target: %s, user: %s\n' "$DISPLAY_TARGET" "$TARGET_USER"
    if openbox_pid >/dev/null; then
        printf 'Openbox: process on :0 present (X11 access not checked here)\n'
    else
        printf 'Openbox: no readable :0 process found\n'
    fi
    if (( ${#kiosk[@]} > 0 )); then
        printf 'Kiosk: matching Chromium browser process(es) %s\n' "${kiosk[*]}"
        for pid in "${kiosk[@]}"; do
            ps -p "$pid" -o pid=,stat=,etime=,args= 2>/dev/null || true
        done
    else
        printf 'Kiosk: no matching browser process confirmed\n'
    fi
    printf 'All Chromium process count (pi): %s\n' "${#all[@]}"
    if (( ${#all[@]} > 0 )); then
        printf 'All Chromium PID(s): %s\n' "${all[*]}"
    fi
    if (( ${#cursor_target[@]} > 0 )); then
        printf 'unclutter on :0: PID(s) %s\n' "${cursor_target[*]}"
    else
        printf 'unclutter on :0: none confirmed\n'
    fi
    printf 'All unclutter process count (pi): %s\n' "${#cursor[@]}"
    printf 'Logs: %s ; %s\n' "$CHROMIUM_LOG" "$UNCLUTTER_LOG"
    printf 'Process state does NOT establish visible fullscreen rendering.\n'
}

main() {
    local command="${1:-}" url
    if [[ "$command" == help || "$command" == -h || "$command" == --help ]]; then
        usage
        return 0
    fi
    case "$command" in
        start|stop|restart|status) ;;
        *) usage >&2; return 2 ;;
    esac
    shift
    require_pi
    case "$command" in
        start|restart)
            (( $# <= 1 )) || fail 'Provide no more than one URL.'
            url="${1:-${CLOCK_URL:-$DEFAULT_URL}}"
            [[ -n "$url" ]] || fail 'URL cannot be empty.'
            [[ "$url" != -* ]] || fail 'URL must not begin with "-".'
            lock_lifecycle
            if [[ "$command" == restart ]]; then
                stop_kiosk || return 1
            fi
            start_kiosk "$url"
            ;;
        stop)
            (( $# == 0 )) || fail "$command does not accept a URL."
            lock_lifecycle
            stop_kiosk
            ;;
        status)
            if (( $# == 0 )); then
                show_status
            elif (( $# == 1 )) && [[ "$1" == --is-active || "$1" == --quiet ]]; then
                kiosk_is_active
            else
                fail 'Usage: clock-kiosk.sh status [--is-active|--quiet]'
            fi
            ;;
    esac
}

main "$@"
