#pragma once
#include <chrono>
#include <cstdint>
#include <functional>

class timer {
public:
  using callback_t = std::function<void()>;

private:
  static inline uint32_t last_id = 0;

  callback_t callback;
  std::chrono::milliseconds interval;
  bool repeat;
  uint32_t id = ++last_id;
  std::chrono::steady_clock::time_point deadline;

public:
  timer(callback_t &&callback, const uint32_t interval_ms, const bool repeat) :
    callback(std::move(callback)), interval(interval_ms), repeat(repeat) {
    reset();
  }

  [[nodiscard]] uint32_t get_id() const { return id; }

  void run() const { callback(); }

  [[nodiscard]] bool is_expired() const { return std::chrono::steady_clock::now() >= deadline; }

  [[nodiscard]] bool should_repeat() const { return repeat; }

  void reset() { deadline = std::chrono::steady_clock::now() + interval; }

  /** Comparator for a heap that has the next timer at the front */
  static bool compare_deadlines_reverse(const timer &lhs, const timer &rhs) { return lhs.deadline > rhs.deadline; }
};
