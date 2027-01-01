// Settings profile requests against a stand-in for the hardware system, which
// can wait, refuse and fail on command.

#include <systems/config/config_system.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <ws/bus/bus.h>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <semaphore>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "details/common/error_field_path.h"
#include "support/temp_dir.h"

namespace {

namespace cfg = ws::systems::config;
namespace hw = ws::systems::hardware;
using scope_lab::test_support::TempDir;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

[[nodiscard]] hw::AcquisitionConfig with_samples(std::uint64_t samples) {
  auto config = hw::default_acquisition_config();
  config.num_samples = samples;
  return config;
}

[[nodiscard]] hw::HardwareError hardware_error(hw::HardwareErrorCode code) {
  return ws::details::common::with_field_path(
      ws::make_error(code, std::string("no"), std::string("hardware")),
      "num_samples");
}

// Keeps the last configuration and asks `gate` before it accepts one.
class FakeHardware {
 public:
  using Gate = std::function<std::optional<hw::HardwareError>(
      const hw::ApplyHardwareConfig&)>;

  explicit FakeHardware(ws::Bus& bus) {
    auto endpoint = bus.create_endpoint({.name = "fake.hardware"});
    REQUIRE(endpoint.has_value());
    endpoint_ = *endpoint;
    auto handle = bus.register_request_handler<hw::ApplyHardwareConfig>(
        endpoint_,
        [this](const hw::ApplyHardwareConfig& req)
            -> hw::HardwareResult<hw::HardwareConfigOperationResult> {
          Gate gate;
          {
            std::scoped_lock lock(mutex_);
            gate = gate_;
          }
          if (gate) {
            if (auto error = gate(req); error.has_value()) {
              return std::unexpected(*std::move(error));
            }
          }
          std::scoped_lock lock(mutex_);
          config_ = req.config;
          return hw::HardwareConfigOperationResult{
              .config_revision = ++revision_,
              .applied = true,
              .dry_run = false,
              .config = config_,
              .warnings = {}};
        });
    REQUIRE(handle.has_value());
    handle_ = *std::move(handle);
    REQUIRE(endpoint_->start_worker().has_value());
  }

  void set_gate(Gate gate) {
    std::scoped_lock lock(mutex_);
    gate_ = std::move(gate);
  }
  [[nodiscard]] hw::AcquisitionConfig config() {
    std::scoped_lock lock(mutex_);
    return config_;
  }

 private:
  std::mutex mutex_;
  Gate gate_;
  hw::AcquisitionConfig config_ = hw::default_acquisition_config();
  std::uint64_t revision_ = 0;
  std::shared_ptr<ws::Endpoint> endpoint_;
  ws::RegistrationHandle handle_;
};

// A started ConfigSystem whose profile file lies in `dir`.
class Rig {
 public:
  explicit Rig(const std::filesystem::path& dir)
      : file(dir / "p.json"), hardware(bus), config(bus) {
    REQUIRE(config
                .initialize(
                    "config/systems/config.json",
                    R"({"settings_profiles_path":")" + file.string() + R"("})")
                .has_value());
    REQUIRE(config.start().has_value());
  }
  ~Rig() { CHECK(config.stop().has_value()); }
  Rig(const Rig&) = delete;
  Rig& operator=(const Rig&) = delete;
  Rig(Rig&&) = delete;
  Rig& operator=(Rig&&) = delete;

  template <typename Request>
  [[nodiscard]] cfg::SettingsProfileResult send(
      Request request, milliseconds patience = milliseconds(5000)) {
    request.not_after = steady_clock::now() + patience;
    auto reply = bus.send_request<cfg::SettingsProfileResult>(
        std::move(request), {}, milliseconds(20000));
    if (!reply.has_value()) {
      return std::unexpected(cfg::SettingsProfileFailure(reply.error()));
    }
    return *std::move(reply);
  }
  [[nodiscard]] cfg::SettingsProfileResult save(const std::string& name,
                                                std::uint64_t samples) {
    return send(cfg::SaveSettingsProfile{.name = name,
                                         .config = with_samples(samples),
                                         .create = true,
                                         .holder_id = {},
                                         .expected_config_revision = {},
                                         .not_after = {}});
  }
  [[nodiscard]] cfg::SettingsProfileList list() const {
    auto reply = bus.send_request<cfg::SettingsProfileList>(
        cfg::ListSettingsProfiles{}, {}, milliseconds(5000));
    REQUIRE(reply.has_value());
    return *std::move(reply);
  }
  [[nodiscard]] std::string file_text() const {
    std::ifstream in(file);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  std::filesystem::path file;
  mutable ws::Bus bus;
  FakeHardware hardware;
  cfg::ConfigSystem config;
};

[[nodiscard]] cfg::UseSettingsProfile use(const std::string& name) {
  return {.name = name, .holder_id = {}, .not_after = {}};
}

}  // namespace

TEST_CASE("Waiting for the oscilloscope holds up only other profile changes",
          "[config][profiles][concurrency]") {
  const TempDir dir;
  Rig rig(dir.path());
  REQUIRE(rig.save("Alpha", 1).has_value());
  REQUIRE(rig.save("Beta", 2).has_value());

  std::binary_semaphore waiting{0};
  std::binary_semaphore go_on{0};
  rig.hardware.set_gate(
      [&](const auto& req) -> std::optional<hw::HardwareError> {
        if (req.config.num_samples == 1) {
          waiting.release();
          go_on.acquire();
        }
        return std::nullopt;
      });
  auto first =
      std::async(std::launch::async, [&rig] { return rig.send(use("Alpha")); });
  waiting.acquire();
  auto second =
      std::async(std::launch::async, [&rig] { return rig.send(use("Beta")); });
  // Too impatient to outlive the first one, so it must never be applied.
  auto dropped = std::async(std::launch::async, [&rig] {
    return rig.send(use("Default"), milliseconds(1));
  });

  CHECK(rig.list().active == "Beta");
  CHECK(rig.bus
            .send_request<cfg::UiConfigSnapshot>(cfg::GetUiConfig{}, {},
                                                 milliseconds(5000))
            .has_value());
  CHECK(rig.config.health().is_healthy());
  (void)rig.config.poll_watched_files();
  CHECK(second.wait_for(milliseconds(20)) == std::future_status::timeout);

  go_on.release();
  CHECK(first.get().has_value());
  CHECK(second.get().has_value());
  const auto late = dropped.get();
  REQUIRE(!late.has_value());
  const auto* error = std::get_if<ws::BusError>(&late.error());
  REQUIRE(error != nullptr);
  CHECK(error->code == ws::BusErrorCode::Timeout);
  CHECK(rig.list().active != "Default");
}

TEST_CASE("Clients that save at the same time never mix up their settings",
          "[config][profiles][concurrency]") {
  const TempDir dir;
  Rig rig(dir.path());
  std::atomic<int> wrong{0};
  {
    std::vector<std::jthread> clients;
    for (std::uint64_t client = 1; client <= 4; ++client) {
      clients.emplace_back([&rig, &wrong, client] {
        for (std::uint64_t i = 1; i <= 5; ++i) {
          const std::uint64_t samples = (client * 100) + i;
          const std::string name = "p" + std::to_string(samples);
          const auto saved = rig.save(name, samples);
          if (!saved.has_value() || saved->list.active != name ||
              saved->config.num_samples != samples) {
            ++wrong;
          }
        }
      });
    }
  }
  CHECK(wrong == 0);
  const auto list = rig.list();
  CHECK(list.profiles.size() == 21);
  const auto active = rig.hardware.config();
  CHECK(list.active == "p" + std::to_string(active.num_samples));
  for (const auto& profile : list.profiles) {
    CHECK((profile.built_in ||
           profile.name == "p" + std::to_string(profile.config.num_samples)));
  }
}

TEST_CASE("A refusal by the oscilloscope passes through and changes nothing",
          "[config][profiles]") {
  const TempDir dir;
  Rig rig(dir.path());
  REQUIRE(rig.save("Alpha", 1).has_value());
  const auto before = rig.list();
  const auto text = rig.file_text();

  const auto refusal = hardware_error(hw::HardwareErrorCode::ConfigInvalid);
  rig.hardware.set_gate([&](const auto&) { return std::optional(refusal); });
  for (const auto& result :
       {rig.save("Beta", 2), rig.send(use("Default")),
        // Alpha is active, so Default has to be applied first.
        rig.send(cfg::DeleteSettingsProfile{
            .name = "Alpha", .holder_id = {}, .not_after = {}})}) {
    REQUIRE(!result.has_value());
    const auto* error = std::get_if<hw::HardwareError>(&result.error());
    REQUIRE(error != nullptr);
    CHECK(*error == refusal);
  }
  CHECK(rig.list() == before);
  CHECK(rig.file_text() == text);
}

TEST_CASE("A start with a refused profile ends in Default and says so",
          "[config][profiles][start]") {
  const TempDir dir;
  {
    Rig rig(dir.path());
    REQUIRE(rig.save("Alpha", 1).has_value());
  }
  {
    Rig rig(dir.path());
    rig.config.restore_active_settings_profile();
    CHECK(rig.hardware.config() == with_samples(1));
    CHECK(rig.config.health().is_healthy());
  }

  Rig rig(dir.path());
  const auto text = rig.file_text();
  rig.hardware.set_gate(
      [](const auto& req) -> std::optional<hw::HardwareError> {
        if (req.config.num_samples == 1) {
          return hardware_error(hw::HardwareErrorCode::DriverError);
        }
        return std::nullopt;
      });
  rig.config.restore_active_settings_profile();
  CHECK(rig.hardware.config() == hw::default_acquisition_config());
  CHECK(rig.list().active == "Default");
  CHECK(rig.list().profiles.size() == 2);
  CHECK(rig.file_text() == text);
  const auto health = rig.config.health();
  CHECK(health.state == ws::systems::Health::Degraded);
  CHECK(health.detail.value_or("").contains("'Alpha'"));
  CHECK(health.detail.value_or("").contains("DriverError"));

  CHECK(rig.send(use("Default")).has_value());
  CHECK(rig.config.health().is_healthy());
}

TEST_CASE("The profile file given at the start survives a config reload",
          "[config][profiles][reload]") {
  const TempDir dir;
  Rig rig(dir.path());
  auto endpoint = rig.bus.create_endpoint({.name = "test.listener"});
  REQUIRE(endpoint.has_value());
  int restarts = 0;
  const auto handle = rig.bus.subscribe<cfg::ConfigRequiresRestart>(
      *endpoint,
      [&restarts](const cfg::ConfigRequiresRestart&) { ++restarts; });
  REQUIRE(handle.has_value());
  REQUIRE(rig.bus
              .send_command(cfg::ReloadConfig{.target_system = "config",
                                              .reason = "test"})
              .has_value());
  // Answered by the same worker, so the reload is done by then.
  (void)rig.list();
  REQUIRE((*endpoint)->drain().has_value());
  CHECK(restarts == 0);
  CHECK(rig.config.settings().settings_profiles_path == rig.file.string());
}
