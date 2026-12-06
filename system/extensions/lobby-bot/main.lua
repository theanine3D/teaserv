-- Lobby bots: fake players that stand in public lobbies, wander around their home spot, say idle lines now and then
-- and answer chat. Every client version sees a normal player. A bot takes one of the lobby's 12 slots only while
-- one is free: when a player needs the slot the bot leaves, and it comes back when there is room again.
--
-- To set up a bot, log in as an admin and stand where you want the bot.
-- Then, in bots.csv, remove the # from the guide example row, then run 'extensions reload'
-- Type $botlook guide to copy your character's look to the bot. Then use '$bot here guide' to set its home location.
-- Walk a few steps away, and the bot will appear where you were standing.
--
-- The bots are set up in three spreadsheet files in this folder (open them in Excel, LibreOffice Calc or Google
-- Sheets, edit, save as CSV, UTF-8, comma separated; then run "extensions reload"). The first row names the
-- columns, in any order and any case. Empty rows and rows whose first cell starts with # are skipped; a bad row is
-- reported in the server log with its line number.
--
-- bots.csv, one bot per row:
--   key           the bot's ID (1-32 characters of a-z 0-9 - _); required
--   lobby         the public lobby: its number (1 = the first lobby; Caelum extra lobbies too) or its name; required
--   look          the appearance file in the bots/ folder: a .psochar ($botlook writes one) or a .pso3char (an
--                 Episode 3 character saved with $savechar); empty = <key>.psochar
--   name          the name players see (at most 12 characters); empty = the name in the appearance file
--   x, z          its home spot; empty = 0. $bot here <key> sets both to where you stand.
--   radius        how far it wanders from home; empty or 0 = it stays put
--   line_seconds  seconds between its idle lines (lines.csv); empty = 120, 0 = it never says them
--   move          walk or run; empty = walk
-- lines.csv: key, text. One idle line per row; a bot says its lines in random order.
-- responses.csv: key, match, trigger, reply. When a player says something in the bot's lobby that matches the
--   trigger (any case), the bot answers with the reply. key * means every bot. match is "contains" (the trigger
--   appears anywhere in the line) or "exact" (the whole line); empty = contains. {name} in the reply becomes the
--   player's name. A bot answers at most one response per line, the first matching row.
--
-- Commands (administrators):
--   $bot list            the bots and where they are
--   $bot reload          take every bot out and bring it back (after a new look file, for example)
--   $bot here <key>      make where you stand the bot's home (and your lobby its lobby); kept across restarts
--   $botlook <key>       copy your character's look to bots/<key>.psochar, then bring the bot back with it
--
-- Lobby numbers here count from 1, as the lobby menu does. The server's own numbering (extensions.bot_spawn) counts
-- from 0.

local TICK_MS = 500
local reply_delay = extensions.setting("reply_delay_ms")

-- The sandbox has no string.find or patterns: trim and compare by hand.
local function trim(text)
  local first, last = 1, #text
  while first <= last and string.byte(text, first) <= 32 do first = first + 1 end
  while last >= first and string.byte(text, last) <= 32 do last = last - 1 end
  return string.sub(text, first, last)
end

local function contains(text, part)
  local n, m = #text, #part
  if m == 0 then return true end
  for i = 1, n - m + 1 do
    if string.sub(text, i, i + m - 1) == part then return true end
  end
  return false
end

local function replace_name(text, name)
  local out, i = {}, 1
  while i <= #text do
    if string.sub(text, i, i + 5) == "{name}" then
      out[#out + 1] = name
      i = i + 6
    else
      out[#out + 1] = string.sub(text, i, i)
      i = i + 1
    end
  end
  return table.concat(out)
end

local function valid_key(key)
  if #key < 1 or #key > 32 then return false end
  for i = 1, #key do
    local b = string.byte(key, i)
    if not ((b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 45 or b == 95) then return false end
  end
  return true
end

local problems = {}   -- logged at package_load: initialization cannot log

-- Reads a CSV data file into a list of {line = n, column = value, ...}, by the header row's names.
local function read_table(file, wanted)
  local rows, csv_error = extensions.csv_rows(extensions.package_text(file) or "")
  if csv_error then problems[#problems + 1] = file .. " " .. csv_error .. "; the rows after it are ignored" end
  local out, columns = {}, nil
  for _, row in ipairs(rows) do
    local first = trim(row[1] or "")
    local empty = true
    for i = 1, #row do if trim(row[i]) ~= "" then empty = false end end
    if not empty and string.sub(first, 1, 1) ~= "#" then
      if not columns then
        columns = {}
        for i = 1, #row do
          local name = string.lower(trim(row[i]))
          if wanted[name] then columns[i] = name
          elseif name ~= "" then problems[#problems + 1] = file .. ": unknown column " .. name .. " (ignored)" end
        end
      else
        local entry = {line = row.line}
        for i, name in pairs(columns) do
          local value = trim(row[i] or "")
          if value == "-" then value = "" end
          entry[name] = value
        end
        out[#out + 1] = entry
      end
    end
  end
  return out
end

local bots, order = {}, {}
for _, row in ipairs(read_table("bots.csv", {key = true, lobby = true, look = true, name = true, x = true, z = true,
                                             radius = true, line_seconds = true, move = true})) do
  local where = "bots.csv line " .. tostring(row.line)
  local key = string.lower(row.key or "")
  local lobby = row.lobby or ""
  local number = tonumber(lobby)
  local x, z = tonumber(row.x ~= "" and row.x or "0"), tonumber(row.z ~= "" and row.z or "0")
  local radius = tonumber((row.radius or "") ~= "" and row.radius or "0")
  local seconds = tonumber((row.line_seconds or "") ~= "" and row.line_seconds or "120")
  local move = string.lower(row.move or "")
  if not valid_key(key) then
    problems[#problems + 1] = "Bot ignored (" .. where .. "): key must be 1-32 characters of a-z 0-9 - _"
  elseif bots[key] then
    problems[#problems + 1] = "Bot " .. key .. " is listed twice (" .. where .. "); the first is used"
  elseif lobby == "" or (number and (number < 1 or number > 64 or number % 1 ~= 0)) then
    problems[#problems + 1] = "Bot ignored (" .. where .. "): lobby must be a lobby number from 1 or a lobby name"
  elseif not x or not z or not radius or radius < 0 or not seconds or seconds < 0 then
    problems[#problems + 1] = "Bot ignored (" .. where .. "): x, z, radius and line_seconds must be numbers"
  elseif move ~= "" and move ~= "walk" and move ~= "run" then
    problems[#problems + 1] = "Bot ignored (" .. where .. "): move must be walk or run"
  else
    local look = row.look or ""
    if look == "" then look = key .. ".psochar" end
    bots[key] = {key = key, lobby = number and (number - 1) or lobby, look = look, name = row.name or "",
                 x = x, z = z, radius = radius, seconds = seconds, run = move == "run", lines = {}}
    order[#order + 1] = key
  end
end
if #order > 8 then
  problems[#problems + 1] = "bots.csv lists " .. #order .. " bots; a package may have 8, the rest are ignored"
  for i = #order, 9, -1 do bots[order[i]] = nil; order[i] = nil end
end

for _, row in ipairs(read_table("lines.csv", {key = true, text = true})) do
  local bot = bots[string.lower(row.key or "")]
  if not bot then
    problems[#problems + 1] = "lines.csv line " .. tostring(row.line) .. ": no bot named " .. tostring(row.key)
  elseif (row.text or "") ~= "" then
    bot.lines[#bot.lines + 1] = row.text
  end
end

local responses = {}
for _, row in ipairs(read_table("responses.csv", {key = true, match = true, trigger = true, reply = true})) do
  local key = string.lower(row.key or "")
  local match = string.lower(row.match or "")
  if key ~= "*" and not bots[key] then
    problems[#problems + 1] = "responses.csv line " .. tostring(row.line) .. ": no bot named " .. key
  elseif match ~= "" and match ~= "contains" and match ~= "exact" then
    problems[#problems + 1] = "responses.csv line " .. tostring(row.line) .. ": match must be contains or exact"
  elseif (row.trigger or "") == "" or (row.reply or "") == "" then
    problems[#problems + 1] = "responses.csv line " .. tostring(row.line) .. ": needs a trigger and a reply"
  else
    responses[#responses + 1] = {key = key, exact = match == "exact", trigger = string.lower(row.trigger),
                                 reply = row.reply}
  end
end

-- Where each bot lives now: bots.csv, or what $bot here stored ("lobby x z")
local function home(bot)
  local stored = extensions.storage_get("home." .. bot.key)
  if stored then
    local parts, start = {}, 1
    for i = 1, #stored + 1 do
      if i > #stored or string.sub(stored, i, i) == " " then
        parts[#parts + 1] = string.sub(stored, start, i - 1)
        start = i + 1
      end
    end
    local lobby, x, z = tonumber(parts[1]), tonumber(parts[2]), tonumber(parts[3])
    if lobby and x and z then return lobby, x, z end
  end
  return bot.lobby, bot.x, bot.z
end

-- Per bot: ticks until its next walk, its next idle line, and its stop after a walk
local state = {}

local function spawn(bot)
  local lobby, x, z = home(bot)
  bot.home_x, bot.home_z = x, z
  local spec = {look = bot.look, x = x, z = z, facing = math.random(0, 359)}
  if bot.name ~= "" then spec.name = bot.name end
  local ok, status = extensions.bot_spawn(lobby, bot.key, spec)
  if not ok then
    extensions.log("Bot " .. bot.key .. " not added: " .. tostring(status) ..
                   (status == "bad_look" and " (copy a look with $botlook " .. bot.key .. ")" or ""))
  end
  state[bot.key] = {walk = math.random(4, 16), line = bot.seconds > 0 and math.random(10, 20) or -1, stop = -1}
  return ok, status
end

local function tick()
  for _, key in ipairs(order) do
    local bot, s = bots[key], state[key]
    if s then
      if s.stop > 0 then
        s.stop = s.stop - 1
        if s.stop == 0 then
          s.stop = -1
          extensions.bot_face(key, math.random(0, 359))
        end
      end
      if bot.radius > 0 then
        s.walk = s.walk - 1
        if s.walk <= 0 then
          local angle, distance = math.random() * 2 * math.pi, math.random() * bot.radius
          local x = bot.home_x + math.cos(angle) * distance
          local z = bot.home_z + math.sin(angle) * distance
          extensions.bot_move(key, x, z, bot.run)
          s.walk = math.random(12, 30)                      -- 6-15 seconds
          s.stop = math.max(2, math.floor(distance / 15) + 2) -- stand still (and turn) once there
        end
      end
      if s.line > 0 and #bot.lines > 0 then
        s.line = s.line - 1
        if s.line == 0 then
          extensions.bot_say(key, bot.lines[math.random(1, #bot.lines)])
          s.line = math.max(1, math.floor(bot.seconds * 1000 / TICK_MS * (0.75 + math.random() * 0.5)))
        end
      end
    end
  end
  extensions.service_after(TICK_MS, tick)
end

local function spawn_all()
  for _, key in ipairs(order) do spawn(bots[key]) end
end

extensions.on("package_load", function()
  for i = 1, math.min(#problems, 5) do extensions.log(problems[i]) end
  if #problems > 5 then extensions.log((#problems - 5) .. " more problems in the bot lists not shown") end
  spawn_all()
  extensions.service_after(TICK_MS, tick)
end)

-- Answers: plain lobby chat only (the server never passes whispers, team chat, game chat or commands)
extensions.on("chat", function(ctx, text)
  if #responses == 0 then return end
  local line = string.lower(trim(text))
  local answered = {}
  for _, info in ipairs(extensions.bot_list()) do
    if info.present and info.lobby_id == ctx.lobby_id and not answered[info.key] then
      for _, r in ipairs(responses) do
        if (r.key == "*" or r.key == info.key) and ((r.exact and line == r.trigger) or (not r.exact and contains(line, r.trigger))) then
          local reply, key = replace_name(r.reply, ctx.player_name or ""), info.key
          answered[key] = true
          extensions.service_after(reply_delay, function() extensions.bot_say(key, reply) end)
          break
        end
      end
    end
  end
end)

local function words(raw)
  local out, current = {}, ""
  for i = 1, #raw do
    local ch = string.sub(raw, i, i)
    if ch == " " then
      if current ~= "" then out[#out + 1] = current end
      current = ""
    else
      current = current .. ch
    end
  end
  if current ~= "" then out[#out + 1] = current end
  return out
end

local function save_look(key)
  local bot = bots[key]
  if not bot then
    extensions.reply("No bot named " .. key .. " in bots.csv.")
    return
  end
  local ok, status = extensions.bot_save_look(key)
  if not ok then
    extensions.reply("The look was not saved (" .. tostring(status) .. ").")
    return
  end
  if bot.look ~= status then
    extensions.reply("Saved bots/" .. status .. ", but bots.csv gives " .. key .. " the look " .. bot.look .. ".")
    return
  end
  local spawned, where = spawn(bot)
  extensions.reply("Saved bots/" .. status .. ". " .. key .. (spawned and (where == "present" and " is back with it." or
                   " comes back when its lobby has room.") or " could not come back (" .. tostring(where) .. ")."))
end

extensions.command("bot", {permission = "admin", cooldown_ms = 0,
  help = "bot list | bot reload | bot here <key>: lobby bots"},
  function(ctx, raw)
    local w = words(raw or "")
    local sub = string.lower(w[1] or "list")
    if sub == "list" then
      local list = extensions.bot_list()
      if #list == 0 then
        extensions.reply(#order == 0 and "No bots are set up (bots.csv)." or "No bot is in a lobby; see the server log.")
        return
      end
      local lines = {}
      for _, info in ipairs(list) do
        lines[#lines + 1] = info.key .. ": lobby " .. (info.lobby + 1) .. (info.present and "" or " (waiting)") ..
                            " at " .. math.floor(info.x) .. "," .. math.floor(info.z)
      end
      extensions.reply(table.concat(lines, "\n"))
    elseif sub == "reload" then
      spawn_all()
      extensions.reply("Bots brought back: " .. #order .. ".")
    elseif sub == "here" then
      local key = string.lower(w[2] or "")
      local bot = bots[key]
      if not bot then
        extensions.reply("Usage: $bot here <key> (a bot in bots.csv)")
        return
      end
      local here = extensions.position()
      if not here or here.is_game or not here.lobby_number then
        extensions.reply("Stand in a public lobby first.")
        return
      end
      extensions.storage_set("home." .. key, here.lobby_number .. " " .. math.floor(here.x) .. " " .. math.floor(here.z))
      local ok, status = spawn(bot)
      extensions.reply(ok and (key .. " lives here now.") or (key .. " could not come (" .. tostring(status) .. ")."))
    elseif sub == "look" then
      save_look(string.lower(w[2] or ""))
    else
      extensions.reply("Usage: $bot list | $bot reload | $bot here <key> | $botlook <key>")
    end
  end)

extensions.command("botlook", {permission = "admin", cooldown_ms = 0,
  help = "botlook <key>: copy your look to a lobby bot"},
  function(ctx, raw)
    local key = string.lower(words(raw or "")[1] or "")
    if key == "" then
      extensions.reply("Usage: $botlook <key>")
      return
    end
    save_look(key)
  end)
