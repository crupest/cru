// spellchecker: ignore Ryzen Neoverse RELWITHDEBINFO
#pragma once

#include "../Base.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace cru::concurrent {
static_assert(std::atomic_uint64_t::is_always_lock_free,
              "Atomic uint64_t is not lock-free on this platform.");

namespace details {
struct RcuThreadEntry;
}  // namespace details

/**
 * Read-copy-update with a two epoch grace period.
 *
 * No reader may be active when the domain is destroyed, and no other thread may
 * be inside Synchronize(). If sync_on_destroy is false, the retire queue must
 * be empty too (call RcuDomain::Synchronize()).
 *
 * On MSVC, /Ob2 is required to reach optimal performance. CMake's
 * RelWithDebInfo defaults to /Ob1, which leaves the small helpers in <atomic>
 * and similar headers out of line and roughly doubles the read path; the top
 * level CMakeLists restores /Ob2 through CRU_MSVC_RELWITHDEBINFO_USE_OB2, and
 * Release already passes it.
 *
 * Benchmarks, ns per operation, single thread, one harness and the same flags
 * everywhere so only the platform differs:
 *
 *   A  Windows 11 x64, Ryzen 5 5600G, MSVC 14.52, /O2 /Ob2
 *   B  WSL2 Debian 13 x86-64, the same CPU, g++ 14.2 -O2
 *   C  Debian 13 aarch64, 8x Neoverse-N2 3.0 GHz, g++ 14.2 -O2
 *
 *   operation                       | A   | B   |  C
 *   --------------------------------|-----|-----|------
 *   RcuObject::Read                 | 4.0 | 3.4 |  3.9
 *   std::shared_mutex read + load   | 5.1 | 5.2 | 16.1
 *   BeginRead + EndRead             | 3.4 | 3.1 |  3.5
 *   std::shared_mutex lock + unlock | 4.7 | 6.2 | 23.2
 *   std::mutex lock + unlock        | 7.8 | 5.9 |  6.4
 *   Retire + Synchronize            | 68  | 39  |  79
 *
 * RcuObject::Read includes a protected load and store, so compare it against
 * shared_mutex read + load and not against the bare pair. It wins 1.3x on A,
 * 1.5x on B and 4.1x on C; little on A, where MSVC's shared_mutex is an
 * SRWLock. The real difference is scaling: on C with 8 threads Read drops to
 * 0.5 ns per operation while shared_mutex read + load climbs to 55.
 *
 * Folly's rcu_domain runs the same protocol and is the reference point. Same
 * harness, v2025.01.06.00, on C:
 *
 *   operation            | ours | folly
 *   ---------------------|------|------
 *   lock + unlock        | 3.5  | 5.9
 *   lock + load          | 3.9  | 6.4
 *   Retire               | 32   | 89
 *   Retire + Synchronize | 79   | 2.5 ms
 *
 * B is the same story: 3.1 / 3.4 ns against 6.5 / 6.9 for a lock, then 39 ns
 * against 1.9 ms for Retire + Synchronize.
 *
 * Fence discipline is the same: relaxed stores published in one 64 bit word, a
 * compiler barrier on the reader, release stores under TSan because it pairs
 * operations rather than fences, and a single hardware fence per scan on the
 * writer instead of one per reader. Two differences, one per gap:
 *
 * - Folly keeps its registry behind hazard pointers, so a scan runs lock free
 *   and many writers can share one grace period; the period is cooperative and
 *   takes milliseconds. We serialize scans on synchronize_mutex_ and scan raw
 *   pointers, so one caller starts and finishes a whole period by itself, see
 *   RcuDomain::Synchronize.
 * - Folly reaches an entry through a per object ThreadLocalPtr slot table, a
 *   bounds checked indirect lookup. We register in the domain on first use and
 *   cache it per thread, so a reader pays a thread_local compare, see
 *   RcuThreadEntryCache.
 *
 * Known room for improvement, roughly in order of value:
 *
 * - Concurrent Synchronize() callers serialize, so N writers cost N grace
 *   periods. Folly shares one through a claimed work target plus a turn
 *   sequencer.
 * - Retire() needs a manual Synchronize(). A background reclaimer would cut the
 *   writer from ~79 ns to ~32 ns on C, at the cost of backpressure to keep
 *   retired memory bounded.
 * - The Synchronize() fast path takes two mutexes only to find nothing to do.
 * - Waiting uses std::this_thread::yield(); a futex would skip the syscalls
 *   when read sections are long.
 */
class CRU_BASE_API RcuDomain : public Object {
 private:
  struct RetiredNode {
    std::function<void()> cleanup;
    RetiredNode* next;
  };

 public:
  /**
   * Process wide domain, for callers that do not need one of their own. It does
   * not synchronize on destruction: like any domain, whoever retired into it
   * has to synchronize before the process ends.
   */
  static RcuDomain* Default();

  explicit RcuDomain(bool sync_on_destroy = false);
  ~RcuDomain() override;

  std::size_t GetId() const { return id_; }

  void BeginRead();
  void EndRead();
  /**
   * cleanup must not throw.
   */
  void Retire(std::function<void()> cleanup);
  void Synchronize();

  void lock() { BeginRead(); }
  /**
   * Always succeeds: a read lock cannot fail.
   */
  bool try_lock() {
    BeginRead();
    return true;
  }
  void unlock() { EndRead(); }

  bool IsSyncOnDestroy() const { return sync_on_destroy_; }
  void SetSyncOnDestroy(bool value) { sync_on_destroy_ = value; }

 private:
  details::RcuThreadEntry* EnsureLocalThreadEntry();
  void RegisterThread(details::RcuThreadEntry* entry);
  void CleanupThreadEntries();

 private:
  std::size_t id_;
  /**
   * Never reused, unlike id_, so a thread local cache entry cannot match a
   * domain that recycled the same id.
   */
  std::uint64_t serial_;

  std::atomic_uint64_t epoch_{0};

  std::mutex thread_entries_mutex_;
  std::vector<details::RcuThreadEntry*> thread_entries_;
  /**
   * Just for reuse to avoid allocate every sync.
   */
  std::vector<details::RcuThreadEntry*> thread_entries_scan_buffer_;

  std::mutex synchronize_mutex_;
  std::atomic<RetiredNode*> retired_nodes_{nullptr};
  bool sync_on_destroy_;
};

/**
 * The object must be cleaned before destruction, usually by RcuObject::Clear(),
 * unless clear_on_destroy is true. The domain must outlive the RcuObject.
 *
 * Deleter must be copy constructible and handle nullptr.
 */
template <typename T, typename Deleter = std::default_delete<T>>
class RcuObject : public Object {
 public:
  explicit RcuObject(RcuDomain* domain = RcuDomain::Default(),
                     Deleter deleter = Deleter{})
      : RcuObject(domain, false, std::move(deleter)) {}

  RcuObject(bool clear_on_destroy, Deleter deleter = Deleter{})
      : RcuObject(RcuDomain::Default(), clear_on_destroy, std::move(deleter)) {}

  RcuObject(RcuDomain* domain, bool clear_on_destroy,
            Deleter deleter = Deleter{})
      : domain_(domain),
        deleter_(std::move(deleter)),
        clear_on_destroy_(clear_on_destroy) {
    CRU_CHECK_ARG_NONNULL(domain);
  }

  ~RcuObject() override {
    if (clear_on_destroy_) {
      Clear();
    }
    assert(obj_.load(std::memory_order_relaxed) == nullptr);
  }

  RcuDomain* GetDomain() const { return domain_; }

  /**
   * @brief Gets the object without locking the domain, so several objects can
   * be read under one manual lock.
   *
   * The caller must already hold the read section (RcuDomain::lock() or
   * BeginRead()); the pointer only stays valid until a grace period runs after
   * EndRead(), which a later Synchronize() provides.
   *
   * The load stays acquire: the read section keeps the writer from reclaiming
   * the pointer, while this load is what pairs with the writer's exchange to
   * publish the pointed to object's contents.
   */
  T* RawGet() { return this->obj_.load(std::memory_order_acquire); }

  /**
   * The callback receives nullptr when the object has been cleared and the
   * pointer is only valid inside it. Do not call Update() from the callback: it
   * waits for the read section that is still active.
   */
  template <typename F>
  void Read(F&& f) {
    std::lock_guard lock(*domain_);
    f(RawGet());
  }

  /**
   * Passing the current pointer is a no-op. With sync false the caller must
   * call RcuDomain::Synchronize() later, for example after a batch of updates.
   */
  void Update(T* obj, bool sync = true) {
    auto* old_obj = this->obj_.exchange(obj, std::memory_order_acq_rel);
    if (old_obj == obj) return;
    domain_->Retire([old_obj, deleter = this->deleter_] { deleter(old_obj); });
    if (sync) {
      domain_->Synchronize();
    }
  }

  template <typename... Args>
  void EmplaceUpdate(Args&&... args) {
    auto obj = new T(std::forward<Args>(args)...);
    Update(obj);
  }

  void Clear() { Update(nullptr); }

  bool IsClearOnDestroy() const { return clear_on_destroy_; }
  void SetClearOnDestroy(bool value) { clear_on_destroy_ = value; }

 private:
  RcuDomain* domain_;
  std::atomic<T*> obj_{nullptr};
  Deleter deleter_;
  bool clear_on_destroy_;
};
}  // namespace cru::concurrent
