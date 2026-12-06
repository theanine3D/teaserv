// Lobby bots owned by extension packages (the "bots" grant) and the "chat" event (the "chat.read" grant). The bots
// themselves are src/LobbyBots.hh; this file keeps each package's bots, puts them back when their lobby has room
// again, and enforces the limits below.

#include "Manager.hh"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>

#include "../Account.hh"
#include "../Client.hh"
#include "../Lobby.hh"
#include "../LobbyBots.hh"
#include "../SaveFileFormats.hh"
#include "../ServerState.hh"

namespace teaserv::extensions {
namespace {

constexpr size_t MAX_BOTS_PER_PACKAGE = 8;
constexpr size_t MAX_BOTS = 16;
constexpr auto MIN_MOVE_INTERVAL = std::chrono::milliseconds(200);
constexpr auto MIN_SAY_INTERVAL = std::chrono::milliseconds(1500);
constexpr auto RESHOW_DELAY = std::chrono::milliseconds(1500);
constexpr size_t BOT_TICK_INTERVAL = 20; // Manager ticks (50 ms each): rejoin checks once a second
constexpr size_t MAX_CHAT_EVENTS = 3; // per player per second
constexpr size_t MAX_CHAT_TEXT_BYTES = 256;

std::string bot_id(const std::string& owner, const std::string& key) {
  return owner + "/" + key;
}

// Appearance files live in the package's bots/ folder: a plain file name ending in .psochar or .pso3char
bool valid_look_name(const std::string& name) {
  if (name.empty() || name.size() > 64 || name[0] == '.') {
    return false;
  }
  for (char ch : name) {
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.')) {
      return false;
    }
  }
  return name.ends_with(".psochar") || name.ends_with(".pso3char");
}

std::filesystem::path bots_folder(const std::string& owner) {
  return std::filesystem::path("system/extensions") / owner / "bots";
}

size_t utf8_length(const std::string& text) {
  size_t count = 0;
  for (char ch : text) {
    count += (static_cast<uint8_t>(ch) & 0xC0) != 0x80;
  }
  return count;
}

} // namespace

uint32_t Manager::bot_guild_card_number(const std::string& owner, const std::string& key) const {
  // A stable number per bot (FNV-1a of its name) in 0x7E000000-0x7EFFFFFF, skipping accounts and other bots
  uint32_t hash = 0x811C9DC5;
  for (char ch : bot_id(owner, key)) {
    hash = (hash ^ static_cast<uint8_t>(ch)) * 0x01000193;
  }
  auto s = this->server.lock();
  for (uint32_t attempt = 0; attempt < 0x1000; attempt++) {
    uint32_t number = 0x7E000000 | ((hash + attempt) & 0x00FFFFFF);
    bool taken = false;
    for (const auto& [id, bot] : this->lobby_bots) {
      (void)id;
      taken |= bot.client && bot.client->login && (bot.client->login->account->account_id == number);
    }
    if (!taken && s && s->account_index) {
      try {
        s->account_index->from_account_id(number);
        taken = true;
      } catch (const std::exception&) {
      }
    }
    if (!taken) {
      return number;
    }
  }
  throw std::runtime_error("no free Guild Card number for a lobby bot");
}

BotResult Manager::bot_spawn(const std::string& owner, uint8_t lobby, const std::string& key, const BotSpawnSpec& spec) {
  auto package = this->packages.find(owner);
  auto s = this->server.lock();
  if (!s || package == this->packages.end() || !package->second->enabled() || !package->second->grants().count("bots")) {
    return {false, "unavailable"};
  }
  auto l = this->public_lobby(lobby);
  if (!l) {
    return {false, "no_such_lobby"};
  }
  if (!valid_look_name(spec.look)) {
    return {false, "bad_look_name"};
  }
  if (!spec.name.empty() && utf8_length(spec.name) > lobby_bots::MAX_NAME_CHARS) {
    return {false, "name_too_long"};
  }
  // Spawning an existing key replaces that bot
  this->bot_remove(owner, key);
  size_t owned = 0;
  for (const auto& [id, bot] : this->lobby_bots) {
    (void)id;
    owned += (bot.owner == owner);
  }
  if (owned >= MAX_BOTS_PER_PACKAGE || this->lobby_bots.size() >= MAX_BOTS) {
    return {false, "too_many_bots"};
  }

  std::shared_ptr<PSOBBCharacterFile> look;
  try {
    look = lobby_bots::load_look((bots_folder(owner) / spec.look).string());
  } catch (const std::exception& e) {
    this->log(owner, std::format("Bot {}: appearance {} not used: {}", key, spec.look, e.what()));
    return {false, "bad_look"};
  }

  LobbyBot bot;
  bot.owner = owner;
  bot.key = key;
  bot.lobby = lobby;
  bot.x = spec.x;
  bot.z = spec.z;
  bot.angle = lobby_bots::angle_from_degrees(spec.facing);
  try {
    bot.client = lobby_bots::create(s, look, this->bot_guild_card_number(owner, key), spec.name, l->is_ep3());
  } catch (const std::exception& e) {
    this->log(owner, std::format("Bot {} not created: {}", key, e.what()));
    return {false, "bad_look"};
  }
  // An administrator's kick (or anything else that disconnects it) takes the bot out until it is spawned again
  std::weak_ptr<Manager> weak = this->weak_from_this();
  uint64_t session = bot.client->id;
  std::static_pointer_cast<LobbyBotChannel>(bot.client->channel)->set_on_disconnect([weak, session]() {
    if (auto manager = weak.lock()) manager->bot_kicked(session);
  });

  bool present = lobby_bots::place(l, bot.client, bot.x, bot.z, bot.angle);
  if (present) {
    bot.reshow_at = std::chrono::steady_clock::now() + RESHOW_DELAY;
  }
  this->lobby_bots.emplace(bot_id(owner, key), std::move(bot));
  this->log(owner, std::format("Bot {} {} lobby {}", key, present ? "joined" : "waits for room in", lobby));
  return {true, present ? "present" : "waiting"};
}

BotResult Manager::bot_move(const std::string& owner, const std::string& key, double x, double z, bool run) {
  auto it = this->lobby_bots.find(bot_id(owner, key));
  if (it == this->lobby_bots.end()) {
    return {false, "no_such_bot"};
  }
  auto& bot = it->second;
  auto now = std::chrono::steady_clock::now();
  if (now - bot.last_move < MIN_MOVE_INTERVAL) {
    return {false, "rate_limited"};
  }
  bot.last_move = now;
  bot.x = x;
  bot.z = z;
  if (!bot.client->lobby.lock()) {
    return {true, "waiting"};
  }
  lobby_bots::move(bot.client, static_cast<float>(x), static_cast<float>(z), run);
  return {true, "present"};
}

BotResult Manager::bot_face(const std::string& owner, const std::string& key, double degrees) {
  auto it = this->lobby_bots.find(bot_id(owner, key));
  if (it == this->lobby_bots.end()) {
    return {false, "no_such_bot"};
  }
  auto& bot = it->second;
  auto now = std::chrono::steady_clock::now();
  if (now - bot.last_move < MIN_MOVE_INTERVAL) {
    return {false, "rate_limited"};
  }
  bot.last_move = now;
  bot.angle = lobby_bots::angle_from_degrees(degrees);
  if (!bot.client->lobby.lock()) {
    return {true, "waiting"};
  }
  lobby_bots::face(bot.client, bot.angle);
  return {true, "present"};
}

BotResult Manager::bot_say(const std::string& owner, const std::string& key, const std::string& text) {
  auto it = this->lobby_bots.find(bot_id(owner, key));
  if (it == this->lobby_bots.end()) {
    return {false, "no_such_bot"};
  }
  auto& bot = it->second;
  if (!bot.client->lobby.lock()) {
    return {false, "not_present"};
  }
  auto now = std::chrono::steady_clock::now();
  if (now - bot.last_say < MIN_SAY_INTERVAL) {
    return {false, "rate_limited"};
  }
  bot.last_say = now;
  lobby_bots::say(bot.client, text);
  return {true, "present"};
}

bool Manager::bot_remove(const std::string& owner, const std::string& key) {
  auto it = this->lobby_bots.find(bot_id(owner, key));
  if (it == this->lobby_bots.end()) {
    return false;
  }
  try {
    lobby_bots::remove(it->second.client);
  } catch (const std::exception& e) {
    this->log(owner, std::format("Bot {} removal: {}", key, e.what()));
  }
  this->lobby_bots.erase(it);
  return true;
}

std::vector<BotInfo> Manager::bot_list(const std::string& owner) const {
  std::vector<BotInfo> ret;
  for (const auto& [id, bot] : this->lobby_bots) {
    (void)id;
    if (bot.owner == owner) {
      auto l = this->public_lobby(bot.lobby);
      ret.emplace_back(BotInfo{bot.key, bot.lobby, l ? static_cast<int64_t>(l->lobby_id) : 0,
          static_cast<bool>(bot.client->lobby.lock()), bot.x, bot.z});
    }
  }
  return ret;
}

BotResult Manager::bot_save_look(const std::string& owner, const Context& context, const std::string& key) {
  auto package = this->packages.find(owner);
  if (package == this->packages.end() || !package->second->enabled() || !package->second->grants().count("bots")) {
    return {false, "unavailable"};
  }
  auto c = this->live_client(context);
  if (!c || c->is_lobby_bot) {
    return {false, "no_player"};
  }
  auto character = c->character_file(false);
  if (!character) {
    return {false, "no_character"};
  }
  try {
    auto folder = bots_folder(owner);
    std::filesystem::create_directories(folder);
    auto filename = key + ".psochar";
    lobby_bots::save_look((folder / filename).string(), *character);
    this->log(owner, std::format("Bot appearance {} saved from {}", filename, context.player_name));
    return {true, filename};
  } catch (const std::exception& e) {
    this->log(owner, std::format("Bot appearance {} not saved: {}", key, e.what()));
    return {false, "save_failed"};
  }
}

void Manager::bot_kicked(uint64_t client_id) {
  for (auto& [id, bot] : this->lobby_bots) {
    if (bot.client && bot.client->id == client_id && !bot.kicked) {
      bot.kicked = true;
      try {
        lobby_bots::remove(bot.client);
      } catch (const std::exception& e) {
        this->log(bot.owner, e.what());
      }
      this->log(bot.owner, std::format("Bot {} was disconnected; it stays out until the package spawns it again", bot.key));
    }
  }
}

void Manager::bots_tick() {
  if (this->lobby_bots.empty()) {
    return;
  }
  auto now = std::chrono::steady_clock::now();
  bool rejoin_check = (this->ticks % BOT_TICK_INTERVAL) == 0;
  for (auto& [id, bot] : this->lobby_bots) {
    (void)id;
    if (bot.kicked) {
      continue;
    }
    if (bot.client->lobby.lock()) {
      // Players who were still loading the lobby when the bot arrived see it where it stands
      if (bot.reshow_at != std::chrono::steady_clock::time_point{} && now >= bot.reshow_at) {
        bot.reshow_at = {};
        lobby_bots::face(bot.client, bot.angle);
      }
    } else if (rejoin_check) {
      // Back in when the lobby has room again (a player took its slot, or the lobby was not there yet)
      auto l = this->public_lobby(bot.lobby);
      if (l && lobby_bots::lobby_has_room(*l) &&
          lobby_bots::place(l, bot.client, static_cast<float>(bot.x), static_cast<float>(bot.z), bot.angle)) {
        bot.reshow_at = now + RESHOW_DELAY;
      }
    }
  }
}

void Manager::bots_cleanup_owner(const std::string& owner) {
  for (auto it = this->lobby_bots.begin(); it != this->lobby_bots.end();) {
    if (it->second.owner == owner) {
      try {
        lobby_bots::remove(it->second.client);
      } catch (const std::exception& e) {
        this->log(owner, e.what());
      }
      it = this->lobby_bots.erase(it);
    } else {
      it++;
    }
  }
}

void Manager::bots_remove_all() {
  for (auto& [id, bot] : this->lobby_bots) {
    (void)id;
    try {
      lobby_bots::remove(bot.client);
    } catch (const std::exception&) {
      // The server may be shutting down; its lobbies go with it
    }
  }
  this->lobby_bots.clear();
}

std::string Manager::bots_info() const {
  size_t present = 0;
  for (const auto& [id, bot] : this->lobby_bots) {
    (void)id;
    present += static_cast<bool>(bot.client->lobby.lock());
  }
  return std::format("Lobby bots: {} ({} in a lobby)", this->lobby_bots.size(), present);
}

void Manager::lobby_chat(std::shared_ptr<Client> client, std::shared_ptr<Lobby> lobby, const std::string& text) {
  if (!client || !lobby || client->is_lobby_bot || client->proxy_session || !client->login || lobby->is_game()) {
    return;
  }
  bool any = false;
  for (const auto& [id, runtime] : this->packages) {
    (void)id;
    any |= runtime->enabled() && runtime->grants().count("chat.read");
  }
  if (!any) {
    return;
  }
  // At most MAX_CHAT_EVENTS lines per player per second reach the packages
  auto now = std::chrono::steady_clock::now();
  auto& window = this->chat_windows[client->id];
  if (now - window.start >= std::chrono::seconds(1)) {
    window.start = now;
    window.count = 0;
  }
  if (++window.count > MAX_CHAT_EVENTS) {
    return;
  }
  std::string line = text;
  if (line.size() > MAX_CHAT_TEXT_BYTES) {
    size_t end = MAX_CHAT_TEXT_BYTES; // never hand Lua a cut UTF-8 sequence
    while ((end > 0) && ((static_cast<uint8_t>(line[end]) & 0xC0) == 0x80)) {
      end--;
    }
    line.resize(end);
  }
  auto context = this->context_for(client, lobby);
  for (auto& [id, runtime] : this->packages) {
    try {
      runtime->emit_chat(context, line);
      if (!runtime->enabled()) {
        this->cleanup_scene_owner(id);
      }
    } catch (const std::exception& e) {
      this->log(id, e.what());
    }
  }
  this->flush_scene_updates();
}

} // namespace teaserv::extensions
