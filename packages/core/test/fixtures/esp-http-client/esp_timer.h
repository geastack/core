#pragma once
#include <cstdint>
// The time a test has set (fake_idf_http.h), not the wall clock.
std::int64_t esp_timer_get_time();
