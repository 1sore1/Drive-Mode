// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_LIVE_TEST_HPP
#define DRIVEMODE_LIVE_TEST_HPP

#include <stdint.h>
#include <string.h>

namespace drivemode {
enum class LiveMode { Unavailable, AwdProfile, DscOff, Other };
struct LiveSample {
  LiveMode mode;
  uint64_t sequence;
};

inline LiveMode decode_live_mode(const char* value) {
  if (!value) return LiveMode::Unavailable;
  if (strcmp(value, "{\"mode\":3}") == 0 || strcmp(value, "{\"mode\":5}") == 0)
    return LiveMode::AwdProfile;
  if (strcmp(value, "{\"mode\":6}") == 0) return LiveMode::DscOff;
  return LiveMode::Other;
}

class LiveMonitor {
 public:
  bool update(LiveSample sample, bool ready) {
    if (!ready || !sample.sequence || sample.mode == LiveMode::Unavailable ||
        sample.mode == LiveMode::Other) {
      awd_sequence_ = 0;
      return false;
    }
    if (sample.mode == LiveMode::AwdProfile) {
      awd_sequence_ = sample.sequence;
      return false;
    }
    const bool changed = awd_sequence_ && sample.sequence > awd_sequence_;
    awd_sequence_ = 0;
    return changed;
  }

  bool waiting_for_dsc_off() const { return awd_sequence_ != 0; }

 private:
  uint64_t awd_sequence_ = 0;
};

enum class LiveReturn { Wait, Profile, Fallback };
inline LiveReturn live_return(LiveSample sample, uint64_t off_sequence) {
  if (!sample.sequence || sample.sequence < off_sequence) return LiveReturn::Fallback;
  if (sample.mode == LiveMode::DscOff) return LiveReturn::Wait;
  if (sample.mode == LiveMode::AwdProfile && sample.sequence > off_sequence) return LiveReturn::Profile;
  return LiveReturn::Fallback;
}
}  // namespace drivemode
#endif
