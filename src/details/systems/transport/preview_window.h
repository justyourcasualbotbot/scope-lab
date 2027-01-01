#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_PREVIEW_WINDOW_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_PREVIEW_WINDOW_H_

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace ws::details::transport {

// Decides when a client may get its next preview. A finished write only means
// that the kernel took the bytes; megabytes of old previews can wait there and
// in a tunnel. So every preview has a number, the ping after it carries that
// number, and the client's pong confirms all previews up to it.
//
// The number of previews that may be unconfirmed grows by one while pongs come
// back in time and halves when they are late. So a slow link carries about as
// many as fit into kInTime, a fast one with a long round trip up to kMaxOpen.
//
// Not thread-safe; the session guards it with its queue mutex.
class PreviewWindow {
 public:
  using TimePoint = std::chrono::steady_clock::time_point;

  static constexpr std::uint64_t kMaxOpen = 8U;
  // Longer than nearly every round trip, short enough to still feel live.
  static constexpr std::chrono::milliseconds kInTime{400};

  [[nodiscard]] bool may_send(TimePoint now) const {
    return open() == 0U ||
           (open() < limit_ && now - sent_at(confirmed_ + 1U) < kInTime);
  }

  void on_sent(TimePoint now) {
    ++sent_;
    sent_at_[slot(sent_)] = now;
  }

  // Ignores everything but the number of a preview that is still unconfirmed.
  void on_pong(std::string_view payload, TimePoint now) {
    std::uint64_t number = 0;
    const char* const begin = payload.data();
    const char* const end = begin + payload.size();
    const auto parsed = std::from_chars(begin, end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || number <= confirmed_ ||
        number > sent_) {
      return;
    }
    // One pong may confirm several previews; the oldest waited longest.
    if (now - sent_at(confirmed_ + 1U) >= kInTime) {
      // One stall delays all open previews and counts only once.
      if (number > sent_at_shrink_) {
        limit_ = std::max<std::uint64_t>(1U, limit_ / 2U);
        sent_at_shrink_ = sent_;
      }
    } else if (open() >= limit_) {
      limit_ = std::min(kMaxOpen, limit_ + 1U);
    }
    confirmed_ = number;
  }

  // What the next ping has to carry.
  [[nodiscard]] std::uint64_t last_sent() const { return sent_; }

 private:
  [[nodiscard]] static std::size_t slot(std::uint64_t number) {
    return static_cast<std::size_t>(number % kMaxOpen);
  }
  [[nodiscard]] TimePoint sent_at(std::uint64_t number) const {
    return sent_at_[slot(number)];
  }
  [[nodiscard]] std::uint64_t open() const { return sent_ - confirmed_; }

  std::uint64_t sent_ = 0;
  std::uint64_t confirmed_ = 0;
  std::uint64_t limit_ = 1;
  // Value of sent_ when the limit was last halved.
  std::uint64_t sent_at_shrink_ = 0;
  std::array<TimePoint, kMaxOpen> sent_at_{};
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_PREVIEW_WINDOW_H_
