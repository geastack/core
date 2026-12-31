// native-wifi-configure-contract.ts against native_host_backends.cpp, which has
// no radio: the program runs once and prints what the Wi-Fi backend was asked.
#include <cstdio>
#include <string>
#include <vector>

namespace gea::framework::graphics::generated { void ensureLinked() {} }
extern void __gea_top_level();
extern std::vector<std::string> gea_test_wifi_calls;

int main()
{
	__gea_top_level();
	for (const std::string &call : gea_test_wifi_calls) std::printf("%s\n", call.c_str());
	return 0;
}
