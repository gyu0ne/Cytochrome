#pragma once

#include <algorithm>
#include <cstdint>

// Geometry/width rules adapted from Chromium, Copyright 2018,2019,2026 The Chromium
// Authors. BSD terms: docs/governance/licenses/CHROMIUM-UI-LICENSE.txt.

// Density-independent native Shell tokens; page colors are engine-owned.
namespace shell_style {
// Pinned Chromium154 grayscale normal light/dark recipes; native OS theme selects the palette.
// Raster hover colors are opaque composites of SysStateHoverOnSubtle.
struct Palette {
  unsigned frame;
  unsigned surface;
  unsigned field;
  unsigned hover;
  unsigned close_hover;
  unsigned ink;
  unsigned muted;
  unsigned disabled;
  unsigned separator;
  unsigned focus;
  unsigned content;
  unsigned popup_border;
  unsigned popup_shadow;
  unsigned selection;
  unsigned notice;
  unsigned notice_text;
  unsigned destructive;
  unsigned tab_hover;
  unsigned dragged_border;
  unsigned split_outline_active;
  unsigned split_outline_inactive;
  unsigned split_highlight;
  unsigned split_primary;
  unsigned split_preview_surface;
  unsigned split_mini_foreground;
  unsigned suggestion_selected;
  unsigned popup;
  unsigned selection_text;
};
inline constexpr Palette light{
    0xffe3e3e3, 0xffffffff, 0xfff2f2f2, 0xffe8e8e8, 0xffd3d3d3, 0xff1f1f1f, 0xff474747,
    0xff9d9d9d, 0xffc7c7c7, 0xff0b57d0, 0xffffffff, 0xffdadce0, 0x1a000000, 0xffa8c7fa,
    0xffffecc2, 0xff5b3d00, 0xffe81123, 0xffeeeeee, 0xff747775, 0xff747775, 0xffc7c7c7,
    0x8c062e6f, 0xff0b57d0, 0xffeff3fa, 0xff474747, 0xffe9effa, 0xffffffff, 0xff1f1f1f};
inline constexpr Palette dark{
    0xff1f2020, 0xff3c3c3c, 0xff282828, 0xff505050, 0xff5b5b5b, 0xffe3e3e3, 0xffc7c7c7,
    0xff7b7b7b, 0xff5e5e5e, 0xffa8c7fa, 0xffffffff, 0xff5e5e5e, 0x66000000, 0xffa8c7fa,
    0xff5b3d00, 0xffffecc2, 0xffe81123, 0xff474747, 0xffababab, 0xff8e918f, 0xff757575,
    0x8ca8c7fa, 0xffa8c7fa, 0xff303030, 0xffc7c7c7, 0xff454746, 0xff282828, 0xff000000};
inline Palette colors = light;
inline bool dark_mode = false;
inline void SetDarkMode(bool value) {
  dark_mode = value;
  colors = value ? dark : light;
}
inline const unsigned &frame = colors.frame, &surface = colors.surface, &field = colors.field,
                      &hover = colors.hover, &close_hover = colors.close_hover, &ink = colors.ink,
                      &muted = colors.muted, &disabled = colors.disabled,
                      &separator = colors.separator, &focus = colors.focus, &popup = colors.popup,
                      &content = colors.content, &popup_border = colors.popup_border,
                      &popup_shadow = colors.popup_shadow, &selection = colors.selection,
                      &selection_text = colors.selection_text, &notice = colors.notice,
                      &notice_text = colors.notice_text, &destructive = colors.destructive;
inline constexpr int tab_height = 40, toolbar_height = 48, control = 32, tab_min = 76,
                     tab_max = 238, icon = 16, row = 40, find_height = 48, download_row = 63,
                     download_header = 40, popup_padding = 8, popup_radius = 12;
// Chromium154 b859317 FindBarView / LayoutProvider / DownloadBubbleRowView.
inline constexpr int find_radius = 8, find_margin = 8, find_button_gap = 4,
                     find_popup_top = 5, find_popup_bottom = 7, download_width = 364,
                     download_scroll_max = 450, download_progress = 3, download_inset = 20,
                     download_icon = 28, download_icon_gap = 12;
inline const unsigned &popup_hover = colors.tab_hover, &popup_pressed = hover, &progress = focus;
// Chromium154 TabStyle: 12DIP extensions minus 2+2+2DIP separator = 18 overlap.
// Native input cells partition at separator centers; paint spans adjacent cells.
inline constexpr int tab_top_radius = 10, tab_bottom_radius = 12, tab_overlap = 18, tab_top = 6,
                     tab_close = 28, location_radius = control / 2,
                     location_inset = location_radius, location_min = 160;
inline constexpr int vertical_radius = 8;
inline constexpr int vertical_rail = 48, vertical_expanded = 240, vertical_row = 40,
                     vertical_header = 40, vertical_new_tab_gap = 8, vertical_new_tab_height = 32,
                     vertical_new_tab_inset = 8, vertical_new_tab_bottom = 12,
                     vertical_new_tab_radius = vertical_radius, caption_gap = 32,
                     vertical_location_min = 100;
inline const unsigned &active_tab = surface, &tab_hover = colors.tab_hover,
                      &active_indicator = focus, &dragged_tab = surface,
                      &dragged_border = colors.dragged_border, &preview_surface = field;
// b859317 ColorMixer light-input branches / baseline SysColorMixer recipes.
inline const unsigned &split_outline_active = colors.split_outline_active,
                      &split_outline_inactive = colors.split_outline_inactive,
                      &split_highlight = colors.split_highlight,
                      &split_primary = colors.split_primary,
                      &split_preview_surface = colors.split_preview_surface,
                      &split_background = surface,
                      &split_mini_foreground = colors.split_mini_foreground;
inline constexpr int split_outline_radius = 8, split_content_radius = 6, split_preview_padding = 8,
                     split_preview_icon = 24, split_preview_duration = 450, split_handle_width = 4,
                     split_handle_height = 24, split_handle_radius = 2, split_keyboard_step = 50,
                     split_member_gap = 2, split_vertical_height = 30,
                     split_vertical_radius = vertical_radius;
inline constexpr int vertical_pair_min_width =
    2 * 64 + 2 * vertical_new_tab_inset + split_member_gap;
constexpr int scroll_limit(int count, int viewport, int extra = 0) {
  return std::max(0, count * vertical_row + extra - std::max(0, viewport));
}
constexpr int vertical_scroll_limit(int tabs, int viewport) {
  return scroll_limit(tabs, viewport,
                      vertical_new_tab_gap + vertical_new_tab_height + vertical_new_tab_bottom);
}
static_assert(vertical_scroll_limit(20, 237) == 615 && vertical_scroll_limit(4, 400) == 0 &&
              20 * vertical_row + vertical_new_tab_gap + vertical_new_tab_height -
                      vertical_scroll_limit(20, 237) ==
                  237 - vertical_new_tab_bottom &&
              vertical_rail - 2 * vertical_new_tab_inset >= vertical_new_tab_height);
constexpr int scroll_step(int offset, int target) {
  const int distance = target - offset;
  return offset + (distance > 0 ? (distance + 2) / 3 : (distance - 2) / 3);
}
inline constexpr int scroll_duration = 120;
constexpr int scroll_position(int from, int target, int elapsed) {
  const std::int64_t remaining = scroll_duration - std::clamp(elapsed, 0, scroll_duration);
  constexpr std::int64_t total = scroll_duration * scroll_duration * scroll_duration;
  const auto moved =
      static_cast<std::int64_t>(target - from) * (total - remaining * remaining * remaining);
  return from + static_cast<int>((moved + (moved >= 0 ? total / 2 : -total / 2)) / total);
}
static_assert([] {
  for (int target = -400; target <= 400; target += 16) {
    int previous = 0;
    for (int elapsed = 0; elapsed <= 128; elapsed += 16) {
      const int position = scroll_position(0, target, elapsed);
      if (position < std::min(previous, target) || position > std::max(previous, target))
        return false;
      previous = position;
    }
    if (previous != target)
      return false;
  }
  return scroll_position(5, 5, 0) == 5 && scroll_position(20, 1, 120) == 1;
}());
static_assert([] {
  for (int target = -400; target <= 400; target += 16) {
    int offset = 0;
    for (int step = 0; step < 32 && offset != target; ++step) {
      const int next = scroll_step(offset, target);
      if (next < std::min(offset, target) || next > std::max(offset, target) || next == offset)
        return false;
      offset = next;
    }
    if (offset != target)
      return false;
  }
  return scroll_step(0, 1) == 1 && scroll_step(0, -1) == -1;
}());
constexpr int reveal_offset(int offset, int index, int viewport) {
  const int top = index * vertical_row;
  return top < offset                             ? top
         : top + vertical_row > offset + viewport ? std::max(0, top + vertical_row - viewport)
                                                  : offset;
}
constexpr int drag_slot(int index, int source, int target) {
  if (index == source)
    return target;
  if (source < target && index > source && index <= target)
    return index - 1;
  if (source > target && index >= target && index < source)
    return index + 1;
  return index;
}
constexpr int drag_target(int top, int offset, int count) {
  return std::clamp((top + offset + vertical_row / 2) / vertical_row, 0, std::max(0, count - 1));
}
static_assert([] {
  for (int count = 1; count <= 12; ++count)
    for (int source = 0; source < count; ++source)
      for (int target = 0; target < count; ++target) {
        unsigned seen = 0;
        for (int index = 0; index < count; ++index) {
          const int slot = drag_slot(index, source, target);
          if (slot < 0 || slot >= count || (seen & (1u << slot)))
            return false;
          seen |= 1u << slot;
        }
      }
  return drag_slot(2, 1, 4) == 1 && drag_slot(2, 4, 1) == 3 && drag_slot(4, 4, 1) == 1 &&
         drag_target(19, 0, 20) == 0 && drag_target(20, 0, 20) == 1 &&
         drag_target(19, 13, 20) == 1 && drag_target(800, 160, 20) == 19;
}());
static_assert(scroll_limit(20, 237) == 563 && scroll_limit(1, 400) == 0 &&
              reveal_offset(13, 0, 237) == 0 && reveal_offset(13, 6, 237) == 43 &&
              reveal_offset(13, 2, 237) == 13);
// 12 visible toolbar children fit the minimum Window, retaining every control and drag gap.
static_assert(8 + 6 * control + 4 + vertical_location_min + caption_gap + 3 * 46 + 11 * 4 <= 520);
static_assert(vertical_rail - 8 >= 32);
constexpr int tab_cell_width(int available, int count) {
  return std::clamp(available / std::max(1, count), tab_min, tab_max);
}
static_assert(tab_cell_width(600, 10) == 76 && tab_cell_width(1000, 2) == 238 &&
              tab_overlap == 2 * tab_bottom_radius - 6 && tab_min > 16 + tab_close + 24);
// Keep the centered field origin integral at the tested Windows125% scale.
static_assert((tab_height + (toolbar_height - control) / 2) % 4 == 0);

// Chromium154 b859317, OmniboxMatchCellView::{GetInsets,GetTextIndent,Layout}.
inline constexpr int suggestion_text_x = 4 + 52, suggestion_right = 7, suggestion_bottom = 8,
                     suggestion_separator = 24;
inline const unsigned &suggestion_surface = popup, &suggestion_hover = hover,
                      &suggestion_selected = colors.suggestion_selected, &suggestion_url = focus;
static_assert(light.surface == 0xffffffff && dark.frame == 0xff1f2020 &&
              dark.surface == 0xff3c3c3c && location_radius * 2 == control &&
              location_inset >= location_radius);
struct SuggestionWidths {
  int title, separator, description;
};
// Equivalent no-chip width allocation: retain useful title space before URL elision.
// Source rules: OmniboxMatchCellView::ComputeMatchMaxWidths, same pinned revision.
constexpr SuggestionWidths suggestion_widths(int available, int title, int description) {
  available = std::max(0, available);
  title = std::max(0, title);
  description = std::max(0, description);
  if (!description || available < suggestion_separator)
    return {std::min(title, available), 0, 0};
  const int text_space = available - suggestion_separator;
  const int primary = std::min(
      title, std::min(text_space,
                      std::max(300, std::max((text_space + 1) / 2, text_space - description))));
  const int secondary = std::min(description, text_space - primary);
  return secondary ? SuggestionWidths{primary, suggestion_separator, secondary}
                   : SuggestionWidths{std::min(title, available), 0, 0};
}
static_assert([] {
  for (int width = 0; width <= 1024; ++width) {
    const auto w = suggestion_widths(width, 440, 600);
    if (w.title < 0 || w.description < 0 || w.title + w.separator + w.description > width)
      return false;
  }
  const auto wide = suggestion_widths(800, 200, 400);
  const auto narrow = suggestion_widths(200, 440, 600);
  return wide.title == 200 && wide.description == 400 && narrow.title == 200 &&
         narrow.description == 0 && suggestion_widths(-1, 20, 20).title == 0 &&
         suggestion_widths(100, 200, 0).title == 100;
}());
}  // namespace shell_style
