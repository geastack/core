#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
constexpr std::uint32_t MALLOC_CAP_8BIT = 1u << 2;
constexpr std::uint32_t MALLOC_CAP_DMA = 1u << 3;
constexpr std::uint32_t MALLOC_CAP_SPIRAM = 1u << 10;
constexpr std::uint32_t MALLOC_CAP_INTERNAL = 1u << 11;
constexpr std::uint32_t MALLOC_CAP_CACHE_ALIGNED = 1u << 19;
inline void *heap_caps_malloc(std::size_t size, std::uint32_t) { return std::malloc(size); }
inline void *heap_caps_malloc_prefer(std::size_t size, std::size_t, ...) { return std::malloc(size); }
inline void heap_caps_free(void *ptr) { std::free(ptr); }
inline std::size_t heap_caps_get_free_size(std::uint32_t) { return 0; }
inline std::size_t heap_caps_get_minimum_free_size(std::uint32_t) { return 0; }
inline std::size_t heap_caps_get_largest_free_block(std::uint32_t) { return 0; }
