#include <gtest/gtest.h>

#include <cstdlib>

#include "itchbook/baseline_book.hpp"
#include "itchbook/fast_book.hpp"
#include "itchbook/parser.hpp"

// Differential test: replay the same file through BaselineBook and FastBook and
// compare best bid/ask + top 5 levels for every symbol every N messages and at
// end of day. Set ITCHBOOK_SAMPLE to an ITCH 5.0 file to enable.
TEST(Differential, BaselineMatchesFast) {
  const char* path = std::getenv("ITCHBOOK_SAMPLE");
  if (path == nullptr) GTEST_SKIP() << "ITCHBOOK_SAMPLE not set";
  GTEST_SKIP() << "not implemented yet (stage 4)";
}
