local n, q, held = 0, {}, 0
function vb()
  n = n + 1
  if held > 0 then held = held - 1; if held == 0 then flycast.input.releaseButtons(1, 0xffff) end end
  if n % 4 == 0 then
    local f = io.open("/tmp/flycast-keys/cmd")
    if f then local b, h = f:read("*n", "*n"); f:close(); os.remove("/tmp/flycast-keys/cmd")
      if b then flycast.input.pressButtons(1, b); held = h or 5 end end
  end
  if n % 4 == 0 then
    local f = io.open("/tmp/flycast-keys/dev")
    if f then
      for l in f:lines() do -- "port type", or "port type slot" for what is in slot 1 or 2 of the device
        local bus, t, slot = l:match("(%d+) (%d+) ?(%d*)")
        if bus and slot ~= "" then flycast.config.maple.setSubDeviceType(tonumber(bus), tonumber(slot), tonumber(t))
        elseif bus then flycast.config.maple.setDeviceType(tonumber(bus), tonumber(t)) end
      end
      f:close(); os.remove("/tmp/flycast-keys/dev")
    end
  end
  if n % 60 == 0 then local g = io.open("/tmp/flycast-keys/frames","w"); g:write(n); g:close() end
end
flycast_callbacks = { vblank = vb }
