#pragma once
// Silent, but the arguments stay evaluated and format-checked.
#include <cstdio>
#define GEA_FAKE_LOG(tag, ...) \
  do { \
    (void)(tag); \
    (void)std::snprintf(nullptr, 0, __VA_ARGS__); \
  } while (0)
#define ESP_LOGE(tag, ...) GEA_FAKE_LOG(tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) GEA_FAKE_LOG(tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) GEA_FAKE_LOG(tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) GEA_FAKE_LOG(tag, __VA_ARGS__)
