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
    if f then local bus, t = f:read("*n", "*n"); f:close(); os.remove("/tmp/flycast-keys/dev")
      if bus then flycast.config.maple.setDeviceType(bus, t) end end
  end
  if n % 60 == 0 then local g = io.open("/tmp/flycast-keys/frames","w"); g:write(n); g:close() end
end
flycast_callbacks = { vblank = vb }
