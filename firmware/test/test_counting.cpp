// Host-side unit tests for counting.h (no Arduino needed).
// Build and run:  g++ -std=c++17 -I../shelf_node test_counting.cpp -o t && ./t
#include <cstdio>
#include <cstdlib>
#include "counting.h"

static int failures = 0;
#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);     \
      failures++;                                                     \
    }                                                                 \
  } while (0)

// 1 item = 1000 raw units, empty plate = 50000 raw.
static StableCounter make(int start) {
  StableCounter c;
  c.setCalibration(50000, 1000.0f);
  c.resetTo(start);
  return c;
}
static long rawFor(float items) { return 50000 + (long)(items * 1000.0f); }

// Feed the same reading every 500 ms for `ms` milliseconds.
static CountChange hold(StableCounter& c, long raw, uint32_t& t, uint32_t ms) {
  CountChange last;
  for (uint32_t end = t + ms; t <= end; t += 500) {
    CountChange r = c.feed(raw, t);
    if (r.changed) last = r;
  }
  return last;
}

void test_counts_all_values_0_to_20() {
  for (int n = 0; n <= 20; n++) {
    StableCounter c = make(n == 0 ? 1 : 0);
    uint32_t t = 0;
    CountChange r = hold(c, rawFor(n + 0.1f), t, 7000);
    CHECK(r.changed);
    CHECK(c.count() == n);
  }
}

void test_item_taken_reported_after_6s() {
  StableCounter c = make(5);
  uint32_t t = 0;
  CountChange r = hold(c, rawFor(4), t, 5000);
  CHECK(!r.changed);  // not yet stable for 6 s
  r = hold(c, rawFor(4), t, 2000);
  CHECK(r.changed);
  CHECK(r.oldCount == 5 && r.newCount == 4);
}

void test_restock_is_reported() {
  StableCounter c = make(2);
  uint32_t t = 0;
  CountChange r = hold(c, rawFor(9), t, 7000);
  CHECK(r.changed && r.oldCount == 2 && r.newCount == 9);
}

void test_pick_up_and_put_back_is_ignored() {  // AC-06
  StableCounter c = make(5);
  uint32_t t = 0;
  for (int rep = 0; rep < 10; rep++) {
    CountChange a = hold(c, rawFor(4), t, 4500);  // lifted for < 5 s
    CountChange b = hold(c, rawFor(5), t, 3000);  // put back
    CHECK(!a.changed && !b.changed);
  }
  CHECK(c.count() == 5);
}

void test_noise_within_residual_is_ok() {
  StableCounter c = make(3);
  uint32_t t = 0;
  CountChange r = hold(c, rawFor(3.2f), t, 8000);
  CHECK(!r.changed);
  CHECK(c.verified());
}

void test_foreign_object_marks_unverified() {  // AC-15 groundwork
  StableCounter c = make(3);
  uint32_t t = 0;
  CountChange r = hold(c, rawFor(3.5f), t, 7000);  // half an item extra
  CHECK(!r.changed);
  CHECK(!c.verified());
  CHECK(c.count() == 3);  // last good count kept
  hold(c, rawFor(3), t, 1000);
  CHECK(c.verified());
}

void test_more_than_max_items_is_not_accepted() {
  StableCounter c = make(20);
  uint32_t t = 0;
  CountChange r = hold(c, rawFor(25), t, 8000);
  CHECK(!r.changed);
  CHECK(c.count() == 20);
}

void test_uncalibrated_never_reports() {
  StableCounter c;
  uint32_t t = 0;
  CountChange r = hold(c, 123456, t, 8000);
  CHECK(!r.changed);
}

int main() {
  test_counts_all_values_0_to_20();
  test_item_taken_reported_after_6s();
  test_restock_is_reported();
  test_pick_up_and_put_back_is_ignored();
  test_noise_within_residual_is_ok();
  test_foreign_object_marks_unverified();
  test_more_than_max_items_is_not_accepted();
  test_uncalibrated_never_reports();
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("All counting tests passed\n");
  return EXIT_SUCCESS;
}
