#include "LogModelAdapter.hpp"
#include "ModelSync.hpp"
#include "SlintString.hpp"

LogModelAdapter::LogModelAdapter()
	: model_(std::make_shared<slint::VectorModel<LogRow>>())
{
}

void LogModelAdapter::update(const std::vector<Presentation::LogRowDto> &rows)
{
	std::vector<LogRow> next;
	next.reserve(rows.size());
	for (const auto &row : rows)
	{
		LogRow result{};
		result.timestamp = SlintUi::toSharedString(row.timestamp);
		result.level = SlintUi::toSharedString(row.level);
		result.category = SlintUi::toSharedString(row.category);
		result.message = SlintUi::toSharedString(row.message);
		result.severity = row.severity;
		next.push_back(std::move(result));
	}
	SlintUi::syncModel(*model_, next);
}
