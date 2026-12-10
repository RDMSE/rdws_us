// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cerrno>
#include <string_view>
#include <sys/socket.h>
#include <sys/types.h>

namespace rdws::broker {

// Writes all of `data` to a blocking socket. One send() may write less than asked (a signal in the
// middle of a large message): the rest follows, so a newline-framed message is never cut. False on
// any error but EINTR; the caller closes the connection then.
inline bool sendAll(int fd, std::string_view data) {
  while (!data.empty()) {
    const ssize_t sent = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
    if (sent < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (sent == 0) {
      return false;
    }
    data.remove_prefix(static_cast<std::size_t>(sent));
  }
  return true;
}

} // namespace rdws::broker
