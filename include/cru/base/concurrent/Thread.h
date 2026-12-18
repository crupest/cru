#pragma once

#include "../Base.h"
#include "../Function.h"
#include "../Guard.h"
#include "StopToken.h"

#include <concepts>
#include <functional>
#include <thread>
#include <type_traits>
#include <utility>

namespace cru::concurrent {
class CRU_BASE_API StoppableThread {
 private:
  enum class StopTokenPassing {
    kInvalid,
    kNone,
    kLvalueRef,
    kRvalueRef,
  };

  template <typename F, typename... Args>
  static consteval StopTokenPassing DetectStopTokenPassing() {
    if constexpr (std::invocable<std::decay_t<F>, StopToken&&,
                                 std::decay_t<Args>...>)
      return StopTokenPassing::kRvalueRef;
    else if constexpr (std::invocable<std::decay_t<F>, StopToken&,
                                      std::decay_t<Args>...>)
      return StopTokenPassing::kLvalueRef;
    else if constexpr (std::invocable<std::decay_t<F>, std::decay_t<Args>...>)
      return StopTokenPassing::kNone;
    else
      return StopTokenPassing::kInvalid;
  }

  template <typename F, typename... Args>
  static inline constexpr bool IsValidThreadArgs =
      !std::same_as<std::remove_cvref_t<F>, StoppableThread> &&
      std::constructible_from<std::decay_t<F>, F> &&
      (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
      DetectStopTokenPassing<F, Args...>() != StopTokenPassing::kInvalid;

 public:
  StoppableThread() noexcept = default;

  template <typename F, typename... Args>
    requires(IsValidThreadArgs<F, Args...>)
  explicit StoppableThread(F&& f, Args&&... args)
      : stop_token_source_(),
        started_(true),
        thread_(CreateThread(std::forward<F>(f), std::forward<Args>(args)...)) {
  }

  CRU_DELETE_COPY(StoppableThread)

  StoppableThread(StoppableThread&&) noexcept = default;
  StoppableThread& operator=(StoppableThread&& other) noexcept;

  ~StoppableThread();

  /**
   * Not thread-safe.
   */
  template <typename F, typename... Args>
    requires(IsValidThreadArgs<F, Args...>)
  void Start(F&& f, Args&&... args) {
    CheckValid();
    if (started_) throw Exception("Thread already started. Can't start again.");
    thread_ = CreateThread(std::forward<F>(f), std::forward<Args>(args)...);
    started_ = true;
  }

  [[nodiscard]] bool IsStopRequested();
  void RequestStop();
  void AddCleanup(Function<void()> cleanup);
  StopToken GetStopToken();

  void join();
  bool joinable() const;
  bool IsAutoStop() const;
  void SetAutoStop(bool auto_stop);
  bool IsAutoJoin() const;
  void SetAutoJoin(bool auto_join);

 private:
  void CheckValid() const;

  template <typename F, typename... Args>
  CRU_ALWAYS_INLINE std::thread CreateThread(F&& f, Args&&... args) {
    return std::thread(
        [stop_source = stop_token_source_](
            std::decay_t<F>&& f, std::decay_t<Args>&&... args) mutable {
          Guard run_cleanup([&stop_source] { stop_source.RunCleanup(); });
          auto stop_token = stop_source.CreateToken();
          constexpr auto passing = DetectStopTokenPassing<F, Args...>();
          if constexpr (passing == StopTokenPassing::kRvalueRef) {
            std::invoke(std::move(f), std::move(stop_token),
                        std::move(args)...);
          } else if constexpr (passing == StopTokenPassing::kLvalueRef) {
            std::invoke(std::move(f), stop_token, std::move(args)...);
          } else {
            std::invoke(std::move(f), std::move(args)...);
          }
        },
        std::forward<F>(f), std::forward<Args>(args)...);
  }

 private:
  bool auto_stop_ = true;
  bool auto_join_ = true;
  StopTokenSource stop_token_source_;
  bool started_ = false;
  std::thread thread_;
};
}  // namespace cru::concurrent
