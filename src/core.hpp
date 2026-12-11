// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_CORE_HPP
#define DRIVEMODE_CORE_HPP
#include <stddef.h>
#include <stdint.h>

namespace drivemode {
enum class Mode { Unknown, AwdTarget, OpenClutchTarget, RwdTarget, Fallback };
enum class Result { Ok, Timeout, Refused, NoRoute, NotParked, Busy, Malformed, NoChannel, Cancelled, Negative };
struct Reading {
  Result result;
  uint8_t bytes[64];
  size_t size;
  uint8_t nrc;
  Reading() : result(Result::NoChannel), bytes(), size(0), nrc(0) {}
};
struct Snapshot {
  Reading dsc, vtg, target, dsc_function;
  uint32_t dsc_id, vtg_id;
  Mode mode;
  uint64_t completed_ms;
  unsigned sequence;
  Snapshot() : dsc_id(0), vtg_id(0), mode(Mode::Unknown), completed_ms(0), sequence(0) {}
};
// Transport deliberately exposes reads only. There is no raw-send or write API.
class Reader {
 public:
  virtual Reading read(uint8_t ecu, uint16_t did) = 0;
  virtual ~Reader() {}
};
bool parse_sgbd(const Reading& reading, uint32_t* id);
Mode parse_target(const Reading& reading);
Reading decode_reply(Result status, uint16_t did, const uint8_t* reply, size_t size);
Snapshot scan(Reader& reader);
bool control_supported(const Snapshot& snapshot);
const char* mode_text(Mode mode);
const char* result_text(Result result);
bool fresh(const Snapshot& snapshot, uint64_t now_ms);
// Labels for the observed F25 iDrive mode codes. Profile text is a preview.
const char* f25_mode_line(const Snapshot& snapshot, uint64_t now_ms, const char* cds_value,
                         bool show_profile);
enum class DrivingMode { Unknown, Comfort, Sport, SportPlus, EcoPro };
enum class DscState { Unknown, Active, Traction, Off };
enum class DesiredDrive { None, Awd, Rwd };
// Checks agreement between two target indicators for the F25 pair.
DesiredDrive f25_target_readback(const Snapshot& snapshot);
// Recommendation only, with no transport access. Statuses must be contemporaneous.
DesiredDrive profile(DrivingMode mode, DscState dsc, bool statuses_fresh);
enum class SimFault { None, Timeout, Refusal, WrongVtg, UnchangedTarget };
class SimulatedVehicle : public Reader {
 public:
  SimulatedVehicle();
  Reading read(uint8_t ecu, uint16_t did);
  void select(DesiredDrive desired);
  void apply_profile();
  DrivingMode driving_mode;
  DscState dsc_state;
  SimFault fault;
  DesiredDrive selected;
 private:
  DesiredDrive simulated_target_;
};
}  // namespace drivemode
#endif
