# Lobby bots

A lobby bot is a server-side fake player. It stands in a public lobby, walks around, says lines in chat and answers players. Clients need no changes: every version sees an ordinary player with a name, a look, a chat bubble and walking animations. Extension packages control bots through the `bots` grant; the bundled `lobby-bot` package sets them up from spreadsheet files.

## How a bot appears in a lobby

A bot is a `Client` with a `LobbyBotChannel` (`src/LobbyBots.hh`) and `Client::is_lobby_bot` set. It has no connection: every packet sent to it is discarded. Because it sits in the lobby's client list, all existing send paths treat it like a player:

* **Joining.** Players already in the lobby get the usual join notification (`68`, with the bot's lobby data, inventory and appearance) converted for their own version. Players who join later get the bot in the lobby join (`67`). A new arrival's floor announcement (`6x1F`) is answered with the bot's position (`6x20`), as real players do.
* **Leaving.** Players get the usual leave notification (`69`) when the bot is removed, when its package is disabled or reloaded, and when the extension host shuts down.
* **Walking.** `6x40` (walk) or `6x42` (run) to a point, then `6x3E` (stop, with facing). Versions without `6x3E` (DC NTE, 11/2000) get `6x3F` instead. Subcommand numbers are translated for each recipient's version.
* **Talking.** `06` chat from the bot's Guild Card number and name, so the chat bubble appears over the bot.

### Slots

* A bot takes one of the lobby's 12 slots only while one is free, and only in a public lobby (not a game, not the overflow lobby). A lobby holds at most two bots.
* A bot never becomes the lobby leader and does not count when the server decides who leads.
* A joining player always gets a slot: when the lobby is full apart from its bots, a bot leaves to make room (`Lobby::add_client` evicts it and sends `69`). The lobby list and the join checks count players only (`Lobby::count_human_clients`).
* An evicted bot comes back by itself when its lobby has a free slot again (checked once a second).

### What players cannot do to a bot

Everything aimed at a bot is dropped: Guild Cards sent to it, trade and card-trade requests, whispers and simple mail. `Lobby::find_client` and `ServerState::find_client` skip bots, so name and Guild Card number lookups (whispers, `$kick`, `$ban` and similar commands) do not find them. A bot's Guild Card number is in `0x7E000000`-`0x7EFFFFFF` and never belongs to an account. Bots are not listed in the server's client list and never run commands.

## Appearance

A bot's look is a character file in its package's `bots/` folder (`system/extensions/<package>/bots/`):

* **`.psochar`** (newserv/Ephinea format). `extensions.bot_save_look(key)` (the `lobby-bot` package's `$botlook <key>`) writes one from the calling player's current character, so an administrator can dress a character in game and copy it. BB characters saved with `$savechar` are also `.psochar` files.
* **`.pso3char`** (an Episode 3 character saved with `$savechar`, from `system/players/backup_player_<account>_<n>.pso3char`).

GameCube memory card exports (`.gci`) are not supported: Episode 3 saves are encrypted per memory card serial number.

Files are checked before use: exact file size, a known class (0-11) and section ID (0-9), at most 30 inventory items and a readable, non-empty name. The name may be replaced per bot (at most 12 characters).

## Script API (`bots` grant)

All functions run in any callback with an extension context (commands, events, timers, schedules); `bot_save_look` needs a live player (a command). Lobbies are public lobby numbers counted from 0 (lobby 1 in the menu is 0, Caelum extra lobbies 20-63) or lobby names. Keys are 1-32 characters of `a-z 0-9 - _`, per package.

| Function | Result |
| --- | --- |
| `extensions.bot_spawn(lobby, key, {look = "file.psochar", name = "Guide", x = 0, z = 0, facing = 90})` | `true, "present"` (in the lobby now), `true, "waiting"` (joins when the lobby has room), or `false` and `"unavailable"`, `"no_such_lobby"`, `"bad_look_name"`, `"bad_look"`, `"name_too_long"`, `"too_many_bots"`. Spawning an existing key replaces that bot. `look` is required; `name`, `x`, `z` and `facing` (degrees) are optional. |
| `extensions.bot_move(key, x, z [, run])` | `true, "present"` or `"waiting"` (the position is kept for its return); `false, "no_such_bot"` or `"rate_limited"`. |
| `extensions.bot_face(key, degrees)` | Stops the bot where it is, facing that way. Same results as `bot_move`. |
| `extensions.bot_say(key, text)` | `true, "present"`; `false, "no_such_bot"`, `"not_present"` or `"rate_limited"`. Text is cut to 120 bytes; control characters are dropped. |
| `extensions.bot_remove(key)` | `true` if the package had that bot; it leaves its lobby. |
| `extensions.bot_list()` | `{{key, lobby, lobby_id, present, x, z}, ...}`. `lobby_id` is a string, comparable with `ctx.lobby_id`. |
| `extensions.bot_save_look(key)` | `true, "<key>.psochar"`, or `false` and `"no_player"`, `"no_character"`, `"save_failed"`. |

Limits: 8 bots per package and 16 in all; `bot_move` and `bot_face` at most every 200 ms per bot; `bot_say` at most every 1.5 s per bot. A disabled or reloaded package's bots leave at once. A bot that something disconnects (for example a server-side kick) stays out until its package spawns it again.

## The `chat` event (`chat.read` grant)

`extensions.on("chat", function(ctx, text) ... end)` receives plain chat in public lobbies: `ctx` is the speaker's usual context (`client_id`, `lobby_id`, `player_name`, `player_key`, ...) and `text` is the decoded line, at most 256 bytes. The server never passes game chat, Episode 3 team or private chat, chat commands, whispers or bot speech. Each player's lines reach packages at most three times per second; the rest are dropped. Handlers share the usual 10 ms callback budget. Registering the event needs both `events` and `chat.read`.

## The `lobby-bot` package

`system/extensions/lobby-bot` turns three spreadsheet files into bots. Enable it with the grants in `system/extensions/lobby-bot.config.example.json` (`commands`, `chat.reply`, `events`, `schedule`, `storage`, `lobby.read`, `bots`, `chat.read`). The file header in `main.lua` describes every column; in short:

* **`bots.csv`**: `key, lobby, look, name, x, z, radius, line_seconds, move`. Lobby numbers count from 1 here, as in the lobby menu. A bot wanders at random within `radius` of its home spot, stops and turns, and says one of its idle lines every `line_seconds` (with some variation).
* **`lines.csv`**: `key, text`, one idle line per row.
* **`responses.csv`**: `key, match, trigger, reply`. `key` `*` means every bot; `match` is `contains` or `exact` (case-insensitive); `{name}` in the reply becomes the speaker's name. A bot in the speaker's lobby answers with the first matching row after the `reply_delay_ms` setting (default 900 ms).

Administrator commands: `$bot list`, `$bot reload` (respawn every bot, for example after a new look file), `$bot here <key>` (the administrator's position and lobby become the bot's home; stored in package storage and kept across restarts) and `$botlook <key>` (copy the administrator's look to `bots/<key>.psochar` and respawn the bot with it). CSV changes take effect with `extensions reload`.

The shipped `bots.csv` has its example row commented out, so the package adds no bot until it is set up.

## Tests

`run-static-tests` covers the slot rules with a real `ServerState` and capturing channels: a bot joins a lobby with a free slot and every player sees a `68` and a `6x3F`; it never becomes leader; a lobby full apart from a bot still accepts a player, who takes the bot's slot while the others get a `69`; packets sent to a bot are discarded; `find_client` skips bots; bot chat carries the bot's Guild Card number; and an appearance file round-trips through `save_look`/`load_look` while bad files are refused. `tests/extensions/LobbyBotTest.cc` (test `extension-lobby-bots`) covers the Lua API, the `chat` event and the shipped `lobby-bot` package against a fake host.
