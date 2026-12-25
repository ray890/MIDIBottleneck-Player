// The Analysis window's inspection box drawn as a table (prompt 016 step 8; internal design notes
// analysis-inspection-table/inspection-box-as-table.png): two label/value pairs per row, labels in the normal weight,
// values bold, a thin grid, every second row lightly shaded, full-width notes under the grid. The facts come from
// app::InspectionTable (core); this file only draws them. While the table is empty the box shows the placeholder text.
#pragma once

#include "ui_common.h"

#include "midibn/app/analysis_summary.h"

namespace midibn {
namespace ui {

const wchar_t kInspectionTableClass[] = L"MidiBnInspectionTable";

void register_inspection_table_class(HINSTANCE instance);
HWND create_inspection_table(HWND parent, int id, UiContext* ctx);
// Gives the table its content. `text` is the same facts as plain text (the window text, for accessibility and tests).
void inspection_table_set(HWND window, const app::InspectionTable& table, const std::string& placeholder, const std::string& text);
// The Application scale or the fonts changed.
void inspection_table_scale_changed(HWND window);

// Row layout used by the drawing (pure arithmetic, tested): the number of grid rows for `cells` cells, two per row.
inline int inspection_table_rows(size_t cells) { return static_cast<int>((cells + 1) / 2); }

} // namespace ui
} // namespace midibn
