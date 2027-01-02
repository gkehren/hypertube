#include "PreferencesUiController.hpp"

#include "BandwidthController.hpp"
#include "CredentialStore.hpp"
#include "ModelSync.hpp"
#include "SearchEngine.hpp"
#include "SlintString.hpp"
#include "WatchedFolderService.hpp"
#include "presentation/UiFormatters.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <utility>
#include <vector>

namespace Format = Presentation::UiFormatters;

namespace
{
constexpr std::array proxyTypes{"socks5", "http"};
constexpr const char *torznabAccount = "torznab_api_key";
constexpr const char *proxyAccount = "proxy_password";

// The fields of a row keep what the user types, so a row that moves to another
// position would show the text of the previous one. A new model rebuilds them.
template <typename Row>
std::shared_ptr<slint::VectorModel<Row>> withoutRow(const slint::VectorModel<Row> &model, int removed)
{
	std::vector<Row> rows;
	for (std::size_t index = 0; index < model.row_count(); ++index)
		if (static_cast<int>(index) != removed)
			rows.push_back(*model.row_data(index));
	return std::make_shared<slint::VectorModel<Row>>(std::move(rows));
}

template <typename Row>
bool contains(const slint::VectorModel<Row> &model, int index)
{
	return index >= 0 && static_cast<std::size_t>(index) < model.row_count();
}

std::array<bool RuleRow::*, 7> dayFields()
{
	return {&RuleRow::monday, &RuleRow::tuesday, &RuleRow::wednesday, &RuleRow::thursday, &RuleRow::friday,
		&RuleRow::saturday, &RuleRow::sunday};
}

ProfileRow toRow(const BandwidthProfile &profile)
{
	ProfileRow row{};
	row.id = SlintUi::toSharedString(profile.id);
	row.name = SlintUi::toSharedString(profile.name);
	row.download_limit = SlintUi::toSharedString(Format::formatSpeedLimit(profile.downloadLimit));
	row.upload_limit = SlintUi::toSharedString(Format::formatSpeedLimit(profile.uploadLimit));
	return row;
}

RuleRow toRow(const BandwidthRule &rule, const std::vector<BandwidthProfile> &profiles)
{
	RuleRow row{};
	const auto days = dayFields();
	for (std::size_t day = 0; day < days.size(); ++day)
		row.*days[day] = (rule.days >> day & 1) != 0;
	row.start = SlintUi::toSharedString(Format::formatTimeOfDay(rule.startMinute));
	row.end = SlintUi::toSharedString(Format::formatTimeOfDay(rule.endMinute));
	const auto profile = std::find_if(profiles.begin(), profiles.end(),
		[&rule](const BandwidthProfile &candidate) { return candidate.id == rule.profileId; });
	row.profile = profile == profiles.end() ? -1 : static_cast<int>(std::distance(profiles.begin(), profile));
	row.enabled = rule.enabled;
	return row;
}

WatchedFolderRow toRow(const WatchedFolder &folder)
{
	WatchedFolderRow row{};
	row.path = SlintUi::toSharedString(folder.path);
	row.download_path = SlintUi::toSharedString(folder.downloadPath);
	row.action = static_cast<int>(folder.action);
	row.archive_path = SlintUi::toSharedString(folder.archivePath);
	row.enabled = folder.enabled;
	row.recursive = folder.recursive;
	row.start_paused = folder.startPaused;
	return row;
}

WatchedFolder fromRow(const WatchedFolderRow &row)
{
	WatchedFolder folder;
	folder.path = SlintUi::toStdString(row.path);
	folder.downloadPath = SlintUi::toStdString(row.download_path);
	folder.action = static_cast<WatchedFolderAction>(std::clamp(row.action, 0, 2));
	folder.archivePath = SlintUi::toStdString(row.archive_path);
	folder.enabled = row.enabled;
	folder.recursive = row.recursive;
	folder.startPaused = row.start_paused;
	return folder;
}
} // namespace

namespace SlintUi
{
PreferencesUiController::PreferencesUiController(Presentation::PreferencesController &preferences,
	NativePicker &picker, MainWindow &window)
	: preferences_(preferences), picker_(picker), window_(window),
	  profileNames_(std::make_shared<slint::VectorModel<slint::SharedString>>())
{
	const auto &store = window_.global<PreferencesStore>();
	store.set_proxy_types(std::make_shared<slint::VectorModel<slint::SharedString>>(
		std::vector<slint::SharedString>{"SOCKS5", "HTTP"}));
	store.set_profile_names(profileNames_);
}

void PreferencesUiController::load()
{
	const auto settings = preferences_.current();
	const auto &store = window_.global<PreferencesStore>();
	store.set_download_path(toSharedString(settings.downloadPath));
	store.set_max_downloads(toSharedString(std::to_string(settings.engine.maxActiveDownloads)));
	store.set_max_seeds(toSharedString(std::to_string(settings.engine.maxActiveSeeds)));
	store.set_seed_ratio(toSharedString(Format::formatShareRatioLimit(settings.engine.seedRatioPercent)));
	store.set_download_limit(toSharedString(Format::formatSpeedLimit(settings.downloadSpeedLimit)));
	store.set_upload_limit(toSharedString(Format::formatSpeedLimit(settings.uploadSpeedLimit)));
	store.set_listen_port(toSharedString(std::to_string(settings.engine.listenPort)));
	store.set_max_connections(toSharedString(std::to_string(settings.engine.maxConnections)));
	store.set_enable_dht(settings.enableDht);
	store.set_enable_upnp(settings.enableUpnp);
	store.set_enable_natpmp(settings.enableNatPmp);
	store.set_proxy_enabled(settings.proxyEnabled);
	store.set_proxy_type(settings.proxyType == "http" ? 1 : 0);
	store.set_proxy_host(toSharedString(settings.proxyHost));
	store.set_proxy_port(toSharedString(std::to_string(settings.proxyPort)));
	store.set_proxy_username(toSharedString(settings.proxyUsername));
	store.set_proxy_password(slint::SharedString());
	store.set_clear_proxy_password(false);
	store.set_torznab_enabled(settings.torznabEnabled);
	store.set_torznab_url(toSharedString(settings.torznabUrl));
	store.set_torznab_key(slint::SharedString());
	store.set_clear_torznab_key(false);

	profiles_ = std::make_shared<slint::VectorModel<ProfileRow>>();
	for (const auto &profile : settings.bandwidth.profiles)
		profiles_->push_back(toRow(profile));
	rules_ = std::make_shared<slint::VectorModel<RuleRow>>();
	for (const auto &rule : settings.bandwidth.rules)
		rules_->push_back(toRow(rule, settings.bandwidth.profiles));
	folders_ = std::make_shared<slint::VectorModel<WatchedFolderRow>>();
	for (const auto &folder : settings.watchedFolders)
		folders_->push_back(toRow(folder));
	showProfileNames();
	store.set_schedule_enabled(settings.bandwidth.scheduleEnabled);
	store.set_profiles(profiles_);
	store.set_rules(rules_);
	store.set_folders(folders_);

	clearErrors();
	refreshCredentials();
	store.set_dirty(false);
}

void PreferencesUiController::discard()
{
	load();
	showMessage(NoticeLevel::Info, {});
}

void PreferencesUiController::showMessage(NoticeLevel level, const std::string &message)
{
	const auto &store = window_.global<PreferencesStore>();
	store.set_message_level(level);
	store.set_message(toSharedString(message));
}

void PreferencesUiController::markDirty()
{
	window_.global<PreferencesStore>().set_dirty(true);
}

void PreferencesUiController::showProfileNames()
{
	std::vector<slint::SharedString> names;
	for (std::size_t index = 0; index < profiles_->row_count(); ++index)
		names.push_back(profiles_->row_data(index)->name);
	syncModel(*profileNames_, names);
}

void PreferencesUiController::clearErrors()
{
	const auto &store = window_.global<PreferencesStore>();
	const slint::SharedString none;
	store.set_download_path_error(none);
	store.set_max_downloads_error(none);
	store.set_max_seeds_error(none);
	store.set_seed_ratio_error(none);
	store.set_download_limit_error(none);
	store.set_upload_limit_error(none);
	store.set_schedule_error(none);
	store.set_listen_port_error(none);
	store.set_max_connections_error(none);
	store.set_proxy_host_error(none);
	store.set_proxy_port_error(none);
	store.set_folders_error(none);
	store.set_torznab_url_error(none);
}

Result PreferencesUiController::readSchedule(BandwidthPlan &plan) const
{
	plan = {};
	plan.scheduleEnabled = window_.global<PreferencesStore>().get_schedule_enabled();
	for (std::size_t index = 0; index < profiles_->row_count(); ++index)
	{
		const auto row = *profiles_->row_data(index);
		BandwidthProfile profile;
		profile.id = toStdString(row.id);
		profile.name = toStdString(row.name);
		const std::string owner = profile.name.empty() ? "Profile " + std::to_string(index + 1) : profile.name;
		if (const Result limit = Format::parseSpeedLimit(toStdString(row.download_limit), profile.downloadLimit); !limit)
			return Result::Failure(owner + ", download: " + limit.message, limit.code);
		if (const Result limit = Format::parseSpeedLimit(toStdString(row.upload_limit), profile.uploadLimit); !limit)
			return Result::Failure(owner + ", upload: " + limit.message, limit.code);
		plan.profiles.push_back(std::move(profile));
	}
	const auto days = dayFields();
	for (std::size_t index = 0; index < rules_->row_count(); ++index)
	{
		const auto row = *rules_->row_data(index);
		const std::string owner = "Rule " + std::to_string(index + 1);
		if (row.profile < 0 || static_cast<std::size_t>(row.profile) >= plan.profiles.size())
			return Result::Failure(owner + " has no profile. Choose one.", ResultCode::InvalidInput);
		BandwidthRule rule;
		rule.days = 0;
		for (std::size_t day = 0; day < days.size(); ++day)
			if (row.*days[day])
				rule.days = static_cast<std::uint8_t>(rule.days | 1U << day);
		if (const Result time = Format::parseTimeOfDay(toStdString(row.start), rule.startMinute); !time)
			return Result::Failure(owner + ": " + time.message, time.code);
		if (const Result time = Format::parseTimeOfDay(toStdString(row.end), rule.endMinute); !time)
			return Result::Failure(owner + ": " + time.message, time.code);
		rule.profileId = plan.profiles[static_cast<std::size_t>(row.profile)].id;
		rule.enabled = row.enabled;
		plan.rules.push_back(std::move(rule));
	}
	return BandwidthController::validate(plan);
}

std::optional<PreferencesUiController::Draft> PreferencesUiController::collect(Scope scope)
{
	const auto &store = window_.global<PreferencesStore>();
	clearErrors();

	std::optional<PreferencesSection> firstInvalid;
	const auto check = [&](const Result &result, PreferencesSection section, auto showError)
	{
		if (result)
			return;
		showError(toSharedString(result.message));
		if (!firstInvalid)
			firstInvalid = section;
	};

	Draft draft;
	auto &settings = draft.settings;
	settings = preferences_.current();
	if (scope == Scope::Everything)
	{
		settings.downloadPath = toStdString(store.get_download_path());
		check(settings.downloadPath.empty() ? Result::Failure("Choose a folder", ResultCode::InvalidInput) : Result::Success(),
			PreferencesSection::General, [&](const auto &error) { store.set_download_path_error(error); });
		check(Format::parseWholeNumber("This", toStdString(store.get_max_downloads()), 1, 1000, settings.engine.maxActiveDownloads),
			PreferencesSection::General, [&](const auto &error) { store.set_max_downloads_error(error); });
		check(Format::parseWholeNumber("This", toStdString(store.get_max_seeds()), 1, 1000, settings.engine.maxActiveSeeds),
			PreferencesSection::General, [&](const auto &error) { store.set_max_seeds_error(error); });
		check(Format::parseShareRatio(toStdString(store.get_seed_ratio()), settings.engine.seedRatioPercent),
			PreferencesSection::General, [&](const auto &error) { store.set_seed_ratio_error(error); });
		check(Format::parseSpeedLimit(toStdString(store.get_download_limit()), settings.downloadSpeedLimit),
			PreferencesSection::Speed, [&](const auto &error) { store.set_download_limit_error(error); });
		check(Format::parseSpeedLimit(toStdString(store.get_upload_limit()), settings.uploadSpeedLimit),
			PreferencesSection::Speed, [&](const auto &error) { store.set_upload_limit_error(error); });
		check(readSchedule(settings.bandwidth), PreferencesSection::Speed,
			[&](const auto &error) { store.set_schedule_error(error); });
		check(Format::parseWholeNumber("The port", toStdString(store.get_listen_port()), 1, 65535, settings.engine.listenPort),
			PreferencesSection::Connection, [&](const auto &error) { store.set_listen_port_error(error); });
		check(Format::parseWholeNumber("This", toStdString(store.get_max_connections()), 2, 65535, settings.engine.maxConnections),
			PreferencesSection::Connection, [&](const auto &error) { store.set_max_connections_error(error); });
		settings.enableDht = store.get_enable_dht();
		settings.enableUpnp = store.get_enable_upnp();
		settings.enableNatPmp = store.get_enable_natpmp();
		settings.watchedFolders.clear();
		for (std::size_t index = 0; index < folders_->row_count(); ++index)
			settings.watchedFolders.push_back(fromRow(*folders_->row_data(index)));
		check(WatchedFolderService::validate(settings.watchedFolders), PreferencesSection::Automation,
			[&](const auto &error) { store.set_folders_error(error); });
	}

	settings.proxyEnabled = store.get_proxy_enabled();
	settings.proxyType = proxyTypes[store.get_proxy_type() == 1 ? 1 : 0];
	settings.proxyHost = toStdString(store.get_proxy_host());
	settings.proxyUsername = toStdString(store.get_proxy_username());
	const Result port = Format::parseWholeNumber("The port", toStdString(store.get_proxy_port()), 1, 65535, settings.proxyPort);
	if (settings.proxyEnabled)
	{
		check(port, PreferencesSection::Connection, [&](const auto &error) { store.set_proxy_port_error(error); });
		check(settings.proxyHost.empty() ? Result::Failure("Enter the address of the proxy", ResultCode::InvalidInput)
			: SearchEngine::validateProxyConfig(true, settings.proxyType, settings.proxyHost, settings.proxyPort),
			PreferencesSection::Connection, [&](const auto &error) { store.set_proxy_host_error(error); });
	}

	if (scope != Scope::Proxy)
	{
		settings.torznabEnabled = store.get_torznab_enabled();
		settings.torznabUrl = toStdString(store.get_torznab_url());
		if (settings.torznabEnabled)
			check(SearchEngine::validateTorznabConfig(settings.torznabUrl), PreferencesSection::Search,
				[&](const auto &error) { store.set_torznab_url_error(error); });
	}

	if (firstInvalid)
	{
		store.set_section(*firstInvalid);
		showMessage(NoticeLevel::Error, "Correct the fields in red first.");
		return std::nullopt;
	}

	// Absent keeps the stored secret, empty removes it.
	const auto secret = [](bool clear, const std::string &typed)
	{
		return !typed.empty() ? std::optional(typed) : clear ? std::optional(std::string()) : std::nullopt;
	};
	draft.torznabKey = secret(store.get_clear_torznab_key(), toStdString(store.get_torznab_key()));
	draft.proxyPassword = secret(store.get_clear_proxy_password(), toStdString(store.get_proxy_password()));
	return draft;
}

void PreferencesUiController::save()
{
	auto draft = collect(Scope::Everything);
	if (!draft)
		return;
	const auto &store = window_.global<PreferencesStore>();
	const Result started = preferences_.beginSave(draft->settings, std::move(draft->torznabKey),
		std::move(draft->proxyPassword));
	if (!started)
	{
		showMessage(NoticeLevel::Error, started.message);
		return;
	}
	store.set_saving(true);
	// Changes made from now on belong to the next save.
	store.set_dirty(false);
	showMessage(NoticeLevel::Info, "Saving…");
}

void PreferencesUiController::saveFinished(const Result &result)
{
	const auto &store = window_.global<PreferencesStore>();
	store.set_saving(false);
	if (!result)
	{
		markDirty();
		showMessage(NoticeLevel::Error, result.message);
		return;
	}
	refreshCredentials();
	if (!store.get_dirty())
		load();
	showMessage(NoticeLevel::Success, "Changes saved.");
}

void PreferencesUiController::refreshCredentials()
{
	const auto &store = window_.global<PreferencesStore>();
	store.set_torznab_key_stored(Utils::CredentialStore::hasStoredCredential(torznabAccount));
	store.set_proxy_password_stored(Utils::CredentialStore::hasStoredCredential(proxyAccount));
}

void PreferencesUiController::showTest(const Result &started, const char *message)
{
	window_.global<PreferencesStore>().set_testing(static_cast<bool>(started));
	showMessage(started ? NoticeLevel::Info : NoticeLevel::Error, started ? message : started.message);
}

void PreferencesUiController::testTorznab()
{
	if (preferences_.isConnectionTestRunning())
		return;
	if (const auto draft = collect(Scope::Torznab))
		showTest(preferences_.beginConnectionTest(draft->settings, draft->torznabKey, draft->proxyPassword),
			"Testing the connection…");
}

void PreferencesUiController::testProxy()
{
	if (preferences_.isConnectionTestRunning())
		return;
	if (const auto draft = collect(Scope::Proxy))
		showTest(preferences_.beginProxyConnectionTest(draft->settings, draft->proxyPassword), "Testing the proxy…");
}

void PreferencesUiController::cancelTest()
{
	preferences_.cancelConnectionTest();
}

void PreferencesUiController::poll()
{
	if (const auto result = preferences_.pollConnectionTest())
	{
		window_.global<PreferencesStore>().set_testing(false);
		const bool cancelled = result->code == ResultCode::Cancelled;
		showMessage(*result ? NoticeLevel::Success : cancelled ? NoticeLevel::Info : NoticeLevel::Error,
			cancelled ? "The test was stopped." : result->message.empty() ? "The connection works." : result->message);
	}
}

void PreferencesUiController::browseDownloadPath()
{
	picker_.pickDirectory([this](const DialogSelection &selection) {
		if (selection.status == DialogSelectionStatus::Selected && selection.path)
		{
			window_.global<PreferencesStore>().set_download_path(toSharedString(selection.path->string()));
			markDirty();
		}
		else if (selection.status != DialogSelectionStatus::Cancelled)
			showMessage(NoticeLevel::Warning, selection.message);
	});
}

void PreferencesUiController::addProfile()
{
	std::set<std::string> ids;
	for (std::size_t index = 0; index < profiles_->row_count(); ++index)
		ids.insert(toStdString(profiles_->row_data(index)->id));
	int number = static_cast<int>(ids.size()) + 1;
	while (ids.contains("profile-" + std::to_string(number)))
		++number;
	BandwidthProfile profile;
	profile.id = "profile-" + std::to_string(number);
	profile.name = "Profile " + std::to_string(number);
	profile.downloadLimit = 1024 * 1024;
	profile.uploadLimit = 256 * 1024;
	profiles_->push_back(toRow(profile));
	showProfileNames();
	markDirty();
}

void PreferencesUiController::updateProfile(int index, const ProfileRow &row)
{
	if (!contains(*profiles_, index))
		return;
	profiles_->set_row_data(static_cast<std::size_t>(index), row);
	showProfileNames();
	markDirty();
}

void PreferencesUiController::removeProfile(int index)
{
	if (!contains(*profiles_, index))
		return;
	profiles_ = withoutRow(*profiles_, index);
	window_.global<PreferencesStore>().set_profiles(profiles_);
	showProfileNames();
	// The rules refer to the position of their profile.
	for (std::size_t position = 0; position < rules_->row_count(); ++position)
	{
		auto rule = *rules_->row_data(position);
		rule.profile = rule.profile == index ? -1 : rule.profile > index ? rule.profile - 1 : rule.profile;
		rules_->set_row_data(position, rule);
	}
	markDirty();
}

void PreferencesUiController::addRule()
{
	BandwidthRule rule;
	rule.days = 0x1f;
	rule.startMinute = 9 * 60;
	rule.endMinute = 18 * 60;
	auto row = toRow(rule, {});
	row.profile = profiles_->row_count() > 0 ? 0 : -1;
	// The first rule would do nothing without the schedule.
	if (rules_->row_count() == 0)
		window_.global<PreferencesStore>().set_schedule_enabled(true);
	rules_->push_back(row);
	markDirty();
}

void PreferencesUiController::updateRule(int index, const RuleRow &row)
{
	if (!contains(*rules_, index))
		return;
	rules_->set_row_data(static_cast<std::size_t>(index), row);
	markDirty();
}

void PreferencesUiController::removeRule(int index)
{
	if (!contains(*rules_, index))
		return;
	rules_ = withoutRow(*rules_, index);
	window_.global<PreferencesStore>().set_rules(rules_);
	markDirty();
}

void PreferencesUiController::addFolder()
{
	picker_.pickDirectory([this](const DialogSelection &selection) {
		if (selection.status == DialogSelectionStatus::Cancelled)
			return;
		// Without a picker on this system, the path is typed instead.
		WatchedFolder folder;
		if (selection.path)
			folder.path = selection.path->string();
		folders_->push_back(toRow(folder));
		markDirty();
	});
}

void PreferencesUiController::updateFolder(int index, const WatchedFolderRow &row)
{
	if (!contains(*folders_, index))
		return;
	folders_->set_row_data(static_cast<std::size_t>(index), row);
	markDirty();
}

void PreferencesUiController::removeFolder(int index)
{
	if (!contains(*folders_, index))
		return;
	folders_ = withoutRow(*folders_, index);
	window_.global<PreferencesStore>().set_folders(folders_);
	markDirty();
}

void PreferencesUiController::browseFolder(int index, int field)
{
	picker_.pickDirectory([this, index, field, rows = folders_](const DialogSelection &selection) {
		// A folder was removed meanwhile, so the index may be the one of another.
		if (rows != folders_)
			return;
		if (selection.status != DialogSelectionStatus::Selected || !selection.path || !contains(*folders_, index))
		{
			if (selection.status != DialogSelectionStatus::Cancelled)
				showMessage(NoticeLevel::Warning, selection.message);
			return;
		}
		auto row = *folders_->row_data(static_cast<std::size_t>(index));
		(field == 0 ? row.path : field == 1 ? row.download_path : row.archive_path) = toSharedString(selection.path->string());
		folders_->set_row_data(static_cast<std::size_t>(index), row);
		// Rebuilds the rows, so that a field already edited shows the new path.
		folders_ = withoutRow(*folders_, -1);
		window_.global<PreferencesStore>().set_folders(folders_);
		markDirty();
	});
}
} // namespace SlintUi
