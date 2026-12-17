#include "cru/base/concurrent/StopToken.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <mutex>
#include <utility>
#include <vector>

namespace cru::concurrent {
namespace details {
class StopTokenState {
 private:
  struct Cleanup {
    int id;
    Function<void()> action;
  };

 public:
  CRU_DEFAULT_CONSTRUCTOR_DESTRUCTOR(StopTokenState)
  CRU_DELETE_COPY(StopTokenState)
  CRU_DELETE_MOVE(StopTokenState)

  [[nodiscard]] bool IsStopRequested() {
    return flag_.test(std::memory_order_acquire);
  }

  bool RequestStop() { return !flag_.test_and_set(std::memory_order_acq_rel); }

  StopTokenCleanupId AddCleanup(Function<void()> cleanup) {
    std::lock_guard lock(cleanup_mutex_);
    auto id = current_cleanup_id_++;
    cleanups_.emplace_back(id, std::move(cleanup));
    return id;
  }

  void RemoveCleanup(StopTokenCleanupId id) {
    std::lock_guard lock(cleanup_mutex_);
    auto it = std::ranges::find_if(
        cleanups_, [id](const Cleanup& cleanup) { return cleanup.id == id; });
    if (it != cleanups_.cend()) {
      cleanups_.erase(it);
    }
  }

  void RunCleanup() {
    while (true) {
      std::vector<Cleanup> cleanups;
      {
        std::lock_guard lock(cleanup_mutex_);
        if (cleanups_.empty()) break;
        std::swap(cleanups, cleanups_);
      }
      for (auto& cleanup : cleanups) {
        cleanup.action();
      }
    }
  }

 private:
  std::atomic_flag flag_{};
  std::mutex cleanup_mutex_;
  StopTokenCleanupId current_cleanup_id_ = 0;
  std::vector<Cleanup> cleanups_;
};
}  // namespace details

StopTokenCleanupRevoker::StopTokenCleanupRevoker(
    const std::shared_ptr<details::StopTokenState>& state,
    details::StopTokenCleanupId id)
    : id_(id), state_(state) {}

void StopTokenCleanupRevoker::operator()() const {
  if (auto state = state_.lock()) {
    state->RemoveCleanup(id_);
  }
}

StopToken::StopToken(const std::shared_ptr<details::StopTokenState>& state)
    : state_(state) {}

[[nodiscard]] bool StopToken::IsStopRequested() {
  CheckValid();
  return state_->IsStopRequested();
}

StopTokenCleanupRevoker StopToken::AddCleanup(Function<void()> cleanup) {
  CheckValid();
  auto id = state_->AddCleanup(std::move(cleanup));
  return StopTokenCleanupRevoker(state_, id);
}

bool StopToken::IsValid() const { return state_ != nullptr; }

void StopToken::CheckValid() const {
  assert(state_ && "StopToken has been moved.");
}

StopTokenSource::StopTokenSource() : state_(new details::StopTokenState()) {}

bool StopTokenSource::IsStopRequested() {
  CheckValid();
  return state_->IsStopRequested();
}

bool StopTokenSource::RequestStop() {
  CheckValid();
  return state_->RequestStop();
}

StopTokenCleanupRevoker StopTokenSource::AddCleanup(Function<void()> cleanup) {
  CheckValid();
  auto id = state_->AddCleanup(std::move(cleanup));
  return StopTokenCleanupRevoker(state_, id);
}

void StopTokenSource::RunCleanup() {
  CheckValid();
  state_->RunCleanup();
}

StopToken StopTokenSource::CreateToken() {
  CheckValid();
  return StopToken(state_);
}

bool StopTokenSource::IsValid() const { return state_ != nullptr; }

void StopTokenSource::CheckValid() const {
  assert(state_ && "StopTokenSource has been moved.");
}
}  // namespace cru::concurrent
