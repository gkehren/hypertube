#include "MainWindowFactory.hpp"
#include "SlintAppController.hpp"

#include <curl/curl.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "App.hpp"
#include "AppPaths.hpp"
#include "SingleInstance.hpp"

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; ++i)
	{
		const std::string_view arg(argv[i]);
		if (arg == "--version" || arg == "-v")
		{
#ifdef HYPERTUBE_VERSION
			std::cout << "Hypertube " << HYPERTUBE_VERSION << std::endl;
#else
			std::cout << "Hypertube 0.1.0" << std::endl;
#endif
			return 0;
		}
	}

	std::error_code directoryError;
	std::vector<std::string> rejected;
	const auto items = Utils::parseOpenArguments(std::vector<std::string>(argv + (argc > 0 ? 1 : 0), argv + argc),
		std::filesystem::current_path(directoryError), rejected);
	for (const auto &argument : rejected)
		std::cerr << "Ignored argument: " << argument << std::endl;

	// Held until the process ends, after the last configuration write.
	Utils::SingleInstance instance(Utils::AppPaths::configDirectory());
	switch (instance.acquire(items, std::chrono::seconds(15)))
	{
	case Utils::SingleInstance::Status::Primary:
		break;
	case Utils::SingleInstance::Status::Forwarded:
		std::cout << "Hypertube is already running; the request was sent to it." << std::endl;
		return 0;
	case Utils::SingleInstance::Status::Unresponsive:
		std::cerr << "Hypertube is already running but is not responding." << std::endl;
		return 1;
	case Utils::SingleInstance::Status::Unavailable:
		std::cerr << "Warning: the configuration directory cannot be locked; do not start Hypertube twice." << std::endl;
		break;
	}

	if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
	{
		std::cerr << "Failed to initialize cURL" << std::endl;
		return 1;
	}

	int exitCode = 0;
	try
	{
		App app;
		Result initResult = app.initialize();
		if (!initResult)
		{
			std::cerr << "Fatal initialization error: " << initResult.message << std::endl;
			curl_global_cleanup();
			return 1;
		}
		int controllerExitCode = 0;
		{
			auto window = SlintUi::createMainWindow();
			SlintAppController controller(app, window);
			controller.bind();
			controller.queueExternalItems(items);
			controller.setExternalItemSource([&instance] { return instance.takeRequests(); });
			controller.start();
			window->run();

			const Result stopResult = controller.stop();
			if (!stopResult)
			{
				std::cerr << "Failed to finalize Slint preferences: " << stopResult.message << std::endl;
				controllerExitCode = 1;
			}
		}
		app.shutdown();
		exitCode = controllerExitCode;
	}
	catch (const std::exception &error)
	{
		std::cerr << "An error occurred: " << error.what() << std::endl;
		exitCode = 1;
	}

	curl_global_cleanup();
	return exitCode;
}
