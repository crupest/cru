#pragma once
#include "Base.h"
#include "Function.h"
#include "Guard.h"
#include "SelfResolvable.h"

#include <algorithm>
#include <cassert>
#include <concepts>
#include <type_traits>
#include <utility>
#include <vector>

namespace cru {
class EventHandlerRevoker;

class EventBase : public Object, public SelfResolvable<EventBase> {
  friend EventHandlerRevoker;

 protected:
  EventBase() = default;
  using EventHandlerToken = int;

  /**
   * Remove the handler with the given token. If the token corresponds to no
   * handler (which might have be revoked before), then nothing will be done.
   */
  virtual void RemoveHandler(EventHandlerToken token) = 0;

  inline EventHandlerRevoker CreateRevoker(EventHandlerToken token);
};

class EventHandlerRevoker {
  friend EventBase;

 private:
  EventHandlerRevoker(ObjectResolver<EventBase>&& resolver,
                      EventBase::EventHandlerToken token)
      : resolver_(std::move(resolver)), token_(token) {}

 public:
  /**
   * Revoke the registered handler. If the event has already been destroyed or
   * the handler is already revoked, nothing will be done.
   */
  void operator()() const {
    if (const auto event = resolver_.Resolve()) {
      event->RemoveHandler(token_);
    }
  }

 private:
  ObjectResolver<EventBase> resolver_;
  EventBase::EventHandlerToken token_;
};

inline EventHandlerRevoker EventBase::CreateRevoker(EventHandlerToken token) {
  return EventHandlerRevoker(CreateResolver(), token);
}

struct IBaseEvent : public virtual Interface {
  using SpyOnlyHandler = Function<void()>;
  virtual EventHandlerRevoker AddSpyOnlyHandler(SpyOnlyHandler handler) = 0;
};

/**
 * @brief Add-handler-only interface of Event.
 *
 * IEvent only allow to add handler but not to raise the event. You may
 * want to create an Event object and expose IEvent only so users won't
 * be able to emit the event.
 */
template <typename... Args>
struct IEvent : virtual IBaseEvent {
  using Handler = Function<void(Args...)>;
  virtual EventHandlerRevoker AddHandler(Handler handler) = 0;
};

/**
 * @brief Single-threaded Event.
 *
 * Can't be used across threads. Can't be destroyed during event raising.
 *
 * Handles handler revoking during event raising correctly.
 *
 * @section event_arguments Event arguments
 *
 * Event is multicast, so each argument is passed to every handler. R-value
 * reference arguments are not allowed because multiple handlers can't share
 * the same moved value. Non-reference arguments must be implicitly copy
 * constructible, and each handler receives an independent copy.
 *
 * As a contract for event argument types:
 * - Read-only large objects should be passed as `const T&`.
 * - Objects that handlers are supposed to modify should be passed as `T&`.
 * - Small cheap-to-copy objects such as `int`, enums or pointers should be
 *   passed by value (`T`). The event copies the value for each handler, so
 *   handlers can't observe mutations made by other handlers.
 */
template <typename... Args>
  requires((... && (std::is_lvalue_reference_v<Args> ||
                    std::convertible_to<const Args&, Args>)))
class Event : public EventBase, public IEvent<Args...> {
  using typename IBaseEvent::SpyOnlyHandler;
  using typename IEvent<Args...>::Handler;

 private:
  struct HandlerData {
    HandlerData(EventHandlerToken token, Handler handler)
        : token(token), handler(std::move(handler)), pending_removal(false) {}
    EventHandlerToken token;
    Handler handler;
    bool pending_removal;
  };

 public:
  Event()
      : handler_data_list_(), current_token_(0), recursive_raise_count_(0) {}

  ~Event() override {
    if (recursive_raise_count_ > 0) {
      // You can't destroy the event during raising. So just terminate the
      // process to avoid undefined behavior.
      std::terminate();
    }
  }

  EventHandlerRevoker AddSpyOnlyHandler(SpyOnlyHandler handler) override {
    return AddHandler([handler = std::move(handler)](Args&&...) { handler(); });
  }

  EventHandlerRevoker AddHandler(Handler handler) override {
    const auto token = current_token_++;
    this->handler_data_list_.emplace_back(token, std::move(handler));
    return CreateRevoker(token);
  }

  void Raise(Args... args) {
    ++recursive_raise_count_;
    for (const auto& data : handler_data_list_) {
      if (!data.pending_removal) {
        // We must not forward here, which would move the value instead of
        // copying it for each handler.
        data.handler(args...);
      }
    }
    --recursive_raise_count_;
    if (recursive_raise_count_ == 0) {
      std::erase_if(handler_data_list_, [](const HandlerData& data) {
        return data.pending_removal;
      });
    }
  }

 protected:
  void RemoveHandler(EventHandlerToken token) override {
    const auto find_result = std::find_if(
        this->handler_data_list_.begin(), this->handler_data_list_.end(),
        [token](const HandlerData& data) { return data.token == token; });
    if (find_result != this->handler_data_list_.end()) {
      if (recursive_raise_count_ > 0) {
        find_result->pending_removal = true;
      } else {
        this->handler_data_list_.erase(find_result);
      }
    }
  }

 private:
  std::vector<HandlerData> handler_data_list_;
  EventHandlerToken current_token_ = 0;
  int recursive_raise_count_ = 0;
};

#define CRU_DEFINE_EVENT(name, ...)       \
 private:                                 \
  ::cru::Event<__VA_ARGS__> name##Event_; \
                                          \
 public:                                  \
  ::cru::IEvent<__VA_ARGS__>* name##Event() { return &name##Event_; }

#define CRU_DEFINE_EVENT_OVERRIDE(name, ...) \
 private:                                    \
  ::cru::Event<__VA_ARGS__> name##Event_;    \
                                             \
 public:                                     \
  ::cru::IEvent<__VA_ARGS__>* name##Event() override { return &name##Event_; }

namespace details {
struct EventHandlerRevokerCaller {
  void operator()(const EventHandlerRevoker& revoker) { revoker(); }
};
}  // namespace details

using EventHandlerRevokerGuard =
    AutoDestruct<EventHandlerRevoker, details::EventHandlerRevokerCaller>;

class EventHandlerRevokerListGuard {
 public:
  void Add(EventHandlerRevoker&& revoker) {
    event_revoker_guard_list_.push_back(
        EventHandlerRevokerGuard(std::move(revoker)));
  }

  EventHandlerRevokerListGuard& operator+=(EventHandlerRevoker&& revoker) {
    this->Add(std::move(revoker));
    return *this;
  }

  void Clear() { event_revoker_guard_list_.clear(); }

  bool IsEmpty() const { return event_revoker_guard_list_.empty(); }

 private:
  std::vector<EventHandlerRevokerGuard> event_revoker_guard_list_;
};
}  // namespace cru
