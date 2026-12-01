#pragma once

#include <string>

namespace gea::platform::storage {

// Ensure the persistent file-cache filesystem is mounted; returns true when a
// writable root is available. Calls the registered mount provider (idempotent —
// safe on every file op). With no provider registered it returns false, so
// targets without persistent storage transparently fall back to no caching.
bool ensureMounted();

// Register the platform's mount provider. A target with persistent storage
// (e.g. a microSD card) calls this at startup with its mount function. Done via
// explicit registration rather than a weak symbol so the provider's translation
// unit is guaranteed to be linked in (see the waveshare-p4-7 sdcard_mount.cpp,
// wired from app_main).
void setMountProvider(bool (*provider)());

// Resolve logical paths backed by read-only platform resources. Install at startup.
void setReadPathProvider(std::string (*provider)(const std::string &));

// Where a logical path such as "/sdcard/notes/a.wav" lives on this host. A
// board reads and writes the path as is; a host with no card (a desktop app)
// installs a provider that moves "/sdcard" into a writable folder of its own.
// Every file operation -- the cache-file API, MediaRecorder, `Files`, tiles,
// images -- resolves its path through hostPath() before touching the disk.
// A read that finds nothing there still falls back to the read-path provider.
void setPathProvider(std::string (*provider)(const std::string &));
std::string hostPath(const std::string &path);

// Used by built-in flash storage only when no target-specific provider exists.
void setFallbackMountProvider(bool (*provider)());

} // namespace gea::platform::storage
