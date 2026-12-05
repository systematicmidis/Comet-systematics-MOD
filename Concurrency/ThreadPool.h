#pragma once

#include <thread>
#include <functional>
#include <future>
#include <memory>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>

class ThreadPool
{
public:
	ThreadPool(size_t threadCount = std::thread::hardware_concurrency());
	~ThreadPool();

	void SubmitJob(std::function<void()> job);
	void WaitForAllJobs();

	// Hands back a future you can wait on, so several chunks can run at once and still be
	// joined individually (the note index uses this to build every key in parallel).
	std::future<void> SubmitJobWithFuture(std::function<void()> job);
	size_t WorkerCount() const { return workers.size(); }

private:
	void WorkerLoop();

	std::vector<std::thread> workers;
	std::queue<std::function<void()>> jobs;

	std::mutex queueMutex;
	std::condition_variable queueCV;
	std::condition_variable finishedCV;

	size_t activeJobs = 0;
	bool stopping = false;
};