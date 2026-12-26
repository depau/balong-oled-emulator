// Stands for luarun, that runs a Lua script from the standard input with access to the router's data model. As on the
// device, the standard output is discarded. Its files are in the current directory:
//
// - dm.*: the parameters that were changed, one per file
// - dm_calls: the changes, including those that failed
// - dm_error: the error code to return for the changes. With "100004", that means busy, it's only returned once.
#include <cstdio>
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

static constexpr const char *DATA_MODEL = R"lua(
  local WIFI = "InternetGatewayDevice.X_Config.Wifi.Radio."
  local values = {}
  for radio, ssid in ipairs { "Home", "Home 5G" } do
    values[WIFI .. radio .. ".Enable"] = 1
    values[WIFI .. radio .. ".Ssid.1.SSID"] = ssid
    values[WIFI .. radio .. ".Ssid.1.WPS.WpsMode"] = ""
    values[WIFI .. radio .. ".Ssid.1.WPS.Status"] = 0
  end

  local function read(path)
    local file = io.open(path)
    if not file then return nil end
    local content = file:read("a")
    file:close()
    return content
  end

  local function write(path, content, mode)
    local file = assert(io.open(path, mode or "w"))
    file:write(content)
    file:close()
  end

  local dm = {}

  function dm.GetParameterValues(path, names)
    local result = {}
    for _, name in ipairs(names) do
      local value = values[path .. name]
      if value == nil then return 9005 end
      local changed = read("dm." .. path .. name)
      result[name] = changed and (math.tointeger(changed) or changed) or value
    end
    return 0, { [path] = result }
  end

  function dm.SetParameterValues(name, value)
    write("dm_calls", name:gsub("^" .. WIFI:gsub("%.", "%%."), "") .. "=" .. value .. "\n", "a")
    local code = tonumber(read("dm_error") or "")
    if code == 100004 then os.remove("dm_error") end
    if code then return code end
    if values[name] == nil then return 9005 end
    write("dm." .. name, value)
    local wps = name:match("^(.*%.)WpsMode$")
    if wps then write("dm." .. wps .. "Status", value == "pbc" and "1" or "0") end
    return 0
  end

  -- The object-set form the Wi-Fi app uses for WPS, one path with a list of named values
  function dm.SetObjToDB(path, params)
    if values[path .. params[1].name] == nil then return 9005 end
    dm.SetParameterValues(path .. params[1].name, params[1].value)
    return 0
  end

  package.preload.dm = function() return dm end
)lua";

int main() {
  if (freopen("/dev/null", "w", stdout) == nullptr)
    return 1;
  lua_State *lua = luaL_newstate();
  luaL_openlibs(lua);
  if (luaL_dostring(lua, DATA_MODEL) || luaL_dofile(lua, nullptr))
    fprintf(stderr, "fake_luarun: %s\n", lua_tostring(lua, -1));
  lua_close(lua);
  return 0;
}
