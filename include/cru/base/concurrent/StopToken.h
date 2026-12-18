#pragma once

#include "../Base.h"
#include "../Function.h"

#include <memory>

namespace cru::concurrent {
namespace details {
using StopTokenCleanupId = int;
class StopTokenState;
}  // namespace details

class StopToken;
class StopTokenSource;

class CRU_BASE_API StopTokenCleanupRevoker {
  friend StopToken;
  friend StopTokenSource;

 private:
  StopTokenCleanupRevoker(const std::shared_ptr<details::StopTokenState>& state,
                          details::StopTokenCleanupId id);

 public:
  CRU_DELETE_COPY(StopTokenCleanupRevoker)
  CRU_DEFAULT_MOVE(StopTokenCleanupRevoker)

  void operator()() const;

 private:
  details::StopTokenCleanupId id_;
  std::weak_ptr<details::StopTokenState> state_;
};

/**
 * Moved StopToken should never be used.
 */
class CRU_BASE_API StopToken {
  friend StopTokenSource;

 private:
  StopToken(const std::shared_ptr<details::StopTokenState>& state);

 public:
  [[nodiscard]] bool IsStopRequested();

  /**
   * @see StopTokenSource::AddCleanup
   */
  StopTokenCleanupRevoker AddCleanup(Function<void()> cleanup);

  bool IsValid() const;

 private:
  void CheckValid() const;

 private:
  std::shared_ptr<details::StopTokenState> state_;
};

/**
 * Moved StopTokenSource should never be used.
 *
 * Cleanup logic is different from std::stop_source:
 * StopTokenSource::RequestStop will not run cleanup callbacks, and you must
 * call StopTokenSource::RunCleanup manually to run them.
 */
class CRU_BASE_API StopTokenSource {
 public:
  StopTokenSource();

  [[nodiscard]] bool IsStopRequested();
  bool RequestStop();

  /**
   * Add new cleanup callback during cleanup is allowed.
   * StopTokenSource::RunCleanup will continue running cleanup callbacks until
   * cleanup callbacks are cleared.
   *
   * However, whether cleanup callbacks added by other threads during cleanup
   * will be called is not guaranteed and relies on locking.
   */
  StopTokenCleanupRevoker AddCleanup(Function<void()> cleanup);
  void RunCleanup();

  StopToken CreateToken();

  bool IsValid() const;

 private:
  void CheckValid() const;

 private:
  std::shared_ptr<details::StopTokenState> state_;
};
}  // namespace cru::concurrent
