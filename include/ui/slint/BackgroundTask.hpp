#pragma once

#include <slint.h>

#include <memory>
#include <thread>
#include <utility>

namespace SlintUi
{
// False once the controllers are going away. Only the UI thread writes it.
using AliveFlag = std::shared_ptr<bool>;

// Runs work on a thread of its own, then done(result) on the UI thread.
//
// The thread is detached because the work may wait for a person or for a
// network drive, which must not hold the exit of the application back. It may
// therefore only use what it captured by value. The result is dropped when the
// controllers are gone.
template <typename Work, typename Done>
void runInBackground(const AliveFlag &alive, Work work, Done done)
{
	std::thread([guard = std::weak_ptr<bool>(alive), work = std::move(work), done = std::move(done)]() mutable {
		auto result = work();
		slint::invoke_from_event_loop([guard = std::move(guard), done = std::move(done), result = std::move(result)]() mutable {
			if (const auto flag = guard.lock(); flag && *flag)
				done(std::move(result));
		});
	}).detach();
}
} // namespace SlintUi
