#pragma once

#include <slint.h>

#include <cstddef>
#include <vector>

namespace SlintUi
{
struct ModelChanges
{
	std::size_t changed = 0;
	std::size_t inserted = 0;
	std::size_t removed = 0;
};

// Makes the model match rows by touching only the rows that differ. Emptying
// and refilling a model shown in a ScrollView resizes its content, which
// restarts the scrollbar animation and redraws the window for nothing.
template <typename Row>
ModelChanges syncModel(slint::VectorModel<Row> &model, const std::vector<Row> &rows)
{
	ModelChanges changes;
	while (model.row_count() > rows.size())
	{
		model.erase(model.row_count() - 1);
		++changes.removed;
	}
	for (std::size_t index = 0; index < rows.size(); ++index)
	{
		if (index >= model.row_count())
		{
			model.push_back(rows[index]);
			++changes.inserted;
		}
		else if (model.row_data(index) != rows[index])
		{
			model.set_row_data(index, rows[index]);
			++changes.changed;
		}
	}
	return changes;
}
} // namespace SlintUi
