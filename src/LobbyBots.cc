#include "LobbyBots.hh"

#include <cmath>
#include <filesystem>

#include <phosg/Filesystem.hh>

#include "Account.hh"
#include "Client.hh"
#include "CommandFormats.hh"
#include "GameServer.hh"
#include "Lobby.hh"
#include "ReceiveSubcommands.hh"
#include "SaveFileFormats.hh"
#include "SendCommands.hh"
#include "ServerState.hh"

LobbyBotChannel::LobbyBotChannel(Version version, std::shared_ptr<asio::io_context> io_context)
    : Channel(version, Language::ENGLISH, "lobby-bot", phosg::TerminalFormat::END, phosg::TerminalFormat::END, false, false),
      io_context(std::move(io_context)) {}

void LobbyBotChannel::set_on_disconnect(std::function<void()> on_disconnect) {
  this->on_disconnect = std::move(on_disconnect);
}

std::string LobbyBotChannel::default_name() const {
  return "lobby-bot";
}

bool LobbyBotChannel::connected() const {
  return this->is_connected;
}

void LobbyBotChannel::disconnect() {
  if (!this->is_connected) {
    return;
  }
  this->is_connected = false;
  // The caller may be iterating the lobby's client list; remove the bot only after it returns.
  if (this->on_disconnect && this->io_context) {
    asio::post(*this->io_context, std::move(this->on_disconnect));
  }
  this->on_disconnect = nullptr;
}

size_t LobbyBotChannel::discarded_commands() const {
  return this->discarded;
}

void LobbyBotChannel::send_raw(std::string&&) {
  this->discarded++;
}

asio::awaitable<void> LobbyBotChannel::recv_raw(void*, size_t) {
  throw std::runtime_error("lobby bots do not receive commands");
  co_return;
}

namespace lobby_bots {

void check_look(const PSOBBCharacterFile& character) {
  const auto& visual = character.disp.visual;
  if (visual.sh.char_class > 11) {
    throw std::runtime_error("appearance has an unknown character class");
  }
  if (visual.sh.section_id > 9) {
    throw std::runtime_error("appearance has an unknown section ID");
  }
  if (character.inventory.num_items > 30) {
    throw std::runtime_error("appearance has more than 30 inventory items");
  }
  std::string name;
  try {
    name = visual.name.decode(Language::ENGLISH);
  } catch (const std::exception&) {
    throw std::runtime_error("appearance has an unreadable name");
  }
  if (name.empty()) {
    throw std::runtime_error("appearance has no name");
  }
}

std::shared_ptr<PSOBBCharacterFile> load_look(const std::string& filename) {
  if (!std::filesystem::is_regular_file(filename)) {
    throw std::runtime_error("appearance file not found");
  }
  std::shared_ptr<PSOBBCharacterFile> character;
  if (filename.ends_with(".pso3char")) {
    if (std::filesystem::file_size(filename) != sizeof(PSOGCEp3CharacterFile::Character)) {
      throw std::runtime_error("Episode 3 appearance file has the wrong size");
    }
    character = PSOBBCharacterFile::create_from_file(
        phosg::load_object_file<PSOGCEp3CharacterFile::Character>(filename));
  } else if (filename.ends_with(".psochar")) {
    if (std::filesystem::file_size(filename) != sizeof(PSOCHARFile)) {
      throw std::runtime_error("appearance file has the wrong size");
    }
    character = PSOCHARFile::load_shared(filename, false).character_file;
  } else {
    throw std::runtime_error("appearance files are .psochar or .pso3char files");
  }
  check_look(*character);
  return character;
}

void save_look(const std::string& filename, const PSOBBCharacterFile& character) {
  check_look(character);
  static const auto empty_system = std::make_shared<PSOBBBaseSystemFile>();
  auto temporary = filename + ".tmp";
  PSOCHARFile::save(temporary, empty_system, std::make_shared<PSOBBCharacterFile>(character));
  std::filesystem::rename(temporary, filename);
}

std::shared_ptr<Client> create(
    std::shared_ptr<ServerState> s,
    std::shared_ptr<PSOBBCharacterFile> look,
    uint32_t guild_card_number,
    const std::string& name,
    bool ep3) {
  if (!s || !look) {
    throw std::logic_error("lobby bot needs a server and an appearance");
  }
  // Extension packages start inside ServerState::create, before the game server exists; the server's startup
  // keeps a game server that is already there and opens its ports on it
  if (!s->game_server) {
    s->game_server = std::make_shared<GameServer>(s);
  }
  auto character = std::make_shared<PSOBBCharacterFile>(*look);
  if (!name.empty()) {
    character->disp.visual.name.encode(name, Language::ENGLISH);
  }
  check_look(*character);

  auto channel = std::make_shared<LobbyBotChannel>(ep3 ? Version::GC_EP3 : Version::GC_V3, s->io_context);
  auto bot = std::make_shared<Client>(s->game_server, channel, ServerBehavior::GAME_SERVER);
  // No connection: nothing to ping, and it never goes idle
  bot->send_ping_timer.cancel();
  bot->idle_timeout_timer.cancel();
  channel->terminal_send_color = phosg::TerminalFormat::END;
  channel->terminal_recv_color = phosg::TerminalFormat::END;
  bot->is_lobby_bot = true;

  auto login = std::make_shared<Login>();
  login->account = std::make_shared<Account>();
  login->account->account_id = guild_card_number;
  login->account->is_temporary = true;
  login->account->last_player_name = character->disp.visual.name.decode(Language::ENGLISH);
  login->gc_license = std::make_shared<GCLicense>();
  login->gc_license->serial_number = guild_card_number;
  bot->login = std::move(login);
  bot->set_lobby_bot_character(std::move(character));
  bot->log.info_f("Lobby bot created with Guild Card number {}", guild_card_number);
  return bot;
}

bool lobby_has_room(const Lobby& l) {
  if (l.is_game() || !l.check_flag(Lobby::Flag::PUBLIC) || l.check_flag(Lobby::Flag::IS_OVERFLOW)) {
    return false;
  }
  return (l.count_clients() < l.max_clients) && (l.count_lobby_bots() < MAX_PER_LOBBY);
}

namespace {

// The players a bot's commands go to: everyone else in its lobby except other bots
std::vector<std::shared_ptr<Client>> viewers(std::shared_ptr<Client> bot) {
  std::vector<std::shared_ptr<Client>> ret;
  auto l = bot->lobby.lock();
  if (!l) {
    return ret;
  }
  for (const auto& lc : l->clients) {
    if (lc && (lc != bot) && !lc->is_lobby_bot) {
      ret.emplace_back(lc);
    }
  }
  return ret;
}

// Sends a 60 subcommand (numbered as on v3) to one player, renumbered for its version. False if its version has no
// such subcommand.
template <typename CmdT>
bool send_subcommand(std::shared_ptr<Client> lc, CmdT cmd) {
  uint8_t number = translate_subcommand_number(lc->version(), Version::GC_V3, cmd.header.subcommand);
  if (!number) {
    return false;
  }
  cmd.header.subcommand = number;
  cmd.header.size = sizeof(CmdT) / 4;
  try {
    send_command_t(lc, 0x60, 0x00, cmd);
  } catch (const std::exception& e) {
    lc->log.warning_f("Failed to send lobby bot command: {}", e.what());
  }
  return true;
}

G_SetPosition_6x3F set_position_command(std::shared_ptr<Client> bot) {
  G_SetPosition_6x3F cmd;
  cmd.header.subcommand = 0x3F;
  cmd.header.client_id = bot->lobby_client_id;
  cmd.angle = bot->lobby_bot_angle;
  cmd.floor = static_cast<int16_t>(bot->floor);
  cmd.room = 0;
  cmd.pos = bot->pos;
  return cmd;
}

} // namespace

bool place(std::shared_ptr<Lobby> l, std::shared_ptr<Client> bot, float x, float z, uint16_t angle) {
  if (!l || !bot || !bot->is_lobby_bot || bot->lobby.lock() || !lobby_has_room(*l)) {
    return false;
  }
  l->add_client(bot);
  bot->pos.x = x;
  bot->pos.y = 0.0f;
  bot->pos.z = z;
  bot->floor = LOBBY_FLOOR;
  bot->lobby_bot_angle = angle;
  for (const auto& lc : viewers(bot)) {
    try {
      send_player_join_notification(lc, l, bot);
    } catch (const std::exception& e) {
      lc->log.warning_f("Failed to show lobby bot: {}", e.what());
    }
    send_subcommand(lc, set_position_command(bot));
  }
  l->log.info_f("Lobby bot {:X} joined in slot {}", bot->id, bot->lobby_client_id);
  return true;
}

void remove(std::shared_ptr<Client> bot) {
  auto l = bot ? bot->lobby.lock() : nullptr;
  if (!l) {
    return;
  }
  uint8_t client_id = bot->lobby_client_id;
  l->remove_client(bot);
  try {
    send_player_leave_notification(l, client_id);
  } catch (const std::exception& e) {
    l->log.warning_f("Failed to send lobby bot leave notification: {}", e.what());
  }
  l->log.info_f("Lobby bot {:X} left slot {}", bot->id, client_id);
}

void move(std::shared_ptr<Client> bot, float x, float z, bool run) {
  if (!bot->lobby.lock()) {
    return;
  }
  bot->pos.x = x;
  bot->pos.z = z;
  for (const auto& lc : viewers(bot)) {
    if (run) {
      G_MoveToPosition_6x41_6x42 cmd;
      cmd.header.subcommand = 0x42;
      cmd.header.client_id = bot->lobby_client_id;
      cmd.pos.x = x;
      cmd.pos.z = z;
      send_subcommand(lc, cmd);
    } else {
      G_WalkToPosition_6x40 cmd;
      cmd.header.subcommand = 0x40;
      cmd.header.client_id = bot->lobby_client_id;
      cmd.pos.x = x;
      cmd.pos.z = z;
      cmd.flags = 0;
      send_subcommand(lc, cmd);
    }
  }
}

void face(std::shared_ptr<Client> bot, uint16_t angle) {
  if (!bot->lobby.lock()) {
    return;
  }
  bot->lobby_bot_angle = angle;
  for (const auto& lc : viewers(bot)) {
    G_StopAtPosition_6x3E cmd;
    cmd.header.subcommand = 0x3E;
    cmd.header.client_id = bot->lobby_client_id;
    cmd.angle = angle;
    cmd.floor = static_cast<int16_t>(bot->floor);
    cmd.room = 0;
    cmd.pos = bot->pos;
    // DC NTE and 11/2000 have no stop command; they get a plain position update
    if (!send_subcommand(lc, cmd)) {
      send_subcommand(lc, set_position_command(bot));
    }
  }
}

void say(std::shared_ptr<Client> bot, const std::string& text) {
  if (!bot->lobby.lock()) {
    return;
  }
  // No control characters (a tab would end the name field) and no cut UTF-8 sequence at the end
  std::string clean;
  for (char ch : text) {
    if (static_cast<uint8_t>(ch) >= 0x20) {
      clean.push_back(ch);
    }
  }
  if (clean.size() > MAX_TEXT_BYTES) {
    size_t end = MAX_TEXT_BYTES;
    while ((end > 0) && ((static_cast<uint8_t>(clean[end]) & 0xC0) == 0x80)) {
      end--;
    }
    clean.resize(end);
  }
  if (clean.empty()) {
    return;
  }
  std::string name = bot->character_file()->disp.visual.name.decode(bot->language());
  uint32_t guild_card_number = bot->login->account->account_id;
  for (const auto& lc : viewers(bot)) {
    try {
      send_chat_message(lc, guild_card_number, name, clean, 0);
    } catch (const std::exception& e) {
      lc->log.warning_f("Failed to send lobby bot chat: {}", e.what());
    }
  }
}

void answer_floor_announcement(std::shared_ptr<Client> c) {
  auto l = c->lobby.lock();
  if (!l || l->is_game() || c->is_lobby_bot) {
    return;
  }
  for (const auto& bot : l->clients) {
    if (!bot || !bot->is_lobby_bot) {
      continue;
    }
    G_SetPosition_6x20 cmd;
    cmd.header.subcommand = 0x20;
    cmd.header.client_id = bot->lobby_client_id;
    cmd.floor = static_cast<int32_t>(bot->floor);
    cmd.pos = bot->pos;
    cmd.angle_y = bot->lobby_bot_angle;
    send_subcommand(c, cmd);
  }
}

uint16_t angle_from_degrees(double degrees) {
  double turns = degrees / 360.0;
  turns -= std::floor(turns);
  return static_cast<uint16_t>(static_cast<uint32_t>(turns * 65536.0) & 0xFFFF);
}

} // namespace lobby_bots
