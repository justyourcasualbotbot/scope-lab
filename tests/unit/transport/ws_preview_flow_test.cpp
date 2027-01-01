// Previews must stay current on a slow connection: the session may only send
// what the client keeps up with, whatever the buffers in between can hold.

#include <algorithm>
#include <boost/beast/websocket.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "details/systems/transport/preview_window.h"
#include "support/ws_flow_fixture.h"

namespace {

using namespace scope_lab::test_support;
namespace websocket = beast::websocket;

constexpr std::string_view kSubscribe =
    R"({"type":"subscribe","preview_enabled":true})";
constexpr std::string_view kUnsubscribe =
    R"({"type":"subscribe","preview_enabled":false})";
constexpr milliseconds kQuiet{150};

using Frame = std::shared_ptr<const std::vector<std::byte>>;

// A preview that carries the time it was made.
[[nodiscard]] Frame stamped_preview(std::size_t size) {
  const auto now = Clock::now().time_since_epoch().count();
  auto bytes = std::make_shared<std::vector<std::byte>>(size);
  std::memcpy(bytes->data(), &now, sizeof(now));
  return bytes;
}

[[nodiscard]] milliseconds age_of(const beast::flat_buffer& buffer) {
  Clock::rep made = 0;
  std::memcpy(&made, buffer.data().data(), sizeof(made));
  return std::chrono::duration_cast<milliseconds>(
      Clock::now().time_since_epoch() - Clock::duration(made));
}

[[nodiscard]] Frame named_preview(char name) {
  return std::make_shared<const std::vector<std::byte>>(
      1000U, static_cast<std::byte>(name));
}

struct LiveRun {
  std::size_t offered = 0;
  std::vector<milliseconds> ages;
};

// Offers 30 previews per second through the relay to a well-behaved client.
[[nodiscard]] LiveRun run_live(const RelayOptions& options,
                               std::size_t frame_size, milliseconds duration) {
  SessionHost host;
  SlowRelay relay(host.endpoint(), options);
  asio::io_context ioc;
  websocket::stream<tcp::socket> ws(ioc);
  ws.next_layer().connect(relay.endpoint());
  LiveRun run;
  std::jthread reader([&] {
    beast::error_code ec;
    ws.handshake("127.0.0.1", "/ws/stream", ec);
    if (!ec) {
      ws.write(asio::buffer(kSubscribe), ec);
    }
    while (!ec) {
      beast::flat_buffer buffer;
      ws.read(buffer, ec);
      if (!ec && ws.got_binary()) {
        run.ages.push_back(age_of(buffer));
      }
    }
  });
  host.accept();
  const bool subscribed = wait_until([&] { return host.preview_wanted(); });
  const auto start = Clock::now();
  auto next = start;
  while (subscribed && next < start + duration) {
    host.session().enqueue_preview_frame(stamped_preview(frame_size));
    ++run.offered;
    // After a pause of this thread there is no burst to catch up.
    next = std::max(next + std::chrono::microseconds(33'333), Clock::now());
    std::this_thread::sleep_until(next);
  }
  host.session().close("test_done");
  reader.join();
  REQUIRE(subscribed);
  return run;
}

// A session with a client that reads but answers no ping by itself.
struct RawSession {
  explicit RawSession(std::uint32_t interval_s = 15,
                      std::uint32_t timeout_s = 30)
      : host(interval_s, timeout_s), client(host.endpoint()) {
    host.accept();
    client.finish_handshake();
    (void)expect_frame(RawFrame::kText);  // hello
    subscribe(true);
  }

  void subscribe(bool on) {
    client.send_text(on ? kSubscribe : kUnsubscribe);
    REQUIRE(wait_until([&] { return host.preview_wanted() == on; }));
  }

  // Reads the next frame, which must be of this kind; returns its payload.
  // A heartbeat may come before the first preview on a loaded machine.
  [[nodiscard]] std::string expect_frame(std::uint8_t opcode) {
    RawFrame frame;
    do {
      frame = client.read_frame().value_or(RawFrame{});
    } while (frame.opcode == RawFrame::kPing && frame.payload == "0");
    REQUIRE(frame.opcode == opcode);
    return frame.payload;
  }

  // Reads one preview and the ping that follows it; returns its payload.
  [[nodiscard]] std::string expect_preview(char name) {
    REQUIRE(expect_frame(RawFrame::kBinary).front() == name);
    return expect_frame(RawFrame::kPing);
  }

  void offer(char name) {
    host.session().enqueue_preview_frame(named_preview(name));
  }

  SessionHost host;
  RawWsClient client;
};

}  // namespace

TEST_CASE("PreviewWindow: grows with pongs in time, shrinks with late ones",
          "[transport][preview_flow]") {
  dtx::PreviewWindow window;
  Clock::time_point now{};
  const auto fill = [&] {
    std::uint64_t sent = 0;
    for (; window.may_send(now); ++sent) {
      window.on_sent(now);
    }
    return sent;
  };
  const auto confirm_all = [&] {
    window.on_pong(std::to_string(window.last_sent()), now);
  };

  for (std::uint64_t expected = 1; expected <= 12U; ++expected) {
    REQUIRE(fill() == std::min(expected, dtx::PreviewWindow::kMaxOpen));
    now += milliseconds(300);
    confirm_all();
  }
  for (const std::uint64_t expected : {8U, 4U, 2U, 1U, 1U}) {
    REQUIRE(fill() == expected);
    now += milliseconds(500);
    confirm_all();
  }
}

TEST_CASE("PreviewWindow: one stall halves the limit once",
          "[transport][preview_flow]") {
  dtx::PreviewWindow window;
  Clock::time_point now{};
  const auto fill = [&] {
    std::uint64_t sent = 0;
    for (; window.may_send(now); ++sent) {
      window.on_sent(now);
    }
    return sent;
  };
  while (fill() < dtx::PreviewWindow::kMaxOpen) {
    window.on_pong(std::to_string(window.last_sent()), now);
  }
  const std::uint64_t last = window.last_sent();
  now += milliseconds(500);
  for (std::uint64_t number = last - 7U; number <= last; ++number) {
    window.on_pong(std::to_string(number), now);
  }
  REQUIRE(fill() == 4U);
}

TEST_CASE("PreviewWindow: a pong for several previews counts by the oldest",
          "[transport][preview_flow]") {
  dtx::PreviewWindow window;
  Clock::time_point now{};
  window.on_sent(now);
  window.on_pong("1", now);
  window.on_sent(now);
  now += milliseconds(350);
  window.on_sent(now);
  now += milliseconds(100);
  window.on_pong("3", now);
  window.on_sent(now);
  REQUIRE_FALSE(window.may_send(now));
}

TEST_CASE("PreviewWindow: an overdue preview stops the next ones",
          "[transport][preview_flow]") {
  dtx::PreviewWindow window;
  Clock::time_point now{};
  window.on_sent(now);
  window.on_pong("1", now);
  window.on_sent(now);
  REQUIRE(window.may_send(now + milliseconds(399)));
  REQUIRE_FALSE(window.may_send(now + milliseconds(400)));
}

TEST_CASE("Previews stay current through a slow link with a 2 MB buffer",
          "[transport][preview_flow]") {
  // Six times more than the link carries: 40 KB pictures take 200 ms each.
  const auto run =
      run_live({.bytes_per_second = 200'000}, 40'000U, milliseconds(3500));
  REQUIRE(run.ages.size() >= 5U);
  const auto oldest = std::ranges::max(run.ages);
  CAPTURE(run.ages.size(), oldest.count());
  REQUIRE(oldest < milliseconds(1500));
}

TEST_CASE("A long round trip alone does not lower the preview rate",
          "[transport][preview_flow]") {
  const auto run = run_live({.one_way_delay = milliseconds(50)}, 40'000U,
                            milliseconds(2500));
  CAPTURE(run.ages.size(), run.offered);
  // One picture per round trip would be a third of them.
  REQUIRE(run.ages.size() * 3U >= run.offered * 2U);
}

TEST_CASE("Unconfirmed previews hold back the next one, but never text",
          "[transport][preview_flow]") {
  RawSession s;
  s.offer('a');
  const std::string confirm_a = s.expect_preview('a');

  s.offer('b');
  s.offer('c');
  s.host.session().enqueue_text_event(
      std::make_shared<const std::string>(R"({"type":"x"})"));
  (void)s.expect_frame(RawFrame::kText);
  REQUIRE_FALSE(s.client.read_frame(kQuiet).has_value());
  REQUIRE(s.host.session().summary().frames_dropped == 1U);

  // The pong alone starts the write, with the newest picture.
  s.client.send_pong(confirm_a);
  (void)s.expect_preview('c');
}

TEST_CASE("Forged pongs neither open the window nor end the session",
          "[transport][preview_flow]") {
  RawSession s;
  s.client.send_pong("1");
  s.client.send_pong("1000000");
  // Once these are answered, the pongs before them have been read as well.
  s.subscribe(false);
  s.subscribe(true);
  s.offer('a');
  const std::string confirm_a = s.expect_preview('a');

  s.offer('b');
  for (const std::string_view forged :
       {"", "0", "-1", "2", "1x", " 1", "18446744073709551615",
        "18446744073709551616", "99999999999999999999999999", "\xff\xfe"}) {
    s.client.send_pong(forged);
  }
  REQUIRE_FALSE(s.client.read_frame(kQuiet).has_value());

  s.client.send_pong(confirm_a);
  const std::string confirm_b = s.expect_preview('b');
  REQUIRE(confirm_b != confirm_a);
}

TEST_CASE("Previews go on after the client turned them off and on",
          "[transport][preview_flow]") {
  RawSession s;
  s.offer('a');
  const std::string confirm_a = s.expect_preview('a');
  s.offer('b');
  s.subscribe(false);
  s.subscribe(true);
  s.client.send_pong(confirm_a);
  REQUIRE_FALSE(s.client.read_frame(kQuiet).has_value());
  s.offer('c');
  const std::string confirm_c = s.expect_preview('c');

  // The same with a pong that comes only after the next preview. The limit is
  // two by now.
  s.offer('d');
  (void)s.expect_preview('d');
  s.subscribe(false);
  s.subscribe(true);
  s.offer('e');
  REQUIRE_FALSE(s.client.read_frame(kQuiet).has_value());
  s.client.send_pong(confirm_c);
  (void)s.expect_preview('e');
}

TEST_CASE("A flood of pongs does not hold up text or previews",
          "[transport][preview_flow]") {
  RawSession s;
  for (int i = 0; i < 20'000; ++i) {
    s.client.send_pong("7");
  }
  s.offer('a');
  s.client.send_pong(s.expect_preview('a'));
  s.host.session().enqueue_text_event(
      std::make_shared<const std::string>(R"({"type":"x"})"));
  (void)s.expect_frame(RawFrame::kText);
}

TEST_CASE("A heartbeat ping can confirm previews too",
          "[transport][preview_flow]") {
  // RFC 6455 lets a client answer only the newest of several pings.
  RawSession s(1, 30);
  s.offer('a');
  (void)s.expect_preview('a');
  s.offer('b');
  s.client.send_pong(s.expect_frame(RawFrame::kPing));
  (void)s.expect_preview('b');
}

TEST_CASE("A client that answers no ping gets text until the timeout",
          "[transport][preview_flow]") {
  RawSession s(1, 2);
  s.offer('a');
  (void)s.expect_preview('a');
  s.host.session().enqueue_text_event(
      std::make_shared<const std::string>(R"({"type":"x"})"));
  bool got_text = false;
  while (const auto frame = s.client.read_frame()) {
    got_text = got_text || frame->opcode == RawFrame::kText;
  }
  REQUIRE(got_text);
  REQUIRE(
      wait_until([&] { return s.host.close_reason() == "heartbeat_timeout"; }));
}

TEST_CASE("A client that stops reading finds its text and few old previews",
          "[transport][preview_flow]") {
  RawSession s;
  const bool fast_before = GENERATE(false, true);
  CAPTURE(fast_before);
  for (int open = 1; fast_before && open <= 8; ++open) {
    std::string confirm;
    for (int i = 0; i < open; ++i) {
      s.offer('w');
      confirm = s.expect_preview('w');
    }
    s.client.send_pong(confirm);
    // Once this is answered, the pong before it has been read as well.
    s.subscribe(false);
    s.subscribe(true);
  }
  for (int i = 0; i < 40; ++i) {
    s.offer('p');
    std::this_thread::sleep_for(milliseconds(5));
  }
  s.host.session().enqueue_text_event(
      std::make_shared<const std::string>(R"({"type":"x"})"));
  std::size_t previews = 0;
  for (;;) {
    const RawFrame frame = s.client.read_frame().value_or(RawFrame{});
    REQUIRE(frame.opcode != 0U);
    if (frame.opcode == RawFrame::kText) {
      break;
    }
    previews += frame.opcode == RawFrame::kBinary ? 1U : 0U;
  }
  REQUIRE(previews >= 1U);
  REQUIRE(previews <= (fast_before ? 8U : 1U));
}
