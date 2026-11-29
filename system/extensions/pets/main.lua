-- Pets: $pet <name> gives you a pet that follows you around the lobby. Caelum
-- players see it (docs/CAELUM_EXT.md, attached objects); stock clients see
-- nothing. The pet plays its idle motion while you stand still and its walk
-- motion while it follows you. The choice is remembered for your account and
-- the pet comes back in every lobby you enter, until $pet off. The server
-- removes a pet when its player leaves the lobby.
--
-- The pets are listed in pets.csv (this folder), a spreadsheet file: open it
-- in Excel, LibreOffice Calc or Google Sheets, edit, and save it as CSV
-- (UTF-8, comma separated). Then run "extensions reload". The first row names
-- the columns, in any order (names in any case):
--   name           what players type ($pet <name>); required
--   displayname    the pet's name in messages ("Nano Dragon"); empty = name.
--                  At most 32 bytes. The pet list shows "Nano Dragon
--                  (nanodragon)" so players still see what to type.
--   model          the BML file (disc or server modpack); required
--   part           the model inside the BML; empty = its first model
--   idle           motion while the player stands still; empty = none
--   walk           motion while the pet follows; empty = the idle motion
--   scale_percent  size in percent (column "scale" also works); empty = 100
--   who            everyone, moderator or admin; empty = everyone
--   offset         units above the ground (negative: below), for a model
--                  that sinks into the floor or floats; decimals allowed,
--                  -100 to 100; empty = 0
-- One pet per row. Empty rows and rows whose first cell starts with # are
-- skipped; a "-" cell counts as empty. Motions are .njm names: Caelum finds
-- a motion in whichever BML holds it (for example wait_re3_b_base.njm is in
-- bm_ene_rappy_motion.bml), so it need not be in the model's BML. A bad row
-- is reported in the server log with its line number and skipped.
--
-- Settings:
--   choices  more pets without editing pets.csv: "name:model.bml:part:idle:
--            walk:scale_percent:who:offset:displayname" entries separated by
--            commas (empty fields allowed, trailing ones may be left out:
--            "cat:cat.bml::cat_idle.njm:::moderator:2.5:Kitty Cat"). pets.csv
--            wins a name listed in both.
--   side     units to your right (negative: left), default 9
--   behind   units behind you, default 6

local side = extensions.setting("side")
local behind = extensions.setting("behind")

-- The sandbox has no string.find or patterns: split and trim by hand.
local function split(text, sep)
  local parts, start = {}, 1
  for i = 1, #text + 1 do
    if i > #text or string.sub(text, i, i) == sep then
      parts[#parts + 1] = string.sub(text, start, i - 1)
      start = i + 1
    end
  end
  return parts
end

local function trim(text)
  local first, last = 1, #text
  while first <= last and string.byte(text, first) <= 32 do first = first + 1 end
  while last >= first and string.byte(text, last) <= 32 do last = last - 1 end
  return string.sub(text, first, last)
end

-- Who may use a pet: the word in the list -> the permission level checked.
local WHO = {[""] = "everyone", everyone = "everyone", moderator = "moderator", moderators = "moderator",
             admin = "admin", admins = "admin"}
local WHO_TEXT = {moderator = "moderators", admin = "admins"}

local choices, names = {}, {}
local problems = {}   -- logged at package_load: initialization cannot log

-- f: name, model, part, idle, walk, scale, who, offset, displayname ("" = not given)
local function add(f, where)
  local name = string.lower(f[1] or "")
  local scale = (f[6] or "") == "" and 100 or tonumber(f[6])
  local who = WHO[string.lower(f[7] or "")]
  local offset = (f[8] or "") == "" and 0 or tonumber(f[8])
  local display = f[9] or ""
  if display == "" then display = name end
  if name == "" or (f[2] or "") == "" or not scale or scale <= 0 then
    problems[#problems + 1] = "Pet ignored (" .. where .. "): needs a name, a model and a positive scale"
  elseif not who then
    problems[#problems + 1] = "Pet ignored (" .. where .. "): who must be everyone, moderator or admin"
  elseif not offset or offset ~= offset or offset < -100 or offset > 100 then
    problems[#problems + 1] = "Pet ignored (" .. where .. "): offset must be a number from -100 to 100"
  elseif #display > 32 then
    problems[#problems + 1] = "Pet ignored (" .. where .. "): displayname is longer than 32 bytes"
  elseif name == "off" then
    problems[#problems + 1] = "Pet ignored (" .. where .. "): \"off\" cannot be a pet's name"
  elseif choices[name] then
    problems[#problems + 1] = "Pet " .. name .. " is listed twice (" .. where .. "); the first is used"
  else
    choices[name] = {model = f[2], part = f[3] or "", motion = f[4] or "", move = f[5] or "", scale = scale / 100, who = who,
                     offset = offset, display = display}
    names[#names + 1] = name
  end
end

-- pets.csv: a header row naming the columns, then one pet per row (the server splits the CSV: extensions.csv_rows).
local COLUMNS = {name = 1, model = 2, part = 3, idle = 4, walk = 5, scale_percent = 6, scale = 6, who = 7, offset = 8,
                 displayname = 9}
local rows, csv_error = extensions.csv_rows(extensions.package_text("pets.csv") or "")
if csv_error then
  problems[#problems + 1] = "pets.csv " .. csv_error .. "; the rows after it are ignored"
end
local function skipped(row)   -- an empty row, or a comment row (first cell starts with #)
  local first = trim(row[1] or "")
  if string.sub(first, 1, 1) == "#" then return true end
  for i = 1, #row do if trim(row[i]) ~= "" then return false end end
  return true
end
local where_in_row = nil   -- column number -> field number of add()
local header_width = 0
for _, row in ipairs(rows) do
  if not skipped(row) then
    if not where_in_row then
      where_in_row = {}
      header_width = #row
      local seen = {}
      for i = 1, #row do
        local column = string.lower(trim(row[i]))
        local field = COLUMNS[column]
        if field and not seen[field] then
          where_in_row[i] = field
          seen[field] = true
        elseif column ~= "" then
          problems[#problems + 1] = "pets.csv line " .. row.line .. ": column \"" .. column .. "\" is unknown or repeated; it is ignored"
        end
      end
      if not seen[1] or not seen[2] then
        problems[#problems + 1] = "pets.csv line " .. row.line .. ": the first row must name the columns, at least name and model"
        where_in_row = {}
        break
      end
    else
      local f = {"", "", "", "", "", "", "", "", ""}
      for i = 1, #row do
        local value = trim(row[i])
        if value == "-" then value = "" end
        if where_in_row[i] then
          f[where_in_row[i]] = value
        elseif value ~= "" and i > header_width then
          problems[#problems + 1] = "pets.csv line " .. row.line .. ": more cells than columns; the rest is ignored"
          break
        end
      end
      add(f, "pets.csv line " .. row.line)
    end
  end
end

for _, entry in ipairs(split(extensions.setting("choices"), ",")) do
  if trim(entry) ~= "" then
    local f = split(entry, ":")
    for i = 1, 9 do f[i] = trim(f[i] or "") end
    add(f, "setting choices: " .. entry)
  end
end

-- What the player of this callback may use: two permission checks, whatever the length of the list.
local function rights()
  return {everyone = true, moderator = extensions.has_permission("moderator"), admin = extensions.has_permission("admin")}
end

-- The pets this player may use, by display name with what to type after it ("Nano Dragon (nanodragon)");
-- staff see which ones are restricted ("Kitty (kitty, admins)").
local function offered(can)
  local out = {}
  for _, name in ipairs(names) do
    local c = choices[name]
    if can[c.who] then
      local notes = {}
      if c.display ~= name then notes[#notes + 1] = name end
      if WHO_TEXT[c.who] then notes[#notes + 1] = WHO_TEXT[c.who] end
      out[#out + 1] = #notes > 0 and (c.display .. " (" .. table.concat(notes, ", ") .. ")") or c.display
    end
  end
  return out
end

-- The server cuts a message after 200 bytes, so a long list goes out as several messages, split between names.
-- suffix is "" or starts with ". " (". Use: ..."); a list that fits stays one message.
local MESSAGE_BYTES = 200
local function reply_list(prefix, items, suffix)
  local whole = prefix .. table.concat(items, ", ") .. suffix
  if #whole <= MESSAGE_BYTES then
    extensions.reply(whole)
    return
  end
  local line, empty = prefix, true
  for _, item in ipairs(items) do
    if not empty and #line + 2 + #item + 1 > MESSAGE_BYTES then
      extensions.reply(line .. ",")
      line = item
    else
      line = line .. (empty and "" or ", ") .. item
    end
    empty = false
  end
  if #line + #suffix > MESSAGE_BYTES then
    extensions.reply(line .. ".")
    extensions.reply(string.sub(suffix, 3))
  else
    extensions.reply(line .. suffix)
  end
end

local function key(ctx) return "pet-" .. ctx.client_id end

-- Shows the pet next to the player of this callback. Returns ok, reason.
local function place(ctx, name)
  local c = choices[name]
  if not c then return false, "unknown_pet" end
  local here = extensions.position()
  if not here or not here.lobby_number then return false, "not_in_lobby" end
  local spec = {model = c.model, attach = ctx.client_id, follow = true, x = -side, z = -behind, scale = c.scale}
  if c.offset ~= 0 then spec.y = c.offset end   -- Caelum adds y to the player's height
  if c.part ~= "" then spec.model_part = c.part end
  if c.motion ~= "" then spec.motion = c.motion end
  if c.move ~= "" then spec.move_motion = c.move end
  return extensions.caelum_object(here.lobby_number, key(ctx), spec)
end

local function remove(ctx)
  local here = extensions.position()
  if here and here.lobby_number then extensions.caelum_remove(here.lobby_number, key(ctx)) end
end

extensions.on("package_load", function()
  for _, text in ipairs(problems) do extensions.log(text) end
end)

-- A remembered pet comes back in every lobby the player enters (while they may still use it).
extensions.on("lobby_join", function(ctx)
  if ctx.is_game or not ctx.player_key then return end
  local name = extensions.player_get(ctx.player_key, "pet")
  local c = name and choices[name]
  if c and (c.who == "everyone" or extensions.has_permission(c.who)) then
    local ok, reason = place(ctx, name)
    if not ok and reason ~= "not_in_lobby" then extensions.log("Pet " .. name .. " not shown: " .. tostring(reason)) end
  end
end)

extensions.command("pet", {cooldown_ms = 3000, help = "pet <name> | pet off | pet: list the pets",
    arguments = {{name = "choice", type = "word", max_bytes = 32, optional = true}}},
  function(ctx, raw, args)
    local choice = args.choice and string.lower(args.choice) or nil
    if choice == "off" then
      remove(ctx)
      if ctx.player_key then extensions.player_set(ctx.player_key, "pet", nil) end
      extensions.reply("Your pet went home.")
      return
    end
    local can = rights()
    local list = offered(can)
    if not choice then
      if #list == 0 then
        extensions.reply("No pets are set up on this server.")
      else
        reply_list("Pets: ", list, ". Use: pet <name>, pet off")
      end
      return
    end
    local c = choices[choice]
    if not c then
      reply_list("No pet named " .. choice .. ". Pets: ", list, "")
      return
    end
    if not can[c.who] then
      extensions.reply("The " .. c.display .. " is for " .. WHO_TEXT[c.who] .. " only.")
      return
    end
    local ok, reason = place(ctx, choice)
    if ok then
      if ctx.player_key then extensions.player_set(ctx.player_key, "pet", choice) end
      extensions.reply("Your " .. c.display .. " follows you now.")
    elseif reason == "not_in_lobby" then
      extensions.reply("Pets can only come along in a lobby.")
    elseif reason == "lobby_full" then
      extensions.reply("This lobby has no room for another pet right now.")
    else
      extensions.reply("Your pet could not come along (" .. tostring(reason) .. ").")
    end
  end)
