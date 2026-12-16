#pragma once
// parallelFor: an index loop on worker threads; the first exception is rethrown to the caller.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace lodlite {

// The thread count to use: the one asked for, else one per core.
inline unsigned threadCount(unsigned requested = 0)
{
	return requested ? requested : std::max(1u, std::thread::hardware_concurrency());
}

// fn(i) for each i in [0, n), on up to threadCount(threads) threads, in no set order. The first
// exception stops the others (items already fetched finish) and is rethrown here.
template <class F>
void parallelFor(size_t n, unsigned threads, F&& fn)
{
	std::atomic<size_t> next{0};
	std::exception_ptr failure;
	std::mutex failureMutex;
	{
		std::vector<std::jthread> workers;
		const size_t count = std::min<size_t>(threadCount(threads), n);
		for (size_t t = 0; t < count; ++t)
			workers.emplace_back([&] {
				for (size_t i; (i = next++) < n;) {
					try {
						fn(i);
					} catch (...) {
						std::lock_guard lock(failureMutex);
						if (!failure)
							failure = std::current_exception();
						next = n;
						return;
					}
				}
			});
	}
	if (failure)
		std::rethrow_exception(failure);
}

}
