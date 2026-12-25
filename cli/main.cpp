#include <cstdlib>
#include <exception>
#include <iostream>
#include <optional>
#include <span>
#include <string>

#include "cli/cli_commands.h"

int main(int argc, char* argv[]) {
  try {
    const std::span<char* const> args(argv, static_cast<std::size_t>(argc));
    const auto env = [](const std::string& name) -> std::optional<std::string> {
      const char* value = std::getenv(name.c_str());
      return value == nullptr ? std::nullopt
                              : std::optional<std::string>(value);
    };
    return ws::cli::run(args.empty() ? args : args.subspan(1), env, std::cout,
                        std::cerr);
  } catch (const std::exception& ex) {
    std::cerr << "scope-cli: " << ex.what() << '\n';
    return 1;
  }
}
