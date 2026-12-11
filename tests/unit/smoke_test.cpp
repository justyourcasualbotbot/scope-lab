#include <isystem.h>
#include <plugin_registry.h>
#include <user_types.h>
#include <ws/bus/bus.h>
#include <ws/config/config_loader.h>
#include <ws/error/error.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#if defined(SCOPED_PLUGIN_ENABLED_FFT) ||          \
    defined(SCOPED_PLUGIN_ENABLED_MEASUREMENTS) || \
    defined(SCOPED_PLUGIN_ENABLED_PROTOCOL_DECODERS)
#error "Non-MVP plugin toggle macros must not be defined."
#endif

namespace {

struct SmokeEvent {
  int value = 0;
};

class DummySystem final : public ws::systems::ISystem {
 public:
  auto initialize(std::filesystem::path const& config_path,
                  std::string_view user_overrides_json)
      -> std::expected<void, ws::systems::SystemError> override {
    if (config_path.empty()) {
      state_ = ws::systems::Health::Failed;
      detail_ = "empty config_path";
      return ws::unexpected_error(ws::systems::SystemErrorCode::InitFailed,
                                  "config_path must not be empty");
    }
    config_path_ = config_path;
    overrides_json_ = std::string(user_overrides_json);
    initialized_ = true;
    state_ = ws::systems::Health::Degraded;
    detail_ = "initialized";
    return {};
  }

  auto start() -> std::expected<void, ws::systems::SystemError> override {
    if (!initialized_) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "must initialize before start");
    }
    state_ = ws::systems::Health::Healthy;
    detail_ = std::nullopt;
    return {};
  }

  auto stop() -> std::expected<void, ws::systems::SystemError> override {
    state_ = ws::systems::Health::Stopped;
    detail_ = "stopped";
    return {};
  }

  [[nodiscard]] auto name() const -> std::string_view override {
    return "dummy";
  }

  [[nodiscard]] auto version() const -> std::string_view override {
    return "0.1.0";
  }

  [[nodiscard]] auto health() const -> ws::systems::HealthStatus override {
    return ws::systems::HealthStatus{
        .state = state_,
        .detail = detail_,
    };
  }

  [[nodiscard]] const std::filesystem::path& last_config_path() const noexcept {
    return config_path_;
  }

  [[nodiscard]] std::string_view last_overrides_json() const noexcept {
    return overrides_json_;
  }

 private:
  bool initialized_ = false;
  ws::systems::Health state_ = ws::systems::Health::Stopped;
  std::optional<std::string> detail_ = std::nullopt;
  std::filesystem::path config_path_;
  std::string overrides_json_;
};

[[nodiscard]] std::unique_ptr<ws::systems::ISystem> make_dummy_system() {
  return std::make_unique<DummySystem>();
}

}  // namespace

TEST_CASE("ws-error-cpp23 and isystem.h symbols work cleanly", "[smoke]") {
  const auto err = ws::make_error(ws::systems::SystemErrorCode::InitFailed,
                                  "driver probe failed");
  REQUIRE(err.code == ws::systems::SystemErrorCode::InitFailed);
  REQUIRE(ws::systems::format_system_error(err) ==
          "InitFailed: driver probe failed");
  REQUIRE(ws::systems::to_string(ws::systems::SystemErrorCode::StartFailed) ==
          "StartFailed");
  REQUIRE(ws::systems::to_string(ws::systems::SystemErrorCode::StopFailed) ==
          "StopFailed");
  REQUIRE(ws::systems::to_string(ws::systems::SystemErrorCode::InvalidState) ==
          "InvalidState");

  const ws::systems::SystemResult<int> failed = ws::unexpected_error(
      ws::systems::SystemErrorCode::InvalidState, "not initialized");
  REQUIRE_FALSE(failed.has_value());
  REQUIRE(failed.error().code == ws::systems::SystemErrorCode::InvalidState);

  REQUIRE(ws::systems::to_string(ws::systems::Health::Healthy) == "healthy");
  REQUIRE(ws::systems::to_string(ws::systems::Health::Degraded) == "degraded");
  REQUIRE(ws::systems::to_string(ws::systems::Health::Stopped) == "stopped");
  REQUIRE(ws::systems::to_string(ws::systems::Health::Failed) == "failed");

  DummySystem sys;
  REQUIRE(sys.name() == "dummy");
  REQUIRE(sys.version() == "0.1.0");
  REQUIRE(sys.health().state == ws::systems::Health::Stopped);
  REQUIRE_FALSE(sys.health().detail.has_value());

  const auto start_before_init = sys.start();
  REQUIRE_FALSE(start_before_init.has_value());
  REQUIRE(start_before_init.error().code ==
          ws::systems::SystemErrorCode::InvalidState);

  const auto bad_init = sys.initialize({}, "{}");
  REQUIRE_FALSE(bad_init.has_value());
  REQUIRE(bad_init.error().code == ws::systems::SystemErrorCode::InitFailed);
  REQUIRE(sys.health().state == ws::systems::Health::Failed);

  REQUIRE(sys.initialize("config/systems/dummy.json", R"({"enabled":true})")
              .has_value());
  REQUIRE(sys.last_config_path() == "config/systems/dummy.json");
  REQUIRE(sys.last_overrides_json() == R"({"enabled":true})");
  REQUIRE(sys.health().state == ws::systems::Health::Degraded);
  REQUIRE(sys.health().detail == "initialized");

  REQUIRE(sys.start().has_value());
  REQUIRE(sys.health().is_healthy());
  REQUIRE_FALSE(sys.health().detail.has_value());

  REQUIRE(sys.stop().has_value());
  REQUIRE(sys.health().state == ws::systems::Health::Stopped);
  REQUIRE(sys.health().detail == "stopped");

  const auto entry = SCOPED_REGISTER_PLUGIN("dummy", &make_dummy_system);
  REQUIRE(entry.name == "dummy");
  REQUIRE(entry.create != nullptr);
  const auto instance = entry.create();
  REQUIRE(instance != nullptr);
  REQUIRE(instance->name() == "dummy");
  REQUIRE(instance->version() == "0.1.0");
}

TEST_CASE("ws-config-cpp23 links and loads schema-validated config",
          "[smoke]") {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "port",
      .type = ws::ValueType::Int,
      .default_value = 20700,
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "mode",
      .type = ws::ValueType::String,
      .default_value = "local",
      .user_whitelisted = true,
      .requires_restart = false,
  });

  const auto loaded = ws::load_from_strings(
      schema, std::nullopt, std::string_view{R"({"mode":"lan"})"});
  REQUIRE(loaded.has_value());

  const auto port = loaded->get_int("port");
  REQUIRE(port.has_value());
  REQUIRE(*port == 20700);

  const auto mode = loaded->get_string("mode");
  REQUIRE(mode.has_value());
  REQUIRE(*mode == "lan");
}

TEST_CASE("ws-bus-cpp23 links and dispatches typed events", "[smoke]") {
  ws::Bus bus;
  const auto ep_res = bus.create_endpoint(ws::EndpointConfig{
      .name = "smoke_ep",
      .queue_capacity = 16,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  REQUIRE(ep_res.has_value());

  int received = 0;
  const auto sub_res = bus.subscribe<SmokeEvent>(
      *ep_res, [&received](const SmokeEvent& ev) { received = ev.value; });
  REQUIRE(sub_res.has_value());

  REQUIRE(bus.publish(SmokeEvent{.value = 42}).has_value());
  const auto drained = bus.drain_all();
  REQUIRE(drained.has_value());
  REQUIRE(*drained == 1U);
  REQUIRE(received == 42);

  REQUIRE(bus.stop_and_drain().has_value());
}

TEST_CASE("plugin_registry.h reflects active preset configuration", "[smoke]") {
  const auto plugins = ws::enabled_plugins();
  REQUIRE(plugins.size() == ws::kEnabledPluginCount);

  std::size_t macro_count = 0;
#define COUNT_PLUGIN(name) ++macro_count;
  SCOPED_FOR_EACH_ENABLED_PLUGIN(COUNT_PLUGIN)
#undef COUNT_PLUGIN
  REQUIRE(macro_count == ws::kEnabledPluginCount);

  const std::size_t flag_sum =
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE) +
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_TIMING_EDGES) +
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_GPIO_EVENTS) +
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_DIFF_CHANNEL) +
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_DECODE_UART) +
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_DECODE_SPI) +
      static_cast<std::size_t>(SCOPED_PLUGIN_ENABLED_DECODE_CAN);
  REQUIRE(flag_sum == ws::kEnabledPluginCount);

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE &&                                     \
    SCOPED_PLUGIN_ENABLED_TIMING_EDGES && SCOPED_PLUGIN_ENABLED_GPIO_EVENTS && \
    SCOPED_PLUGIN_ENABLED_DIFF_CHANNEL && SCOPED_PLUGIN_ENABLED_DECODE_UART && \
    SCOPED_PLUGIN_ENABLED_DECODE_SPI && SCOPED_PLUGIN_ENABLED_DECODE_CAN
  constexpr std::array<std::string_view, 7> kExpectedPlugins = {
      "basic_voltage", "timing_edges", "gpio_events", "diff_channel",
      "decode_uart",   "decode_spi",   "decode_can",
  };
  REQUIRE(ws::kEnabledPluginCount == kExpectedPlugins.size());
  for (std::size_t i = 0; i < kExpectedPlugins.size(); ++i) {
    REQUIRE(plugins[i] == kExpectedPlugins[i]);
  }
#elif !SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE &&                                  \
    !SCOPED_PLUGIN_ENABLED_TIMING_EDGES &&                                     \
    !SCOPED_PLUGIN_ENABLED_GPIO_EVENTS &&                                      \
    !SCOPED_PLUGIN_ENABLED_DIFF_CHANNEL &&                                     \
    !SCOPED_PLUGIN_ENABLED_DECODE_UART && !SCOPED_PLUGIN_ENABLED_DECODE_SPI && \
    !SCOPED_PLUGIN_ENABLED_DECODE_CAN
  REQUIRE(ws::kEnabledPluginCount == 0U);
  REQUIRE(plugins.empty());
#endif
}
