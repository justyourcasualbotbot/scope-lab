#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_STATIC_ASSET_HANDLER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_STATIC_ASSET_HANDLER_H_

#include <filesystem>
#include <string_view>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/auth_middleware.h"

namespace ws::details::transport {

// Serves static files from ui_dist_dir with SPA fallback to index.html. Below
// assets/ (content-hashed names) a missing file is 404 and a found file may be
// cached forever; everything else must be revalidated.
// Enforces AuthMiddleware (public boot route: CIDR + Host + Origin, skips
// Bearer), strictly confines canonical paths inside ui_dist_dir, rejects path
// traversal ('..', '\\', NUL) with 400 BadRequest, and returns 404 NotFound
// JSON ApiError if ui_dist_dir/index.html is missing.
[[nodiscard]] HttpResponse serve_static_ui_or_spa(
    const AuthMiddleware& auth, const AuthRequestMeta& auth_meta,
    const std::filesystem::path& ui_dist_dir, std::string_view raw_path,
    std::string_view corr_id);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_STATIC_ASSET_HANDLER_H_
