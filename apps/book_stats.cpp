// book_stats: replays a file through FastBook with a DepthHistogram probe and prints how deep
// in the book each price-level operation lands.
//
//   book_stats <file> [--limit-mb N]
//
// d = number of price levels better than the one an operation touches. It is the scan length
// from the best level, and for inserts and erases also the number of elements moved, so its
// distribution is what decides whether a sorted vector with the best level at the back is the
// right structure (see PERF_LOG.md).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>
#include <string_view>

#include "itchbook/book_common.hpp"
#include "itchbook/fast_book.hpp"
#include "itchbook/level_probe.hpp"
#include "itchbook/mapped_file.hpp"
#include "itchbook/parser.hpp"

namespace {

using itchbook::DepthHistogram;
using itchbook::LevelOp;
using DepthBook = itchbook::BasicFastBook<DepthHistogram>;

double pct(uint64_t part, uint64_t whole) {
  return whole == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
}

void print_row(const char* name, const DepthHistogram::Summary& s, uint64_t at_zero,
               uint64_t within_three) {
  std::printf("%-26s %12llu %7.2f %6.1f%% %6.1f%% %5llu %5llu %5llu %6llu %7llu %6llu\n", name,
              static_cast<unsigned long long>(s.count), s.mean, pct(at_zero, s.count),
              pct(within_three, s.count), static_cast<unsigned long long>(s.p50),
              static_cast<unsigned long long>(s.p90), static_cast<unsigned long long>(s.p99),
              static_cast<unsigned long long>(s.p999), static_cast<unsigned long long>(s.p9999),
              static_cast<unsigned long long>(s.max));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <file> [--limit-mb N]\n", argv[0]);
    return 2;
  }
  std::size_t limit_mb = 0;
  for (int i = 2; i < argc; ++i) {
    if (std::string_view(argv[i]) == "--limit-mb" && i + 1 < argc) {
      limit_mb = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
    } else {
      std::fprintf(stderr, "usage: %s <file> [--limit-mb N]\n", argv[0]);
      return 2;
    }
  }

  try {
    const itchbook::MappedFile file(argv[1]);
    std::size_t size = file.size();
    if (limit_mb != 0 && limit_mb * 1024 * 1024 < size) {
      size = limit_mb * 1024 * 1024;
    }
    auto book = std::make_unique<DepthBook>();  // the histogram is ~130 KB, keep it off the stack
    itchbook::BookHandler<DepthBook> handler{*book};
    const itchbook::ParseResult result = itchbook::parse(file.data(), size, handler);
    const DepthHistogram& h = book->probe();

    std::printf("file %s, %llu messages, %zu bytes replayed\n\n", argv[1],
                static_cast<unsigned long long>(result.messages), size);
    std::printf("d = number of price levels better than the one touched\n\n");
    std::printf("%-26s %12s %7s %7s %7s %5s %5s %5s %6s %7s %6s\n", "operation", "count", "mean",
                "d=0", "d<=3", "p50", "p90", "p99", "p99.9", "p99.99", "max");
    const struct {
      const char* name;
      LevelOp op;
    } rows[] = {{"add, existing level", LevelOp::AddExisting},
                {"add, new level (insert)", LevelOp::AddNew},
                {"reduce, level kept", LevelOp::ReduceKept},
                {"reduce, level removed", LevelOp::ReduceRemoved}};
    for (const auto& row : rows) {
      print_row(row.name, h.summary(row.op), h.count_between(row.op, 0, 1),
                h.count_between(row.op, 0, 4));
    }
    print_row("ALL", h.summary_all(), h.count_between_all(0, 1), h.count_between_all(0, 4));

    const uint64_t total = h.summary_all().count;
    std::printf("\ndistribution of d over all level operations\n");
    const std::size_t edges[] = {0, 1, 2, 3, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096, 1u << 31};
    for (std::size_t b = 0; b + 1 < std::size(edges); ++b) {
      const double share = pct(h.count_between_all(edges[b], edges[b + 1]), total);
      const std::string label =
          edges[b + 1] - edges[b] == 1
              ? std::to_string(edges[b])
              : std::to_string(edges[b]) + "-" +
                    (b + 2 == std::size(edges) ? std::string("")
                                               : std::to_string(edges[b + 1] - 1));
      std::printf("  d %-10s %8.4f%%  %s\n", label.c_str(), share,
                  std::string(static_cast<std::size_t>(share + 0.5), '#').c_str());
    }
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "book_stats: %s\n", e.what());
    return 1;
  }
}
