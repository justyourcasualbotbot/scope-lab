#ifndef SCOPE_LAB_DETAILS_COMMON_ATOMIC_FILE_H_
#define SCOPE_LAB_DETAILS_COMMON_ATOMIC_FILE_H_

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace ws::details::common {

namespace atomic_file {

[[nodiscard]] inline std::error_code last_error() noexcept {
  return {errno, std::generic_category()};
}

[[nodiscard]] inline std::error_code write_all(int fd,
                                               std::string_view text) noexcept {
  while (!text.empty()) {
    const ssize_t put = ::write(fd, text.data(), text.size());
    if (put < 0 && errno != EINTR) {
      return last_error();
    }
    if (put > 0) {
      text.remove_prefix(static_cast<std::size_t>(put));
    }
  }
  return {};
}

[[nodiscard]] inline std::error_code sync(int fd) noexcept {
  while (::fsync(fd) != 0) {
    if (errno != EINTR) {
      return last_error();
    }
  }
  return {};
}

}  // namespace atomic_file

// Replaces a file as a whole: after a crash it holds the old or the new text,
// never a part. Creates missing folders. Only one writer per path.
[[nodiscard]] inline std::error_code write_file_atomic(
    const std::filesystem::path& path, std::string_view text, ::mode_t mode) {
  std::error_code ec;
  const auto folder = path.parent_path();
  if (!folder.empty()) {
    std::filesystem::create_directories(folder, ec);
    if (ec) {
      return ec;
    }
  }
  const std::string partial = path.string() + ".tmp";
  ::unlink(partial.c_str());  // Left behind by a crash.
  const int fd =
      ::open(partial.c_str(),
             O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
  if (fd < 0) {
    return atomic_file::last_error();
  }
  ec = atomic_file::write_all(fd, text);
  if (!ec) {
    ec = atomic_file::sync(fd);
  }
  if (::close(fd) != 0 && !ec) {
    ec = atomic_file::last_error();
  }
  if (!ec && ::rename(partial.c_str(), path.c_str()) != 0) {
    ec = atomic_file::last_error();
  }
  if (ec) {
    ::unlink(partial.c_str());
    return ec;
  }
  // Best effort: makes the new name itself survive a power cut.
  const int dir = ::open(folder.empty() ? "." : folder.c_str(),
                         O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir >= 0) {
    [[maybe_unused]] const auto synced = atomic_file::sync(dir);
    ::close(dir);
  }
  return {};
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_ATOMIC_FILE_H_
