#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/config/config_system.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using ws::systems::Health;
using ws::systems::acquisition::AcquisitionResult;
using ws::systems::acquisition::AcquisitionSystem;
using ws::systems::acquisition::AgentInspectionRecorded;
using ws::systems::acquisition::CaptureListResult;
using ws::systems::acquisition::CapturePersisted;
using ws::systems::acquisition::CaptureReady;
using ws::systems::acquisition::CaptureSummary;
using ws::systems::acquisition::CaptureViewRef;
using ws::systems::acquisition::EnvelopePayload;
using ws::systems::acquisition::GetCaptureEnvelope;
using ws::systems::acquisition::GetCaptureMetadata;
using ws::systems::acquisition::GetCaptureSlice;
using ws::systems::acquisition::GetCaptureView;
using ws::systems::acquisition::kChannelA;
using ws::systems::acquisition::kDigitalPort0;
using ws::systems::acquisition::kSlabAlignmentBytes;
using ws::systems::acquisition::ListCaptures;
using ws::systems::acquisition::OpenCaptureRawStream;
using ws::systems::acquisition::RawCapturePart;
using ws::systems::acquisition::RawCaptureStreamInfo;
using ws::systems::acquisition::RequestCapture;
using ws::systems::acquisition::SliceRequest;
using ws::systems::acquisition::SliceResult;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigSystem;
using ws::systems::hardware::HardwareSystem;

class TempWorkspace {
 public:
  TempWorkspace() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_stage12_int_XXXXXX")
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    root_ = std::filesystem::path(created);
    std::filesystem::copy("config", root_ / "config",
                          std::filesystem::copy_options::recursive);
  }

  ~TempWorkspace() {
    std::error_code ec;
    std::filesystem::remove_all(root_, ec);
  }

  TempWorkspace(const TempWorkspace&) = delete;
  TempWorkspace& operator=(const TempWorkspace&) = delete;

  [[nodiscard]] const std::filesystem::path& root() const noexcept {
    return root_;
  }

 private:
  std::filesystem::path root_;
};

template <typename EventT>
class EventCollector {
 public:
  void push(const EventT& ev) {
    {
      std::scoped_lock lk(mutex_);
      events_.push_back(ev);
    }
    cv_.notify_all();
  }

  [[nodiscard]] bool wait_for_count(std::size_t min_count,
                                    std::chrono::milliseconds timeout) {
    std::unique_lock lk(mutex_);
    return cv_.wait_for(lk, timeout,
                        [&]() { return events_.size() >= min_count; });
  }

  [[nodiscard]] std::vector<EventT> snapshot() const {
    std::scoped_lock lk(mutex_);
    return events_;
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<EventT> events_;
};

[[nodiscard]] nlohmann::json read_json_file(const std::filesystem::path& path) {
  std::ifstream in(path);
  REQUIRE(in.is_open());
  return nlohmann::json::parse(in);
}

void write_json_file(const std::filesystem::path& path,
                     const nlohmann::json& doc) {
  std::ofstream out(path, std::ios::out | std::ios::binary | std::ios::trunc);
  REQUIRE(out.is_open());
  out << doc.dump(2) << '\n';
  out.flush();
  REQUIRE(out.good());
}

}  // namespace

TEST_CASE(
    "Stage 1.2 integration: ConfigSystem + HardwareSystem (MockDriver) + "
    "AcquisitionSystem zero-copy capture, eviction mmap reload, slicing & "
    "hot-reload",
    "[integration][stage_1_2]") {
  TempWorkspace workspace;

  // Tune temp acquisition.json to a compact slab size & ring depth for fast
  // eviction testing without touching repo files.
  const auto acq_cfg_path =
      workspace.root() / "config/systems/acquisition.json";
  const auto data_dir = workspace.root() / "var/captures";
  {
    nlohmann::json acq_doc = read_json_file(acq_cfg_path);
    acq_doc["values"]["max_samples_per_capture"] = 65536;
    acq_doc["values"]["capture_ring_slabs"] = 4;
    acq_doc["values"]["data_dir"] = data_dir.string();
    acq_doc["values"]["persist_captures"] = true;
    acq_doc["values"]["default_envelope_bins"] = 256;
    write_json_file(acq_cfg_path, acq_doc);
  }

  ws::Bus bus;

  auto obs_ep_res = bus.create_endpoint(ws::EndpointConfig{
      .name = "stage_1_2_observer",
      .queue_capacity = 128,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  REQUIRE(obs_ep_res.has_value());
  auto obs_ep = std::move(*obs_ep_res);

  EventCollector<ConfigChanged> cfg_changed;
  EventCollector<CaptureReady> cap_ready;
  EventCollector<CapturePersisted> cap_persisted;
  EventCollector<AgentInspectionRecorded> agent_inspections;

  auto h_cfg = bus.subscribe<ConfigChanged>(
      obs_ep, [&](const ConfigChanged& ev) { cfg_changed.push(ev); });
  auto h_ready = bus.subscribe<CaptureReady>(
      obs_ep, [&](const CaptureReady& ev) { cap_ready.push(ev); });
  auto h_pers = bus.subscribe<CapturePersisted>(
      obs_ep, [&](const CapturePersisted& ev) { cap_persisted.push(ev); });
  auto h_insp = bus.subscribe<AgentInspectionRecorded>(
      obs_ep,
      [&](const AgentInspectionRecorded& ev) { agent_inspections.push(ev); });
  REQUIRE(h_cfg.has_value());
  REQUIRE(h_ready.has_value());
  REQUIRE(h_pers.has_value());
  REQUIRE(h_insp.has_value());
  REQUIRE(obs_ep->start_worker().has_value());

  // 1. Start ConfigSystem -> HardwareSystem -> AcquisitionSystem.
  ConfigSystem config_sys(bus);
  auto manifest =
      config_sys.load_app_config(workspace.root() / "config/app.config.json");
  REQUIRE(manifest.has_value());
  REQUIRE(manifest->systems.contains("config"));
  REQUIRE(manifest->systems.contains("hardware"));
  REQUIRE(manifest->systems.contains("acquisition"));

  const auto& cfg_entry = manifest->systems.at("config");
  const auto& hw_entry = manifest->systems.at("hardware");
  const auto& acq_entry = manifest->systems.at("acquisition");

  REQUIRE(config_sys
              .initialize(cfg_entry.config_path,
                          config_sys.extract_system_overrides("config"))
              .has_value());
  REQUIRE(config_sys.start().has_value());

  HardwareSystem hardware_sys(bus);
  REQUIRE(hardware_sys
              .initialize(hw_entry.config_path,
                          config_sys.extract_system_overrides("hardware"))
              .has_value());
  REQUIRE(hardware_sys.start().has_value());

  AcquisitionSystem acq_sys(bus);
  REQUIRE(acq_sys
              .initialize(acq_entry.config_path,
                          config_sys.extract_system_overrides("acquisition"))
              .has_value());
  REQUIRE(acq_sys.start().has_value());

  REQUIRE(config_sys.health().state == Health::Healthy);
  REQUIRE(hardware_sys.health().state == Health::Healthy);
  REQUIRE(acq_sys.health().state == Health::Healthy);

  // 2. Mixed-signal zero-copy RequestCapture with inline config_override_json
  //    enabling Ch A, Ch B, and PORT0.
  const std::string mixed_override = R"({
    "num_samples": 4096,
    "sample_rate_hz": 10000000.0,
    "channels": [
      {"channel": "A", "enabled": true, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
      {"channel": "B", "enabled": true, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
      {"channel": "C", "enabled": false, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
      {"channel": "D", "enabled": false, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1}
    ],
    "digital_ports": [
      {"port": "PORT0", "enabled": true, "threshold_v": 1.5},
      {"port": "PORT1", "enabled": false, "threshold_v": 1.5}
    ]
  })";

  auto first_cap = bus.send_request<AcquisitionResult<CaptureSummary>>(
      RequestCapture{
          .config_override_json = mixed_override,
          .request_id = std::string("stage12-cap-0"),
          .persist = true,
      },
      {}, std::chrono::milliseconds{5000});
  REQUIRE(first_cap.has_value());
  REQUIRE(first_cap->has_value());
  const std::string first_id = (*first_cap)->capture_id;
  REQUIRE((*first_cap)->metadata.num_samples == 4096U);
  REQUIRE((*first_cap)->analog_stats.size() == 2U);
  REQUIRE((*first_cap)->digital_summary.size() == 1U);
  REQUIRE(cap_ready.wait_for_count(1, std::chrono::milliseconds{2000}));

  // Snapshot RAM samples of the first capture to verify bit-exact cold mmap
  // reload after eviction.
  std::vector<std::int16_t> expected_a;
  std::vector<std::int16_t> expected_p0;
  {
    auto ram_view = bus.send_request<AcquisitionResult<CaptureViewRef>>(
        GetCaptureView{.capture_id = first_id}, {},
        std::chrono::milliseconds{2000});
    REQUIRE(ram_view.has_value());
    REQUIRE(ram_view->has_value());
    REQUIRE((*ram_view)->is_in_ram());
    const auto span_a = (*ram_view)->analog_span(kChannelA);
    const auto span_p0 = (*ram_view)->digital_span(kDigitalPort0);
    REQUIRE(reinterpret_cast<std::uintptr_t>(span_a.data()) %
                kSlabAlignmentBytes ==
            0U);
    REQUIRE(reinterpret_cast<std::uintptr_t>(span_p0.data()) %
                kSlabAlignmentBytes ==
            0U);
    expected_a.assign(span_a.begin(), span_a.end());
    expected_p0.assign(span_p0.begin(), span_p0.end());
  }

  // 3. Issue capture_ring_slabs + 2 total captures (6 total for ring=4) to
  //    force RAM eviction of the earliest capture.
  const std::uint32_t total_captures =
      acq_sys.settings().capture_ring_slabs + 2U;
  for (std::uint32_t i = 1; i < total_captures; ++i) {
    auto cap = bus.send_request<AcquisitionResult<CaptureSummary>>(
        RequestCapture{
            .request_id = "stage12-cap-" + std::to_string(i),
            .persist = true,
        },
        {}, std::chrono::milliseconds{5000});
    REQUIRE(cap.has_value());
    REQUIRE(cap->has_value());
  }

  REQUIRE(acq_sys.flush_persistence());
  REQUIRE(cap_persisted.wait_for_count(total_captures,
                                       std::chrono::milliseconds{3000}));

  // Earliest capture must now be evicted from RAM (in_ram == false) and
  // persisted on disk (persisted == true).
  auto first_meta = bus.send_request<AcquisitionResult<CaptureSummary>>(
      GetCaptureMetadata{.capture_id = first_id}, {},
      std::chrono::milliseconds{2000});
  REQUIRE(first_meta.has_value());
  REQUIRE(first_meta->has_value());
  REQUIRE_FALSE((*first_meta)->in_ram);
  REQUIRE((*first_meta)->persisted);

  // 4. Cold 64B-aligned mmap reload of evicted capture via GetCaptureView.
  {
    auto cold_view = bus.send_request<AcquisitionResult<CaptureViewRef>>(
        GetCaptureView{.capture_id = first_id}, {},
        std::chrono::milliseconds{2000});
    REQUIRE(cold_view.has_value());
    REQUIRE(cold_view->has_value());
    REQUIRE_FALSE((*cold_view)->is_in_ram());
    const auto span_a = (*cold_view)->analog_span(kChannelA);
    const auto span_p0 = (*cold_view)->digital_span(kDigitalPort0);
    REQUIRE(reinterpret_cast<std::uintptr_t>(span_a.data()) %
                kSlabAlignmentBytes ==
            0U);
    REQUIRE(reinterpret_cast<std::uintptr_t>(span_p0.data()) %
                kSlabAlignmentBytes ==
            0U);
    REQUIRE(std::vector<std::int16_t>(span_a.begin(), span_a.end()) ==
            expected_a);
    REQUIRE(std::vector<std::int16_t>(span_p0.begin(), span_p0.end()) ==
            expected_p0);
  }

  // 5. Cold GetCaptureEnvelope, GetCaptureSlice (AgentInspectionRecorded), and
  //    OpenCaptureRawStream (.bin / .json) on the evicted capture.
  auto cold_env = bus.send_request<AcquisitionResult<EnvelopePayload>>(
      GetCaptureEnvelope{
          .capture_id = first_id,
          .t_start_ns = (*first_cap)->metadata.t_start_ns / 2,
          .t_end_ns = (*first_cap)->metadata.t_end_ns / 2,
          .bins = 64U,
          .channels = {"A", "PORT0"},
      },
      {}, std::chrono::milliseconds{2000});
  REQUIRE(cold_env.has_value());
  REQUIRE(cold_env->has_value());
  REQUIRE((*cold_env)->bin_count == 64U);
  REQUIRE((*cold_env)->analog.size() == 1U);
  REQUIRE((*cold_env)->digital_envelope.has_value());
  REQUIRE_FALSE((*cold_env)->digital_rle.empty());

  auto cold_slice = bus.send_request<AcquisitionResult<SliceResult>>(
      GetCaptureSlice{
          .request =
              SliceRequest{
                  .capture_id = first_id,
                  .t_start_ns = (*first_cap)->metadata.t_start_ns / 4,
                  .t_end_ns = (*first_cap)->metadata.t_end_ns / 4,
                  .bins = 48U,
                  .channels = {"A", "B", "PORT0"},
                  .source_tool = "scope-cli slice",
                  .is_agent_inspection = true,
              }},
      {}, std::chrono::milliseconds{2000});
  REQUIRE(cold_slice.has_value());
  REQUIRE(cold_slice->has_value());
  REQUIRE((*cold_slice)->envelope.bin_count == 48U);
  REQUIRE((*cold_slice)->analog_stats.size() == 2U);
  REQUIRE((*cold_slice)->digital_summary.size() == 1U);
  REQUIRE(agent_inspections.wait_for_count(1, std::chrono::milliseconds{2000}));
  REQUIRE(agent_inspections.snapshot().front().inspection.capture_id ==
          first_id);
  REQUIRE(agent_inspections.snapshot().front().inspection.source_tool ==
          "scope-cli slice");

  auto bin_stream = bus.send_request<AcquisitionResult<RawCaptureStreamInfo>>(
      OpenCaptureRawStream{.capture_id = first_id, .part = RawCapturePart::Bin},
      {}, std::chrono::milliseconds{2000});
  REQUIRE(bin_stream.has_value());
  REQUIRE(bin_stream->has_value());
  REQUIRE((*bin_stream)->content_type == "application/octet-stream");
  auto magic_chunk = (*bin_stream)->read_chunk(0U, 8U);
  REQUIRE(magic_chunk.has_value());
  REQUIRE(
      std::string_view(reinterpret_cast<const char*>(magic_chunk->data.data()),
                       magic_chunk->data.size()) == "SCOPBIN1");

  auto json_stream = bus.send_request<AcquisitionResult<RawCaptureStreamInfo>>(
      OpenCaptureRawStream{.capture_id = first_id,
                           .part = RawCapturePart::Json},
      {}, std::chrono::milliseconds{2000});
  REQUIRE(json_stream.has_value());
  REQUIRE(json_stream->has_value());
  REQUIRE((*json_stream)->content_type == "application/json");
  auto sidecar_chunk =
      (*json_stream)->read_chunk(0U, (*json_stream)->total_bytes + 16U);
  REQUIRE(sidecar_chunk.has_value());
  REQUIRE(sidecar_chunk->eof);
  const auto sidecar_json = nlohmann::json::parse(sidecar_chunk->data.begin(),
                                                  sidecar_chunk->data.end());
  REQUIRE(sidecar_json.at("capture_id").get<std::string>() == first_id);
  REQUIRE(sidecar_json.at("bin_format").get<std::string>() ==
          "soa_int16_le_v1");

  // 6. Hot-reload temp acquisition.json via ConfigSystem and confirm
  //    AcquisitionSystem::settings() updates live.
  {
    nlohmann::json acq_doc = read_json_file(acq_cfg_path);
    acq_doc["values"]["default_envelope_bins"] = 512;
    acq_doc["values"]["persist_captures"] = false;
    write_json_file(acq_cfg_path, acq_doc);
  }
  REQUIRE(config_sys.poll_watched_files() >= 1U);
  REQUIRE(cfg_changed.wait_for_count(1, std::chrono::milliseconds{2000}));

  // Synchronize against acquisition.control endpoint via ListCaptures.
  auto listed = bus.send_request<AcquisitionResult<CaptureListResult>>(
      ListCaptures{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(listed.has_value());
  REQUIRE(listed->has_value());
  REQUIRE((*listed)->captures.size() == total_captures);

  REQUIRE(acq_sys.settings().default_envelope_bins == 512U);
  REQUIRE_FALSE(acq_sys.settings().persist_captures);

  // 7. Clean reverse-order teardown: AcquisitionSystem -> HardwareSystem ->
  //    ConfigSystem.
  REQUIRE(acq_sys.stop().has_value());
  REQUIRE(hardware_sys.stop().has_value());
  REQUIRE(config_sys.stop().has_value());
  REQUIRE(acq_sys.health().state == Health::Stopped);
  REQUIRE(hardware_sys.health().state == Health::Stopped);
  REQUIRE(config_sys.health().state == Health::Stopped);

  h_cfg->unsubscribe();
  h_ready->unsubscribe();
  h_pers->unsubscribe();
  h_insp->unsubscribe();
  REQUIRE(obs_ep->stop_and_drain().has_value());
}
