#pragma once

#include <functional>
#include <memory>
#include <string>

#include "Channel.hh"

class Client;
struct Lobby;
class ServerState;
struct PSOBBCharacterFile;

// The connection of a lobby bot. Everything sent to it is discarded, so every lobby send path (chat, guild cards,
// info board, movement, joins and leaves) works without a special case for bots. disconnect() (for example from an
// administrator's kick) calls on_disconnect once, on the next turn of the event loop.
class LobbyBotChannel : public Channel {
public:
  LobbyBotChannel(Version version, std::shared_ptr<asio::io_context> io_context);
  void set_on_disconnect(std::function<void()> on_disconnect);
  std::string default_name() const override;
  bool connected() const override;
  void disconnect() override;
  size_t discarded_commands() const;

protected:
  void send_raw(std::string&& data) override;
  asio::awaitable<void> recv_raw(void* data, size_t size) override;

private:
  std::shared_ptr<asio::io_context> io_context;
  std::function<void()> on_disconnect;
  bool is_connected = true;
  size_t discarded = 0;
};

// Server-side lobby bots: fake players that stand in a public lobby, walk and talk. Every client version sees a
// normal player (the usual join packets carry the bot's appearance). A bot is a Client with a LobbyBotChannel and
// Client::is_lobby_bot set; Lobby keeps it from leading and evicts it when a joining player needs its slot.
namespace lobby_bots {

constexpr size_t MAX_PER_LOBBY = 2;
constexpr size_t MAX_TEXT_BYTES = 120;
constexpr size_t MAX_NAME_CHARS = 12;
constexpr uint32_t LOBBY_FLOOR = 0x0F;

// Reads an appearance file: a .psochar (newserv/Ephinea format, as $botlook and BB $savechar write it) or a .pso3char
// (an Episode 3 character from $savechar). Throws std::runtime_error if the file is missing or fails check_look.
std::shared_ptr<PSOBBCharacterFile> load_look(const std::string& filename);
// Throws std::runtime_error unless the character can be shown as a lobby player (name, class, inventory size).
void check_look(const PSOBBCharacterFile& character);
// Writes the character as a .psochar file.
void save_look(const std::string& filename, const PSOBBCharacterFile& character);

// Creates a bot that is not yet in a lobby. guild_card_number is its Guild Card number; it should not belong to an
// account. name, if not empty, replaces the character's name. ep3 picks the Episode 3 client version for the bot.
// Its channel is a LobbyBotChannel (see set_on_disconnect).
std::shared_ptr<Client> create(
    std::shared_ptr<ServerState> s,
    std::shared_ptr<PSOBBCharacterFile> look,
    uint32_t guild_card_number,
    const std::string& name,
    bool ep3);

// Whether the lobby takes a bot now: a public lobby (not a game, not an overflow lobby) with a free slot and fewer
// than MAX_PER_LOBBY bots.
bool lobby_has_room(const Lobby& l);

// Adds the bot to the lobby at (x, z), facing angle (0x10000 = a full turn), and shows it to everyone there.
// Returns false (and changes nothing) when lobby_has_room is false or the bot is already in a lobby.
bool place(std::shared_ptr<Lobby> l, std::shared_ptr<Client> bot, float x, float z, uint16_t angle);
// Takes the bot out of its lobby, if it is in one, and tells everyone there that it left.
void remove(std::shared_ptr<Client> bot);

// Walks (or runs) the bot to (x, z).
void move(std::shared_ptr<Client> bot, float x, float z, bool run);
// Stops the bot where it stands, facing angle.
void face(std::shared_ptr<Client> bot, uint16_t angle);
// Says text in the lobby (a chat bubble from the bot). Text is cut to MAX_TEXT_BYTES.
void say(std::shared_ptr<Client> bot, const std::string& text);

// A player in a lobby announced its floor (6x1F), as a new arrival does. Real players answer with their position
// (6x20); bots answer here, so the new player sees each bot where it stands.
void answer_floor_announcement(std::shared_ptr<Client> c);

uint16_t angle_from_degrees(double degrees);

} // namespace lobby_bots
