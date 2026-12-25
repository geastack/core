#pragma once
// Tasks are threads and a queue is a locked list (fake_idf_http_client.cpp).
#include <cstdint>
using BaseType_t = int;
using UBaseType_t = unsigned;
using TickType_t = std::uint32_t;
constexpr BaseType_t pdFALSE = 0;
constexpr BaseType_t pdTRUE = 1;
constexpr BaseType_t pdPASS = 1;
constexpr TickType_t portMAX_DELAY = 0xffffffffu;
constexpr TickType_t pdMS_TO_TICKS(std::uint32_t ms) { return ms; }
