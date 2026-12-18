#include "cru/base/concurrent/Thread.h"

#include <cassert>
#include <utility>

namespace cru::concurrent {
StoppableThread& StoppableThread::operator=(StoppableThread&& other) noexcept {
  if (this != &other) {
    // Release the thread currently owned by *this first, like std::jthread's
    // move assignment. This also guarantees thread_ is no longer joinable
    // before letting std::thread's move assignment overwrite it (which would
    // otherwise call std::terminate()), and the old stop_token_source_ outlives
    // the old thread's cleanup callbacks.
    if (auto_stop_ && stop_token_source_.IsValid()) RequestStop();
    if (auto_join_ && joinable()) join();

    thread_ = std::move(other.thread_);
    stop_token_source_ = std::move(other.stop_token_source_);
    started_ = other.started_;
    auto_stop_ = other.auto_stop_;
    auto_join_ = other.auto_join_;
  }
  return *this;
}

StoppableThread::~StoppableThread() {
  if (auto_stop_ && stop_token_source_.IsValid()) RequestStop();
  if (auto_join_ && joinable()) join();
}

[[nodiscard]] bool StoppableThread::IsStopRequested() {
  CheckValid();
  return stop_token_source_.IsStopRequested();
}

void StoppableThread::RequestStop() {
  CheckValid();
  stop_token_source_.RequestStop();
}

void StoppableThread::AddCleanup(Function<void()> cleanup) {
  CheckValid();
  stop_token_source_.AddCleanup(std::move(cleanup));
}

StopToken StoppableThread::GetStopToken() {
  CheckValid();
  return stop_token_source_.CreateToken();
}

void StoppableThread::join() { thread_.join(); }

bool StoppableThread::joinable() const { return thread_.joinable(); }

bool StoppableThread::IsAutoStop() const { return auto_stop_; }

void StoppableThread::SetAutoStop(bool auto_stop) { auto_stop_ = auto_stop; }

bool StoppableThread::IsAutoJoin() const { return auto_join_; }

void StoppableThread::SetAutoJoin(bool auto_join) { auto_join_ = auto_join; }

void StoppableThread::CheckValid() const {
  assert(stop_token_source_.IsValid() && "StoppableThread has been moved.");
}
}  // namespace cru::concurrent
