// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_COMPATIBILITY_HPP
#define DRIVEMODE_COMPATIBILITY_HPP

#include "core.hpp"
#include <string.h>

namespace drivemode {
enum class CompatibilityStatus { Match, Unsupported, Unverified };
enum class BlockIssue { None, IdNotRead, IdMismatch, SoftwareNotRead, SoftwareMismatch };

struct BlockProfile {
  uint32_t id;
  const uint8_t* software;
  size_t software_size;
};

inline BlockProfile dsc_profile() {
  static const uint8_t software[] = {
      0x01, 0x01, 0x00, 0x04, 0x16, 0x04, 0x20, 0x8B, 0x00, 0x96,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x06, 0x28, 0x32,
      0x01, 0x01, 0x06, 0x00, 0x00, 0x0C, 0x78, 0x37, 0x01, 0x01, 0x08, 0x00, 0x00,
      0x0C, 0x79, 0x3C, 0x01, 0x01, 0x05, 0x00, 0x00, 0x06, 0x29, 0x19, 0x0D, 0x0A};
  return BlockProfile{0x0F1620, software, sizeof(software)};
}

inline BlockProfile vtg_profile() {
  static const uint8_t software[] = {
      0x01, 0x01, 0x00, 0x05, 0x99, 0x99, 0x99, 0x8B, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x03, 0x7F, 0x3D,
      0x00, 0x00, 0x06, 0x00, 0x00, 0x1D, 0x89, 0xA1, 0x2E, 0x02, 0x08, 0x00, 0x00,
      0x1D, 0x8D, 0x00, 0x36, 0x02, 0x08, 0x00, 0x00, 0x1D, 0x8E, 0x01, 0x36, 0x02,
      0x05, 0x00, 0x00, 0x15, 0x43, 0x00, 0x36, 0x09};
  return BlockProfile{0x0F1480, software, sizeof(software)};
}

struct BlockCheck {
  uint32_t id;
  CompatibilityStatus status;
  BlockIssue issue;
};

struct CompatibilityCheck {
  BlockCheck dsc;
  BlockCheck vtg;

  CompatibilityStatus status() const {
    if (dsc.status == CompatibilityStatus::Unsupported || vtg.status == CompatibilityStatus::Unsupported)
      return CompatibilityStatus::Unsupported;
    if (dsc.status == CompatibilityStatus::Match && vtg.status == CompatibilityStatus::Match)
      return CompatibilityStatus::Match;
    return CompatibilityStatus::Unverified;
  }
};

inline BlockCheck check_block(Reader& reader, uint8_t ecu, BlockProfile profile) {
  using Status = CompatibilityStatus;
  const Reading identification = reader.read(ecu, 0xF150);
  uint32_t id = 0;
  if (!parse_sgbd(identification, &id)) return BlockCheck{0, Status::Unverified, BlockIssue::IdNotRead};
  if (id != profile.id || identification.size != 3)
    return BlockCheck{id, Status::Unsupported, BlockIssue::IdMismatch};
  const Reading software = reader.read(ecu, 0xF101);
  if (software.result != Result::Ok || software.nrc || !software.size)
    return BlockCheck{id, Status::Unverified, BlockIssue::SoftwareNotRead};
  const bool matches = software.size == profile.software_size &&
                       memcmp(software.bytes, profile.software, profile.software_size) == 0;
  return BlockCheck{id, matches ? Status::Match : Status::Unsupported,
                    matches ? BlockIssue::None : BlockIssue::SoftwareMismatch};
}

inline CompatibilityCheck check_compatibility(Reader& reader) {
  return CompatibilityCheck{check_block(reader, 0x29, dsc_profile()), check_block(reader, 0x19, vtg_profile())};
}
}  // namespace drivemode
#endif
