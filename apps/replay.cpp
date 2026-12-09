// replay: full-day ITCH 5.0 replay through a chosen book and pipeline mode.
//
//   replay <file> [--mode inline|threaded] [--book baseline|pooled|fast]
//
// Stage 1 skeleton: argument parsing only. Wiring lands in stages 2-5.
#include <cstdio>
#include <cstring>
#include <string_view>

#include "itchbook/baseline_book.hpp"
#include "itchbook/fast_book.hpp"
#include "itchbook/parser.hpp"
#include "itchbook/spsc_queue.hpp"

namespace {

void usage(const char* argv0) {
  std::fprintf(stderr, "usage: %s <file> [--mode inline|threaded] [--book baseline|pooled|fast]\n",
               argv0);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage(argv[0]);
    return 2;
  }
  const char* path = argv[1];
  std::string_view mode = "inline";
  std::string_view book = "fast";

  for (int i = 2; i < argc; ++i) {
    std::string_view arg = argv[i];
    if (arg == "--mode" && i + 1 < argc) {
      mode = argv[++i];
    } else if (arg == "--book" && i + 1 < argc) {
      book = argv[++i];
    } else {
      usage(argv[0]);
      return 2;
    }
  }
  if ((mode != "inline" && mode != "threaded") ||
      (book != "baseline" && book != "pooled" && book != "fast")) {
    usage(argv[0]);
    return 2;
  }

  std::printf("file=%s mode=%.*s book=%.*s\n", path, static_cast<int>(mode.size()), mode.data(),
              static_cast<int>(book.size()), book.data());
  std::fprintf(stderr, "replay: not implemented yet\n");
  return 1;
}
