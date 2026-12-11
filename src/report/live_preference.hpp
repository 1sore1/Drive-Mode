// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_LIVE_PREFERENCE_HPP
#define DRIVEMODE_LIVE_PREFERENCE_HPP

#include <cstdio>
#include <unistd.h>

namespace drivemode {
class LivePreference {
 public:
  explicit LivePreference(const char* directory) {
    if (!directory || directory[0] != '/') return;
    const int size = std::snprintf(path_, sizeof(path_), "%s/live-enabled", directory);
    valid_ = size > 0 && static_cast<unsigned>(size) < sizeof(path_);
  }

  bool enabled() const {
    if (!valid_) return false;
    FILE* file = std::fopen(path_, "rb");
    if (!file) return false;
    const bool active = std::fgetc(file) == '1' && std::fgetc(file) == '\n' &&
                        std::fgetc(file) == EOF && !std::ferror(file);
    std::fclose(file);
    return active;
  }

  bool save(bool enabled) const {
    if (!valid_) return false;
    char temporary[sizeof(path_) + 4];
    std::snprintf(temporary, sizeof(temporary), "%s.tmp", path_);
    FILE* file = std::fopen(temporary, "wb");
    if (!file) return false;
    const bool written = std::fputs(enabled ? "1\n" : "0\n", file) >= 0 &&
                         std::fflush(file) == 0 && fsync(fileno(file)) == 0;
    const bool closed = std::fclose(file) == 0;
    if (written && closed && std::rename(temporary, path_) == 0) return true;
    std::remove(temporary);
    return false;
  }

 private:
  char path_[512] = {};
  bool valid_ = false;
};
}  // namespace drivemode
#endif
