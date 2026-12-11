// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_CYCLE_CHANNEL_HPP
#define DRIVEMODE_CYCLE_CHANNEL_HPP

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <stdint.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "drive_status.hpp"

namespace drivemode {
enum class DriveCommand : unsigned char { Cycle, Open, Restore, EnableLive, DisableLive, Status };
enum class LiveStatus : unsigned char { Off, WaitForAwdProfile, WaitForDscOff, Running, SaveFailed };
struct DriveStatus {
  CycleStatus cycle;
  LiveStatus live;
  DriveIssue issue;
};
struct DriveRequest {
  uint64_t issued;
  DriveCommand command;
  unsigned char reserved[7];
};

// The GUI and service share the application's private NBT_DATA_DIR.
class CycleChannel {
 public:
  CycleChannel() = default;
  CycleChannel(const CycleChannel&) = delete;
  CycleChannel& operator=(const CycleChannel&) = delete;
  ~CycleChannel() {
    if (fd_ >= 0) {
      close(fd_);
      unlink(local_.sun_path);
    }
  }

  bool open(const char* directory, bool service) {
    if (!address(local_, directory, service ? "cycle-s.sock" : "cycle-ui.sock") ||
        !address(peer_, directory, service ? "cycle-ui.sock" : "cycle-s.sock")) return false;
    struct stat existing;
    if (lstat(local_.sun_path, &existing) == 0) {
      if (!S_ISSOCK(existing.st_mode) || unlink(local_.sun_path)) return false;
    } else if (errno != ENOENT) {
      return false;
    }
    const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) || fcntl(fd, F_SETFD, FD_CLOEXEC) ||
        bind(fd, reinterpret_cast<const sockaddr*>(&local_), length(local_))) {
      close(fd);
      return false;
    }
    if (chmod(local_.sun_path, S_IRUSR | S_IWUSR)) {
      close(fd);
      unlink(local_.sun_path);
      return false;
    }
    fd_ = fd;
    return true;
  }

  template <typename Message>
  bool send(const Message& message) const {
    return fd_ >= 0 &&
           sendto(fd_, &message, sizeof(message), 0, reinterpret_cast<const sockaddr*>(&peer_),
                  length(peer_)) == static_cast<ssize_t>(sizeof(message));
  }

  template <typename Message>
  bool receive(Message& message) const {
    if (fd_ < 0) return false;
    sockaddr_un from = {};
    socklen_t size = sizeof(from);
    unsigned char bytes[sizeof(Message) + 1];
    const ssize_t count = recvfrom(fd_, bytes, sizeof(bytes), 0,
                                   reinterpret_cast<sockaddr*>(&from), &size);
    if (count != static_cast<ssize_t>(sizeof(message)) || from.sun_family != AF_UNIX ||
        std::strncmp(from.sun_path, peer_.sun_path, sizeof(from.sun_path)) != 0) return false;
    std::memcpy(&message, bytes, sizeof(message));
    return true;
  }

 private:
  static socklen_t length(const sockaddr_un& addr) {
    return static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + std::strlen(addr.sun_path) + 1);
  }

  static bool address(sockaddr_un& addr, const char* dir, const char* name) {
    if (!dir || dir[0] != '/') return false;
    addr.sun_family = AF_UNIX;
    const int n = std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", dir, name);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(addr.sun_path)) return false;
#ifdef __QNX__
    addr.sun_len = length(addr);
#endif
    return true;
  }

  int fd_ = -1;
  sockaddr_un local_ = {};
  sockaddr_un peer_ = {};
};
}  // namespace drivemode
#endif
