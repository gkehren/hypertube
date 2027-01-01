#include "SingleInstance.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <random>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace
{
constexpr std::size_t maxItems = 100;
constexpr std::uintmax_t maxRequestBytes = 1024 * 1024;
constexpr char itemSeparator = '\0';

bool startsWithIgnoringCase(std::string_view value, std::string_view prefix)
{
	return value.size() >= prefix.size()
		&& std::equal(prefix.begin(), prefix.end(), value.begin(), [](unsigned char left, unsigned char right) {
			return std::tolower(left) == std::tolower(right);
		});
}

std::optional<std::string> decodePercent(std::string_view value)
{
	const auto digit = [](char character) -> int {
		if (character >= '0' && character <= '9') return character - '0';
		if (character >= 'a' && character <= 'f') return character - 'a' + 10;
		if (character >= 'A' && character <= 'F') return character - 'A' + 10;
		return -1;
	};
	std::string decoded;
	for (std::size_t index = 0; index < value.size(); ++index)
	{
		if (value[index] != '%')
		{
			decoded += value[index];
			continue;
		}
		const int high = index + 2 < value.size() ? digit(value[index + 1]) : -1;
		const int low = index + 2 < value.size() ? digit(value[index + 2]) : -1;
		if (high < 0 || low < 0 || (high == 0 && low == 0))
			return std::nullopt;
		decoded += static_cast<char>(high * 16 + low);
		index += 2;
	}
	return decoded;
}

std::optional<std::string> pathFromFileUri(std::string_view uri)
{
	uri.remove_prefix(std::string_view("file://").size());
	if (startsWithIgnoringCase(uri, "localhost/"))
		uri.remove_prefix(std::string_view("localhost").size());
	if (uri.empty() || uri.front() != '/')
		return std::nullopt; // A file on another host.
	auto path = decodePercent(uri);
#ifdef _WIN32
	// file:///C:/file.torrent
	if (path && path->size() > 2 && (*path)[2] == ':')
		path->erase(0, 1);
#endif
	return path;
}
} // namespace

namespace Utils
{
bool isMagnetUri(std::string_view value)
{
	return startsWithIgnoringCase(value, "magnet:?");
}

std::vector<std::string> parseOpenArguments(const std::vector<std::string> &arguments,
	const std::filesystem::path &workingDirectory, std::vector<std::string> &rejected)
{
	std::vector<std::string> items;
	for (const auto &argument : arguments)
	{
		if (argument.empty())
			continue;
		if (items.size() >= maxItems)
		{
			rejected.push_back(argument);
			continue;
		}
		if (isMagnetUri(argument))
		{
			// The scheme is case-insensitive, but the rest of the application
			// expects it in lower case.
			items.push_back("magnet:?" + argument.substr(8));
			continue;
		}
		std::optional<std::string> path = argument;
		if (startsWithIgnoringCase(argument, "file://"))
			path = pathFromFileUri(argument);
		else if (argument.front() == '-' || argument.find("://") != std::string::npos)
			path = std::nullopt;
		if (!path)
		{
			rejected.push_back(argument);
			continue;
		}
		items.push_back((workingDirectory / *path).lexically_normal().string());
	}
	return items;
}

SingleInstance::SingleInstance(std::filesystem::path directory)
	: directory_(std::move(directory)), requestDirectory_(directory_ / "open-requests")
{
}

SingleInstance::~SingleInstance()
{
#ifdef _WIN32
	if (lock_)
		CloseHandle(lock_);
#else
	if (lock_ >= 0)
		close(lock_);
#endif
}

SingleInstance::LockResult SingleInstance::tryLock()
{
	std::error_code error;
	std::filesystem::create_directories(directory_, error);
	const auto path = directory_ / "hypertube.lock";
#ifdef _WIN32
	// No sharing: opening the file fails while another process holds it.
	HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE)
		return GetLastError() == ERROR_SHARING_VIOLATION ? LockResult::Busy : LockResult::Unavailable;
	lock_ = handle;
	return LockResult::Acquired;
#else
	// Close-on-exec: a file opener started by this process must not keep the lock.
	const int descriptor = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (descriptor < 0)
		return LockResult::Unavailable;
	if (flock(descriptor, LOCK_EX | LOCK_NB) != 0)
	{
		const int reason = errno;
		close(descriptor);
		return reason == EWOULDBLOCK ? LockResult::Busy : LockResult::Unavailable;
	}
	lock_ = descriptor;
	return LockResult::Acquired;
#endif
}

std::optional<std::filesystem::path> SingleInstance::writeRequest(const std::vector<std::string> &items) const
{
	std::error_code error;
	std::filesystem::create_directories(requestDirectory_, error);
	std::random_device random;
	const auto path = requestDirectory_ / (std::to_string(random()) + "-" + std::to_string(random()) + ".request");
	auto temporary = path;
	temporary += ".tmp";
	{
		std::ofstream output(temporary, std::ios::binary);
		for (const auto &item : items)
			output << item << itemSeparator;
		output.close();
		if (!output)
		{
			std::filesystem::remove(temporary, error);
			return std::nullopt;
		}
	}
	// The reader only sees complete files.
	std::filesystem::rename(temporary, path, error);
	if (error)
	{
		std::filesystem::remove(temporary, error);
		return std::nullopt;
	}
	return path;
}

SingleInstance::Status SingleInstance::acquire(const std::vector<std::string> &items, std::chrono::milliseconds timeout)
{
	LockResult lock = tryLock();
	if (lock == LockResult::Acquired)
		return Status::Primary;
	if (lock == LockResult::Unavailable)
		return Status::Unavailable;

	const auto request = writeRequest(items);
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while (std::chrono::steady_clock::now() < deadline)
	{
		std::error_code error;
		if (request && !std::filesystem::exists(*request, error) && !error)
			return Status::Forwarded;
		if (tryLock() == LockResult::Acquired)
		{
			// The caller still has the items and handles them itself.
			if (request)
				std::filesystem::remove(*request, error);
			return Status::Primary;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	// The caller reports a failure: the items must not open later on their own.
	std::error_code error;
	if (request && !std::filesystem::remove(*request, error) && !error)
		return Status::Forwarded; // Taken at the last moment.
	return Status::Unresponsive;
}

std::optional<std::vector<std::string>> SingleInstance::takeRequests()
{
	std::error_code error;
	std::filesystem::directory_iterator entries(requestDirectory_, error);
	if (error)
		return std::nullopt;

	std::vector<std::filesystem::path> paths;
	for (const std::filesystem::directory_iterator end; entries != end && !error; entries.increment(error))
	{
		if (entries->path().extension() == ".request")
			paths.push_back(entries->path());
	}

	std::optional<std::vector<std::string>> items;
	for (const auto &path : paths)
	{
		std::string content;
		const auto size = std::filesystem::file_size(path, error);
		if (!error && size <= maxRequestBytes)
		{
			std::ifstream input(path, std::ios::binary);
			content.assign(std::istreambuf_iterator<char>(input), {});
		}
		// A request that cannot be deleted would be replayed forever.
		if (!std::filesystem::remove(path, error) || error)
			continue;
		if (!items)
			items.emplace();
		for (std::size_t start = 0; start < content.size() && items->size() < maxItems;)
		{
			const auto end = content.find(itemSeparator, start);
			if (end == std::string::npos)
				break;
			if (end > start)
				items->push_back(content.substr(start, end - start));
			start = end + 1;
		}
	}
	return items;
}
} // namespace Utils
