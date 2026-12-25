// SPDX-License-Identifier: Apache-2.0
#pragma once

// Commands an app adds to the board's device console: the GEADEV line console
// a host reaches over the USB serial port (devctl on ESP32, targets'
// services/device_control.cpp). The TS `DeviceConsole` class
// (core runtime/device-console.ts) sits on this facade.
//
// A request line `GEADEV <VERB> <args>` for an added verb is read on the
// console's own task. deliver() copies the arguments, takes a request slot and
// posts the handler to the application thread (workers::Context::main()), then
// returns: the console never waits for the app, and a full queue answers
// `GEADEV:ERR <VERB> busy` at once. The handler reads the request's verb and
// arguments and replies when it is ready -- later, from a timer or a fetch
// callback, is fine -- with exactly one whole line that reply() hands the
// console to print. The arguments are never logged.
//
// Where the build has no device console (every target but ESP32, or an ESP32
// build without devctl) supported() is false and add() refuses.

#include <cstddef>
#include <functional>
#include <string>

#ifdef ESP_PLATFORM
// Supplied by the ESP32 device console when the build has one.
// gea_device_console_add registers a verb with it (false when its command
// table is full); gea_device_console_write prints one reply line, which
// already ends in '\n', in a single write.
extern "C" bool gea_device_console_add(const char *verb) __attribute__((weak));
extern "C" bool gea_device_console_write(const char *line, std::size_t length) __attribute__((weak));
#endif

namespace gea::host {

namespace device_console {

// A verb is 1-31 letters, digits, '-' or '_', starting with a letter; the
// console matches it without regard to case.
constexpr std::size_t kMaxVerbLength = 31;
// devctl reads request lines of up to 511 characters.
constexpr std::size_t kMaxRequestLength = 511;
// A reply line without its newline.
constexpr std::size_t kMaxReplyLength = 1023;
// Requests handed to the app and not yet answered.
constexpr std::size_t kMaxPending = 8;

using Handler = std::function<void(double)>;

bool supported();
bool validVerb(const std::string &verb);
bool add(const std::string &verb, Handler handler);
// "" for a request that is unknown or already answered.
std::string verb(double request);
std::string args(double request);
// `line` is the whole reply without the newline: "GEADEV:OK <VERB> ...". False
// when the request is unknown, already answered, or the line is malformed
// (no "GEADEV:" prefix, a control character, longer than kMaxReplyLength).
bool reply(double request, const std::string &line);

// The platform console's entry point, on its own task: `verb` is the added
// verb as the request spelled it, `args` the rest of the line. Never blocks.
// False when the request was refused; `refusal` then holds the reply line the
// console should print (it has no trailing newline).
bool deliver(const char *verb, const char *args, std::string &refusal);

// Test hooks: a host that is not ESP32 can stand in for the console.
struct Platform {
  bool (*add)(const char *verb) = nullptr;
  bool (*write)(const char *line, std::size_t length) = nullptr;
};
void setPlatform(const Platform &platform);

}  // namespace device_console

struct DeviceConsoleFacade {
  bool supported() const { return device_console::supported(); }
  bool add(const std::string &verb, std::function<void(double)> handler) const {
    return device_console::add(verb, std::move(handler));
  }
  std::string verb(double request) const { return device_console::verb(request); }
  std::string args(double request) const { return device_console::args(request); }
  bool reply(double request, const std::string &line) const { return device_console::reply(request, line); }
};

inline constexpr DeviceConsoleFacade DeviceConsole{};

}  // namespace gea::host
