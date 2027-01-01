#pragma once

#include "ConfigManager.hpp"
#include "Result.hpp"

#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

class TorrentManager;
class SearchEngine;
struct ConnectionTestCancellation;

#include "CredentialStore.hpp"

namespace Presentation
{
class PreferencesController
{
public:
	using ThemeCallback = std::function<void(int)>;
	// Applies the settings owned by other services, the speed limits included.
	// A failure rolls the whole save back. Without it, the controller applies the
	// speed limits itself.
	using AutomationCallback = std::function<Result(const PreferencesSettings &)>;
	void setAutomationCallback(AutomationCallback callback) { automationCallback_ = std::move(callback); }
	struct CredentialStoreOps
	{
		std::function<Result(const std::string &, const std::string &)> store;
		std::function<Result(const std::string &)> erase;
		std::function<Utils::CredentialStore::CredentialLoadResult(const std::string &)> load;
	};
	enum class SaveKind
	{
		None,
		Preferences,
		UiState
	};

	PreferencesController(TorrentManager &torrentManager, SearchEngine &searchEngine,
		ConfigManager &configManager, ThemeCallback themeCallback = {}, CredentialStoreOps credentialStore = {},
		std::string settingsPath = {});
	~PreferencesController();

	PreferencesSettings current() const;
	bool isSaving() const { return pendingSave_.has_value() || pendingCredentialRollback_.has_value(); }
	bool isConnectionTestRunning() const { return pendingConnectionTest_.has_value(); }
	SaveKind saveKind() const { return pendingSave_ ? pendingSaveKind_ : SaveKind::None; }
	SaveKind lastCompletedSaveKind() const { return lastCompletedSaveKind_; }
	Result beginSave(const PreferencesSettings &settings,
		std::optional<std::string> torznabApiKey = std::nullopt,
		std::optional<std::string> proxyPassword = std::nullopt);
	Result beginConnectionTest(const PreferencesSettings &settings,
		std::optional<std::string> torznabApiKey = std::nullopt,
		std::optional<std::string> proxyPassword = std::nullopt);
	Result beginProxyConnectionTest(const PreferencesSettings &settings,
		std::optional<std::string> proxyPassword = std::nullopt);
	std::optional<Result> pollConnectionTest();
	Result waitForConnectionTest();
	Result cancelConnectionTest();
	// UI-only saves deliberately skip network validation and credential access.
	// If a network transaction is already in flight, the newest UI snapshot is
	// queued and committed immediately after it completes.
	Result beginUiStateSave(const PreferencesSettings &settings);
	std::optional<Result> pollSave();
	Result waitForSave();
	Result applyRuntime(const PreferencesSettings &settings);

private:
	TorrentManager &torrentManager;
	SearchEngine &searchEngine;
	ConfigManager &configManager;
	ThemeCallback themeCallback;
	CredentialStoreOps credentialStore;
	AutomationCallback automationCallback_;
	std::string settingsPath_;
	std::optional<SaveHandle> pendingSave_;
	struct ConnectionTestState
	{
		mutable std::mutex mutex;
		std::optional<Result> result;
	};
	struct ConnectionTestOperation
	{
		std::shared_ptr<ConnectionTestCancellation> cancellation;
		std::shared_ptr<ConnectionTestState> state;
		std::thread worker;
	};
	std::optional<ConnectionTestOperation> pendingConnectionTest_;
	std::optional<std::shared_future<Result>> pendingCredentialRollback_;
	SaveKind pendingSaveKind_ = SaveKind::None;
	SaveKind lastCompletedSaveKind_ = SaveKind::None;
	std::optional<PreferencesSettings> queuedUiState_;
	PreferencesSettings pendingPreferences_;
	PreferencesSettings previousPreferences_;
	std::optional<std::string> previousTorznabCredential_;
	std::optional<std::string> previousProxyCredential_;
	std::optional<std::string> runtimeTorznabCredential_;
	std::string runtimeProxyCredential_;
	bool torznabCredentialChanged_ = false;
	bool proxyCredentialChanged_ = false;

	Result finishSave(const Result &saveResult);
	enum class ConnectionTestKind
	{
		Torznab,
		Proxy
	};
	Result beginConnectionTest(ConnectionTestKind kind, const PreferencesSettings &settings,
		std::optional<std::string> torznabApiKey, std::optional<std::string> proxyPassword);
	std::optional<Result> takeConnectionTestResult(bool wait);
	Result beginUiStateSaveNow(const PreferencesSettings &settings);
	const std::string &settingsPath() const;
	Result applyUiRuntime(const PreferencesSettings &settings);
	PreferencesSettings mergeUiStateIntoCurrent(const PreferencesSettings &uiState) const;
};
} // namespace Presentation
