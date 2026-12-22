// GoldenNote - GridFocus.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/components/grid_focus.hpp"

#include <algorithm>

namespace hui::ui
{

void GridFocus::set_layout(int count, int columns, int page_rows)
{
    count_ = std::max(0, count);
    columns_ = std::max(1, columns);
    page_rows_ = std::max(1, page_rows);
    set_focus(focus_);
}

int GridFocus::rows() const
{
    return count_ == 0 ? 0 : (count_ + columns_ - 1) / columns_;
}

void GridFocus::set_focus(int index)
{
    focus_ = count_ == 0 ? 0 : std::clamp(index, 0, count_ - 1);
}

GridStep GridFocus::move(Direction direction)
{
    if (count_ == 0)
        return direction == Direction::up ? GridStep::exit_up : GridStep::none;
    int next = focus_;
    switch (direction)
    {
    case Direction::left:
        if (column() == 0)
            return GridStep::edge;
        next = focus_ - 1;
        break;
    case Direction::right:
        if (column() == columns_ - 1 || focus_ + 1 >= count_)
            return GridStep::edge;
        next = focus_ + 1;
        break;
    case Direction::up:
        if (row() == 0)
            return GridStep::exit_up;
        next = focus_ - columns_;
        break;
    case Direction::down:
        if (row() + 1 >= rows())
            return GridStep::edge;
        // A short last row: land on its last item rather than refusing.
        next = std::min(focus_ + columns_, count_ - 1);
        break;
    case Direction::none:
    default:
        return GridStep::none;
    }
    focus_ = next;
    return GridStep::moved;
}

GridStep GridFocus::page(int direction)
{
    if (count_ == 0 || direction == 0)
        return GridStep::none;
    const int last_row = rows() - 1;
    const int target_row =
        std::clamp(row() + (direction > 0 ? page_rows_ : -page_rows_), 0, last_row);
    int next = std::min(target_row * columns_ + column(), count_ - 1);
    // At the last page already: a page on still reaches the very last item,
    // a page back the very first, before it refuses.
    if (target_row == row())
        next = direction > 0 ? count_ - 1 : 0;
    if (next == focus_)
        return GridStep::edge;
    focus_ = next;
    return GridStep::moved;
}

} // namespace hui::ui
