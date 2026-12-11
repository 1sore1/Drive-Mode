// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_DTC_REPLY_HPP
#define DRIVEMODE_DTC_REPLY_HPP

#include <stddef.h>
#include <stdint.h>

namespace drivemode {
inline bool valid_dtc_reply(const uint8_t* reply, size_t size) {
  return reply && size >= 3 && reply[0] == 0x59 && reply[1] == 0x02 &&
         (size - 3) % 4 == 0;
}
}
#endif
