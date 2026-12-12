// replay: full-day ITCH 5.0 replay through a chosen book and pipeline mode.
//
//   replay <file> [--mode inline|threaded] [--book count|baseline|fast]
//                 [--limit-mb N] [--populate] [--cpus A,B]
//
// inline:   one thread parses and updates the book directly (the reference point for what the
//           queue costs; measured slower than threaded for FastBook, see PERF_LOG.md §4).
// threaded: the parser thread pushes events through an SPSC queue to a book thread.
// --book count only parses and tallies events (no book).
// --limit-mb N replays only the first N MiB (the cut message is reported as truncated).
// --populate pre-faults the whole mapping, which needs the file to fit in RAM.
// --cpus A,B pins the parser (or the only) thread to CPU A and the book thread to CPU B.
//
// Built with ITCHBOOK_LATENCY=1 (preset release-latency), every book update is timed with the
// TSC and a latency table is printed. The timing costs throughput, so that build is for latency
// numbers only; throughput numbers come from the plain release build.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <immintrin.h>
#include <memory>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <string_view>
#include <thread>

#include "itchbook/baseline_book.hpp"
#include "itchbook/book_common.hpp"
#include "itchbook/event.hpp"
#include "itchbook/fast_book.hpp"
#include "itchbook/histogram.hpp"
#include "itchbook/mapped_file.hpp"
#include "itchbook/parser.hpp"
#include "itchbook/spsc_queue.hpp"

namespace {

using itchbook::Event;
using itchbook::EventType;

#ifndef ITCHBOOK_LATENCY
#define ITCHBOOK_LATENCY 0
#endif
constexpr bool kTimed = ITCHBOOK_LATENCY != 0;

constexpr std::size_t kEventTypes = 7;  // number of EventType values

// One histogram per event type; allocated before the replay starts (~3.5 MB), never during it.
struct LatencyRecorder {
  itchbook::LatencyHistogram by_type[kEventTypes];
};

// The one place a book is updated. In the latency build it is bracketed by TSC reads.
template <typename Book>
inline void apply_event(Book& book, const Event& e, LatencyRecorder* latency) {
  if constexpr (kTimed) {
    const uint64_t t0 = itchbook::tsc_start();
    book.apply(e);
    const uint64_t t1 = itchbook::tsc_stop();
    latency->by_type[static_cast<std::size_t>(e.type)].record(t1 - t0);
  } else {
    (void)latency;
    book.apply(e);
  }
}

// Inline mode: the parser calls straight into the book.
template <typename Book>
struct InlineHandler {
  Book& book;
  LatencyRecorder* latency;

  void on_event(const Event& e) { apply_event(book, e, latency); }
  void on_stock(uint16_t locate, const uint8_t*) {
    Event e{};
    e.type = EventType::Symbol;
    e.locate = locate;
    book.apply(e);  // setup, not a book update: not timed
  }
};

void usage(const char* argv0) {
  std::fprintf(stderr,
               "usage: %s <file> [--mode inline|threaded] [--book count|baseline|fast]\n"
               "          [--limit-mb N] [--populate] [--cpus A,B]\n",
               argv0);
}

const char* status_name(itchbook::ParseStatus s) {
  switch (s) {
    case itchbook::ParseStatus::Ok:
      return "ok";
    case itchbook::ParseStatus::Truncated:
      return "truncated";
    case itchbook::ParseStatus::Malformed:
      return "malformed";
  }
  return "?";
}

unsigned long long ull(uint64_t v) {
  return static_cast<unsigned long long>(v);
}

// Pins the calling thread to one CPU. Returns false if the CPU does not exist or is not allowed.
bool pin_to_cpu(int cpu) {
  if (cpu < 0) {
    return true;
  }
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(static_cast<std::size_t>(cpu), &set);
  return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
}

struct Options {
  std::size_t limit_mb = 0;
  bool populate = false;
  int cpu_parser = -1;
  int cpu_book = -1;
};

// Tallies what the parser delivers. Used to check the parser against the file.
struct CountingHandler {
  uint64_t by_type[7] = {};  // indexed by EventType
  uint64_t stocks = 0;

  void on_event(const Event& e) { ++by_type[static_cast<std::size_t>(e.type)]; }
  void on_stock(uint16_t, const uint8_t*) { ++stocks; }
};

// Threaded mode: the parser thread's handler. It never touches the book; it only pushes.
constexpr std::size_t kQueueCapacity = std::size_t{1} << 16;
using EventQueue = itchbook::SpscQueue<Event, kQueueCapacity>;

struct QueueHandler {
  EventQueue& queue;

  void push(const Event& e) {
    while (!queue.try_push(e)) {
      _mm_pause();  // backpressure: a full ring stalls the parser, events are never dropped
    }
  }
  void on_event(const Event& e) { push(e); }
  void on_stock(uint16_t locate, const uint8_t*) {
    Event e{};
    e.type = EventType::Symbol;
    e.locate = locate;
    push(e);
  }
};

void print_extra(const itchbook::BaselineBook&) {}
void print_extra(const itchbook::FastBook& book) {
  std::printf("allocation events after start: table_rehashes=%zu level_growths=%zu\n",
              book.table_rehashes(), book.level_growths());
}

void print_latency(const LatencyRecorder& latency) {
  const double ghz = itchbook::calibrate_tsc_ghz_median();
  const itchbook::LatencyHistogram overhead = itchbook::measure_tsc_overhead();
  auto ns = [ghz](uint64_t cycles) { return static_cast<double>(cycles) / ghz; };

  std::printf(
      "\nbook update latency (TSC %.3f GHz; timing overhead itself: p50 %llu cycles = "
      "%.1f ns, included below)\n",
      ghz, ull(overhead.quantile(0.5)), ns(overhead.quantile(0.5)));
  std::printf("%-9s %12s %9s %9s %9s %9s %9s %9s %10s\n", "event", "count", "mean ns", "p50", "p90",
              "p99", "p99.9", "p99.99", "max");
  auto row = [&](const char* name, const itchbook::LatencyHistogram& h) {
    if (h.count() == 0) {
      return;
    }
    // A quantile equal to kExactLimit lies in the overflow bucket: printed with a ">=".
    auto q = [&](double p) {
      const uint64_t c = h.quantile(p);
      const bool overflow = c >= itchbook::LatencyHistogram::kExactLimit;
      return (overflow ? ">=" : "") + std::to_string(static_cast<long long>(ns(c) + 0.5));
    };
    std::printf("%-9s %12llu %9.1f %9s %9s %9s %9s %9s %10.0f\n", name, ull(h.count()),
                h.mean() / ghz, q(0.5).c_str(), q(0.9).c_str(), q(0.99).c_str(), q(0.999).c_str(),
                q(0.9999).c_str(), ns(h.max()));
  };
  const char* names[kEventTypes] = {"invalid", "add",     "execute", "cancel",
                                    "delete",  "replace", "symbol"};
  itchbook::LatencyHistogram all;
  for (std::size_t t = 0; t < kEventTypes; ++t) {
    row(names[t], latency.by_type[t]);
    all.merge(latency.by_type[t]);
  }
  row("ALL", all);
}

template <typename Book>
int report(const Book& book, const itchbook::ParseResult& result, std::size_t size, double secs,
           bool partial_ok) {
  const itchbook::BookStats& s = book.stats();
  std::printf("status     %s, stopped at byte %zu of %zu\n", status_name(result.status),
              result.bytes_consumed, size);
  std::printf("messages   %llu\n", ull(result.messages));
  std::printf("open orders at end  %zu\n", book.order_count());
  std::printf(
      "anomalies  unknown_ref=%llu over_reduce=%llu duplicate_ref=%llu bad_add=%llu "
      "invalid=%llu\n",
      ull(s.unknown_ref), ull(s.over_reduce), ull(s.duplicate_ref), ull(s.bad_add),
      ull(s.invalid_event));
  print_extra(book);
  std::printf("invariants %s\n", book.check_invariants() ? "ok" : "VIOLATED");
  std::printf("time       %.3f s  (%.1f M msgs/s)%s\n", secs,
              secs > 0 ? static_cast<double>(result.messages) / secs / 1e6 : 0.0,
              kTimed ? "  [latency build: throughput includes timing cost]" : "");
  return result.status == itchbook::ParseStatus::Ok || partial_ok ? 0 : 1;
}

template <typename Book>
int run_inline(const itchbook::MappedFile& file, std::size_t size, const Options& opt) {
  if (!pin_to_cpu(opt.cpu_parser)) {
    std::fprintf(stderr, "replay: cannot pin to cpu %d\n", opt.cpu_parser);
    return 1;
  }
  Book book;
  auto latency = kTimed ? std::make_unique<LatencyRecorder>() : nullptr;
  InlineHandler<Book> handler{book, latency.get()};
  const auto t0 = std::chrono::steady_clock::now();
  const itchbook::ParseResult result = itchbook::parse(file.data(), size, handler);
  const auto t1 = std::chrono::steady_clock::now();
  const int rc =
      report(book, result, size, std::chrono::duration<double>(t1 - t0).count(), opt.limit_mb != 0);
  if (latency) {
    print_latency(*latency);
  }
  return rc;
}

template <typename Book>
int run_threaded(const itchbook::MappedFile& file, std::size_t size, const Options& opt) {
  Book book;
  auto latency = kTimed ? std::make_unique<LatencyRecorder>() : nullptr;
  EventQueue queue;
  std::atomic<bool> parser_done{false};
  std::atomic<bool> pin_failed{false};

  // The book thread owns the book. It drains the queue in batches until the parser is done and
  // everything pushed before that has been applied.
  std::thread book_thread([&] {
    if (!pin_to_cpu(opt.cpu_book)) {
      pin_failed = true;
    }
    constexpr std::size_t kBatch = 64;
    Event batch[kBatch];
    for (;;) {
      std::size_t n = queue.try_pop_n(batch, kBatch);
      if (n == 0) {
        if (!parser_done.load(std::memory_order_acquire)) {
          _mm_pause();
          continue;
        }
        n = queue.try_pop_n(batch, kBatch);  // all pushes before parser_done are visible now
        if (n == 0) {
          break;
        }
      }
      for (std::size_t i = 0; i < n; ++i) {
        if (batch[i].type == EventType::Symbol) {
          book.apply(batch[i]);  // setup, not a book update: not timed
        } else {
          apply_event(book, batch[i], latency.get());
        }
      }
    }
  });

  if (!pin_to_cpu(opt.cpu_parser)) {
    pin_failed = true;
  }
  QueueHandler handler{queue};
  const auto t0 = std::chrono::steady_clock::now();
  const itchbook::ParseResult result = itchbook::parse(file.data(), size, handler);
  parser_done.store(true, std::memory_order_release);
  book_thread.join();
  const auto t1 = std::chrono::steady_clock::now();

  if (pin_failed) {
    std::fprintf(stderr, "replay: warning: could not pin a thread (cpus %d,%d)\n", opt.cpu_parser,
                 opt.cpu_book);
  }
  const int rc =
      report(book, result, size, std::chrono::duration<double>(t1 - t0).count(), opt.limit_mb != 0);
  if (latency) {
    print_latency(*latency);
  }
  return rc;
}

int run_count(const itchbook::MappedFile& file, std::size_t size, const Options& opt) {
  CountingHandler handler;
  pin_to_cpu(opt.cpu_parser);
  const auto t0 = std::chrono::steady_clock::now();
  const itchbook::ParseResult result = itchbook::parse(file.data(), size, handler);
  const auto t1 = std::chrono::steady_clock::now();

  const double secs = std::chrono::duration<double>(t1 - t0).count();
  std::printf("status     %s, stopped at byte %zu of %zu\n", status_name(result.status),
              result.bytes_consumed, size);
  std::printf("messages   %llu\n", ull(result.messages));
  std::printf("  stocks   %llu\n", ull(handler.stocks));
  const char* names[] = {"invalid", "add", "execute", "cancel", "delete", "replace"};
  for (std::size_t t = 1; t < 6; ++t) {
    std::printf("  %-8s %llu\n", names[t], ull(handler.by_type[t]));
  }
  std::printf("time       %.3f s  (%.1f M msgs/s)\n", secs,
              secs > 0 ? static_cast<double>(result.messages) / secs / 1e6 : 0.0);
  return result.status == itchbook::ParseStatus::Ok || opt.limit_mb != 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage(argv[0]);
    return 2;
  }
  const char* path = argv[1];
  std::string_view mode = "inline";
  std::string_view book = "count";
  Options opt;

  for (int i = 2; i < argc; ++i) {
    std::string_view arg = argv[i];
    if (arg == "--mode" && i + 1 < argc) {
      mode = argv[++i];
    } else if (arg == "--book" && i + 1 < argc) {
      book = argv[++i];
    } else if (arg == "--limit-mb" && i + 1 < argc) {
      opt.limit_mb = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
    } else if (arg == "--populate") {
      opt.populate = true;
    } else if (arg == "--cpus" && i + 1 < argc) {
      if (std::sscanf(argv[++i], "%d,%d", &opt.cpu_parser, &opt.cpu_book) < 1) {
        usage(argv[0]);
        return 2;
      }
    } else {
      usage(argv[0]);
      return 2;
    }
  }
  if ((mode != "inline" && mode != "threaded") ||
      (book != "count" && book != "baseline" && book != "fast")) {
    usage(argv[0]);
    return 2;
  }
  if (book == "count" && mode == "threaded") {
    std::fprintf(stderr, "replay: --book count only supports --mode inline\n");
    return 2;
  }

  try {
    const itchbook::MappedFile file(path, opt.populate);
    std::size_t size = file.size();
    if (opt.limit_mb != 0 && opt.limit_mb * 1024 * 1024 < size) {
      size = opt.limit_mb * 1024 * 1024;
    }
    std::printf("file       %s (%zu bytes)\nbook       %.*s, mode %.*s\n", path, file.size(),
                static_cast<int>(book.size()), book.data(), static_cast<int>(mode.size()),
                mode.data());

    if (book == "count") {
      return run_count(file, size, opt);
    }
    if (book == "baseline") {
      return mode == "inline" ? run_inline<itchbook::BaselineBook>(file, size, opt)
                              : run_threaded<itchbook::BaselineBook>(file, size, opt);
    }
    return mode == "inline" ? run_inline<itchbook::FastBook>(file, size, opt)
                            : run_threaded<itchbook::FastBook>(file, size, opt);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "replay: %s\n", e.what());
    return 1;
  }
}
