#pragma once

#include "../Base.h"
#include "../Function.h"
#include "Thread.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <vector>

namespace cru::concurrent {
struct ThreadPoolOptions {
  std::optional<int> min_thread;
  std::optional<int> max_thread;
  std::optional<std::chrono::milliseconds> thread_idle_timeout;

  void Validate() const {
    if (min_thread && *min_thread < 0)
      throw Exception("min_thread can't be smaller than 0.");
    if (max_thread && *max_thread < 1)
      throw Exception("max_thread must be greater than 0.");
    if (thread_idle_timeout &&
        *thread_idle_timeout < std::chrono::milliseconds::zero())
      throw Exception("thread_idle_timeout can't be smaller than 0.");
  }
};

class CRU_BASE_API ThreadPool : public Object {
 public:
  using TaskId = int;
  using TaskType = int;

 private:
  static std::atomic_int default_min_thread;
  static std::atomic_int default_max_thread;
  static std::atomic<long long> default_thread_idle_timeout;

 public:
  static int GetDefaultMinThread();
  static void SetDefaultMinThread(int value);

  static int GetDefaultMaxThread();
  static void SetDefaultMaxThread(int value);

  static std::chrono::milliseconds GetDefaultThreadIdleTimeout();
  static void SetDefaultThreadIdleTimeout(std::chrono::milliseconds value);

  static TaskType RegisterTaskType();

 private:
  struct TaskData {
    TaskId id;
    Function<void()> action;
    TaskType type;
  };

  struct ThreadData {
    ThreadData(ThreadPool* thread_pool, bool is_core);

    CRU_DELETE_COPY(ThreadData)

    ThreadPool* thread_pool;
    bool is_core;
    bool is_waiting;
    std::atomic_flag is_stopped;
    StoppableThread thread;
  };

 public:
  struct QueueTaskOptions {
    QueueTaskOptions(TaskType type = -1, bool deduplicate_for_type = false)
        : type(type), deduplicate_for_type(deduplicate_for_type) {}

    TaskType type;
    bool deduplicate_for_type;
  };

 public:
  explicit ThreadPool(const ThreadPoolOptions& options = {});

  ~ThreadPool() override;

  std::optional<TaskId> QueueTask(
      Function<void()> action,
      const QueueTaskOptions& options = QueueTaskOptions());

  bool CancelTask(TaskId id);

 private:
  void AddThread();
  int WaitingThreadCount();

  StoppableThread CreateCoreThread(ThreadData* thread_data);
  StoppableThread CreateNonCoreThread(ThreadData* thread_data);

  void EraseOneFromTaskTypeSet(TaskType type);

  std::optional<TaskData> PopFrontTask();

  void CleanupStoppedThread();

 private:
  int min_thread_;
  int max_thread_;
  std::chrono::milliseconds thread_idle_timeout_;
  std::mutex mutex_;
  std::condition_variable cv_;
  TaskId current_task_id_;
  std::list<TaskData> tasks_;
  std::unordered_multiset<TaskType> task_type_set_;
  std::vector<std::unique_ptr<ThreadData>> threads_;
};
}  // namespace cru::concurrent
