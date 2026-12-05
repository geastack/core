#pragma once

#include <cstddef>
#include <cstdint>

namespace gea::framework::services {

class OtaServer {
public:
	enum class Result : std::uint8_t {
		Ok = 0,
		InvalidSize = 1,
		NoPartition = 2,
		BeginFailed = 3,
		WriteFailed = 4,
		SizeMismatch = 5,
		ValidationFailed = 6,
		BootSelectionFailed = 7,
		NotStarted = 8,
	};

	static bool start();
	static Result beginImage(std::size_t imageSize);
	static Result writeImage(const std::uint8_t *data, std::size_t length);
	static Result finishImage();
	static void abortImage();
	static std::size_t receivedBytes();
	static std::size_t expectedBytes();
	static void rebootSoon();
};

}  // namespace gea::framework::services

// Adds routes to the device's HTTP server (a system shell's remote app
// install). The hook gets the platform's server handle (an esp_http_server
// httpd_handle_t on ESP32) when the server starts, or at once if it already
// has. Call at boot; false when no more fit. A build without the HTTP server
// does not define it: a caller that may run there declares it weak.
extern "C" bool gea_http_server_add_routes(void (*hook)(void *httpServer));
