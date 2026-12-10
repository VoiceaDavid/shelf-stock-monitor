// counting.h - turns raw load-cell readings into a stable item count.
//
// Pure C++ (no Arduino headers) so the same logic is unit-tested on a PC
// (see firmware/test/test_counting.cpp) and runs unchanged on the ESP32.
//
// Rules (from the technical offer, section 4):
//   * count = (raw - emptyRaw) / rawPerItem, rounded to the nearest item
//   * a new count is accepted only after it has been stable for STABLE_MS
//     (6 s), so picking an item up and putting it back within 5 s is ignored
//     (AC-06)
//   * if the weight is not close to a whole number of items (residual too
//     big, e.g. a foreign object on the plate) the position is "unverified"
//     and no count change is reported
#pragma once
#include <stdint.h>
#include <math.h>

struct CountingConfig {
  uint32_t stableMs = 6000;      // how long a new count must hold
  float maxResidual = 0.30f;     // max distance from a whole item (0..0.5)
  int maxItems = 20;             // FR-01: up to 20 items per position
};

struct CountChange {
  bool changed = false;          // true when a new stable count was accepted
  int oldCount = 0;
  int newCount = 0;
};

class StableCounter {
 public:
  explicit StableCounter(CountingConfig cfg = CountingConfig()) : cfg_(cfg) {}

  // Calibration values. rawPerItem must be > 0 for counting to work.
  void setCalibration(long emptyRaw, float rawPerItem) {
    emptyRaw_ = emptyRaw;
    rawPerItem_ = rawPerItem;
  }
  long emptyRaw() const { return emptyRaw_; }
  float rawPerItem() const { return rawPerItem_; }
  bool isCalibrated() const { return rawPerItem_ > 0.0f; }

  // Force the accepted count (used after tare / calibration).
  void resetTo(int count) {
    stable_ = count;
    candidate_ = count;
    candidateSince_ = 0;
    hasCandidate_ = false;
    verified_ = true;
  }

  int count() const { return stable_; }
  bool verified() const { return verified_; }

  // Converts one raw reading to (rounded count, residual).
  void estimate(long raw, int& count, float& residual) const {
    float items = (float)(raw - emptyRaw_) / rawPerItem_;
    int rounded = (int)lroundf(items);
    residual = fabsf(items - (float)rounded);
    count = rounded;
  }

  // Feed one (averaged) reading. nowMs is a monotonic millisecond clock.
  CountChange feed(long raw, uint32_t nowMs) {
    CountChange out;
    if (!isCalibrated()) return out;

    int c;
    float residual;
    estimate(raw, c, residual);
    bool plausible = residual <= cfg_.maxResidual && c >= 0 && c <= cfg_.maxItems;

    if (!plausible) {
      // Track how long the reading has been implausible; mark unverified
      // only if it stays that way (a hand on the plate is not an error).
      if (!badSinceSet_) { badSince_ = nowMs; badSinceSet_ = true; }
      if (nowMs - badSince_ >= cfg_.stableMs) verified_ = false;
      hasCandidate_ = false;
      return out;
    }
    badSinceSet_ = false;

    if (c == stable_) {
      // Back to the accepted value: forget any pending change (pick-up and
      // put-back) and trust the position again.
      hasCandidate_ = false;
      verified_ = true;
      return out;
    }

    if (!hasCandidate_ || c != candidate_) {
      candidate_ = c;
      candidateSince_ = nowMs;
      hasCandidate_ = true;
      return out;
    }

    if (nowMs - candidateSince_ >= cfg_.stableMs) {
      out.changed = true;
      out.oldCount = stable_;
      out.newCount = c;
      stable_ = c;
      hasCandidate_ = false;
      verified_ = true;
    }
    return out;
  }

 private:
  CountingConfig cfg_;
  long emptyRaw_ = 0;
  float rawPerItem_ = 0.0f;
  int stable_ = 0;
  int candidate_ = 0;
  bool hasCandidate_ = false;
  uint32_t candidateSince_ = 0;
  bool verified_ = true;
  bool badSinceSet_ = false;
  uint32_t badSince_ = 0;
};
