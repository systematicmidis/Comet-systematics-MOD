#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class Progress
{
public:
	Progress(const char* name) : name(name) {}

	// The loading dialog draws on the UI thread while the loader parses on the loading
	// thread. Every access below is guarded, and the reader gets a copy instead of a
	// reference into the loader, so a long load can't be crashed by the dialog reading
	// a name or a bar that is being replaced at that moment.
	std::string GetName()
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		return name;
	}

	int GetBarCount()
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		return (int)bars.size();
	}

	// Evaluated while the lock is held: ClearBars() cannot free a bar function while the
	// dialog is calling it, and the state the bar reads is still owned by the loader.
	double GetBarValue(int index)
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		if (index < 0 || index >= (int)bars.size()) return 0.0;
		return bars[(size_t)index]();
	}

	virtual void Stop() { hasStopped = true; }

	std::atomic<bool> hasStopped = false;

	void SetName(const char* name)
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		this->name = name;
	}

	void AddBar(std::function<double()> bar)
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		bars.push_back(std::move(bar));
	}

	void ClearBars()
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		bars.clear();
	}
protected:
	bool RemoveBar(std::function<double()> bar)
	{
		std::lock_guard<std::mutex> lock(stateMutex);
		for (int i = 0; i < bars.size(); i++)
		{
			if (bars[i].target_type() == bar.target_type())
			{
				bars.erase(bars.begin() + i);
				return true;
			}
		}
		return false;
	}
private:
	std::mutex stateMutex;
	std::string name;
	std::vector<std::function<double()>> bars;
};
