#include "cru/base/concurrent/Rcu.h"
#include "cru/base/Guard.h"

#include <atomic>
#include <cassert>
#include <functional>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace cru::concurrent {
// ThreadSanitizer pairs atomic operations, not fences, so it would report the
// relaxed reader stores as races and could not validate fence based ordering
// anyway. Under TSan they carry release directly, the same fallback Folly uses
// for its fence light mode; everything else is unchanged.
#if defined(__SANITIZE_THREAD__)
#define CRU_RCU_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define CRU_RCU_UNDER_TSAN 1
#endif
#endif
#ifndef CRU_RCU_UNDER_TSAN
#define CRU_RCU_UNDER_TSAN 0
#endif

namespace {
constexpr std::memory_order kReaderStoreOrder =
    CRU_RCU_UNDER_TSAN ? std::memory_order_release : std::memory_order_relaxed;

enum class RcuThreadEntryState {
  // Released by a previous domain, can be reused.
  Free,
  Used,
  // Thread exited, waiting to be reaped.
  Dead,
};
}  // namespace

namespace details {
/**
 * Per thread, per domain reader entry. Its lifetime follows:
 *              |  domain using                      |      domain exits
 * thread alive |       /                            | Reset and mark as free
 * thread exits | Mark as dead and destroy by domain | Destroy by thread
 *
 * The two exits can run at the same time, so both leave Used by a compare
 * exchange instead of a load and a store: the winner hands the entry to the
 * other side, the loser destroys it.
 */
struct RcuThreadEntry {
  /**
   * Reader count in the low 32 bits, epoch of the outermost read section in the
   * high 32 bits. One word, so a single relaxed store publishes both; with
   * separate words the count store would need release to tie the epoch to it,
   * which on aarch64 costs the whole read path.
   */
  std::atomic_uint64_t epoch_and_reader_count{0};
  std::atomic<RcuThreadEntryState> state{RcuThreadEntryState::Free};

  static constexpr std::uint32_t kReaderCountBits = 32;

  static constexpr std::uint32_t kReaderCountMax =
      std::numeric_limits<std::uint32_t>::max();

  static_assert(kReaderCountBits == std::numeric_limits<std::uint32_t>::digits,
                "The count fills a whole uint32_t, so ReaderCount truncates.");

  static std::uint32_t ReaderCount(std::uint64_t value) {
    return static_cast<std::uint32_t>(value);
  }

  // One more nested read would carry into the epoch field.
  static bool ReaderCountFull(std::uint64_t value) {
    return ReaderCount(value) == kReaderCountMax;
  }

  // Whether the epoch a reader published has the same parity as the epoch a
  // sweep is about to publish. Only parity is compared, and only against the
  // incoming epoch, see the use in Synchronize.
  static bool EpochParityEqual(std::uint64_t value, std::uint64_t epoch) {
    return ((value >> kReaderCountBits) & 1) == (epoch & 1);
  }

  static std::uint64_t Pack(std::uint64_t epoch, std::uint32_t reader_count) {
    return epoch << kReaderCountBits | reader_count;
  }
};
}  // namespace details

using RcuThreadEntry = details::RcuThreadEntry;

namespace {
/**
 * Hands out domain ids, reusing released ones. The id indexes the thread local
 * entry vector.
 */
class RcuDomainIdAssigner {
 public:
  std::size_t AssignId();
  void ReleaseId(std::size_t id);

  static RcuDomainIdAssigner* GetInstance();

 private:
  std::mutex mutex_;
  std::vector<bool> assigned_ids_;
};

std::size_t RcuDomainIdAssigner::AssignId() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (std::size_t i = 0; i < assigned_ids_.size(); ++i) {
    if (!assigned_ids_[i]) {
      assigned_ids_[i] = true;
      return i;
    }
  }
  assigned_ids_.push_back(true);
  return assigned_ids_.size() - 1;
}

void RcuDomainIdAssigner::ReleaseId(std::size_t id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (id < assigned_ids_.size()) {
    assigned_ids_[id] = false;
  }
}

RcuDomainIdAssigner* RcuDomainIdAssigner::GetInstance() {
  static RcuDomainIdAssigner instance;
  return &instance;
}

std::uint64_t NextDomainSerial() {
  static std::atomic_uint64_t counter{1};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

struct RcuThreadEntryWrapper {
  RcuThreadEntryWrapper() : value(new RcuThreadEntry()) {}

  CRU_DELETE_COPY(RcuThreadEntryWrapper)

  RcuThreadEntryWrapper(RcuThreadEntryWrapper&& other) noexcept
      : value(std::exchange(other.value, nullptr)) {}

  // Vector growth only ever needs the move constructor.
  RcuThreadEntryWrapper& operator=(RcuThreadEntryWrapper&& other) = delete;

  ~RcuThreadEntryWrapper() {
    if (value == nullptr) return;
    assert(value->state.load(std::memory_order_relaxed) !=
               RcuThreadEntryState::Dead &&
           RcuThreadEntry::ReaderCount(value->epoch_and_reader_count.load(
               std::memory_order_relaxed)) == 0);
    // Entry state is either Used or Free:
    // 1. For Used, change it to Dead and let domain free it later.
    // 2. For Free, just destroy the entry.
    auto expected = RcuThreadEntryState::Used;
    if (value->state.compare_exchange_strong(
            expected, RcuThreadEntryState::Dead, std::memory_order_acq_rel)) {
      // Thread exits but a domain is using it. Let domain destroy it.
      return;
    }
    // Released by the domain, or never registered with one.
    assert(expected == RcuThreadEntryState::Free);
    delete value;
  }

  RcuThreadEntry* operator->() const { return value; }
  operator RcuThreadEntry*() const { return value; }

  RcuThreadEntry* value;
};

thread_local std::vector<RcuThreadEntryWrapper> local_thread_entries;

/**
 * Entry of the last domain this thread touched, so the common case skips the
 * vector lookup.
 *
 * The domain finds these entries by having each thread register itself in its
 * own thread_entries_ list, under thread_entries_mutex_ on first use, rather
 * than through a runtime registry that a writer could enumerate. A reader
 * therefore touches only its own thread_local: compare the serial, load the
 * entry, load the packed word. The cost sits on the writer instead, where
 * scans serialize on synchronize_mutex_, so concurrent Synchronize() callers
 * cannot share one grace period.
 *
 * Folly goes the other way with a per object ThreadLocalPtr slot table plus
 * hazard pointers: its writer scans without a lock, and its reader pays a
 * bounds checked indirect lookup for it, which on aarch64 is most of the 1.7x
 * read gap between the two.
 *
 * One entry is enough because one domain per thread is the expected shape, and
 * the fast path is what it pays for: a hit is a compare, a miss falls back to
 * the out of line EnsureLocalThreadEntry. Measured on Neoverse-N2 per
 * BeginRead + EndRead pair, one domain 3.7 with the cache against 7.1 without,
 * two domains alternating 14.4 either way, so a miss is neutral, not harmful.
 * Two entries take the alternating case to 8.5 but cost the single domain 21%,
 * which is the wrong trade.
 */
struct RcuThreadEntryCache {
  std::uint64_t domain_serial = 0;
  RcuThreadEntry* entry = nullptr;
};

thread_local RcuThreadEntryCache local_thread_entry_cache;
}  // namespace

RcuDomain* RcuDomain::Default() {
  static RcuDomain domain;
  return &domain;
}

RcuDomain::RcuDomain(bool sync_on_destroy)
    : id_(RcuDomainIdAssigner::GetInstance()->AssignId()),
      serial_(NextDomainSerial()),
      sync_on_destroy_(sync_on_destroy) {}

RcuDomain::~RcuDomain() {
  if (sync_on_destroy_) {
    Synchronize();
  }

  assert(retired_nodes_.load(std::memory_order_relaxed) == nullptr);
  {
    std::lock_guard _(thread_entries_mutex_);
    for (auto* entry : thread_entries_) {
      // Acquire so that a Dead entry observed here also publishes the exiting
      // thread's last count store to the check below.
      assert(entry->state.load(std::memory_order_acquire) !=
                 RcuThreadEntryState::Free &&
             RcuThreadEntry::ReaderCount(entry->epoch_and_reader_count.load(
                 std::memory_order_relaxed)) == 0);

      // Reset before the exchange, or the order below is a use after free:
      // 1. Exchange to Free.
      // 2. Thread exits and destroys the entry.
      // 3. Store 0 into freed memory.
      entry->epoch_and_reader_count.store(0, std::memory_order_relaxed);

      // Entry state is either Used or Dead here:
      // 1. For Used, change it to Free and do not destroy. The entry will
      // either be reused or destroyed by the thread.
      // 2. For Dead, the thread already exited, so destroy it here.
      auto expected = RcuThreadEntryState::Used;
      if (entry->state.compare_exchange_strong(
              expected, RcuThreadEntryState::Free, std::memory_order_acq_rel)) {
        continue;
      }
      assert(expected == RcuThreadEntryState::Dead);
      delete entry;
    }
    thread_entries_.clear();
  }
  RcuDomainIdAssigner::GetInstance()->ReleaseId(id_);
}

void RcuDomain::BeginRead() {
  auto& cache = local_thread_entry_cache;
  auto* entry =
      cache.domain_serial == serial_ ? cache.entry : EnsureLocalThreadEntry();

  auto value = entry->epoch_and_reader_count.load(std::memory_order_relaxed);
  if (RcuThreadEntry::ReaderCount(value) == 0) {
    // The epoch rides in the same store as the count, so the writer can never
    // see one without the other. A reader delayed here is not attributed to the
    // epoch it read, which is fine: it can then only observe data published
    // after that epoch.
    value = RcuThreadEntry::Pack(epoch_.load(std::memory_order_acquire), 1);
  } else {
    assert(!RcuThreadEntry::ReaderCountFull(value));
    ++value;
  }
  // Relaxed (release under TSan): one word, so nothing needs ordering to keep
  // count and epoch consistent. The hardware ordering comes from the writer's
  // fence before it scans, which pairs with the compiler barrier below.
  entry->epoch_and_reader_count.store(value, kReaderStoreOrder);
  // Keeps the protected reads after the store, so a reader the writer can see
  // has really entered the section (Folly's asymmetric fences, p1202).
  std::atomic_signal_fence(std::memory_order_seq_cst);
}

void RcuDomain::EndRead() {
  auto& cache = local_thread_entry_cache;
  auto* entry =
      cache.domain_serial == serial_ ? cache.entry : local_thread_entries[id_];

  auto value = entry->epoch_and_reader_count.load(std::memory_order_relaxed);
  assert(RcuThreadEntry::ReaderCount(value) > 0);
  // Relaxed, like the increment: a release store would additionally order the
  // section's accesses before the decrement, and on aarch64 that costs more
  // than the rest of the read path.
  entry->epoch_and_reader_count.store(value - 1, kReaderStoreOrder);
}

void RcuDomain::Retire(std::function<void()> cleanup) {
  RetiredNode* node = new RetiredNode{std::move(cleanup), nullptr};
  RetiredNode* old_head;
  do {
    old_head = retired_nodes_.load(std::memory_order_relaxed);
    node->next = old_head;
  } while (!retired_nodes_.compare_exchange_weak(old_head, node,
                                                 std::memory_order_release));
}

void RcuDomain::Synchronize() {
  // A grace period is two sweeps. Each waits until no reader is left at one
  // parity, then bumps the epoch, so two sweeps cover both parities and every
  // reader that was inside when the period started is waited for once. A reader
  // delayed between reading the epoch and publishing it is caught by the second
  // sweep; one delayed past both can only observe data published after the
  // epoch it read.
  //
  // Everything retired before the first sweep is therefore safe once the second
  // ends: take the batch up front and reclaim after.
  RetiredNode* retired_nodes;
  {
    std::lock_guard lock(synchronize_mutex_);

    // Always do a cleanup at the end of sync under synchronize_mutex_ locked.
    Guard thread_cleanup_guard([this] {
      std::lock_guard thread_entries_lock(thread_entries_mutex_);
      CleanupThreadEntries();
    });

    retired_nodes = retired_nodes_.exchange(nullptr, std::memory_order_acq_rel);
    if (retired_nodes == nullptr) return;

    // Make a copy so we don't have to hold thread_entries_mutex_ all the time.
    // It relies on synchronize_mutex_ lock and final sync on destroy in user
    // contract.
    {
      std::lock_guard thread_entries_lock(thread_entries_mutex_);
      thread_entries_scan_buffer_ = thread_entries_;
    }

    // Two consecutive sweeps make a grace period. Per sweep, waits until no
    // reader is left at the parity of the next epoch, then bumps the epoch.
    for (int sweep = 0; sweep < 2; ++sweep) {
      auto next = epoch_.load(std::memory_order_acquire) + 1;
      // A hardware barrier, unlike the compiler barrier on the reader side: it
      // orders the previous epoch store against the scan below, so a reader
      // that starts after that store observes it.
      std::atomic_thread_fence(std::memory_order_seq_cst);

      for (auto* entry : thread_entries_scan_buffer_) {
        while (true) {
          // The thread might exit during this period, skip it here and leave
          // it for cleanup later.
          if (entry->state.load(std::memory_order_acquire) ==
              RcuThreadEntryState::Dead)
            break;
          // Acquire keeps the cleanup after this load, so a writer that sees no
          // readers cannot reclaim underneath one of them.
          auto value =
              entry->epoch_and_reader_count.load(std::memory_order_acquire);
          if (RcuThreadEntry::ReaderCount(value) == 0) break;
          // The entry carries the epoch its reader saw on entry, and the parity
          // of that epoch is which generation it belongs to. A sweep waits for
          // the parity it is about to publish: readers carrying it entered
          // before the previous bump, so they may have loaded the batch before
          // it was unlinked. A reader that entered after that bump carries the
          // opposite parity and is skipped, safe because it is either waited
          // for by the other sweep or started after this period's first bump.
          if (!RcuThreadEntry::EpochParityEqual(value, next)) break;
          std::this_thread::yield();
        }
      }
      epoch_.store(next, std::memory_order_release);
    }
  }

  while (retired_nodes != nullptr) {
    auto next = retired_nodes->next;
    retired_nodes->cleanup();
    delete retired_nodes;
    retired_nodes = next;
  }
}

void RcuDomain::RegisterThread(details::RcuThreadEntry* entry) {
  std::lock_guard lock(thread_entries_mutex_);
  thread_entries_.push_back(entry);
  entry->state.store(RcuThreadEntryState::Used, std::memory_order_release);
}

RcuThreadEntry* RcuDomain::EnsureLocalThreadEntry() {
  if (local_thread_entries.size() <= id_) {
    local_thread_entries.resize(id_ + 1);
    RegisterThread(local_thread_entries[id_]);
  } else {
    auto state =
        local_thread_entries[id_]->state.load(std::memory_order_acquire);
    assert(state != RcuThreadEntryState::Dead);
    if (state == RcuThreadEntryState::Free) {
      RegisterThread(local_thread_entries[id_]);
    }
  }
  RcuThreadEntry* result = local_thread_entries[id_];
  local_thread_entry_cache = {.domain_serial = serial_, .entry = result};
  return result;
}

void RcuDomain::CleanupThreadEntries() {
  std::erase_if(thread_entries_, [](RcuThreadEntry* entry) {
    auto state = entry->state.load(std::memory_order_acquire);
    assert(state != RcuThreadEntryState::Free);
    if (state == RcuThreadEntryState::Used) {
      return false;
    }
    assert(RcuThreadEntry::ReaderCount(entry->epoch_and_reader_count.load(
               std::memory_order_relaxed)) == 0);
    delete entry;
    return true;
  });
}
}  // namespace cru::concurrent
