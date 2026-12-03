#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/domain.h"

namespace browser {
// Geometry adapted from Chromium154 b859317, Copyright2025,2026 The Chromium Authors.
// BSD notice: docs/governance/licenses/CHROMIUM-UI-LICENSE.txt.
inline constexpr int split_outer_inset = 8, split_container_inset = 5, split_resize_area = 10;
struct SplitPaneRect {
  int x, y, width, height;
};
struct SplitPaneLayout {
  SplitPaneRect containers[2], contents[2], divider;
};
inline SplitPaneLayout split_pane_layout(int width, int height, double ratio) {
  width = std::max(0, width);
  height = std::max(0, height);
  const int outer = std::min(split_outer_inset, width / 4);
  const int divider = std::min(split_resize_area, width - 2 * outer);
  const int available = width - 2 * outer - divider;
  const int minimum = std::min(160 + 2 * split_container_inset, available / 2);
  const int first =
      std::clamp(static_cast<int>(std::lround(available * ratio)), minimum, available - minimum);
  const int pane_height = std::max(0, height - split_outer_inset);
  SplitPaneLayout result{{{outer, 0, first, pane_height},
                          {outer + first + divider, 0, available - first, pane_height}},
                         {},
                         {outer + first, 0, divider, pane_height}};
  for (int i = 0; i < 2; ++i) {
    const auto& pane = result.containers[i];
    const int inset = std::min({split_container_inset, pane.width / 2, pane.height / 2});
    result.contents[i] = {pane.x + inset, pane.y + inset, pane.width - 2 * inset,
                          pane.height - 2 * inset};
  }
  return result;
}
inline double split_pane_ratio(int width, int divider_center) {
  const auto equal = split_pane_layout(width, 1, .5);
  const int available = equal.containers[0].width + equal.containers[1].width;
  if (!available)
    return .5;
  const auto requested =
      static_cast<double>(divider_center - equal.containers[0].x - equal.divider.width / 2) /
      available;
  const auto clamped = split_pane_layout(width, 1, std::clamp(requested, 0.0, 1.0));
  return std::clamp(static_cast<double>(clamped.containers[0].width) / available, .001, .999);
}
// Chromium154 tab-edge zones; content remains unchanged until the drop commits.
constexpr int split_drop_side(int width, int height, int x, int y) {
  if (width < 328 || height < 80 || x < 0 || x >= width || y < 0 || y >= height)
    return 0;
  const int edge = std::min(width / 2, std::clamp(width / 5, 120, 360));
  return x < edge ? -1 : x >= width - edge ? 1 : 0;
}
// Chromium154 tab drag: dwell before Full; link-only Nudge is outside this path.
struct SplitPreviewDwell {
  int side = 0, x = 0, y = 0;
  std::uint64_t started = 0;
  bool update(int next_side, int px, int py, std::uint64_t now) {
    if (!next_side) {
      *this = {};
      return false;
    }
    const auto dx = static_cast<std::int64_t>(px) - x;
    const auto dy = static_cast<std::int64_t>(py) - y;
    if (!side || dx * dx + dy * dy > 400) {
      x = px;
      y = py;
      started = now;
    }
    side = next_side;
    return now - started >= 1000;
  }
};
inline bool split_drop_eligible(const Snapshot& state,
                                TabId source,
                                TabId target,
                                std::int64_t source_generation,
                                std::int64_t target_generation) {
  if (state.lifecycle != BrowserLifecycle::Running || source == target ||
      !state.tabs.count(source) || !state.tabs.count(target))
    return false;
  const auto& a = state.tabs.at(source);
  const auto& b = state.tabs.at(target);
  if (a.workspace != b.workspace || !state.workspaces.count(a.workspace) ||
      state.workspaces.at(a.workspace).state != WorkspaceState::Active || a.split_group ||
      b.split_group || a.runtime.generation != source_generation ||
      b.runtime.generation != target_generation)
    return false;
  for (const auto* tab : {&a, &b})
    if ((tab->runtime.state != RuntimeState::LiveVisible &&
         tab->runtime.state != RuntimeState::LiveHidden) ||
        tab->runtime.closed_for_suspend)
      return false;
  return true;
}
struct SplitWidths {
  int first, divider, second;
};
inline SplitWidths split_widths(int width, double ratio) {
  const int divider = std::min(8, std::max(0, width - 2));
  const int available = std::max(0, width - divider);
  const int minimum = std::min(160, available / 2);
  const int first =
      std::clamp(static_cast<int>(std::lround(available * ratio)), minimum, available - minimum);
  return {first, divider, available - first};
}
inline double split_ratio(int width, int position) {
  const auto sizes = split_widths(width, 0.5);
  const int available = sizes.first + sizes.second;
  if (!available)
    return 0.5;
  const auto clamped = split_widths(width, static_cast<double>(position) / available);
  return std::clamp(static_cast<double>(clamped.first) / available, 0.001, 0.999);
}
}  // namespace browser
