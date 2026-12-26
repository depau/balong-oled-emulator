-- Speed test, based on the official Ookla client.

-- /etc/resolv.conf is on a read-only partition and it may point to a VPN that isn't running. Replace it with the one in
-- /online, but only for this process.
local COMMAND = [[
exec busyboxx unshare -m sh -c '
  busyboxx mount --bind /online/resolv.conf /system/etc/resolv.conf
  HOME=/root exec /system/xbin/speedtest --format=jsonl --progress=yes --accept-gdpr
' 2>&1]]

local status, last_error, running, dirty
local results

local function mbps(line, key)
  local bandwidth = line:match('"' .. key .. '":{.-"bandwidth":(%d+)')
  return bandwidth and tonumber(bandwidth) * 8 / 1e6
end

local function on_line(line)
  local kind = line:match('"type":"(%w+)"')
  if kind == "testStart" then
    results.server = line:match('"server":{.-"name":"([^"]+)"')
  elseif kind == "ping" then
    status = "Ping"
    results.ping = tonumber(line:match('"latency":([%d.]+)'))
  elseif kind == "download" or kind == "upload" then
    status = kind == "download" and "Download" or "Upload"
    results[kind] = mbps(line, kind)
    results.progress = tonumber(line:match('"progress":([%d.]+)'))
    table.insert(results.graph, { results[kind] or 0, kind })
  elseif kind == "result" then
    results.download, results.upload = mbps(line, "download"), mbps(line, "upload")
  else
    last_error = line:match('"message":"([^"]+)"') or last_error
  end
  dirty = true
end

local function start()
  status, last_error, running, dirty = "Connecting", nil, true, true
  results = { graph = {} }
  ui.exec(COMMAND, on_line, function(code)
    running, dirty = false, true
    status = code == 0 and "Done" or (last_error or "Failed, code " .. code)
  end)
end

local COLORS = { download = 0x40C0FF, upload = 0xC080FF }

local function draw_result(y, label, kind)
  gfx.text(4, y, label, 0xA0A0A0, 8)
  local value = results[kind] and ("%.1f"):format(results[kind]) or "-"
  local width = gfx.text_size(value)
  gfx.text(94 - width, y - 4, value, COLORS[kind])
  gfx.text(98, y, "Mbps", 0xA0A0A0, 8)
end

local function draw()
  local small = gfx.height <= 64
  gfx.clear(0x000000)
  gfx.text(4, 2, status, 0xFFFFFF, 8)
  if results.ping then
    local ping = ("%.0f ms"):format(results.ping)
    gfx.text(gfx.width - 4 - gfx.text_size(ping, 8), 2, ping, 0xA0A0A0, 8)
  end
  draw_result(20, "Down", "download")
  draw_result(38, "Up", "upload")

  if not small then
    -- The graph scrolls once it's full
    local top, height, columns = 58, 48, gfx.width - 8
    local first = math.max(1, #results.graph - columns + 1)
    local max = 1
    for i = first, #results.graph do
      max = math.max(max, results.graph[i][1])
    end
    for i = first, #results.graph do
      local bar = math.floor(results.graph[i][1] / max * height + 0.5)
      gfx.rect(4 + i - first, top + height - bar, 1, bar, COLORS[results.graph[i][2]])
    end
    gfx.rect(4, top + height, columns, 1, 0x606060)
  end
  local help = running and "Any key: stop" or "Menu: exit   Power: again"
  gfx.text((gfx.width - gfx.text_size(help, 8)) // 2, gfx.height - 14, help, 0xA0A0A0, 8)
end

ui.menu("Speed test", {
  "Every test uses about 100 MB of data on a fast connection.",
  "The Ookla client shares the connection results and the public IP address with Ookla and its partners. Starting the test accepts its terms.",
  { "Start and accept", function()
    start()
    ui.canvas {
      fps = 5,
      awake = true,
      tick = function()
        if dirty then
          dirty = false
          return true
        end
      end,
      draw = draw,
      key = function(key)
        if key == "power" and not running then
          start()
        else
          ui.exit()
        end
      end,
    }
  end },
})
