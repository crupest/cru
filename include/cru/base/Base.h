#pragma once
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#ifdef CRU_IS_DLL
#ifdef CRU_BASE_EXPORT_API
#define CRU_BASE_API __declspec(dllexport)
#else
#define CRU_BASE_API __declspec(dllimport)
#endif
#else
#define CRU_BASE_API
#endif

#define CRU_UNUSED(entity) static_cast<void>(entity);

#ifdef _MSC_VER
#define CRU_ALWAYS_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define CRU_ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define CRU_ALWAYS_INLINE inline
#endif

#ifdef _MSC_VER
#define CRU_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#define CRU_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif

#define CRU_DEFAULT_COPY(classname)      \
  classname(const classname&) = default; \
  classname& operator=(const classname&) = default;

#define CRU_DEFAULT_MOVE(classname) \
  classname(classname&&) = default; \
  classname& operator=(classname&&) = default;

#define CRU_DELETE_COPY(classname)      \
  classname(const classname&) = delete; \
  classname& operator=(const classname&) = delete;

#define CRU_DELETE_MOVE(classname) \
  classname(classname&&) = delete; \
  classname& operator=(classname&&) = delete;

#define CRU_DEFAULT_DESTRUCTOR(classname) ~classname() = default;

#define CRU_DEFAULT_CONSTRUCTOR_DESTRUCTOR(classname) \
  classname() = default;                              \
  ~classname() = default;

namespace cru {
class CRU_BASE_API Object {
 public:
  Object() = default;
  CRU_DELETE_COPY(Object)
  CRU_DELETE_MOVE(Object)
  virtual ~Object() = default;
};

struct CRU_BASE_API Interface {
  Interface() = default;
  CRU_DELETE_COPY(Interface)
  CRU_DELETE_MOVE(Interface)
  virtual ~Interface() = default;
};

using Index = std::ptrdiff_t;

// https://www.boost.org/doc/libs/1_54_0/doc/html/hash/reference.html#boost.hash_combine
template <class T>
inline void hash_combine(std::size_t& s, const T& v) {
  std::hash<T> h;
  s ^= h(v) + 0x9e3779b9 + (s << 6) + (s >> 2);
}

#ifdef _MSC_VER
#pragma warning(disable : 4275)
#endif
class CRU_BASE_API Exception : public std::exception {
 public:
  explicit Exception(std::string message = "",
                     std::shared_ptr<std::exception> inner = nullptr);

  ~Exception() override;

 public:
  std::string GetMessage() const { return this->message_; }

  std::exception* GetInner() const noexcept { return inner_.get(); }

  const char* what() const noexcept override;

 protected:
  void SetMessage(std::string message) { message_ = std::move(message); }
  void AppendMessage(std::string_view additional_message);
  void AppendMessage(std::optional<std::string_view> additional_message);

 private:
  std::string message_;
  std::shared_ptr<std::exception> inner_;
};

#define CheckArgumentNonNull(arg)                          \
  if (arg == nullptr) {                                    \
    throw Exception("Argument '" #arg "' can't be null."); \
  }  // namespace cru

/**
 * @brief Check if the argument value is no less than the specified minimum
 * @param arg The argument value to check.
 * @param min The minimum value (inclusive).
 * @throws Exception if the argument value is less than the specified minimum.
 */
#define CheckArgumentNoLessThan(arg, min)                                \
  if ((arg) < (min)) {                                                   \
    throw Exception("Argument '" #arg "' can't be less than " #min "."); \
  }

/**
 * @brief Check if the argument value is no greater than the specified maximum
 * @param arg The argument value to check.
 * @param max The maximum value (inclusive).
 * @throws Exception if the argument value is greater than the specified
 * maximum.
 */
#define CheckArgumentNoGreaterThan(arg, max)                                \
  if ((arg) > (max)) {                                                      \
    throw Exception("Argument '" #arg "' can't be greater than " #max "."); \
  }

/**
 * @brief Check if the argument value is within the specified range.
 * @param arg The argument value to check.
 * @param min The minimum value (inclusive).
 * @param max The maximum value (exclusive).
 * @throws Exception if the argument value is out of the specified range.
 */

#define CheckArgumentRange(arg, min, max)                                  \
  if ((arg) < (min) || (arg) >= (max)) {                                   \
    throw Exception("Argument '" #arg "' is out of range [" #min ", " #max \
                    ").");                                                 \
  }

class CRU_BASE_API NotImplementedException : public Exception {
 public:
  using Exception::Exception;  // inherit constructors
};

[[noreturn]] void CRU_BASE_API NotImplemented();
[[noreturn]] void CRU_BASE_API
NotImplemented(std::string_view additional_message);
[[noreturn]] void CRU_BASE_API PlatformNotImplemented(
    std::string_view platform, std::string_view operation,
    std::optional<std::string_view> additional_message = std::nullopt);

class CRU_BASE_API PlatformException : public Exception {
 public:
  using Exception::Exception;  // inherit constructors
};

class CRU_BASE_API ErrnoException : public Exception {
 public:
  /**
   * @brief will retrieve errno automatically.
   */
  ErrnoException();
  explicit ErrnoException(int error_code);
  /**
   * @brief will retrieve errno automatically.
   */
  explicit ErrnoException(std::string_view message);
  ErrnoException(std::string_view message, int errno_code);

  int GetErrnoCode() const { return errno_code_; }

 private:
  int errno_code_;
};
}  // namespace cru
