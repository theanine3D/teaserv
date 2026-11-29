-- Wear a hat: $wearhat <name> puts a cosmetic on your head. It sits on the
-- head bone, stays level and bobs with your animation. Caelum players see it
-- (docs/CAELUM_EXT.md, attached objects); stock clients see nothing. The
-- choice is remembered for your account and put back in every lobby you
-- enter, until $wearhat off. The server removes it when you leave a lobby.
--
-- The hats are listed in hats.csv (this folder), a spreadsheet file: open it
-- in Excel, LibreOffice Calc or Google Sheets, edit, and save it as CSV
-- (UTF-8, comma separated). Then run "extensions reload". The first row names
-- the columns, in any order (names in any case):
--   name           what players type ($wearhat <name>); required
--   displayname    the hat's name in messages ("Top Hat"); empty = name.
--                  At most 32 bytes. The hat list shows "Top Hat (tophat)"
--                  so players still see what to type.
--   model          the BML file (disc or server modpack); required
--   part           the model inside the BML; empty = its first model
--   height         units above the head bone (about 13.8 above the feet);
--                  empty = 1.5
--   scale_percent  size in percent (column "scale" also works); empty = 100
--   tilt           degrees around the sideways axis (rot_x); empty = 0
--   who            everyone, moderator or admin; empty = everyone
-- One hat per row. Empty rows and rows whose first cell starts with # are
-- skipped; a "-" cell counts as empty. The hat stays level and faces the way
-- the player faces: model it standing upright with its front toward +Z. A bad
-- row is reported in the server log with its line number and skipped.
--
-- Settings:
--   choices  more hats without editing hats.csv: "name:model.bml:part:height:
--            scale_percent:tilt:who:displayname" entries separated by commas
--            (empty fields allowed, trailing ones may be left out:
--            "crown:crown.bml:::::admin:Royal Crown"). hats.csv wins a name
--            listed in both.

local function split(text, sep)   -- the sandbox has no string.find or patterns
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

-- Who may wear a hat: the word in the list -> the permission level checked.
local WHO = {[""] = "everyone", everyone = "everyone", moderator = "moderator", moderators = "moderator",
             admin = "admin", admins = "admin"}
local WHO_TEXT = {moderator = "moderators", admin = "admins"}

local hats, names = {}, {}
local problems = {}   -- logged at package_load: initialization cannot log

-- f: name, model, part, height, scale, tilt, who, displayname ("" = not given)
local function add(f, where)
  local name = string.lower(f[1] or "")
  local height = (f[4] or "") == "" and 1.5 or tonumber(f[4])
  local scale = (f[5] or "") == "" and 100 or tonumber(f[5])
  local tilt = (f[6] or "") == "" and 0 or tonumber(f[6])
  local who = WHO[string.lower(f[7] or "")]
  local display = f[8] or ""
  if display == "" then display = name end
  if name == "" or (f[2] or "") == "" or not height or not scale or scale <= 0 or not tilt then
    problems[#problems + 1] = "Hat ignored (" .. where .. "): needs a name, a model and numbers for height, scale and tilt"
  elseif not who then
    problems[#problems + 1] = "Hat ignored (" .. where .. "): who must be everyone, moderator or admin"
  elseif #display > 32 then
    problems[#problems + 1] = "Hat ignored (" .. where .. "): displayname is longer than 32 bytes"
  elseif name == "off" then
    problems[#problems + 1] = "Hat ignored (" .. where .. "): \"off\" cannot be a hat's name"
  elseif hats[name] then
    problems[#problems + 1] = "Hat " .. name .. " is listed twice (" .. where .. "); the first is used"
  else
    hats[name] = {model = f[2], part = f[3] or "", height = height, scale = scale / 100, tilt = tilt, who = who,
                  display = display}
    names[#names + 1] = name
  end
end

-- hats.csv: a header row naming the columns, then one hat per row (the server splits the CSV: extensions.csv_rows).
local COLUMNS = {name = 1, model = 2, part = 3, height = 4, scale_percent = 5, scale = 5, tilt = 6, who = 7,
                 displayname = 8}
local rows, csv_error = extensions.csv_rows(extensions.package_text("hats.csv") or "")
if csv_error then
  problems[#problems + 1] = "hats.csv " .. csv_error .. "; the rows after it are ignored"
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
          problems[#problems + 1] = "hats.csv line " .. row.line .. ": column \"" .. column .. "\" is unknown or repeated; it is ignored"
        end
      end
      if not seen[1] or not seen[2] then
        problems[#problems + 1] = "hats.csv line " .. row.line .. ": the first row must name the columns, at least name and model"
        where_in_row = {}
        break
      end
    else
      local f = {"", "", "", "", "", "", "", ""}
      for i = 1, #row do
        local value = trim(row[i])
        if value == "-" then value = "" end
        if where_in_row[i] then
          f[where_in_row[i]] = value
        elseif value ~= "" and i > header_width then
          problems[#problems + 1] = "hats.csv line " .. row.line .. ": more cells than columns; the rest is ignored"
          break
        end
      end
      add(f, "hats.csv line " .. row.line)
    end
  end
end

for _, entry in ipairs(split(extensions.setting("choices"), ",")) do
  if trim(entry) ~= "" then
    local f = split(entry, ":")
    for i = 1, 8 do f[i] = trim(f[i] or "") end
    add(f, "setting choices: " .. entry)
  end
end

-- What the player of this callback may wear: two permission checks, whatever the length of the list.
local function rights()
  return {everyone = true, moderator = extensions.has_permission("moderator"), admin = extensions.has_permission("admin")}
end

-- The hats this player may wear, by display name with what to type after it ("Top Hat (tophat)"); staff see which
-- ones are restricted ("Royal Crown (crown, admins)").
local function offered(can)
  local out = {}
  for _, name in ipairs(names) do
    local h = hats[name]
    if can[h.who] then
      local notes = {}
      if h.display ~= name then notes[#notes + 1] = name end
      if WHO_TEXT[h.who] then notes[#notes + 1] = WHO_TEXT[h.who] end
      out[#out + 1] = #notes > 0 and (h.display .. " (" .. table.concat(notes, ", ") .. ")") or h.display
    end
  end
  return out
end

local function key(ctx) return "hat-" .. ctx.client_id end

-- Puts the hat on the player of this callback. Returns ok, reason.
local function wear(ctx, name)
  local h = hats[name]
  if not h then return false, "unknown_hat" end
  local here = extensions.position()
  if not here or not here.lobby_number then return false, "not_in_lobby" end
  local spec = {model = h.model, attach = ctx.client_id, bone = "head", upright = true, y = h.height, scale = h.scale}
  if h.part ~= "" then spec.model_part = h.part end
  if h.tilt ~= 0 then spec.rot_x = h.tilt end
  return extensions.caelum_object(here.lobby_number, key(ctx), spec)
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

extensions.on("package_load", function()
  for _, text in ipairs(problems) do extensions.log(text) end
end)

-- A remembered hat is put back in every lobby the player enters (while they may still wear it).
extensions.on("lobby_join", function(ctx)
  if ctx.is_game or not ctx.player_key then return end
  local name = extensions.player_get(ctx.player_key, "hat")
  local h = name and hats[name]
  if h and (h.who == "everyone" or extensions.has_permission(h.who)) then
    local ok, reason = wear(ctx, name)
    if not ok and reason ~= "not_in_lobby" then extensions.log("Hat " .. name .. " not shown: " .. tostring(reason)) end
  end
end)

extensions.command("wearhat", {cooldown_ms = 3000, help = "wearhat <name> | wearhat off | wearhat: list the hats",
    arguments = {{name = "choice", type = "word", max_bytes = 32, optional = true}}},
  function(ctx, raw, args)
    local choice = args.choice and string.lower(args.choice) or nil
    if choice == "off" then
      local here = extensions.position()
      if here and here.lobby_number then extensions.caelum_remove(here.lobby_number, key(ctx)) end
      if ctx.player_key then extensions.player_set(ctx.player_key, "hat", nil) end
      extensions.reply("Hat off.")
      return
    end
    local can = rights()
    local list = offered(can)
    if not choice then
      if #list == 0 then
        extensions.reply("No hats are set up on this server.")
      else
        reply_list("Hats: ", list, ". Use: wearhat <name>, wearhat off")
      end
      return
    end
    local h = hats[choice]
    if not h then
      reply_list("No hat named " .. choice .. ". Hats: ", list, "")
      return
    end
    if not can[h.who] then
      extensions.reply("The " .. h.display .. " is for " .. WHO_TEXT[h.who] .. " only.")
      return
    end
    local ok, reason = wear(ctx, choice)
    if ok then
      if ctx.player_key then extensions.player_set(ctx.player_key, "hat", choice) end
      extensions.reply("You are wearing the " .. h.display .. ".")
    elseif reason == "not_in_lobby" then
      extensions.reply("Hats can only be worn in a lobby.")
    elseif reason == "lobby_full" then
      extensions.reply("This lobby has no room for another hat right now.")
    else
      extensions.reply("The hat could not be put on (" .. tostring(reason) .. ").")
    end
  end)
