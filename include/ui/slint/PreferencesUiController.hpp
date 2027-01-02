#pragma once

#include "DialogCoordinator.hpp"
#include "main-window.h"
#include "presentation/PreferencesController.hpp"

#include <memory>
#include <optional>
#include <string>

namespace SlintUi
{
// Edits a draft of the preferences in the window and saves it as a whole.
class PreferencesUiController
{
public:
	PreferencesUiController(Presentation::PreferencesController &preferences, NativePicker &picker, MainWindow &window);

	// Replaces the draft with the saved preferences.
	void load();
	void discard();
	void save();
	// Reports the outcome of a save started by save().
	void saveFinished(const Result &result);
	void testTorznab();
	void testProxy();
	void cancelTest();
	// Called regularly to follow the work in progress.
	void poll();
	void refreshCredentials();

	void browseDownloadPath();
	void addProfile();
	void updateProfile(int index, const ProfileRow &row);
	void removeProfile(int index);
	void addRule();
	void updateRule(int index, const RuleRow &row);
	void removeRule(int index);
	void addFolder();
	void updateFolder(int index, const WatchedFolderRow &row);
	void removeFolder(int index);
	// field: 0 for the watched folder, 1 for the destination, 2 for the archive.
	void browseFolder(int index, int field);

private:
	enum class Scope
	{
		Everything,
		Torznab,
		Proxy
	};
	struct Draft
	{
		PreferencesSettings settings;
		std::optional<std::string> torznabKey;
		std::optional<std::string> proxyPassword;
	};

	// Reads the window, and shows an error next to each invalid field.
	std::optional<Draft> collect(Scope scope);
	Result readSchedule(BandwidthPlan &plan) const;
	void clearErrors();
	void showMessage(NoticeLevel level, const std::string &message);
	void showTest(const Result &started, const char *message);
	void showProfileNames();
	void markDirty();

	Presentation::PreferencesController &preferences_;
	NativePicker &picker_;
	MainWindow &window_;
	std::shared_ptr<slint::VectorModel<ProfileRow>> profiles_;
	std::shared_ptr<slint::VectorModel<RuleRow>> rules_;
	std::shared_ptr<slint::VectorModel<WatchedFolderRow>> folders_;
	std::shared_ptr<slint::VectorModel<slint::SharedString>> profileNames_;
};
} // namespace SlintUi
