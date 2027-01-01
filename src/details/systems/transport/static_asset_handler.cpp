#include "details/systems/transport/static_asset_handler.h"

#include <systems/transport/transport_types.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "details/systems/transport/api_dispatcher_internal.h"
#include "details/systems/transport/api_error_mapper.h"

namespace ws::details::transport {

namespace {

using ws::systems::transport::TransportErrorCode;

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char ch : sv) {
    if (ch >= 'A' && ch <= 'Z') {
      out.push_back(static_cast<char>(ch - 'A' + 'a'));
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

[[nodiscard]] std::string_view mime_type_for_extension(
    const std::filesystem::path& path) {
  const std::string ext = to_lower_ascii(path.extension().string());
  if (ext == ".html" || ext == ".htm") {
    return "text/html; charset=utf-8";
  }
  if (ext == ".js" || ext == ".mjs") {
    return "application/javascript; charset=utf-8";
  }
  if (ext == ".css") {
    return "text/css; charset=utf-8";
  }
  if (ext == ".svg") {
    return "image/svg+xml";
  }
  if (ext == ".png") {
    return "image/png";
  }
  if (ext == ".json" || ext == ".map") {
    return "application/json";
  }
  if (ext == ".wasm") {
    return "application/wasm";
  }
  if (ext == ".ico") {
    return "image/x-icon";
  }
  if (ext == ".woff2") {
    return "font/woff2";
  }
  return "application/octet-stream";
}

[[nodiscard]] bool has_unsafe_path_chars_or_traversal(std::string_view sv) {
  if (sv.find('\0') != std::string_view::npos ||
      sv.find('\\') != std::string_view::npos) {
    return true;
  }
  std::size_t pos = 0U;
  while (pos <= sv.size()) {
    const std::size_t slash = sv.find('/', pos);
    const std::string_view seg = (slash == std::string_view::npos)
                                     ? sv.substr(pos)
                                     : sv.substr(pos, slash - pos);
    if (seg == "..") {
      return true;
    }
    if (slash == std::string_view::npos) {
      break;
    }
    pos = slash + 1U;
  }
  return false;
}

// True for paths below assets/, which hold the build's content-hashed files.
[[nodiscard]] bool is_below_assets(std::string_view rel) {
  const std::filesystem::path normal =
      std::filesystem::path(rel).lexically_normal();
  auto it = normal.begin();
  if (it == normal.end() || *it != "assets") {
    return false;
  }
  return std::next(it) != normal.end();
}

[[nodiscard]] bool is_path_within_root(const std::filesystem::path& root,
                                       const std::filesystem::path& candidate) {
  auto root_it = root.begin();
  auto cand_it = candidate.begin();
  for (; root_it != root.end(); ++root_it, ++cand_it) {
    if (cand_it == candidate.end() || *cand_it != *root_it) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::optional<std::string> read_file_bytes(
    const std::filesystem::path& file_path) {
  std::ifstream in(file_path, std::ios::binary | std::ios::ate);
  if (!in.is_open()) {
    return std::nullopt;
  }
  const auto end_pos = in.tellg();
  if (end_pos < 0) {
    return std::nullopt;
  }
  const auto size = static_cast<std::size_t>(end_pos);
  std::string content(size, '\0');
  in.seekg(0, std::ios::beg);
  if (size > 0U &&
      !in.read(content.data(), static_cast<std::streamsize>(size))) {
    return std::nullopt;
  }
  return content;
}

}  // namespace

HttpResponse serve_static_ui_or_spa(const AuthMiddleware& auth,
                                    const AuthRequestMeta& auth_meta,
                                    const std::filesystem::path& ui_dist_dir,
                                    std::string_view raw_path,
                                    std::string_view corr_id) {
  if (auto ok = auth.authorize_http(auth_meta); !ok.has_value()) {
    return internal::error_response(map_transport_error(ok.error()), corr_id);
  }

  if (has_unsafe_path_chars_or_traversal(raw_path)) {
    return internal::transport_error_response(TransportErrorCode::BadRequest,
                                              "Path traversal is not permitted",
                                              corr_id);
  }
  auto decoded = internal::percent_decode(raw_path, false);
  if (!decoded.has_value() || has_unsafe_path_chars_or_traversal(*decoded)) {
    return internal::transport_error_response(
        TransportErrorCode::BadRequest, "Invalid or unsafe static asset path",
        corr_id);
  }

  std::error_code fs_ec;
  if (ui_dist_dir.empty() ||
      !std::filesystem::is_directory(ui_dist_dir, fs_ec)) {
    return internal::transport_error_response(
        TransportErrorCode::NotFound, "UI asset directory not available",
        corr_id);
  }
  const std::filesystem::path dist_root =
      std::filesystem::weakly_canonical(ui_dist_dir, fs_ec);
  if (fs_ec || dist_root.empty()) {
    return internal::transport_error_response(
        TransportErrorCode::NotFound, "UI asset directory not available",
        corr_id);
  }

  std::string_view rel_sv = *decoded;
  while (!rel_sv.empty() && rel_sv.front() == '/') {
    rel_sv.remove_prefix(1U);
  }
  const std::filesystem::path target_file =
      rel_sv.empty() ? (dist_root / "index.html")
                     : (dist_root / std::filesystem::path(std::string(rel_sv)));

  const std::filesystem::path canonical_target =
      std::filesystem::weakly_canonical(target_file, fs_ec);
  if (fs_ec || !is_path_within_root(dist_root, canonical_target)) {
    return internal::transport_error_response(
        TransportErrorCode::BadRequest, "Requested path escapes ui_dist_dir",
        corr_id);
  }

  const bool hashed_asset = is_below_assets(rel_sv);
  std::filesystem::path chosen = canonical_target;
  if (!std::filesystem::is_regular_file(chosen, fs_ec)) {
    if (hashed_asset) {
      return internal::transport_error_response(
          TransportErrorCode::NotFound, "Static UI asset not found", corr_id);
    }
    const std::filesystem::path spa_index =
        std::filesystem::weakly_canonical(dist_root / "index.html", fs_ec);
    if (fs_ec || !is_path_within_root(dist_root, spa_index) ||
        !std::filesystem::is_regular_file(spa_index, fs_ec)) {
      return internal::transport_error_response(
          TransportErrorCode::NotFound, "Static UI asset not found", corr_id);
    }
    chosen = spa_index;
  }

  auto bytes = read_file_bytes(chosen);
  if (!bytes.has_value()) {
    return internal::transport_error_response(TransportErrorCode::NotFound,
                                              "Failed to read static UI asset",
                                              corr_id);
  }
  return HttpResponse{
      .status = 200,
      .content_type = std::string(mime_type_for_extension(chosen)),
      .correlation_id = std::string(corr_id),
      .body = std::move(*bytes),
      .raw_stream = std::nullopt,
      .cache_control =
          hashed_asset ? "public, max-age=31536000, immutable" : "no-cache",
  };
}

}  // namespace ws::details::transport
