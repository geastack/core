#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gea::framework::services {

class StorageService {
public:
	static bool init();

	// Persistent key/value strings (NVS "gea" namespace on esp32). getString
	// fills buf and returns true iff the key exists; setString persists + commits.
	// Used for device settings such as the default launch app (read at boot).
	static bool getString(const char *key, char *buf, unsigned capacity);
	static bool setString(const char *key, const char *value);

	// Whole-store blob persistence for the app-facing `localStorage` (see
	// gea::host::StorageFacade). The facade keeps the live key/value set in RAM
	// and serializes it to one opaque, binary-safe blob; loadKv restores it at
	// boot (empty `out` if none stored), saveKv persists it (an empty blob clears
	// the slot). Backed by an NVS blob on esp32, RAM elsewhere.
	static bool loadKv(std::string &out);
	static void saveKv(const std::string &blob);

	// The app's secure byte store (gea::host::SecureStore): its own NVS
	// namespace on esp32, so NVS encryption covers it when the app turns that
	// on. Keys are 1-15 printable ASCII characters, which the caller checks.
	// secureGet is Absent only when nothing is stored under the key; when that
	// could not be told it is Failed, so a caller never takes a value it could
	// not read for one that was never set.
	// secureRemove is true when the key is gone afterwards. Flash operations:
	// call from an internal-RAM stack.
	enum class SecureRead { Found, Absent, Failed };
	static SecureRead secureGet(const char *key, std::vector<std::uint8_t> &out);
	static bool secureSet(const char *key, const std::uint8_t *data, std::size_t size);
	static bool secureRemove(const char *key);
	static bool secureClear();
	// NVS encryption is enabled and NVS came up with its keys.
	static bool secureEncrypted();
};

}  // namespace gea::framework::services
