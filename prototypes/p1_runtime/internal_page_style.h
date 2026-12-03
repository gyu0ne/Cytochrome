#pragma once

#include "../primary_shell/style.h"

#include <cstdio>
#include <string>

namespace internal_page_style {
inline constexpr char css[] = R"CSS(
:root {
  color-scheme: light;
  --font: "Segoe UI", system-ui, sans-serif;
  --icons: "Segoe Fluent Icons", "Segoe MDL2 Assets";
  --panel: #fff;
  --field: #e9ebef;
  --ink: #202124;
  --muted: #5f6368;
  --line: #dadce0;
  --hover: #e8eaed;
  --selected: #dce8fa;
  --accent: #0b57d0;
  --on-accent: #fff;
  --danger: #b3261e;
  --shadow: #20212418;
  --scrim: #0005;
  --column: 704px;
  --gutter: 24px;
  --rail: 228px;
  --header-height: 64px;
  --radius: 10px;
  font: 14px/1.5 var(--font);
}
:root[data-theme=dark] {
  color-scheme: dark;
  --panel: #2b2c30;
  --field: #2c2e33;
  --ink: #e3e3e3;
  --muted: #bdc1c6;
  --line: #484a50;
  --hover: #383a40;
  --selected: #304363;
  --accent: #a8c7fa;
  --on-accent: #10294f;
  --danger: #f2b8b5;
  --shadow: #0004;
  --scrim: #0009;
}
* { box-sizing: border-box; }
html, body { margin: 0; min-width: 0; overflow-x: clip; }
body { color: var(--ink); background: var(--page); }
[hidden] { display: none !important; }
a { color: inherit; }
button, input, select { font: inherit; color: inherit; }
button { cursor: pointer; }
button:disabled, select:disabled, input:disabled { opacity: .55; cursor: default; }
:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
.page-header {
  position: sticky;
  top: 0;
  z-index: 2;
  background: var(--page);
}
.header-grid, .page-grid {
  display: grid;
  grid-template-columns: minmax(var(--rail), 1fr) minmax(0, var(--column)) minmax(0, 1fr);
  column-gap: var(--gutter);
  padding-inline: var(--gutter);
}
.header-grid { min-height: var(--header-height); align-items: center; }
.page-title {
  display: flex;
  align-items: center;
  gap: 12px;
  margin: 0;
  font-size: 22px;
  font-weight: 500;
  white-space: nowrap;
}
.icon { font: normal 16px/1 var(--icons); color: var(--muted); }
.page-title .icon { font-size: 22px; color: var(--ink); }
.search-field { position: relative; min-width: 0; }
.search-field .icon {
  position: absolute;
  inset-inline-start: 14px;
  top: 50%;
  transform: translateY(-50%);
  pointer-events: none;
}
.search-field input {
  width: 100%;
  height: 38px;
  border: 1px solid transparent;
  border-radius: 20px;
  background: var(--field);
  padding: 0 14px 0 40px;
}
.search-field input::placeholder { color: var(--muted); }
.search-field input:focus { border-color: var(--accent); }
.search-field input:focus-visible { border-color: transparent; outline-offset: 0; }
.page-content { grid-column: 2; min-width: 0; padding: 20px 0 56px; }
.card {
  border: 1px solid var(--line);
  border-radius: var(--radius);
  background: var(--panel);
  box-shadow: 0 2px 4px var(--shadow);
}
.row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 14px;
  min-height: 48px;
  padding: 10px 18px;
}
.row:not(:last-child) { border-bottom: 1px solid var(--line); }
.row > span:first-child { min-width: 0; overflow-wrap: anywhere; }
.row:first-child { border-radius: var(--radius) var(--radius) 0 0; }
.action {
  min-height: 32px;
  padding: 4px 13px;
  border: 1px solid var(--line);
  border-radius: 16px;
  color: var(--accent);
  background: transparent;
  white-space: nowrap;
}
.action:hover:not(:disabled) { background: var(--hover); }
.action:active:not(:disabled) { background: var(--selected); }
.action.primary {
  background: var(--accent);
  color: var(--on-accent);
  border-color: var(--accent);
}
.action.primary:hover:not(:disabled) {
  background: color-mix(in srgb, var(--accent) 90%, var(--on-accent));
}
.action.primary:active:not(:disabled) {
  background: color-mix(in srgb, var(--accent) 82%, var(--on-accent));
}
.empty-state { color: var(--muted); text-align: center; margin: 52px 0; }
@media (max-width: 1050px) {
  .header-grid, .page-grid { grid-template-columns: var(--rail) minmax(0, var(--column)); }
}
@media (max-width: 720px) {
  :root { --gutter: 16px; --header-height: 92px; }
  .header-grid, .page-grid { grid-template-columns: minmax(0, 1fr); }
  .header-grid { row-gap: 8px; padding-block: 9px; }
  .page-title { font-size: 19px; }
  .page-content { grid-column: 1; }
}
)CSS";

inline std::string Styles(const char* page_css) {
  char palette[64];
  std::snprintf(palette, sizeof(palette), ":root{--page:#%06x}:root[data-theme=dark]{--page:#%06x}",
                shell_style::light.frame & 0xffffff, shell_style::dark.frame & 0xffffff);
  return std::string(palette) + css + page_css;
}
}  // namespace internal_page_style
