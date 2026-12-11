#include "VacuumWidgets.h"

#include <algorithm>
#include <memory>

namespace
{
constexpr int32_t kGap = 10;
constexpr uint32_t kInkOnAccent = 0x10141A;

bool contains(const std::vector<int> &list, int id) { return std::find(list.begin(), list.end(), id) != list.end(); }

lv_obj_t *wrapRow(lv_obj_t *parent, int32_t width)
{
    lv_obj_t *row = Theme_row(parent, width, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(row, kGap, 0);
    return row;
}

// `count` buttons in a row, exactly one lit: *level is 1..count, or 0 for none. `draw` fills button number n (1-based).
lv_obj_t *levels(lv_obj_t *parent, int32_t width, const char *title, int count, int *level,
                 void (*draw)(lv_obj_t *button, int n, int count))
{
    lv_obj_t *box = Theme_column(parent, width, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(box, 6, 0);
    Theme_label(box, title, UI_FONT_S, UI_COL_TEXT_DIM);
    lv_obj_t *row = wrapRow(box, width);
    auto buttons = std::make_shared<std::vector<lv_obj_t *>>();
    for (int n = 1; n <= count; ++n)
    {
        lv_obj_t *button = Theme_actionButton(row, "", (width - (count - 1) * kGap) / count, 60, Tone::Neutral, [buttons, level, n] {
            *level = n;
            for (size_t i = 0; i < buttons->size(); ++i)
            {
                VacuumWidgets_paintChoice((*buttons)[i], static_cast<int>(i) + 1 == *level);
            }
        });
        draw(button, n, count);
        buttons->push_back(button);
        VacuumWidgets_paintChoice(button, n == *level);
    }
    return box;
}

void drawBars(lv_obj_t *button, int n, int count)
{
    lv_obj_t *bars = Theme_row(button, LV_SIZE_CONTENT, 36);
    lv_obj_set_style_pad_gap(bars, 5, 0);
    lv_obj_set_flex_align(bars, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_center(bars);
    for (int i = 0; i < count; ++i)
    {
        lv_obj_t *bar = lv_obj_create(bars);
        lv_obj_remove_style_all(bar);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(bar, 10, 12 + i * 8);
        lv_obj_set_style_radius(bar, 3, 0);
        lv_obj_set_style_bg_opa(bar, i < n ? LV_OPA_COVER : LV_OPA_20, 0);
    }
}

void drawDrops(lv_obj_t *button, int n, int)
{
    std::string drops = LV_SYMBOL_TINT;
    for (int i = 1; i < n; ++i)
    {
        drops += "  " LV_SYMBOL_TINT;
    }
    lv_obj_t *label = lv_obj_get_child(button, 0);
    lv_label_set_text(label, drops.c_str());
    lv_obj_set_style_text_font(label, UI_FONT_L, 0);
}
} // namespace

void VacuumWidgets_paintChoice(lv_obj_t *button, bool chosen)
{
    const lv_color_t ink = chosen ? lv_color_hex(kInkOnAccent) : UI_COL_TEXT;
    lv_obj_set_style_bg_color(button, chosen ? UI_COL_ACCENT : UI_COL_SURFACE_HI, 0);
    lv_obj_set_style_text_color(button, ink, 0);
    // The drawn bars (a suction button's second child) take the same ink.
    if (lv_obj_get_child_count(button) > 1)
    {
        lv_obj_t *bars = lv_obj_get_child(button, 1);
        for (uint32_t i = 0; i < lv_obj_get_child_count(bars); ++i)
        {
            lv_obj_set_style_bg_color(lv_obj_get_child(bars, i), ink, 0);
        }
    }
}

lv_obj_t *VacuumWidgets_heading(lv_obj_t *parent, const char *text)
{
    lv_obj_t *label = Theme_label(parent, text, UI_FONT_L, UI_COL_TEXT);
    lv_obj_set_style_pad_top(label, 8, 0);
    return label;
}

void VacuumWidgets_rooms(lv_obj_t *parent, int32_t width, const std::vector<VacuumRoom> &rooms, std::vector<int> *selected,
                         std::function<void()> changed)
{
    lv_obj_t *grid = wrapRow(parent, width);
    for (const VacuumRoom &room : rooms)
    {
        const int id = room.id;
        auto self = std::make_shared<lv_obj_t *>(nullptr);
        *self = Theme_actionButton(grid, room.name.c_str(), (width - 2 * kGap) / 3, 56, Tone::Neutral, [self, id, selected, changed] {
            const auto found = std::find(selected->begin(), selected->end(), id);
            if (found == selected->end())
            {
                selected->push_back(id);
            }
            else
            {
                selected->erase(found);
            }
            VacuumWidgets_paintChoice(*self, contains(*selected, id));
            if (changed)
            {
                changed();
            }
        });
        VacuumWidgets_paintChoice(*self, contains(*selected, id));
    }
}

void VacuumWidgets_modes(lv_obj_t *parent, int32_t width, std::string *mode, std::function<void()> changed)
{
    static const char *const kMode[3] = {"vacuum", "mop", "both"};
    static const char *const kText[3] = {LV_SYMBOL_REFRESH "  Vacuum", LV_SYMBOL_TINT "  Mop",
                                         LV_SYMBOL_REFRESH " " LV_SYMBOL_TINT "  Both"};
    lv_obj_t *row = wrapRow(parent, width);
    auto buttons = std::make_shared<std::vector<lv_obj_t *>>();
    for (int i = 0; i < 3; ++i)
    {
        lv_obj_t *button = Theme_actionButton(row, kText[i], (width - 2 * kGap) / 3, 56, Tone::Neutral, [buttons, mode, changed, i] {
            *mode = kMode[i];
            for (int m = 0; m < 3; ++m)
            {
                VacuumWidgets_paintChoice((*buttons)[m], *mode == kMode[m]);
            }
            if (changed)
            {
                changed();
            }
        });
        buttons->push_back(button);
        VacuumWidgets_paintChoice(button, *mode == kMode[i]);
    }
}

lv_obj_t *VacuumWidgets_suction(lv_obj_t *parent, int32_t width, int *level)
{
    return levels(parent, width, "Suction", 4, level, drawBars);
}

lv_obj_t *VacuumWidgets_water(lv_obj_t *parent, int32_t width, int *level)
{
    return levels(parent, width, "Water", 3, level, drawDrops);
}

void VacuumWidgets_show(lv_obj_t *obj, bool shown)
{
    if (!obj)
    {
        return;
    }
    if (shown)
    {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
    else
    {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}
