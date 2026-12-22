// GoldenNote - GridFocus: where the focus goes in a grid of items, rows filled left to right.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/input.hpp"

#include <cstdint>

namespace hui::ui
{

// What a step did.
enum class GridStep : std::uint8_t
{
    none,    // not a step this grid takes (no direction, an empty grid)
    moved,   // the focus changed
    edge,    // against an edge: nothing changed (the owner refuses)
    exit_up, // up from the first row: the owner hands the focus to what sits above
};

// The focus logic of a grid, without drawing: the song browser keeps one and
// draws its tiles where it says. Left and right stay in the row; down from a
// column the last row does not reach lands on the last item; paging moves by
// whole pages of rows and keeps the column where it can.
class GridFocus
{
  public:
    // count items, `columns` per row, `page_rows` rows per page (L1/R1).
    // The focus is clamped into the new layout.
    void set_layout(int count, int columns, int page_rows);

    int count() const
    {
        return count_;
    }
    int columns() const
    {
        return columns_;
    }
    int rows() const;
    int focus() const
    {
        return focus_;
    }
    int row() const
    {
        return columns_ > 0 ? focus_ / columns_ : 0;
    }
    int column() const
    {
        return columns_ > 0 ? focus_ % columns_ : 0;
    }
    void set_focus(int index);

    GridStep move(Direction direction);
    // direction -1: a page back (L1), 1: a page on (R1).
    GridStep page(int direction);

  private:
    int count_ = 0;
    int columns_ = 1;
    int page_rows_ = 1;
    int focus_ = 0;
};

} // namespace hui::ui
