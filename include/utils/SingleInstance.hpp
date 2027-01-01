#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Utils
{
/**
 * Converts command-line arguments into items to open.
 *
 * An item is a magnet URI or an absolute .torrent path: a running instance that
 * receives it may have another working directory. `file://` URIs are accepted
 * because Linux desktops pass them. Anything else is added to `rejected`.
 */
std::vector<std::string> parseOpenArguments(const std::vector<std::string> &arguments,
	const std::filesystem::path &workingDirectory, std::vector<std::string> &rejected);

bool isMagnetUri(std::string_view value);

/**
 * Keeps a single instance per configuration directory, so that two processes
 * never overwrite each other's settings and torrent list.
 *
 * The operating system releases the lock when the process ends, even after a
 * crash. A later instance leaves its items in a request directory, which the
 * first one reads periodically.
 */
class SingleInstance
{
public:
	enum class Status
	{
		Primary,      // This process owns the configuration directory.
		Forwarded,    // The running instance has taken the items.
		Unresponsive, // Another instance holds the lock but did not answer.
		Unavailable   // Locking is not possible here; there is no protection.
	};

	explicit SingleInstance(std::filesystem::path directory);
	~SingleInstance();
	SingleInstance(const SingleInstance &) = delete;
	SingleInstance &operator=(const SingleInstance &) = delete;

	// Takes over if the running instance exits while this one is waiting.
	Status acquire(const std::vector<std::string> &items, std::chrono::milliseconds timeout);

	// Items left by other instances. An engaged but empty result means that
	// another instance was started without anything to open.
	std::optional<std::vector<std::string>> takeRequests();

private:
	enum class LockResult
	{
		Acquired,
		Busy,
		Unavailable
	};

	LockResult tryLock();
	std::optional<std::filesystem::path> writeRequest(const std::vector<std::string> &items) const;

	std::filesystem::path directory_;
	std::filesystem::path requestDirectory_;
#ifdef _WIN32
	void *lock_ = nullptr;
#else
	int lock_ = -1;
#endif
};
} // namespace Utils
