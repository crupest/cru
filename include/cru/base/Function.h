#pragma once

#include "Base.h"

#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace cru {
template <typename T>
struct MemberFunctionTraits {};

#define CRU_DEFINE_MEMBER_FUNCTION_TRAITS(QUALIFIERS, OBJECT_TYPE)           \
  template <typename C, typename R, typename... Args>                        \
  struct MemberFunctionTraits<R (C::*)(Args...) QUALIFIERS> {                \
    using Signature = R(Args...);                                            \
    using ObjectSignature = R(OBJECT_TYPE, Args...);                         \
    static constexpr std::size_t argument_count = sizeof...(Args);           \
    static constexpr std::size_t object_argument_count = argument_count + 1; \
  };  // namespace cru

CRU_DEFINE_MEMBER_FUNCTION_TRAITS(, C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(const, const C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(noexcept, C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(const noexcept, const C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(&, C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(const&, const C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(& noexcept, C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(const& noexcept, const C&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(&&, C&&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(const&&, const C&&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(&& noexcept, C&&)
CRU_DEFINE_MEMBER_FUNCTION_TRAITS(const&& noexcept, const C&&)

#undef CRU_DEFINE_MEMBER_FUNCTION_TRAITS

template <typename T>
struct CallableTraits {};

#define CRU_DEFINE_CALLABLE_TRAITS(POINTER, NOEXCEPT)              \
  template <typename R, typename... Args>                          \
  struct CallableTraits<R POINTER(Args...) NOEXCEPT> {             \
    using Signature = R(Args...);                                  \
    static constexpr std::size_t argument_count = sizeof...(Args); \
  };  // namespace cru

CRU_DEFINE_CALLABLE_TRAITS(, )
CRU_DEFINE_CALLABLE_TRAITS(, noexcept)
CRU_DEFINE_CALLABLE_TRAITS((*), )
CRU_DEFINE_CALLABLE_TRAITS((*), noexcept)

#undef CRU_DEFINE_CALLABLE_TRAITS

// If T is a functor.
template <typename T>
  requires requires {
    &T::operator();
    typename MemberFunctionTraits<decltype(&T::operator())>::Signature;
  }
struct CallableTraits<T> {
  using Signature =
      typename MemberFunctionTraits<decltype(&T::operator())>::Signature;
  static constexpr std::size_t argument_count =
      MemberFunctionTraits<decltype(&T::operator())>::argument_count;
};

// If T is a member pointer
template <typename T>
  requires requires { typename MemberFunctionTraits<T>::ObjectSignature; }
struct CallableTraits<T> {
  using Signature = typename MemberFunctionTraits<T>::ObjectSignature;
  static constexpr std::size_t argument_count =
      MemberFunctionTraits<T>::object_argument_count;
};

template <typename T>
using CallableSignature = typename CallableTraits<T>::Signature;

template <typename T>
class Function {};

template <typename R, typename... Args>
class Function<R(Args...)> {
 public:
  using ResultType = R;

 private:
  struct FunctionStorageBase {
    virtual ~FunctionStorageBase() = default;
    virtual R Invoke(Args&&... args) = 0;
  };

  template <typename S>
  struct FunctionStorage : FunctionStorageBase {
    template <typename U>
      requires(std::constructible_from<S, U>)
    explicit FunctionStorage(U&& u) : storage(std::forward<U>(u)) {}
    ~FunctionStorage() override = default;

    R Invoke(Args&&... args) override {
      if constexpr (std::is_void_v<R>) {
        std::invoke(storage, std::forward<Args>(args)...);
      } else {
        return std::invoke(storage, std::forward<Args>(args)...);
      }
    }

    S storage;
  };

 public:
  Function() = default;

  Function(std::nullptr_t) noexcept {}

  // Use enable_if instead of a requires-clause here: clang treats the
  // recursive construction check as a self-dependent constraint error
  // when an invocable class has a constructor taking Function (e.g. when
  // instantiating std::optional for such a class).
  template <
      typename F,
      std::enable_if_t<!std::same_as<std::decay_t<F>, Function> &&
                           std::is_constructible_v<std::decay_t<F>, F> &&
                           std::is_invocable_r_v<R, std::decay_t<F>&, Args...>,
                       int> = 0>
  Function(F&& f) {
    using S = std::decay_t<F>;
    if constexpr ((std::is_pointer_v<S> &&
                   std::is_function_v<std::remove_pointer_t<S>>) ||
                  std::is_member_pointer_v<S>) {
      if (!f) return;
    }
    storage_ptr_.reset(new FunctionStorage<S>(std::forward<F>(f)));
  }

  CRU_DELETE_COPY(Function)
  CRU_DEFAULT_MOVE(Function)

  Function& operator=(std::nullptr_t) {
    storage_ptr_.reset();
    return *this;
  }

  void swap(Function& other) noexcept { storage_ptr_.swap(other.storage_ptr_); }

  explicit operator bool() const noexcept {
    return static_cast<bool>(storage_ptr_);
  }

  R operator()(Args... args) const {
    if (!storage_ptr_) throw std::bad_function_call();
    return storage_ptr_->Invoke(std::forward<Args>(args)...);
  }

  bool operator==(std::nullptr_t) const noexcept {
    return !static_cast<bool>(*this);
  }

 private:
  std::unique_ptr<FunctionStorageBase> storage_ptr_;
};

template <typename F>
inline void swap(Function<F>& left, Function<F>& right) noexcept {
  left.swap(right);
}

template <typename F>
  requires(requires { typename CallableSignature<std::decay_t<F>>; })
Function(F&&) -> Function<CallableSignature<std::decay_t<F>>>;
}  // namespace cru
