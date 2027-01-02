#include "SearchModelAdapter.hpp"
#include "ModelSync.hpp"
#include "SlintString.hpp"

SearchModelAdapter::SearchModelAdapter()
	: model_(std::make_shared<slint::VectorModel<SearchResultRow>>())
{
}

void SearchModelAdapter::update(const std::vector<Presentation::SearchResultDto> &rows)
{
	std::vector<SearchResultRow> next;
	next.reserve(rows.size());
	for (const auto &row : rows)
	{
		SearchResultRow result{};
		result.id = SlintUi::toSharedString(row.id);
		result.name = SlintUi::toSharedString(row.name);
		result.size_label = SlintUi::toSharedString(row.sizeLabel);
		result.seeders_label = SlintUi::toSharedString(row.seedersLabel);
		result.leechers_label = SlintUi::toSharedString(row.leechersLabel);
		result.category = SlintUi::toSharedString(row.category);
		result.published_label = SlintUi::toSharedString(row.createdLabel);
		result.favorite = row.favorite;
		result.magnet_available = !row.magnetUri.empty();
		result.added = row.added;
		next.push_back(std::move(result));
	}
	SlintUi::syncModel(*model_, next);
}
