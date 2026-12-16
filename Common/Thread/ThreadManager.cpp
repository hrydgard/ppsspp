#include "ppsspp_config.h"

#include <cstdio>
#include <algorithm>
#include <thread>
#include <deque>
#include <condition_variable>
#include <mutex>
#include <vector>
#include <atomic>
#include <chrono>
#include <system_error>

#include "Common/Log.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/Thread/ThreadManager.h"

// Threads and task scheduling
//
// * The threadpool should contain a number of threads that's the the number of cores,
//   plus a fixed number more for I/O-limited background tasks.
// * Parallel compute-limited loops should use as many threads as there are cores.
//   They should always be scheduled to the first N threads.
// * For some tasks, splitting the input values up linearly between the threads
//   is not fair. However, we ignore that for now.

const int MIN_IO_BLOCKING_THREADS = 4;
static constexpr size_t TASK_PRIORITY_COUNT = (size_t)TaskPriority::COUNT;

ThreadManager g_threadManager;

struct GlobalThreadContext {
	std::mutex mutex;
	std::deque<Task *> compute_queue[TASK_PRIORITY_COUNT];
	std::atomic<int> compute_queue_size;
	std::deque<Task *> io_queue[TASK_PRIORITY_COUNT];
	std::atomic<int> io_queue_size;
	std::vector<TaskThreadContext *> threads_;

	std::atomic<int> roundRobin;
};

struct TaskThreadContext {
	std::atomic<int> queue_size;
	std::deque<Task *> private_queue[TASK_PRIORITY_COUNT];
	std::thread thread; // the worker thread
	std::condition_variable cond; // used to signal new work
	std::mutex mutex; // protects the local queue.
	int index;
	TaskType type;
	std::atomic<bool> cancelled;
	bool exited = false;  // Under mutex, signalled through cond.
	char name[16];
};

ThreadManager::ThreadManager() : global_(new GlobalThreadContext()) {
	global_->compute_queue_size = 0;
	global_->io_queue_size = 0;
	global_->roundRobin = 0;
}

ThreadManager::~ThreadManager() {
	// Make sure the worker threads are stopped and joined before we free global_ -
	// otherwise, if Teardown() was never called (e.g. an early return between Init()
	// and the caller's normal shutdown path), the still-running threads would go on
	// touching global_'s mutexes/queues/condition variables after they're freed here.
	if (IsInitialized()) {
		Teardown();
	}
	delete global_;
}

void ThreadManager::Teardown() {
	for (TaskThreadContext *&threadCtx : global_->threads_) {
		std::unique_lock<std::mutex> lock(threadCtx->mutex);
		threadCtx->cancelled = true;
		threadCtx->cond.notify_one();
	}

	// Once cancelled is set, no worker thread will pick up any more tasks from either
	// queue, so anything still sitting in the global queues at this point will never
	// run. Drain them here so they're properly cancelled/released instead of leaking
	// when global_ is destroyed.
	{
		std::unique_lock<std::mutex> lock(global_->mutex);
		for (size_t i = 0; i < TASK_PRIORITY_COUNT; ++i) {
			for (Task *task : global_->compute_queue[i])
				TeardownTask(task);
			global_->compute_queue[i].clear();
			for (Task *task : global_->io_queue[i])
				TeardownTask(task);
			global_->io_queue[i].clear();
		}
		global_->compute_queue_size = 0;
		global_->io_queue_size = 0;
	}

	// Now wait for the threads to exit. An idle thread wakes up from the notify above and exits right
	// away. A thread in the middle of a task finishes that task first, since tasks can't be interrupted,
	// and then exits. When a thread exits, it sets its exited flag under its own mutex and notifies its
	// own cond (see the end of WorkerThreadFunc), which is what we wait for here. After that it's safe to
	// join it and delete its context.
	//
	// On Android, a task stuck in a slow system call (opening a content URI through a slow provider)
	// would hold up shutdown, which runs on the UI thread, long enough for an ANR. So there we only wait
	// until a shared deadline, 2 seconds from now. A thread that hasn't exited by then is detached
	// instead of joined, and its context is leaked, not deleted: when its task eventually returns, the
	// thread sees it's cancelled, exits, and touches nothing but that context on the way out, so it
	// doesn't matter that the rest of the thread manager has moved on (or been initialized again).
	//
	// Elsewhere we wait as long as it takes. Shutdown is followed by exit there, and a thread left behind
	// could still be running when static destructors run.
#if PPSSPP_PLATFORM(ANDROID)
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
#endif
	for (TaskThreadContext *&threadCtx : global_->threads_) {
		bool exited;
		std::deque<Task *> leftover;
		{
			std::unique_lock<std::mutex> lock(threadCtx->mutex);
#if PPSSPP_PLATFORM(ANDROID)
			exited = threadCtx->cond.wait_until(lock, deadline, [threadCtx]() { return threadCtx->exited; });
#else
			threadCtx->cond.wait(lock, [threadCtx]() { return threadCtx->exited; });
			exited = true;
#endif
			// Same reasoning as above - anything left in a thread's private queue will never run, since a
			// cancelled thread takes nothing more from it. Collected here under the lock, torn down outside it.
			for (size_t i = 0; i < TASK_PRIORITY_COUNT; ++i) {
				leftover.insert(leftover.end(), threadCtx->private_queue[i].begin(), threadCtx->private_queue[i].end());
				threadCtx->private_queue[i].clear();
			}
		}
		for (Task *task : leftover) {
			TeardownTask(task);
		}
		if (!exited) {
			// Android only, past the deadline. threadCtx is intentionally leaked, see above.
			WARN_LOG(Log::System, "ThreadManager::Teardown: %s is still busy, leaving it behind", threadCtx->name);
			threadCtx->thread.detach();
			continue;
		}
		threadCtx->thread.join();
		delete threadCtx;
	}
	global_->threads_.clear();
}

void ThreadManager::TeardownTask(Task *task) {
	if (!task)
		return;

	if (task->Cancellable()) {
		task->Cancel();
	} else {
		WARN_LOG(Log::System, "ThreadManager::Teardown() dropping a non-cancellable task that will never run");
	}
	task->Release();
}

static void WorkerThreadFunc(GlobalThreadContext *global, TaskThreadContext *thread) {
	if (thread->type == TaskType::CPU_COMPUTE) {
		snprintf(thread->name, sizeof(thread->name), "PoolW %d", thread->index);
	} else {
		_assert_(thread->type == TaskType::IO_BLOCKING);
		snprintf(thread->name, sizeof(thread->name), "PoolW IO %d", thread->index);
	}
	SetCurrentThreadName(thread->name);

	// Should we do this on all threads?
	if (thread->type == TaskType::IO_BLOCKING) {
		AttachThreadToJNI();
	}

	const bool isCompute = thread->type == TaskType::CPU_COMPUTE;
	const auto global_queue_size = [isCompute, &global]() -> int {
		return isCompute ? global->compute_queue_size.load() : global->io_queue_size.load();
	};

	while (!thread->cancelled) {
		Task *task = nullptr;

		// Check the global queue first, then check the private queue and wait if there's nothing to do.
		if (global_queue_size() > 0) {
			// Grab one from the global queue if there is any.
			std::unique_lock<std::mutex> lock(global->mutex);
			std::deque<Task *> *queue = isCompute ? global->compute_queue : global->io_queue;
			std::atomic<int> &queue_size = isCompute ? global->compute_queue_size : global->io_queue_size;

			for (size_t p = 0; p < TASK_PRIORITY_COUNT; ++p) {
				if (!queue[p].empty()) {
					task = queue[p].front();
					queue[p].pop_front();
					queue_size--;

					// We are processing one now, so mark that.
					thread->queue_size++;
					break;
				} else if (thread->queue_size != 0) {
					// Check the thread, as we prefer a HIGH thread task to a global NORMAL task.
					// NOTE: lock order is global->mutex before thread->mutex - never lock them in the opposite order.
					std::unique_lock<std::mutex> lock(thread->mutex);
					if (!thread->private_queue[p].empty()) {
						task = thread->private_queue[p].front();
						thread->private_queue[p].pop_front();
						break;
					}
				}
			}
		}

		if (!task) {
			// We didn't have any global, do we have anything on the thread?
			std::unique_lock<std::mutex> lock(thread->mutex);
			for (size_t p = 0; p < TASK_PRIORITY_COUNT; ++p) {
				if (thread->private_queue[p].empty())
					continue;

				task = thread->private_queue[p].front();
				thread->private_queue[p].pop_front();
				break;
			}

			// We must check both queue and single again, while locked.
			bool wait = !thread->cancelled && !task && global_queue_size() == 0;

			if (wait)
				thread->cond.wait(lock);
		}
		// The task itself takes care of notifying anyone waiting on it. Not the
		// responsibility of the ThreadManager (although it could be!).
		if (task) {
			task->Run();
			task->Release();
			// Reduce the queue size once complete.
			thread->queue_size--;
			// _dbg_assert_(thread->queue_size == thread->private_queue[0].size() + thread->private_queue[1].size() + thread->private_queue[2].size());
		}
	}

	// In case it got attached to JNI, detach it. Don't think this has any side effects if called redundantly.
	if (thread->type == TaskType::IO_BLOCKING) {
		DetachThreadFromJNI();
	}

	// Only our own context from here on: Teardown may have given up on us and moved on.
	{
		std::unique_lock<std::mutex> lock(thread->mutex);
		thread->exited = true;
	}
	thread->cond.notify_all();
}

void ThreadManager::Init(int numRealCores, int numLogicalCoresPerCpu) {
	if (IsInitialized()) {
		Teardown();
	}
	
	numComputeThreads_ = std::min(32, numRealCores * numLogicalCoresPerCpu);
	// Double it for the IO blocking threads.
	const int numIOThreads = std::min(32, std::max(MIN_IO_BLOCKING_THREADS, numComputeThreads_) * 2);
	numThreads_ = numComputeThreads_ + numIOThreads;

	INFO_LOG(Log::System, "ThreadManager::Init(compute threads: %d, all: %d)", numComputeThreads_, numThreads_);

	for (int i = 0; i < numThreads_; i++) {
		TaskThreadContext *thread = new TaskThreadContext();
		thread->cancelled.store(false);
		thread->type = i < numComputeThreads_ ? TaskType::CPU_COMPUTE : TaskType::IO_BLOCKING;
		thread->index = i;
		thread->thread = std::thread(&WorkerThreadFunc, global_, thread);
		global_->threads_.push_back(thread);
	}
}

void ThreadManager::EnqueueTask(Task *task) {
#if !PPSSPP_PLATFORM(SWITCH)
	// libnx can't detach threads, so there dedicated tasks go to the IO blocking threads below.
	if (task->Type() == TaskType::DEDICATED_THREAD) {
		try {
			std::thread th([=](Task *task) {
				SetCurrentThreadName("DedicatedThreadTask");
				task->Run();
				task->Release();
			}, task);
			th.detach();
			return;
		} catch (const std::system_error &e) {
			// Out of threads or address space (seen on 32-bit). Fall back to the IO blocking threads.
			WARN_LOG(Log::System, "Couldn't start a dedicated thread (%s), queuing the task instead", e.what());
		}
	}
#endif

	_assert_msg_(IsInitialized(), "ThreadManager not initialized");

	size_t queueIndex = (size_t)task->Priority();
	int minThread;
	int maxThread;
	if (task->Type() == TaskType::CPU_COMPUTE) {
		// only the threads reserved for heavy compute.
		minThread = 0;
		maxThread = numComputeThreads_;
	} else {
		// Only IO blocking threads (to avoid starving compute threads.)
		minThread = numComputeThreads_;
		maxThread = numThreads_;
	}

	_assert_msg_(maxThread > minThread, "ThreadManager: no threads available for task type %d (was Init() called with 0 compute threads?)", (int)task->Type());

	// Find a thread with no outstanding work.
	_assert_(maxThread <= (int)global_->threads_.size());
	for (int threadNum = minThread; threadNum < maxThread; threadNum++) {
		TaskThreadContext *thread = global_->threads_[threadNum];
		if (thread->queue_size.load() == 0) {
			std::unique_lock<std::mutex> lock(thread->mutex);
			thread->private_queue[queueIndex].push_back(task);
			thread->queue_size++;
			thread->cond.notify_one();
			// Found it - done.
			return;
		}
	}

	// Still not scheduled? Put it on the global queue and notify a thread chosen by round-robin.
	// Not particularly scientific, but hopefully we should not run into this too much.
	{
		std::unique_lock<std::mutex> lock(global_->mutex);
		if (task->Type() == TaskType::CPU_COMPUTE) {
			global_->compute_queue[queueIndex].push_back(task);
			global_->compute_queue_size++;
		} else if (task->Type() == TaskType::IO_BLOCKING) {
			global_->io_queue[queueIndex].push_back(task);
			global_->io_queue_size++;
		} else {
			_assert_(false);
		}
	}

	int chosenIndex = global_->roundRobin++;
	chosenIndex = minThread + (chosenIndex % (maxThread - minThread));
	TaskThreadContext *&chosenThread = global_->threads_[chosenIndex];

	// Lock the thread to ensure it gets the message.
	std::unique_lock<std::mutex> lock(chosenThread->mutex);
	chosenThread->cond.notify_one();
}

void ThreadManager::EnqueueTaskOnThread(int threadNum, Task *task) {
	_assert_msg_(task->Type() != TaskType::DEDICATED_THREAD, "Dedicated thread tasks can't be put on specific threads");

	_assert_msg_(threadNum >= 0 && threadNum < (int)global_->threads_.size(), "Bad threadnum %d(/%d) or not initialized", threadNum, (int)global_->threads_.size());
	TaskThreadContext *thread = global_->threads_[threadNum];
	size_t queueIndex = (size_t)task->Priority();

	thread->queue_size++;

	std::unique_lock<std::mutex> lock(thread->mutex);
	thread->private_queue[queueIndex].push_back(task);
	thread->cond.notify_one();
}

int ThreadManager::GetNumLooperThreads() const {
	return numComputeThreads_;
}

bool ThreadManager::IsInitialized() const {
	return !global_->threads_.empty();
}
