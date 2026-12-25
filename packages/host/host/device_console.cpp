// SPDX-License-Identifier: Apache-2.0
#include "host/device_console.h"

#include "host/worker.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>

namespace gea::host::device_console {

namespace {

// devctl keeps the verb's address, so verbs live in fixed storage that is
// never moved or freed. Sixteen is devctl's own command table size.
constexpr std::size_t kMaxCommands = 16;
// A request its handler never answered stops holding a slot after this long,
// so a forgotten reply cannot leave the console answering `busy` for good.
constexpr std::chrono::seconds kAbandoned{60};

struct Command {
  char verb[kMaxVerbLength + 1] = {};
  Handler handler;
};

struct Request {
  std::uint32_t id = 0;  // 0: free
  std::chrono::steady_clock::time_point since{};
  std::string verb;
  std::string args;
};

std::mutex &tableMutex() {
  static std::mutex mutex;
  return mutex;
}
std::array<Command, kMaxCommands> &commands() {
  static std::array<Command, kMaxCommands> table;
  return table;
}
std::array<Request, kMaxPending> &requests() {
  static std::array<Request, kMaxPending> table;
  return table;
}
std::uint32_t nextId = 1;
bool cleanupRegistered = false;
Platform platform{};

char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

bool sameVerb(const char *a, const char *b) {
  if (!a || !b) return false;
  for (; *a && *b; ++a, ++b) {
    if (upper(*a) != upper(*b)) return false;
  }
  return *a == *b;
}

Command *findCommand(const char *verb) {
  for (auto &command : commands()) {
    if (command.verb[0] && sameVerb(command.verb, verb)) return &command;
  }
  return nullptr;
}

Request *findRequest(double request) {
  if (!(request >= 1) || request > 4294967295.0) return nullptr;
  const auto id = static_cast<std::uint32_t>(request);
  for (auto &slot : requests()) {
    if (slot.id == id) return &slot;
  }
  return nullptr;
}

bool platformAdd(const char *verb) {
  if (platform.add) return platform.add(verb);
#ifdef ESP_PLATFORM
  if (gea_device_console_add) return gea_device_console_add(verb);
#endif
  return false;
}

bool platformWrite(const std::string &line) {
  if (platform.write) return platform.write(line.data(), line.size());
#ifdef ESP_PLATFORM
  if (gea_device_console_write) return gea_device_console_write(line.data(), line.size());
#endif
  return false;
}

// Unmounting the app releases its handlers (and the closures they hold). The
// verbs stay with the console, which then answers `unavailable` until the
// next mount adds them again.
void registerCleanup() {
  if (cleanupRegistered) return;
  auto main = workers::Context::main();
  if (!main) return;
  cleanupRegistered = true;
  main->addCleanup([] {
    std::lock_guard<std::mutex> lock(tableMutex());
    for (auto &command : commands()) command.handler = {};
    for (auto &slot : requests()) slot = Request{};
    cleanupRegistered = false;
  });
}

std::string refusalLine(const char *verb, const char *code) {
  std::string line = "GEADEV:ERR ";
  line += verb;
  line += ' ';
  line += code;
  return line;
}

void dispatch(std::uint32_t id) {
  Handler handler;
  std::string verb;
  {
    std::lock_guard<std::mutex> lock(tableMutex());
    Request *slot = findRequest(id);
    if (!slot) return;
    verb = slot->verb;
    if (Command *command = findCommand(verb.c_str())) handler = command->handler;
    if (!handler) *slot = Request{};
  }
  if (handler) handler(static_cast<double>(id));
  else platformWrite(refusalLine(verb.c_str(), "unavailable") + "\n");
}

}  // namespace

void setPlatform(const Platform &replacement) { platform = replacement; }

bool supported() {
  if (platform.add && platform.write) return true;
#ifdef ESP_PLATFORM
  return gea_device_console_add && gea_device_console_write;
#else
  return false;
#endif
}

bool validVerb(const std::string &verb) {
  if (verb.empty() || verb.size() > kMaxVerbLength) return false;
  const char first = upper(verb[0]);
  if (first < 'A' || first > 'Z') return false;
  for (char c : verb) {
    const char u = upper(c);
    if (!((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '-' || u == '_')) return false;
  }
  return true;
}

bool add(const std::string &verb, Handler handler) {
  if (!handler || !validVerb(verb) || !supported()) return false;
  registerCleanup();
  std::lock_guard<std::mutex> lock(tableMutex());
  if (Command *existing = findCommand(verb.c_str())) {
    existing->handler = std::move(handler);
    return true;
  }
  for (auto &command : commands()) {
    if (command.verb[0]) continue;
    std::memcpy(command.verb, verb.data(), verb.size());
    command.verb[verb.size()] = '\0';
    if (!platformAdd(command.verb)) {
      command.verb[0] = '\0';
      return false;
    }
    command.handler = std::move(handler);
    return true;
  }
  return false;
}

std::string verb(double request) {
  std::lock_guard<std::mutex> lock(tableMutex());
  const Request *slot = findRequest(request);
  return slot ? slot->verb : std::string();
}

std::string args(double request) {
  std::lock_guard<std::mutex> lock(tableMutex());
  const Request *slot = findRequest(request);
  return slot ? slot->args : std::string();
}

bool reply(double request, const std::string &line) {
  if (line.size() > kMaxReplyLength || line.compare(0, 7, "GEADEV:") != 0) return false;
  for (unsigned char c : line) {
    if (c < 0x20 || c == 0x7f) return false;
  }
  {
    std::lock_guard<std::mutex> lock(tableMutex());
    Request *slot = findRequest(request);
    if (!slot) return false;
    *slot = Request{};
  }
  return platformWrite(line + "\n");
}

bool deliver(const char *verb, const char *rest, std::string &refusal) {
  if (!verb) return false;
  const char *args = rest ? rest : "";
  while (*args == ' ' || *args == '\t') ++args;
  std::size_t length = std::strlen(args);
  while (length && (args[length - 1] == ' ' || args[length - 1] == '\t')) --length;
  std::uint32_t id = 0;
  {
    std::lock_guard<std::mutex> lock(tableMutex());
    Command *command = findCommand(verb);
    if (!command || !command->handler) {
      refusal = refusalLine(command ? command->verb : verb, "unavailable");
      return false;
    }
    const auto now = std::chrono::steady_clock::now();
    Request *free = nullptr;
    for (auto &slot : requests()) {
      if (slot.id && now - slot.since > kAbandoned) slot = Request{};
      if (!slot.id && !free) free = &slot;
    }
    if (!free || length > kMaxRequestLength) {
      refusal = refusalLine(command->verb, "busy");
      return false;
    }
    id = nextId++;
    if (nextId == 0) nextId = 1;
    free->id = id;
    free->since = now;
    free->verb = command->verb;
    free->args.assign(args, length);
  }
  auto main = workers::Context::main();
  if (main && !main->stopped() && main->post([id] { dispatch(id); })) return true;
  std::lock_guard<std::mutex> lock(tableMutex());
  if (Request *slot = findRequest(id)) {
    refusal = refusalLine(slot->verb.c_str(), "busy");
    *slot = Request{};
  }
  return false;
}

}  // namespace gea::host::device_console
