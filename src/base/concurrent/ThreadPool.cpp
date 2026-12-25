#include "cru/base/concurrent/ThreadPool.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <mutex>

namespace cru::concurrent {
std::atomic_int ThreadPool::default_min_thread{1};
std::atomic_int ThreadPool::default_max_thread{16};
std::atomic<long long> ThreadPool::default_thread_idle_timeout{30000};

int ThreadPool::GetDefaultMinThread() {
  return default_min_thread.load(std::memory_order::acquire);
}

void ThreadPool::SetDefaultMinThread(int value) {
  CRU_CHECK_ARG_NO_LESS_THAN(value, 0);
  default_min_thread.store(value, std::memory_order::release);
}

int ThreadPool::GetDefaultMaxThread() {
  return default_max_thread.load(std::memory_order::acquire);
}

void ThreadPool::SetDefaultMaxThread(int value) {
  CRU_CHECK_ARG_NO_LESS_THAN(value, 1);
  default_max_thread.store(value, std::memory_order::release);
}

std::chrono::milliseconds ThreadPool::GetDefaultThreadIdleTimeout() {
  return std::chrono::milliseconds(
      default_thread_idle_timeout.load(std::memory_order::acquire));
}

void ThreadPool::SetDefaultThreadIdleTimeout(std::chrono::milliseconds value) {
  if (value < std::chrono::milliseconds::zero())
    throw Exception("thread_idle_timeout can't be smaller than 0.");
  default_thread_idle_timeout.store(value.count(), std::memory_order::release);
}

auto ThreadPool::RegisterTaskType() -> TaskType {
  static std::atomic<TaskType> current_type{0};
  return current_type.fetch_add(1, std::memory_order::acq_rel);
}

ThreadPool* ThreadPool::Default() {
  static ThreadPool instance;
  return &instance;
}

ThreadPool::ThreadData::ThreadData(ThreadPool* thread_pool, bool is_core)
    : thread_pool(thread_pool), is_core(is_core), is_waiting(false), thread() {}

void ThreadPool::ThreadData::Start() {
  if (is_core) {
    thread.Start([this](StopToken stop_token) {
      while (true) {
        std::optional<TaskData> task;
        {
          std::unique_lock lock(this->thread_pool->mutex_);
          task = this->thread_pool->PopFrontTask();
          if (!task) {
            if (stop_token.IsStopRequested()) return;
            this->is_waiting = true;
            this->thread_pool->cv_.wait(lock);
            this->is_waiting = false;
            continue;
          }
        }
        task->action();
      }
    });
  } else {
    thread.Start([this](StopToken stop_token) {
      while (!stop_token.IsStopRequested()) {
        std::optional<TaskData> task;
        {
          std::unique_lock lock(this->thread_pool->mutex_);
          task = this->thread_pool->PopFrontTask();
          if (!task) {
            this->is_waiting = true;
            const bool awakened = thread_pool->cv_.wait_for(
                lock, this->thread_pool->thread_idle_timeout_,
                [this, &stop_token] {
                  return !this->thread_pool->tasks_.empty() ||
                         stop_token.IsStopRequested();
                });
            this->is_waiting = false;
            if (!awakened) return;
            continue;
          }
        }
        task->action();
      }
    });
  }
}

ThreadPool::ThreadPool(const ThreadPoolOptions& options)
    : min_thread_(options.min_thread.value_or(GetDefaultMinThread())),
      max_thread_(options.max_thread.value_or(GetDefaultMaxThread())),
      thread_idle_timeout_(
          options.thread_idle_timeout.value_or(GetDefaultThreadIdleTimeout())),
      current_task_id_(0) {
  options.Validate();
  if (min_thread_ > max_thread_)
    throw Exception("min_thread can't be greater than max_thread.");
}

ThreadPool::~ThreadPool() {
  {
    std::lock_guard lock(mutex_);
    for (auto& t : threads_) {
      t->thread.RequestStop();
    }
  }
  cv_.notify_all();
}

std::optional<ThreadPool::TaskId> ThreadPool::QueueTask(
    Function<void()> action, const QueueTaskOptions& options) {
  std::unique_lock lock(mutex_);
  CleanupStoppedThread();
  if (options.type >= 0 && options.deduplicate_for_type &&
      task_type_set_.contains(options.type)) {
    return std::nullopt;
  }
  auto id = current_task_id_++;
  tasks_.emplace_back(id, std::move(action), options.type);
  if (options.type >= 0) {
    task_type_set_.insert(options.type);
  }
  if (threads_.size() < max_thread_ && tasks_.size() > WaitingThreadCount()) {
    AddThread();
  }
  cv_.notify_one();
  return id;
}

bool ThreadPool::CancelTask(TaskId id) {
  std::lock_guard lock(mutex_);
  CleanupStoppedThread();
  auto it = std::ranges::find_if(
      tasks_, [id](const auto& task) { return task.id == id; });
  if (it == tasks_.cend()) return false;
  EraseOneFromTaskTypeSet(it->type);
  tasks_.erase(it);
  return true;
}

void ThreadPool::AddThread() {
  std::unique_ptr<ThreadData> ptr(
      new ThreadData(this, threads_.size() < min_thread_));
  ptr->thread.AddCleanup([thread_data = ptr.get()] {
    thread_data->is_stopped.test_and_set(std::memory_order_release);
  });
  threads_.push_back(std::move(ptr));
  try {
    threads_.back()->Start();
  } catch (...) {
    threads_.pop_back();
    throw;
  }
}

int ThreadPool::WaitingThreadCount() {
  return static_cast<int>(std::ranges::count_if(
      threads_, [](const auto& t) { return t->is_waiting; }));
}

void ThreadPool::EraseOneFromTaskTypeSet(TaskType type) {
  if (type < 0) return;
  auto it = task_type_set_.find(type);
  assert(it != task_type_set_.cend());
  task_type_set_.erase(it);
}

std::optional<ThreadPool::TaskData> ThreadPool::PopFrontTask() {
  if (tasks_.empty()) {
    return std::nullopt;
  }
  auto task = std::move(tasks_.front());
  EraseOneFromTaskTypeSet(task.type);
  tasks_.pop_front();
  return std::move(task);
}

void ThreadPool::CleanupStoppedThread() {
  erase_if(threads_, [](const auto& t) {
    return t->is_stopped.test(std::memory_order_acquire);
  });
}
}  // namespace cru::concurrent
