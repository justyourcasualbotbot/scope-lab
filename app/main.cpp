#include <user_api.h>

#include <csignal>
#include <exception>
#include <iostream>
#include <span>

namespace {

int fail(const ws::AppError& error) {
  std::cerr << "scoped: " << ws::format_app_error(error) << '\n';
  return ws::exit_code(error.code);
}

int run(std::span<char* const> args) {
  if (args.size() == 1U) {
    if (const auto info = ws::info_text(args.front()); info.has_value()) {
      std::cout << *info;
      return 0;
    }
  }
  const auto config = ws::parse_app_args(args);
  if (!config.has_value()) {
    return fail(config.error());
  }

  ws::App app;
  if (const auto started = app.start(*config); !started.has_value()) {
    return fail(started.error());
  }
  std::cout << app.ready_line() << '\n' << std::flush;
  const auto waited = app.wait_for_shutdown();
  const auto stopped = app.stop();
  if (!waited.has_value()) {
    return fail(waited.error());
  }
  return stopped.has_value() ? 0 : fail(stopped.error());
}

}  // namespace

int main(int argc, char* argv[]) {
  try {
    // Losing the reader of the log must not end the daemon.
    (void)std::signal(SIGPIPE, SIG_IGN);
    const std::span<char* const> args(argv, static_cast<std::size_t>(argc));
    return run(args.empty() ? args : args.subspan(1));
  } catch (const std::exception& ex) {
    std::cerr << "scoped: " << ex.what() << '\n';
    return 1;
  }
}
