#pragma once

#include <mutex>
#include <string>
#include <utility>

namespace sl {

class DecoderBudget {
 public:
  explicit DecoderBudget(int maximum) : maximum_(maximum > 0 ? maximum : 1) {}

  bool acquire(int& active, int& maximum) {
    std::lock_guard<std::mutex> lock(mu_);
    maximum = maximum_;
    if (active_ >= maximum_) {
      active = active_;
      return false;
    }
    active = ++active_;
    return true;
  }

  void release() {
    std::lock_guard<std::mutex> lock(mu_);
    if (active_ > 0) --active_;
  }

  std::pair<int, int> counts() const {
    std::lock_guard<std::mutex> lock(mu_);
    return {active_, maximum_};
  }

 private:
  const int maximum_;
  mutable std::mutex mu_;
  int active_ = 0;
};

class DecoderSlot {
 public:
  DecoderSlot() = default;
  DecoderSlot(const DecoderSlot&) = delete;
  DecoderSlot& operator=(const DecoderSlot&) = delete;
  ~DecoderSlot() { release(); }

  bool acquire(DecoderBudget& budget, int& active, int& maximum) {
    if (budget_) return true;
    if (!budget.acquire(active, maximum)) return false;
    budget_ = &budget;
    return true;
  }

  void release() {
    if (budget_) {
      budget_->release();
      budget_ = nullptr;
    }
  }

 private:
  DecoderBudget* budget_ = nullptr;
};

inline std::string decoder_limit_message(int active, int maximum) {
  return "display limit: decoders " + std::to_string(active) + "/" +
         std::to_string(maximum) + ", using screencap";
}

}  // namespace sl
