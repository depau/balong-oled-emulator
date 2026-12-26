#!/system/bin/busybox sh
# Controls the Wi-Fi radios through the router's data model, for the Wi-Fi app. Radio 1 is 2.4 GHz, radio 2 is 5 GHz.
#
#   status              print the state of the radios
#   set RADIO 0|1       disable or enable a radio
#   wps RADIO pbc|stop  start or stop the WPS pairing
#   arm                 enable both radios in 2 minutes, unless it's canceled or armed again in the meantime
#   cancel              cancel that, leaving the radios as they are
#
# The caller must arm the restore in a separate run before disabling a radio. That may lock out whoever is using the
# router over Wi-Fi, and a caller that gives up on a run also kills everything that was started by it.

LUARUN=${WIFI_LUARUN:-/system/xbin/luarun}
PENDING=${WIFI_STATE_DIR:-/var}/wifi_restore # contains the PID of the run that armed it
DELAY=${WIFI_RESTORE_DELAY:-120}
RADIO=InternetGatewayDevice.X_Config.Wifi.Radio

# Run some Lua code, printing what it writes to `out`: luarun discards the standard output.
# luarun reads its script from stdin, but it silently does nothing when stdin is a pipe
# (how mksh, the default /system/bin/sh, implements here-docs); feed it a regular file.
run_lua() {
  rm -f "$PENDING.$$"
  local script="$PENDING.$$.lua"
  {
    # printf, not echo: mksh's echo interprets backslash escapes, mangling the Lua code
    printf '%s\n' 'dm = require("dm")'
    printf 'out = io.open("%s", "w")\n' "$PENDING.$$"
    printf '%s\n' "$1"
    printf '%s\n' 'out:close()'
  } > "$script"
  "$LUARUN" > /dev/null 2>&1 < "$script"
  rm -f "$script"
  cat "$PENDING.$$" && rm -f "$PENDING.$$"
}

set_parameter() {
  # 100004 means that the data model is busy
  # The change is applied asynchronously while the client session lives: if
  # luarun exits right after a successful write, the apply is aborted and the
  # data model stays busy (100004) until the wlan daemon restarts. Wait for
  # the apply inside the same session.
  code=$(run_lua "
    local code
    for _ = 1, 10 do
      code = dm.SetParameterValues('$1', '$2')
      if code ~= 100004 then break end
      os.execute('sleep 1')
    end
    if code == 0 then
      os.execute('sleep 3')
    end
    out:write(tostring(code))
  ")
  [ "$code" = 0 ] && return
  echo "error=$code"
  return 1
}

is_pending() {
  [ "$(cat "$PENDING")" = $$ ]
}

restore_later() {
  # The time doesn't pass while the router is suspended
  echo "wifi_restore_$$" > /sys/power/wake_lock
  sleep "$DELAY"
  while is_pending; do
    failed=
    set_parameter "$RADIO.1.Enable" 1 || failed=1
    set_parameter "$RADIO.2.Enable" 1 || failed=1
    if [ -n "$failed" ]; then
      sleep 10
    elif is_pending; then
      rm -f "$PENDING"
    fi
  done
  echo "wifi_restore_$$" > /sys/power/wake_unlock
}

case "$1" in
status)
  run_lua "
    local function get(path, name)
      local code, values = dm.GetParameterValues(path, { name })
      if code ~= 0 then return '' end
      return (tostring(values[path][name]):gsub('%c', ' '))
    end
    for radio = 1, 2 do
      local path = '$RADIO.' .. radio .. '.'
      out:write('enabled', radio, '=', get(path, 'Enable'), '\n')
      out:write('ssid', radio, '=', get(path .. 'Ssid.1.', 'SSID'), '\n')
      out:write('wps', radio, '=', get(path .. 'Ssid.1.WPS.', 'Status'), '\n')
    end
  " || exit 1
  if [ -e "$PENDING" ]; then echo "restore=1"; fi
  ;;
set) set_parameter "$RADIO.$2.Enable" "$3" ;;
wps)
  # WpsMode rejects plain SetParameterValues with 100004 while a value is being
  # applied; the object-set form is accepted, like the web UI does it
  code=$(run_lua "
    local code, errs = dm.SetObjToDB('$RADIO.$2.Ssid.1.WPS.', { { name = 'WpsMode', value = '$3' } })
    out:write(tostring(code))
  ")
  if [ "$code" != 0 ]; then
    echo "error=$code"
    exit 1
  fi
  ;;
arm)
  echo $$ > "$PENDING" || exit 1
  restore_later < /dev/null > /dev/null 2>&1 &
  ;;
cancel) rm -f "$PENDING" ;;
*) exit 2 ;;
esac
