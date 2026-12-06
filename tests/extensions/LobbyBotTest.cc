// The lobby bot script API, the "chat" event and the shipped lobby-bot package, against a fake host.
// The bots themselves (slots, packets) are covered by run-static-tests.

#include "Runtime.hh"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

using namespace teaserv::extensions;

namespace {

struct Spawn {
  uint8_t lobby;
  std::string key;
  BotSpawnSpec spec;
};

struct TestHost : Host {
  bool admin = true;
  std::vector<std::string> replies;
  std::vector<std::string> logs;
  std::vector<Spawn> spawns;
  std::vector<std::pair<std::string, std::string>> said; // key, text
  std::vector<std::string> moves;
  std::vector<std::string> saved_looks;
  std::map<std::string, BotInfo> bots;
  bool authorized(const Context& c) const override { return c.permission == "everyone" || admin; }
  void reply(const Context&, const std::string& text) override { replies.emplace_back(text); }
  void broadcast(const Context&, const std::string&) override {}
  bool whisper(const Context&, uint64_t, const std::string&) override { return false; }
  void log(const std::string&, const std::string& text) override { logs.emplace_back(text); }
  bool command_reserved(const std::string&) const override { return false; }
  uint8_t caelum_lobby_named(const std::string& name) const override { return name == "Stage" ? 20 : CaelumScenes::NO_LOBBY; }
  std::optional<Position> player_position(const Context&) const override {
    Position where;
    where.x = 12.7;
    where.z = -60.2;
    where.lobby_number = 20;
    where.lobby_name = "Stage";
    return where;
  }
  BotResult bot_spawn(const std::string&, uint8_t lobby, const std::string& key, const BotSpawnSpec& spec) override {
    if (lobby == CaelumScenes::NO_LOBBY) return {false, "no_such_lobby"};
    spawns.emplace_back(Spawn{lobby, key, spec});
    bots[key] = BotInfo{key, lobby, lobby + 1, true, spec.x, spec.z};
    return {true, "present"};
  }
  BotResult bot_move(const std::string&, const std::string& key, double x, double z, bool run) override {
    moves.emplace_back(key + (run ? " run " : " walk ") + std::to_string(static_cast<int>(x)) + "," + std::to_string(static_cast<int>(z)));
    return {true, "present"};
  }
  BotResult bot_face(const std::string&, const std::string&, double) override { return {true, "present"}; }
  BotResult bot_say(const std::string&, const std::string& key, const std::string& text) override {
    if (!bots.count(key)) return {false, "no_such_bot"};
    said.emplace_back(key, text);
    return {true, "present"};
  }
  bool bot_remove(const std::string&, const std::string& key) override { return bots.erase(key) > 0; }
  std::vector<BotInfo> bot_list(const std::string&) const override {
    std::vector<BotInfo> ret;
    for (const auto& [key, info] : bots) ret.emplace_back(info);
    return ret;
  }
  BotResult bot_save_look(const std::string&, const Context&, const std::string& key) override {
    saved_looks.emplace_back(key);
    return {true, key + ".psochar"};
  }
};

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

std::string read_file(const char* path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error(std::string("cannot read ") + path);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

Setting setting(int64_t value) { return {"integer", SettingValue{value}}; }

// Runs timers until the condition holds (or half a second passes)
template <typename FnT>
void run_until(Runtime& runtime, FnT condition) {
  for (int z = 0; z < 50 && !condition(); z++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    for (int y = 0; y < 8; y++) runtime.tick();
  }
}

} // namespace

int main(int argc, char** argv) {
  try {
    const std::set<std::string> all_grants{"commands", "chat.reply", "events", "schedule", "storage", "lobby.read", "bots", "chat.read"};
    Context player{42, 1, "Alice", "everyone"};

    // --- API checks: grants, keys, results ---
    {
      TestHost host;
      bool rejected = false;
      try {
        Runtime runtime(host, {"t", "1", "extensions.on('chat', function() end)", {"events"}, {}});
      } catch (const std::exception&) {
        rejected = true;
      }
      check(rejected, "chat event registered without chat.read");

      Runtime runtime(host, {"t", "1", R"(
        extensions.command('spawn', {cooldown_ms = 0}, function(ctx, raw)
          local ok, status = extensions.bot_spawn(0, raw, {look = 'a.psochar', name = 'Guide', x = 1.5, z = -2, facing = 90})
          extensions.reply(tostring(ok) .. ' ' .. status)
        end)
        extensions.command('say', {cooldown_ms = 0}, function(ctx, raw)
          local ok, status = extensions.bot_say('guide', raw)
          extensions.reply(tostring(ok) .. ' ' .. status)
        end)
        extensions.command('list', {cooldown_ms = 0}, function()
          local list = extensions.bot_list()
          extensions.reply(#list .. ' ' .. list[1].key .. ' ' .. list[1].lobby .. ' ' .. list[1].lobby_id .. ' ' .. tostring(list[1].present))
        end)
        extensions.command('nolook', {cooldown_ms = 0}, function()
          extensions.bot_spawn(0, 'x', {name = 'n'})
        end)
        extensions.on('chat', function(ctx, text) extensions.reply('heard ' .. ctx.player_name .. ': ' .. text) end)
      )", all_grants, {}});
      runtime.activate("startup");
      runtime.dispatch("spawn", "guide", player);
      check(host.replies.back() == "true present", "bot_spawn result");
      check(host.spawns.size() == 1 && host.spawns[0].spec.look == "a.psochar" && host.spawns[0].spec.name == "Guide" &&
              host.spawns[0].spec.x == 1.5 && host.spawns[0].spec.z == -2 && host.spawns[0].spec.facing == 90,
          "bot_spawn spec");
      runtime.dispatch("spawn", "Bad Key", player);
      check(host.spawns.size() == 1 && runtime.diagnostics().callback_errors == 1, "invalid bot key accepted");
      runtime.dispatch("say", "hello", player);
      check(host.said.size() == 1 && host.said[0].second == "hello" && host.replies.back() == "true present", "bot_say");
      runtime.dispatch("list", "", player);
      check(host.replies.back() == "1 guide 0 1 true", "bot_list");
      runtime.emit_chat(player, "hi there");
      check(host.replies.back() == "heard Alice: hi there", "chat event");
      runtime.dispatch("nolook", "", player);
      check(runtime.diagnostics().callback_errors == 2, "bot_spawn without a look accepted");
    }
    {
      TestHost host;
      Runtime runtime(host, {"t", "1", R"(
        extensions.command('spawn', {cooldown_ms = 0}, function() extensions.bot_spawn(0, 'a', {look = 'a.psochar'}) end)
      )", {"commands"}, {}});
      runtime.activate("startup");
      runtime.dispatch("spawn", "", player);
      check(host.spawns.empty() && runtime.diagnostics().callback_errors == 1, "bot_spawn without the bots grant");
    }

    // --- The shipped lobby-bot package ---
    if (argc > 1) {
      TestHost host;
      std::map<std::string, std::string> files{
          {"bots.csv", "Key,Lobby,Look,Name,X,Z,Radius,Line_Seconds,Move\n"
                       "guide,1,,Guide,10,20,0,0,walk\n"
                       "# comment row\n"
                       "singer,Stage,singer.pso3char,,0,0,0,0,run\n"
                       "BAD KEY,1,,,0,0,0,0,\n"
                       "far,0,,,0,0,0,0,\n"},
          {"lines.csv", "key,text\nguide,Welcome!\nnobody,Hi\n"},
          {"responses.csv", "key,match,trigger,reply\n*,contains,hello,\"Hello, {name}!\"\nguide,exact,help,Type $help.\n"}};
      Runtime runtime(host, {"lobby-bot", "0.1.0", read_file(argv[1]), all_grants, {}, 0, 0, {{"reply_delay_ms", setting(50)}}, files});
      runtime.activate("startup");
      check(host.spawns.size() == 2, "lobby-bot did not spawn the two valid bots");
      check(host.spawns[0].key == "guide" && host.spawns[0].lobby == 0 && host.spawns[0].spec.look == "guide.psochar" &&
              host.spawns[0].spec.name == "Guide" && host.spawns[0].spec.x == 10 && host.spawns[0].spec.z == 20,
          "guide spawn wrong");
      check(host.spawns[1].key == "singer" && host.spawns[1].lobby == 20 && host.spawns[1].spec.look == "singer.pso3char" &&
              host.spawns[1].spec.name.empty(),
          "singer spawn wrong (lobby name, look)");
      bool bad_key = false, bad_lobby = false, unknown_line = false;
      for (const auto& line : host.logs) {
        bad_key |= line.find("line 5") != std::string::npos && line.find("key") != std::string::npos;
        bad_lobby |= line.find("line 6") != std::string::npos && line.find("lobby") != std::string::npos;
        unknown_line |= line.find("nobody") != std::string::npos;
      }
      check(bad_key && bad_lobby && unknown_line, "lobby-bot did not report the bad rows");

      // Chat in the bots' lobby: every bot there answers with the first matching row
      host.bots["singer"].lobby_id = 1; // both bots in lobby ID 1 for this check
      runtime.emit_chat(player, "Well HELLO everyone");
      run_until(runtime, [&] { return host.said.size() >= 2; });
      check(host.said.size() == 2 && host.said[0].second == "Hello, Alice!" && host.said[1].second == "Hello, Alice!",
          "contains response wrong");
      host.said.clear();
      runtime.emit_chat(player, " help ");
      run_until(runtime, [&] { return host.said.size() >= 1; });
      check(host.said.size() == 1 && host.said[0].first == "guide" && host.said[0].second == "Type $help.",
          "exact response wrong");
      host.said.clear();
      runtime.emit_chat(player, "help me");
      Context elsewhere = player;
      elsewhere.lobby_id = 7;
      runtime.emit_chat(elsewhere, "hello");
      run_until(runtime, [&] { return !host.said.empty(); });
      check(host.said.empty(), "a bot answered a non-matching line or another lobby");

      // Administrator commands
      runtime.dispatch("bot", "list", player);
      check(host.replies.back().find("guide: lobby 1 at 10,20") != std::string::npos, "$bot list wrong");
      size_t spawned = host.spawns.size();
      runtime.dispatch("bot", "here guide", player);
      if (host.spawns.size() != spawned + 1) {
        std::cerr << "bot here reply: " << (host.replies.empty() ? std::string("(none)") : host.replies.back()) << std::endl;
      }
      check(host.spawns.size() == spawned + 1 && host.spawns.back().lobby == 20 && host.spawns.back().spec.x == 12 &&
              host.spawns.back().spec.z == -61 && runtime.storage().at("home.guide") == "20 12 -61",
          "$bot here wrong");
      check(host.replies.back() == "guide lives here now.", "$bot here reply wrong");
      runtime.dispatch("botlook", "guide", player);
      check(host.saved_looks.size() == 1 && host.saved_looks[0] == "guide" && host.spawns.size() == spawned + 2 &&
              host.replies.back() == "Saved bots/guide.psochar. guide is back with it.",
          "$botlook wrong");
      runtime.dispatch("botlook", "singer", player);
      check(host.replies.back().find("gives singer the look singer.pso3char") != std::string::npos, "$botlook look mismatch not reported");
      runtime.dispatch("bot", "reload", player);
      check(host.replies.back() == "Bots brought back: 2.", "$bot reload wrong");
      host.admin = false;
      size_t replies = host.replies.size();
      runtime.dispatch("bot", "reload", player);
      check(host.replies.size() == replies || host.replies.back() != "Bots brought back: 2.", "$bot allowed a non-administrator");
      check(runtime.enabled() && runtime.diagnostics().callback_errors == 0, "lobby-bot package faulted");

      // A restart keeps the home set with $bot here
      TestHost restarted_host;
      Runtime restarted(restarted_host, {"lobby-bot", "0.1.0", read_file(argv[1]), all_grants, runtime.storage(), 0, 0,
          {{"reply_delay_ms", setting(50)}}, files});
      restarted.activate("startup");
      check(restarted_host.spawns.size() == 2 && restarted_host.spawns[0].lobby == 20 && restarted_host.spawns[0].spec.x == 12,
          "$bot here home lost on restart");
    }
    std::cout << "Lobby bot tests passed\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
