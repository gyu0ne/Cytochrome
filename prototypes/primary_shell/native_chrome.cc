// P0-A/D independently drawn geometry reused; existing evidence/source unchanged.
#include "native_chrome.h"
#include "native_menu.h"
#include "style.h"
#include "ui/split_layout.h"

#include <commctrl.h>
#include <imm.h>
#include <objidl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <tuple>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#pragma warning(push)
#pragma warning(disable : 4458)
#include <gdiplus.h>
#pragma warning(pop)

#include "parity_icons.h"
#include "toolbar_icons.h"

#include "include/base/cef_callback.h"
#include "include/cef_color_ids.h"
#include "include/cef_parser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"

namespace {
const unsigned& kFrame = shell_style::frame;
const unsigned& kToolbar = shell_style::surface;
const unsigned& kOmnibox = shell_style::field;
const unsigned& kHover = shell_style::hover;
constexpr int kTabHeight = shell_style::tab_height, kToolbarHeight = shell_style::toolbar_height;
constexpr int kBookmarkInset = 8, kBookmarkGap = 2, kBookmarkOverflowWidth = 28;
constexpr int kPopupOffset = 8, kPopupOpenMs = 150, kPopupCloseMs = 100;
constexpr int kHorizontalTabOverhead = 250;
constexpr int kRecentHistoryFirst = 28200;
constexpr int kBookmarkFirst = 28500;
constexpr int kBookmarkOverflow = 340, kBookmarkBarHeight = 30;
constexpr int kBookmarkTop = 1, kBookmarkBottom = 3;
constexpr int kBookmarkDone = 342, kBookmarkRemove = 343, kBookmarkDismiss = 344;
constexpr int kToastImage = 807;
constexpr int kWorkspaceMenu = 56000, kNameWorkspace = 56001, kNewWorkspace = 56002;
constexpr int kSavedWorkspaceFirst = 56003, kSavedWorkspaceEnd = 59000;
constexpr int kToastHeight = 48;
constexpr int kToastMargin = 14;
constexpr int kToastShift = 10;
constexpr int ScaleGrab(int offset, int original, int current) {
  if (current <= 0)
    return 0;
  return std::clamp(static_cast<int>((static_cast<std::int64_t>(std::max(0, offset)) * current +
                                      std::max(1, original) / 2) /
                                     std::max(1, original)),
                    0, current - 1);
}
static_assert(ScaleGrab(50, 100, 200) == 100 && ScaleGrab(99, 100, 40) == 39 &&
              ScaleGrab(-1, 100, 40) == 0 && ScaleGrab(0, 0, 0) == 0);
constexpr bool SystemCloseKey(UINT message, WPARAM key, LPARAM flags) {
  // Context0 system messages can be ordinary keys sent to an unfocused active Window.
  return message == WM_SYSKEYDOWN && key == VK_F4 && (flags & (1LL << 29)) != 0;
}
static_assert(SystemCloseKey(WM_SYSKEYDOWN, VK_F4, 1LL << 29) &&
              !SystemCloseKey(WM_SYSKEYDOWN, VK_F4, 0) &&
              !SystemCloseKey(WM_KEYDOWN, VK_F4, 1LL << 29) &&
              !SystemCloseKey(WM_SYSKEYDOWN, VK_F5, 1LL << 29));
// Match Session's registered modifiers; popup focus must not turn Ctrl+Shift+R into Reload.
constexpr int PopupAccelerator(int key, bool control, bool shift, bool alt) {
  if (alt)
    return !control && !shift ? (key == 'D' ? 6 : key == VK_LEFT ? 8 : key == VK_RIGHT ? 9 : 0) : 0;
  if (control) {
    if (key == VK_TAB)
      return shift ? 12 : 3;
    if (key == 'G')
      return shift ? 22 : 21;
    if (key == 'R')
      return shift ? 18 : 10;
    if (key == VK_OEM_PLUS)
      return shift ? 29 : 23;
    if (shift)
      return key == 'T' ? NativeChrome::kReopenTabAccelerator : 0;
    if (key >= '1' && key <= '9')
      return NativeChrome::kFirstNumberedTabAccelerator + key - '1';
    return key == 'T'            ? 1
           : key == 'W'          ? 2
           : key == 'L'          ? 4
           : key == 'S'          ? 13
           : key == 'D'          ? 14
           : key == 'J'          ? 15
           : key == 'F'          ? 20
           : key == VK_ADD       ? 26
           : key == VK_OEM_MINUS ? 24
           : key == VK_SUBTRACT  ? 27
           : key == '0'          ? 25
                                 : 0;
  }
  return !shift ? (key == VK_F11 ? 5 : key == VK_F6 ? 7 : key == VK_F5 ? 11 : 0) : 0;
}
static_assert(PopupAccelerator('L', true, false, false) == 4 &&
              PopupAccelerator('R', true, true, false) == 18 &&
              PopupAccelerator('R', true, false, false) == 10 &&
              PopupAccelerator(VK_TAB, true, true, false) == 12 &&
              PopupAccelerator('G', true, true, false) == 22 &&
              PopupAccelerator('D', false, false, true) == 6 &&
              PopupAccelerator(VK_LEFT, false, false, true) == 8 &&
              PopupAccelerator(VK_F11, false, false, false) == 5 &&
              PopupAccelerator(VK_OEM_PLUS, true, true, false) == 29 &&
              PopupAccelerator('T', true, true, false) == NativeChrome::kReopenTabAccelerator &&
              PopupAccelerator('9', true, false, false) ==
                  NativeChrome::kFirstNumberedTabAccelerator + 8 &&
              PopupAccelerator('1', true, true, false) == 0 &&
              PopupAccelerator('L', true, false, true) == 0);
unsigned Blend(unsigned from, unsigned to, float amount) {
  unsigned result = 0xff000000;
  for (int shift : {0, 8, 16}) {
    const float a = static_cast<float>((from >> shift) & 255);
    const float b = static_cast<float>((to >> shift) & 255);
    result |= static_cast<unsigned>(std::round(a + (b - a) * amount)) << shift;
  }
  return result;
}
unsigned TabFill(bool vertical, bool active, bool dragged, float hover) {
  if (vertical)
    return dragged ? shell_style::dragged_tab : active ? shell_style::active_tab
           : hover > 0 ? shell_style::tab_hover : kFrame;
  return active || dragged ? kToolbar : Blend(kFrame, shell_style::tab_hover, hover);
}
int TabTitleLeft(bool vertical, int split_side) {
  return vertical ? 28 : split_side > 0 ? 32 : 35;
}
int TabTitleTrailing(bool media_playing, bool compact, int width) {
  return media_playing && !compact && width >= 74 ? 54 : 34;
}
unsigned ThemeColor(CefRefPtr<CefWindow> window, int role, unsigned fallback) {
  const auto color = window->GetThemeColor(role);
  // Public CEF returns this placeholder when the Alloy provider lacks a Chrome role.
  return color == 0xffff0000 ? fallback : color;
}
void StyleMenu(CefRefPtr<CefMenuModel> model) {
  model->SetFontListAt(-1, "Segoe UI, 13px");
  model->SetColorAt(-1, CEF_MENU_COLOR_TEXT, shell_style::ink);
  model->SetColorAt(-1, CEF_MENU_COLOR_TEXT_HOVERED, shell_style::ink);
  model->SetColorAt(-1, CEF_MENU_COLOR_TEXT_ACCELERATOR, shell_style::muted);
  model->SetColorAt(-1, CEF_MENU_COLOR_TEXT_ACCELERATOR_HOVERED, shell_style::ink);
  model->SetColorAt(-1, CEF_MENU_COLOR_BACKGROUND, shell_style::popup);
  model->SetColorAt(-1, CEF_MENU_COLOR_BACKGROUND_HOVERED, shell_style::popup_hover);
  // Native accelerator columns align independently of labels and font metrics.
  for (const auto& [command, key] : std::vector<std::pair<int, int>>{{201, 'T'},
                                                                     {3, 'W'},
                                                                     {5, 'W'},
                                                                     {311, 'F'},
                                                                     {307, VK_OEM_MINUS},
                                                                     {309, '0'},
                                                                     {310, VK_OEM_PLUS},
                                                                     {316, 'J'},
                                                                     {331, 'M'},
                                                                     {332, VK_F12},
                                                                     {903, VK_F4}}) {
    const int index = model->GetIndexOf(command);
    if (index < 0)
      continue;
    const auto label = model->GetLabelAt(index).ToString();
    const auto shortcut = label.find('\t');
    if (shortcut == std::string::npos)
      continue;  // Command3 is MoveRight in Tab menus, Close in AllTabs.
    model->SetLabelAt(index, label.substr(0, shortcut));
    model->SetAccelerator(command, key, command == 331 || command == 332,
                          command != 903, command == 903);
  }
}
void TextMenu(CefRefPtr<CefMenuModel> model, CefRefPtr<CefTextfield> field) {
  for (const auto& [command, label] :
       std::vector<std::pair<cef_text_field_commands_t, const char*>>{
           {CEF_TFC_UNDO, "실행 취소"},
           {CEF_TFC_CUT, "잘라내기"},
           {CEF_TFC_COPY, "복사"},
           {CEF_TFC_PASTE, "붙여넣기"},
           {CEF_TFC_DELETE, "삭제"},
           {CEF_TFC_SELECT_ALL, "모두 선택"}}) {
    if (command == CEF_TFC_CUT || command == CEF_TFC_SELECT_ALL)
      model->AddSeparator();
    model->AddItem(command, label);
    model->SetEnabled(command, field->IsCommandEnabled(command));
    const int key = command == CEF_TFC_UNDO         ? 'Z'
                    : command == CEF_TFC_CUT        ? 'X'
                    : command == CEF_TFC_COPY       ? 'C'
                    : command == CEF_TFC_PASTE      ? 'V'
                    : command == CEF_TFC_SELECT_ALL ? 'A'
                                                    : 0;
    if (key)
      model->SetAccelerator(command, key, false, true, false);
  }
  StyleMenu(model);
}

class NativeMenuDelegate final : public CefMenuModelDelegate {
 public:
  NativeMenuDelegate(std::function<void(int)> execute,
                     std::function<void(CefRefPtr<CefMenuModel>)> closed)
      : execute_(std::move(execute)), closed_(std::move(closed)) {}
  void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override {
    execute_(command);
  }
  void MenuClosed(CefRefPtr<CefMenuModel> model) override { closed_(model); }

 private:
  std::function<void(int)> execute_;
  std::function<void(CefRefPtr<CefMenuModel>)> closed_;
  IMPLEMENT_REFCOUNTING(NativeMenuDelegate);
};

void Rounded(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
  path.AddArc(x, y, 2 * r, 2 * r, 180, 90);
  path.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
  path.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
  path.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
  path.CloseFigure();
}

CefRefPtr<CefImage> TabHoverImage(CefSize size, float scale,
                                 CefRefPtr<CefImage> thumbnail, int preview_height, bool status) {
  const int width = static_cast<int>(std::ceil(size.width * scale));
  const int height = static_cast<int>(std::ceil(size.height * scale));
  std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
  Gdiplus::Bitmap canvas(width, height, width * 4, PixelFormat32bppPARGB, pixels.data());
  Gdiplus::Graphics paint(&canvas);
  paint.ScaleTransform(scale, scale);
  paint.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  Gdiplus::GraphicsPath shape;
  Rounded(shape, 0.5f, 0.5f, size.width - 1.0f, size.height - 1.0f, 10);
  Gdiplus::SolidBrush surface{Gdiplus::Color(shell_style::popup)};
  Gdiplus::Pen edge{Gdiplus::Color(shell_style::popup_border), 1};
  const auto clip = paint.Save();
  paint.ExcludeClip(Gdiplus::Rect(12, 11, size.width - 25, 49));
  if (status)
    paint.ExcludeClip(Gdiplus::Rect(12, 69 + preview_height, size.width - 25, 16));
  paint.FillPath(&surface, &shape);
  paint.DrawPath(&edge, &shape);
  paint.Restore(clip);
  const float text_width = size.width - 24.0f;
  if (thumbnail && preview_height > 0) {
    int image_width = 0, image_height = 0;
    const auto image = thumbnail->GetAsBitmap(
        1.0f, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED, image_width, image_height);
    if (image && image_width > 0 && image_height > 0) {
      std::vector<unsigned char> bitmap(image->GetSize());
      image->GetData(bitmap.data(), bitmap.size(), 0);
      Gdiplus::Bitmap preview(image_width, image_height, image_width * 4, PixelFormat32bppPARGB,
                              bitmap.data());
      const float resize = std::min(text_width / image_width,
                                    static_cast<float>(preview_height) / image_height);
      const float w = resize * image_width;
      const float h = resize * image_height;
      paint.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
      paint.DrawImage(&preview, Gdiplus::RectF((size.width - w) / 2, 66, w, h));
    }
  }
  paint.Flush(Gdiplus::FlushIntentionSync);
  const auto image = CefImage::CreateImage();
  return image->AddBitmap(scale, width, height, CEF_COLOR_TYPE_BGRA_8888,
                          CEF_ALPHA_TYPE_PREMULTIPLIED, pixels.data(), pixels.size())
             ? image : nullptr;
}

// Chromium154 HorizontalTabStyleViews::GetPath active silhouette, in local DIP.
// Copyright 2026 The Chromium Authors; BSD notice in governance/licenses/.
void TabOutline(Gdiplus::GraphicsPath& p, float x, float width, int split_side = 0) {
  const float top = shell_style::tab_top, bottom = kTabHeight;
  const float r = shell_style::tab_top_radius, e = shell_style::tab_bottom_radius;
  const float left = x + e, right = x + width - e, k = 0.55228475f;
  // Extend joined edges past each raster cell so fractional-DPI antialiasing leaves no seam.
  const float start = split_side > 0 ? x + shell_style::tab_overlap / 2.0f - 1 : x;
  const float end = split_side < 0 ? x + width - shell_style::tab_overlap / 2.0f + 1 : x + width;
  if (split_side > 0)
    p.AddLine(start, bottom, start, top);
  else {
    p.AddBezier(x, bottom, x + e * k, bottom, left, bottom - e * (1 - k), left, bottom - e);
    p.AddLine(left, bottom - e, left, top + r);
    p.AddArc(left, top, 2 * r, 2 * r, 180, 90);
  }
  p.AddLine(split_side > 0 ? start : left + r, top, split_side < 0 ? end : right - r, top);
  if (split_side < 0)
    p.AddLine(end, top, end, bottom);
  else {
    p.AddArc(right - 2 * r, top, 2 * r, 2 * r, 270, 90);
    p.AddLine(right, top + r, right, bottom - e);
    p.AddBezier(right, bottom - e, right, bottom - e * (1 - k), x + width - e * k, bottom,
                x + width, bottom);
  }
  p.CloseFigure();
}

void DrawGlobe(Gdiplus::Graphics& g, float x, float y, unsigned color) {
  Gdiplus::Pen globe(Gdiplus::Color(color), 1.2f);
  g.DrawEllipse(&globe, x + 2, y + 2, 12.0f, 12.0f);
  g.DrawEllipse(&globe, x + 5, y + 2, 6.0f, 12.0f);
  g.DrawLine(&globe, x + 2, y + 8, x + 14, y + 8);
}

void DrawInternalPageIcon(Gdiplus::Graphics& g, int id, float x, float y,
                          Gdiplus::SolidBrush& ink) {
  const auto transform = g.Save();
  g.TranslateTransform(x, y);
  Gdiplus::Color color;
  ink.GetColor(&color);
  Gdiplus::Pen outline(color, 1.35f);
  outline.SetLineJoin(Gdiplus::LineJoinRound);
  if (id == 809) {
    Gdiplus::PointF points[] = {{8, 1}, {10, 5.6f}, {15, 6}, {11.2f, 9.4f},
                               {12.5f, 14.5f}, {8, 11.7f}, {3.5f, 14.5f},
                               {4.8f, 9.4f}, {1, 6}, {6, 5.6f}};
    g.DrawPolygon(&outline, points, 10);
  } else if (id == 810) {
    g.DrawArc(&outline, 2, 2, 12, 12, 198, 307);
    g.DrawLine(&outline, 2.f, 3.f, 2.f, 6.5f);
    g.DrawLine(&outline, 2.f, 6.5f, 5.5f, 6.5f);
    g.DrawLine(&outline, 8.f, 4.7f, 8.f, 8.f);
    g.DrawLine(&outline, 8.f, 8.f, 10.8f, 9.7f);
  } else if (id == 811) {
    Gdiplus::GraphicsPath path;
    parity_icons::Download(path);
    g.ScaleTransform(16.f / 24, 16.f / 24);
    g.FillPath(&ink, &path);
  } else if (id == 815 || id == 818) {
    const wchar_t glyph = id == 815 ? L'\ue72e' : L'\ue7ba';
    Gdiplus::Font font(L"Segoe MDL2 Assets", 14, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(&glyph, 1, &font, Gdiplus::RectF(0, 0, 16, 16), &format, &ink);
  } else {
    static constexpr wchar_t icons[] = {L'\ue713', L'\ue943', L'\ue943'};
    Gdiplus::Font font(L"Segoe MDL2 Assets", 14, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(&icons[id - 812], 1, &font, Gdiplus::RectF(0, 0, 16, 16), &format, &ink);
  }
  g.Restore(transform);
}

// Independent geometry/icons, rendered at the display scale into public CefImage.
// shortcut: raster resources cover bounded tab counts; measure before adding
// animation/large-session scaling.
CefRefPtr<CefImage> Image(int width,
                          int height,
                          float scale,
                          int id,
                          bool active,
                          float hover,
                          bool maximized,
                          const std::wstring& = {},
                          int tab_width = 0,
                          bool enabled = true,
                          bool loading = false,
                          CefRefPtr<CefImage> favicon = nullptr,
                          bool close_hover = false,
                          int badge = 0,
                          bool left_active = false,
                          bool right_active = false,
                          bool vertical = false,
                          bool dragged = false,
                          bool focused = false,
                          bool compact = false,
                          bool closing = false,
                          int download_percent = -1,
                          int split_side = 0,
                          unsigned split_ink = 0,
                          unsigned split_state = 0x14000000,
                          unsigned field_surface = 0,
                          int internal_icon = 0,
                          bool unloaded = false,
                          bool media_playing = false) {
  const unsigned field = field_surface ? field_surface : kOmnibox;
  const int pw = static_cast<int>(std::ceil(width * scale));
  const int ph = static_cast<int>(std::ceil(height * scale));
  std::vector<unsigned char> pixels(static_cast<size_t>(pw) * ph * 4);
  Gdiplus::Bitmap bitmap(pw, ph, pw * 4, PixelFormat32bppPARGB, pixels.data());
  Gdiplus::Graphics g(&bitmap);
  g.ScaleTransform(scale, scale);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
  const bool tab = id == 100 || id == 101;
  const bool caption = id >= 901;
  const unsigned background = id == 8301 || (id >= 800 && id <= 804) ||
                                      (id >= 808 && id <= 818) || id == NativeChrome::kSiteControls ||
                                      id == 315 || (id >= 5300 && id <= 5403) || id == 305
                                  ? 0
                              : id >= 701 && id <= 704                     ? shell_style::popup
                              : vertical && caption                        ? kToolbar
                              : tab || caption || (id >= 201 && id <= 204) ? kFrame
                                                                           : kToolbar;
  g.Clear(Gdiplus::Color(background));
  Gdiplus::SolidBrush ink(Gdiplus::Color(enabled ? shell_style::ink : shell_style::disabled));
  Gdiplus::Pen pen(Gdiplus::Color(enabled ? shell_style::ink : shell_style::disabled), 1.5f);
  pen.SetStartCap(Gdiplus::LineCapRound);
  pen.SetEndCap(Gdiplus::LineCapRound);
  if (id == 5305) {
    Gdiplus::GraphicsPath pill;
    pill.AddRectangle(Gdiplus::RectF(-1, -1, width + 2.0f, height + 2.0f));
    Rounded(pill, 3, 2, width - 6.0f, height - 4.0f, (height - 4) / 2.0f);
    Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::suggestion_surface)};
    g.FillPath(&fill, &pill);
    if (active) {
      Gdiplus::Pen indicator{Gdiplus::Color(shell_style::focus), 2};
      g.DrawLine(&indicator, 8.0f, 12.0f, 8.0f, height - 12.0f);
    }
  } else if (id == 802) {
    const float h = static_cast<float>(height);
    const float w = static_cast<float>(width);
    Gdiplus::GraphicsPath path;
    // Keep the mask opaque at the raster boundary when Views positions it on a fractional pixel.
    path.AddRectangle(Gdiplus::RectF(-1, -1, w + 2, h + 2));
    Rounded(path, 0, 0, w, h, shell_style::location_radius);
    // Mask only the exterior corners; an opaque image over the edit can hide cached glyphs.
    Gdiplus::SolidBrush fill{Gdiplus::Color(kToolbar)};
    g.FillPath(&fill, &path);
    if (focused) {
      Gdiplus::GraphicsPath ring;
      Rounded(ring, 1, 1, width - 2.0f, height - 2.0f, shell_style::location_radius - 1);
      Gdiplus::Pen outline{Gdiplus::Color(shell_style::focus), 2};
      g.DrawPath(&outline, &ring);
    }
  } else if (id == 317) {
    if (hover > 0) {
      Gdiplus::SolidBrush fill{Gdiplus::Color(split_state)};
      g.FillEllipse(&fill, 0, 0, width, height);
    }
    const auto saved = g.Save();
    g.TranslateTransform((width - 20) / 2.0f, (height - 20) / 2.0f);
    g.ScaleTransform(20.0f / 24, 20.0f / 24);
    Gdiplus::GraphicsPath path;
    if (!active)
      toolbar_icons::SplitNone(path);
    else if (split_side < 0)
      toolbar_icons::SplitLeft(path);
    else
      toolbar_icons::SplitRight(path);
    Gdiplus::SolidBrush fill{Gdiplus::Color(split_ink)};
    g.FillPath(&fill, &path);
    g.Restore(saved);
    if (active)
      g.FillRectangle(&fill, (width - 14) / 2, (height - 20) / 2 + 21, 14, 2);
  } else if (id >= 8400 && id <= 8403) {
    g.Clear(Gdiplus::Color(shell_style::split_background));
    const int edge = id - 8400;
    const float full_width = static_cast<float>(tab_width), full_height = static_cast<float>(badge);
    const float padding = static_cast<float>(browser::split_container_inset);
    g.TranslateTransform(edge == 3 ? -(full_width - padding) : 0, edge == 1
                                                                      ? -(full_height - padding)
                                                                  : edge >= 2 ? -padding
                                                                              : 0);
    const float thickness = hover > 0 ? 3.0f : 1.0f;
    Gdiplus::GraphicsPath path;
    Rounded(path, thickness / 2, thickness / 2, full_width - thickness, full_height - thickness,
            shell_style::split_outline_radius - thickness / 2);
    Gdiplus::Pen outline(Gdiplus::Color(split_ink   ? split_ink
                                        : hover > 0 ? shell_style::split_highlight
                                        : active    ? shell_style::split_outline_active
                                                    : shell_style::split_outline_inactive),
                         thickness);
    g.DrawPath(&outline, &path);
  } else if (id == 8300) {
    g.Clear(Gdiplus::Color(shell_style::split_background));
    if (active) {
      Gdiplus::GraphicsPath handle;
      Rounded(handle, (width - shell_style::split_handle_width) / 2.0f,
              (height - shell_style::split_handle_height) / 2.0f, shell_style::split_handle_width,
              shell_style::split_handle_height, shell_style::split_handle_radius);
      Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::split_outline_active)};
      g.FillPath(&fill, &handle);
    }
  } else if (id == 8301) {
    g.Clear(Gdiplus::Color(0));
    // CEF image layers paint above native text; keep the label's native surface clear.
    if (tab_width > 0)
      g.ExcludeClip(Gdiplus::Rect((width - tab_width) / 2, 48, tab_width, 20));
    Gdiplus::GraphicsPath path;
    Rounded(path, 0, 0, static_cast<float>(width), static_cast<float>(height),
            shell_style::split_content_radius);
    Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::split_preview_surface)};
    g.FillPath(&fill, &path);
  } else if (id == 8302) {
    g.Clear(Gdiplus::Color(0));
    Gdiplus::Pen circle(Gdiplus::Color(split_ink ? split_ink : shell_style::split_primary), 2);
    Gdiplus::SolidBrush fill{Gdiplus::Color(split_ink ? split_ink : shell_style::split_primary)};
    g.DrawEllipse(&circle, 3.0f, 3.0f, 18.0f, 18.0f);
    g.FillRectangle(&fill, 11, 7, 2, 10);
    g.FillRectangle(&fill, 7, 11, 10, 2);
  } else if (id == 8350) {
    g.Clear(Gdiplus::Color(0));
    // ContentsContainerOutline::SetClipPath inside the existing mini Widget footprint.
    // shortcut: transparent corners retain the existing rectangular Widget hit area.
    g.ExcludeClip(Gdiplus::Rect(width - 25, height - 25, 24, 24));
    if (tab_width)
      g.ExcludeClip(Gdiplus::Rect(16, height - 25, tab_width, 24));
    const float r = 7.5f, left = .5f, right = width - .5f, bottom = height - .5f;
    Gdiplus::GraphicsPath contour, surface;
    contour.AddArc(right - 2 * r, .5f - r, 2 * r, 2 * r, 0, 90);
    contour.AddLine(right - r, .5f + r, left + 2 * r, .5f + r);
    contour.AddArc(left + r, .5f + r, 2 * r, 2 * r, 270, -90);
    contour.AddLine(left + r, .5f + 2 * r, left + r, bottom - r);
    contour.AddArc(left - r, bottom - 2 * r, 2 * r, 2 * r, 0, 90);
    surface.AddPath(&contour, false);
    surface.AddLine(left, bottom, right, bottom);
    surface.AddLine(right, bottom, right, .5f);
    surface.CloseFigure();
    Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::split_background)};
    Gdiplus::Pen outline(Gdiplus::Color(split_ink), 1);
    g.FillPath(&fill, &surface);
    g.DrawPath(&outline, &contour);
  } else if (id == 8351) {
    g.Clear(Gdiplus::Color(0));
    if (favicon) {
      int iw = 0, ih = 0;
      const auto raw =
          favicon->GetAsBitmap(1, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED, iw, ih);
      if (raw && iw > 0 && ih > 0 && iw <= 64 && ih <= 64) {
        std::vector<unsigned char> bytes(raw->GetSize());
        raw->GetData(bytes.data(), bytes.size(), 0);
        Gdiplus::Bitmap icon(iw, ih, iw * 4, PixelFormat32bppPARGB, bytes.data());
        g.DrawImage(&icon, Gdiplus::RectF(0, 0, 16, 16));
      }
    } else
      DrawGlobe(g, 0, 0, split_ink ? split_ink : shell_style::split_mini_foreground);
  } else if (id == 8352) {
    g.Clear(Gdiplus::Color(shell_style::split_background));
    pen.SetColor(Gdiplus::Color(split_ink ? split_ink : shell_style::split_mini_foreground));
    if (hover > 0) {
      Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::tab_hover)};
      g.FillEllipse(&fill, 0, 0, width, height);
    }
    const float cx = width / 2.0f, cy = height / 2.0f;
    g.DrawLine(&pen, cx - 4, cy - 4, cx + 4, cy + 4);
    g.DrawLine(&pen, cx + 4, cy - 4, cx - 4, cy + 4);
  } else if (id == 803) {
    pen.SetColor(Gdiplus::Color(shell_style::focus));
    const float cx = width / 2.0f, cy = height / 2.0f;
    g.DrawEllipse(&pen, cx - 8, cy - 4, 8.0f, 8.0f);
    g.DrawLine(&pen, cx, cy, cx + 9, cy);
    g.DrawLine(&pen, cx + 5, cy, cx + 5, cy + 3);
    g.DrawLine(&pen, cx + 9, cy, cx + 9, cy + 3);
  } else if (id == 817) {
    if (hover > 0) {
      Gdiplus::GraphicsPath pill;
      pill.AddRectangle(Gdiplus::RectF(-1, -1, width + 2.0f, height + 2.0f));
      Rounded(pill, 0, 0, width, height, height / 2.0f);
      Gdiplus::SolidBrush surface{Gdiplus::Color(kToolbar)};
      g.FillPath(&surface, &pill);
    }
  } else if (id == 808) {
    constexpr float x = 0;
    const float y = (height - 16) / 2.0f;
    if (favicon) {
      int iw = 0, ih = 0;
      const auto data = favicon->GetAsBitmap(scale, CEF_COLOR_TYPE_BGRA_8888,
                                            CEF_ALPHA_TYPE_PREMULTIPLIED, iw, ih);
      if (data && iw > 0 && ih > 0) {
        std::vector<unsigned char> icon_pixels(data->GetSize());
        data->GetData(icon_pixels.data(), icon_pixels.size(), 0);
        Gdiplus::Bitmap icon(iw, ih, iw * 4, PixelFormat32bppPARGB, icon_pixels.data());
        g.DrawImage(&icon, Gdiplus::RectF(x, y, 16, 16));
      }
    } else
      DrawGlobe(g, x, y, shell_style::muted);
  } else if ((id >= 809 && id <= 815) || id == 818) {
    DrawInternalPageIcon(g, id, 0, 0, ink);
  } else if (id == NativeChrome::kAgentControl) {
    g.Clear(Gdiplus::Color(0));
    Gdiplus::GraphicsPath corners;
    corners.AddRectangle(Gdiplus::RectF(0, 0, static_cast<float>(width), static_cast<float>(height)));
    Rounded(corners, 1, 1, width - 2.0f, height - 2.0f, (height - 2) / 2.0f);
    Gdiplus::SolidBrush toolbar{Gdiplus::Color(kToolbar)};
    g.FillPath(&toolbar, &corners);
  } else if (id == 816 || id == 804) {
    Gdiplus::GraphicsPath pill;
    pill.AddRectangle(Gdiplus::RectF(-1, -1, width + 2.0f, height + 2.0f));
    Rounded(pill, 0, 0, width, height, id == 816 ? height / 2.0f : 13.0f);
    Gdiplus::SolidBrush surface{Gdiplus::Color(shell_style::popup)};
    g.FillPath(&surface, &pill);
  } else if (id == kToastImage) {
    g.Clear(Gdiplus::Color(0));
    Gdiplus::GraphicsPath pill;
    Rounded(pill, 2, 1, width - 4.0f, height - 4.0f, (height - 4) / 2.0f);
    Gdiplus::SolidBrush fill{Gdiplus::Color(field_surface)};
    Gdiplus::SolidBrush foreground{Gdiplus::Color(split_ink)};
    const auto clip = g.Save();
    g.ExcludeClip(Gdiplus::Rect(40, 7, width - 57, height - 16));
    g.FillPath(&fill, &pill);
    g.Restore(clip);
    const float y = (height - 2.0f) / 2.0f;
    pen.SetColor(Gdiplus::Color(split_ink));
    g.DrawEllipse(&pen, 15.0f, y - 8, 16.0f, 16.0f);
    g.FillEllipse(&foreground, 22.0f, y - 5, 2.0f, 2.0f);
    g.DrawLine(&pen, 23.0f, y, 23.0f, y + 4);
  } else if (id == 800 || id == 801) {
    const auto clip = g.Save();
    const bool find = id == 800;
    const int top = find ? shell_style::find_popup_top : shell_style::popup_padding;
    const int bottom = find ? shell_style::find_popup_bottom : shell_style::popup_padding;
    const int sides = shell_style::popup_padding;
    // The Views content rounds its DIP bounds to native pixels independently of the image.
    // Paint under its edges so both layers meet at fractional display scales.
    constexpr int overlap = 2;
    if (width > 2 * (sides + overlap) && height > top + bottom + 2 * overlap)
      g.ExcludeClip(Gdiplus::Rect(sides + overlap, top + overlap,
                                 width - 2 * (sides + overlap), height - top - bottom - 2 * overlap));
    const float radius = find ? shell_style::find_radius : shell_style::popup_radius;
    Gdiplus::GraphicsPath surface;
    for (int spread : {3, 2, 1}) {
      Gdiplus::GraphicsPath shadow;
      Rounded(shadow, 3.0f - spread, 4.0f + (spread - 1) * .5f,
              width - 6.0f + 2 * spread, height - 9.0f + spread, radius + spread);
      Gdiplus::SolidBrush shade{Gdiplus::Color(((shell_style::popup_shadow >> 24) / 3) << 24)};
      g.FillPath(&shade, &shadow);
    }
    Rounded(surface, 3, 3, width - 6.0f, height - 7.0f, radius);
    Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::popup)};
    Gdiplus::Pen border{Gdiplus::Color(shell_style::popup_border), 1};
    // CEF image layers composite above unlayered text; leave the native interior clear.
    g.FillPath(&fill, &surface);
    g.DrawPath(&border, &surface);
    g.Restore(clip);
  } else if (tab) {
    const bool expanded = !vertical || !compact;
    const float row_height = vertical ? static_cast<float>(height) : kTabHeight;
    const float cy = vertical ? row_height / 2.0f : (kTabHeight + shell_style::tab_top) / 2.0f;
    if (id == 101)
      g.TranslateTransform(-static_cast<float>(tab_width - shell_style::tab_close), 0);
    // Paint shared extensions into both cells, without overlapping native input Views.
    auto active_shape = [&](float origin) {
      Gdiplus::GraphicsPath path;
      TabOutline(path, origin - shell_style::tab_overlap / 2.0f,
                 static_cast<float>(tab_width + shell_style::tab_overlap), split_side);
      Gdiplus::SolidBrush fill{Gdiplus::Color(kToolbar)};
      g.FillPath(&fill, &path);
    };
    if (vertical) {
      if (active || hover || dragged) {
        Gdiplus::GraphicsPath path;
        Rounded(path, 0, 0, static_cast<float>(tab_width), row_height,
                shell_style::vertical_radius);
        Gdiplus::SolidBrush fill{Gdiplus::Color(TabFill(true, active, dragged, hover))};
        g.FillPath(&fill, &path);
        // Facing edges join the collection; outer corners identify its orientation.
        if (split_side && !dragged) {
          if (compact)
            g.FillRectangle(&fill, 0.0f, split_side < 0 ? row_height / 2 : 0.0f,
                            static_cast<float>(tab_width), row_height / 2);
          else
            g.FillRectangle(&fill, split_side < 0 ? tab_width / 2.0f : 0.0f, 0.0f,
                            tab_width / 2.0f + .5f, row_height);
        }
      }
    } else if (active || dragged)
      active_shape(0);
    else if (hover) {
      Gdiplus::GraphicsPath path;
      if (split_side) {
        const float left = split_side > 0 ? -1.0f : 3.0f;
        const float right = split_side < 0 ? tab_width + 1.0f : tab_width - 3.0f;
        const float top = shell_style::tab_top, bottom = kTabHeight - 1.0f, r = 10;
        if (split_side < 0) {
          path.AddArc(left, top, 2 * r, 2 * r, 180, 90);
          path.AddLine(left + r, top, right, top);
          path.AddLine(right, top, right, bottom);
          path.AddLine(right, bottom, left + r, bottom);
          path.AddArc(left, bottom - 2 * r, 2 * r, 2 * r, 90, 90);
        } else {
          path.AddLine(left, top, right - r, top);
          path.AddArc(right - 2 * r, top, 2 * r, 2 * r, 270, 90);
          path.AddArc(right - 2 * r, bottom - 2 * r, 2 * r, 2 * r, 0, 90);
          path.AddLine(right - r, bottom, left, bottom);
        }
        path.CloseFigure();
      } else
        Rounded(path, 3, shell_style::tab_top, tab_width - 6.0f,
                kTabHeight - shell_style::tab_top - 2.0f, shell_style::tab_top_radius);
      Gdiplus::SolidBrush fill{Gdiplus::Color(Blend(kFrame, shell_style::tab_hover, hover))};
      g.FillPath(&fill, &path);
    }
    if (!vertical && left_active)
      active_shape(-static_cast<float>(tab_width));
    if (!vertical && right_active)
      active_shape(static_cast<float>(tab_width));
    if (!vertical && split_side >= 0 && !active && !right_active && !hover) {
      Gdiplus::Pen separator(Gdiplus::Color(shell_style::separator), 1);
      g.DrawLine(&separator, tab_width - 0.5f, cy - 8, tab_width - 0.5f, cy + 8);
    }
    if (id == 100) {
      const float icon_x = vertical ? 8.0f : split_side > 0 ? 8.0f : 11.0f;
      const auto icon_transform = g.Save();
      if (unloaded && !loading) {
        Gdiplus::Pen ring(Gdiplus::Color(shell_style::muted), 1.2f);
        for (int slot = 0; slot < 8; ++slot)
          g.DrawArc(&ring, icon_x - 2.f, cy - 10.f, 20.f, 20.f, 45.f * slot, 23.f);
        g.TranslateTransform(icon_x + 8, cy);
        g.ScaleTransform(.75f, .75f);
        g.TranslateTransform(-icon_x - 8, -cy);
      }
      if (loading) {
        Gdiplus::Pen icon(Gdiplus::Color(shell_style::muted), 1.2f);
        g.DrawArc(&icon, icon_x + 2, cy - 6, 12.0f, 12.0f, 35.0f, 275.0f);
      } else if (internal_icon) {
        DrawInternalPageIcon(g, internal_icon, icon_x, cy - 8, ink);
      } else {
        bool painted = false;
        int iw = 0, ih = 0;
        const auto icon_data = favicon ? favicon->GetAsBitmap(
            scale, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED, iw, ih) : nullptr;
        if (icon_data && iw > 0 && ih > 0 && iw <= 64 && ih <= 64) {
          std::vector<unsigned char> icon_pixels(static_cast<std::size_t>(iw) * ih * 4);
          if (icon_data->GetData(icon_pixels.data(), icon_pixels.size(), 0) == icon_pixels.size()) {
            for (std::size_t alpha = 3; alpha < icon_pixels.size(); alpha += 4) {
              if (!icon_pixels[alpha])
                continue;
              Gdiplus::Bitmap icon(iw, ih, iw * 4, PixelFormat32bppPARGB, icon_pixels.data());
              painted = g.DrawImage(
                  &icon, Gdiplus::RectF(icon_x, cy - 8, shell_style::icon, shell_style::icon)) ==
                  Gdiplus::Ok;
              break;
            }
          }
        }
        if (!painted)
          DrawGlobe(g, icon_x, cy - 8, shell_style::muted);
      }
      g.Restore(icon_transform);
      const bool media_badge = compact || tab_width < 74;
      if (media_playing) {
        const float x = media_badge ? icon_x + 13.0f : tab_width - 43.0f;
        const float y = media_badge ? cy + 7.0f : cy;
        const auto transform = g.Save();
        g.TranslateTransform(x, y);
        if (media_badge) {
          Gdiplus::SolidBrush back{Gdiplus::Color(vertical && active ? shell_style::active_tab
                                                   : active ? kToolbar : kFrame)};
          g.FillEllipse(&back, -7.5f, -7.5f, 15.f, 15.f);
          g.ScaleTransform(.72f, .72f);
        }
        const Gdiplus::PointF speaker[] =
            {{-7, -3}, {-4, -3}, {0, -6}, {0, 6}, {-4, 3}, {-7, 3}};
        Gdiplus::Color speaker_color;
        ink.GetColor(&speaker_color);
        Gdiplus::Pen wave(speaker_color, 1.25f);
        g.FillPolygon(&ink, speaker, 6);
        g.DrawArc(&wave, -3.f, -4.f, 8.f, 8.f, -56.f, 112.f);
        g.DrawArc(&wave, -5.f, -6.f, 12.f, 12.f, -52.f, 104.f);
        g.Restore(transform);
      }
      const int left = TabTitleLeft(vertical, split_side);
      const int text_width = tab_width - left - TabTitleTrailing(media_playing, compact, tab_width);
      if (expanded && text_width > 0) {
        // The CEF image layer composites above the native label.
        Gdiplus::SolidBrush clear{Gdiplus::Color(0)};
        const auto mode = g.GetCompositingMode();
        g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        g.FillRectangle(&clear, static_cast<float>(left), cy - 11,
                        static_cast<float>(text_width), 22.f);
        g.SetCompositingMode(mode);
      }
    }
    if (id == 101 && close_hover) {
      Gdiplus::SolidBrush close_fill{Gdiplus::Color(shell_style::close_hover)};
      g.FillEllipse(&close_fill, tab_width - 28.0f, cy - 10, 20.0f, 20.0f);
    }
    if (expanded && !closing) {
      Gdiplus::GraphicsPath close;
      parity_icons::Close(close);
      const auto transform = g.Save();
      g.TranslateTransform(tab_width - 30.0f, cy - 12);
      g.FillPath(&ink, &close);
      g.Restore(transform);
    }
  } else {
    if (vertical && id == 201 && hover > 0) {
      Gdiplus::GraphicsPath path;
      Rounded(path, 0, 0, static_cast<float>(width), static_cast<float>(height),
              shell_style::vertical_new_tab_radius);
      Gdiplus::SolidBrush fill(Gdiplus::Color(Blend(kFrame, shell_style::tab_hover, hover)));
      g.FillPath(&fill, &path);
    }
    if ((id == 201 && left_active) || (id == 202 && right_active)) {
      Gdiplus::GraphicsPath path;
      const float origin = id == 201 ? -static_cast<float>(tab_width) : width;
      TabOutline(path, origin - shell_style::tab_overlap / 2.0f,
                 static_cast<float>(tab_width + shell_style::tab_overlap));
      Gdiplus::SolidBrush fill{Gdiplus::Color(kToolbar)};
      g.FillPath(&fill, &path);
    }
    if (hover > 0.0f && !(vertical && id == 201) &&
        id != NativeChrome::kSiteControls && id != 704) {
      Gdiplus::SolidBrush fill(Gdiplus::Color(
          id == 903 ? Blend(kFrame, shell_style::destructive, hover)
          : id == 305
                      ? Blend(field, shell_style::ink, hover * 0.20f)
                      : Blend(background, kHover, hover)));
      if (caption) {
        g.FillRectangle(&fill, 0, 0, width, height);
      } else if (vertical && id == 204) {
        Gdiplus::GraphicsPath path;
        Rounded(path, 2, 2, width - 4.0f, height - 4.0f, shell_style::vertical_radius);
        g.FillPath(&fill, &path);
      } else {
        const float diameter = std::min(28.0f, static_cast<float>(std::min(width, height) - 4));
        const float offset = id == 201 || id == 202 ? shell_style::tab_top / 2.0f : 0;
        g.FillEllipse(&fill, (width - diameter) / 2, (height - diameter) / 2 + offset, diameter,
                      diameter);
      }
    }
    if (id == 903 && hover > 0.5f) {
      pen.SetColor(Gdiplus::Color(shell_style::selection_text));
    }
    const float x = width / 2.0f;
    const float y =
        height / 2.0f + (!vertical && (id == 201 || id == 202) ? shell_style::tab_top / 2.0f : 0);
    if (id >= 5400 && id <= 5403) {
      if (id == 5401) {
        Gdiplus::PointF points[3]{{x - 6, y}, {x - 1, y + 5}, {x + 7, y - 5}};
        g.DrawLines(&pen, points, 3);
      } else if (id == 5402 || id == 5403) {
        g.DrawEllipse(&pen, x - 8, y - 8, 16.0f, 16.0f);
        if (id == 5402) {
          g.DrawLine(&pen, x, y - 4, x, y + 1);
          g.FillEllipse(&ink, x - 1, y + 4, 2.0f, 2.0f);
        } else
          g.DrawLine(&pen, x - 5, y - 5, x + 5, y + 5);
      } else {
        Gdiplus::PointF points[6]{{x - 6, y - 9}, {x + 2, y - 9}, {x + 7, y - 4},
                                  {x + 7, y + 9}, {x - 6, y + 9}, {x - 6, y - 9}};
        g.DrawLines(&pen, points, 6);
        g.DrawLine(&pen, x + 2, y - 9, x + 2, y - 4);
        g.DrawLine(&pen, x + 2, y - 4, x + 7, y - 4);
      }
    } else if (id == 5300) {
      g.DrawEllipse(&pen, x - 6, y - 6, 8.0f, 8.0f);
      g.DrawLine(&pen, x + 1, y + 1, x + 6, y + 6);
    } else if (id == 5301) {
      g.DrawRectangle(&pen, x - 6, y - 5, 12.0f, 10.0f);
      g.DrawLine(&pen, x - 6, y - 2, x + 6, y - 2);
    } else if (id == 5302) {
      Gdiplus::PointF points[5]{
          {x - 4, y - 6}, {x + 4, y - 6}, {x + 4, y + 6}, {x, y + 3}, {x - 4, y + 6}};
      g.DrawPolygon(&pen, points, 5);
    } else if (id == 5303) {
      g.DrawEllipse(&pen, x - 6, y - 6, 12.0f, 12.0f);
      g.DrawLine(&pen, x, y - 3, x, y);
      g.DrawLine(&pen, x, y, x + 3, y + 2);
    } else if (id == 5304) {
      g.DrawLine(&pen, x - 5, y, x + 5, y);
      g.DrawLine(&pen, x + 1, y - 4, x + 5, y);
      g.DrawLine(&pen, x + 5, y, x + 1, y + 4);
    } else if (id == 901) {
      g.DrawLine(&pen, x - 5, y, x + 5, y);
    } else if (id == 902) {
      if (maximized) {
        g.DrawRectangle(&pen, x - 3, y - 6, 8.0f, 8.0f);
      }
      Gdiplus::SolidBrush back(Gdiplus::Color(hover > 0.0f ? kHover : background));
      g.FillRectangle(&back, x - 5, y - 4, 8.0f, 8.0f);
      g.DrawRectangle(&pen, x - 5, y - 4, 8.0f, 8.0f);
    } else if (id == 903) {
      g.DrawLine(&pen, x - 5, y - 5, x + 5, y + 5);
      g.DrawLine(&pen, x + 5, y - 5, x - 5, y + 5);
    } else if (id == 204) {
      const float direction = active ? -1.0f : 1.0f;
      g.DrawLine(&pen, x - direction * 2, y - 5, x + direction * 3, y);
      g.DrawLine(&pen, x + direction * 3, y, x - direction * 2, y + 5);
      g.DrawLine(&pen, x - direction * 6, y - 6, x - direction * 6, y + 6);
    } else if (id == 201) {
      const float arm = vertical ? 6.0f : 5.0f;
      g.DrawLine(&pen, x - arm, y, x + arm, y);
      g.DrawLine(&pen, x, y - arm, x, y + arm);
    } else if (id == 301 || id == 302) {
      const float direction = id == 301 ? -1.0f : 1.0f;
      g.DrawLine(&pen, x - direction * 6, y, x + direction * 5, y);
      g.DrawLine(&pen, x + direction * 5, y, x, y - 5);
      g.DrawLine(&pen, x + direction * 5, y, x, y + 5);
    } else if (id == 308 || id == 303) {
      Gdiplus::GraphicsPath path;
      if (id == 308)
        toolbar_icons::Stop(path);
      else
        toolbar_icons::Reload(path);
      g.TranslateTransform(x - 10, y - 10);
      g.FillPath(&ink, &path);
    } else if (id == 701 || id == 702 || id == 703) {
      Gdiplus::GraphicsPath path;
      if (id == 701)
        parity_icons::Previous(path);
      else if (id == 702)
        parity_icons::Next(path);
      else
        parity_icons::Close(path);
      g.TranslateTransform(x - 12, y - 12);
      g.FillPath(&ink, &path);
    } else if (id == 202) {
      const float direction = 1.0f;
      g.DrawLine(&pen, x - 4, y - direction * 2, x, y + direction * 2);
      g.DrawLine(&pen, x, y + direction * 2, x + 4, y - direction * 2);
    } else if (id == 312) {
      for (int offset : {-5, 0, 5})
        g.FillEllipse(&ink, x - 1.4f, y + offset - 1.4f, 2.8f, 2.8f);
    } else if (id == NativeChrome::kSiteControls && enabled) {
      Gdiplus::SolidBrush surface{
          Gdiplus::Color(Blend(field, shell_style::ink, 0.10f + 0.14f * hover))};
      g.FillEllipse(&surface, x - 12, y - 12, 24.0f, 24.0f);
      for (const int offset : {-4, 4}) {
        const float knob = x - offset * 0.75f;
        const float row = y + offset;
        g.DrawLine(&pen, x - 7, row, knob - 2.5f, row);
        g.DrawLine(&pen, knob + 2.5f, row, x + 7, row);
        g.DrawEllipse(&pen, knob - 2, row - 2, 4.0f, 4.0f);
      }
    } else if (id == 305) {
      Gdiplus::PointF points[10];
      for (int i = 0; i < 10; ++i) {
        const double angle = (i * 36.0 - 90.0) * 3.141592653589793 / 180.0;
        const float radius = i % 2 ? 3.4f : 8.0f;
        points[i] = Gdiplus::PointF(x + radius * static_cast<float>(std::cos(angle)),
                                    y + radius * static_cast<float>(std::sin(angle)));
      }
      if (active)
        g.FillPolygon(&ink, points, 10);
      g.DrawPolygon(&pen, points, 10);
    } else if (id == 306) {
      if (active || badge) {
        ink.SetColor(Gdiplus::Color(shell_style::progress));
        pen.SetColor(Gdiplus::Color(shell_style::progress));
      }
      if (badge) {
        Gdiplus::Pen track(Gdiplus::Color(shell_style::separator), 2);
        pen.SetWidth(2);
        g.DrawEllipse(&track, x - 9, y - 9, 18.0f, 18.0f);
        g.DrawArc(&pen, x - 9, y - 9, 18.0f, 18.0f, -90.0f,
                  download_percent < 0 ? 90.0f : download_percent * 3.6f);
      }
      Gdiplus::GraphicsPath path;
      parity_icons::Download(path);
      const auto transform = g.Save();
      const float factor = badge ? 0.58f : 0.83f;
      g.TranslateTransform(x - 12 * factor, y - 12 * factor);
      g.ScaleTransform(factor, factor);
      g.FillPath(&ink, &path);
      g.Restore(transform);
      if (badge) {
        // The native counter sits in the upper-right corner of the toolbar button.
        g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        Gdiplus::SolidBrush clear{Gdiplus::Color(0)};
        g.FillRectangle(&clear, width - 13, 3, 12, 11);
      }
    }
  }
  if (focused && enabled && id != 802) {
    g.ResetTransform();
    g.ScaleTransform(scale, scale);
    Gdiplus::GraphicsPath ring;
    Rounded(ring, 2, 2, width - 4.0f, height - 4.0f, 5);
    Gdiplus::Pen border{Gdiplus::Color(shell_style::focus), 1.5f};
    g.DrawPath(&border, &ring);
  }
  auto image = CefImage::CreateImage();
  g.Flush(Gdiplus::FlushIntentionSync);
  image->AddBitmap(scale, pw, ph, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED,
                   pixels.data(), pixels.size());
  return image;
}

}  // namespace

thread_local std::vector<NativeChrome*> NativeChrome::input_owners_;
thread_local HHOOK NativeChrome::shared_input_hook_ = nullptr;

NativeChrome::NativeChrome(CefRefPtr<CefWindow> window,
                           CefRefPtr<CefTextfieldDelegate> field_delegate,
                           Action action,
                           TabAction tab_action,
                           ReorderAction reorder,
                           ReorderPreview reorder_preview,
                           PasteAction paste,
                           Diagnostic diagnostic,
                           bool private_mode, bool private_available)
    : window_(window),
      action_(std::move(action)),
      tab_action_(std::move(tab_action)),
      reorder_(std::move(reorder)),
      reorder_preview_(std::move(reorder_preview)),
      paste_(std::move(paste)),
      diagnostic_(std::move(diagnostic)),
      private_mode_(private_mode),
      private_available_(private_available) {
  diagnostic_("native_chrome_begin");
  Theme();
  RefreshMotionPreference();
  Gdiplus::GdiplusStartupInput input;
  if (Gdiplus::GdiplusStartup(&drawing_token_, &input, nullptr) != Gdiplus::Ok)
    throw std::runtime_error("native drawing startup failed");
  root_ = CefPanel::CreatePanel(this);
  main_ = CefPanel::CreatePanel(this);
  tabstrip_ = CefPanel::CreatePanel(this);
  tabstrip_->SetID(11);
  toolbar_ = CefPanel::CreatePanel(this);
  toolbar_->SetID(12);
  bookmark_bar_ = CefPanel::CreatePanel(this);
  bookmark_bar_->SetID(13);
  bookmark_bar_->SetBackgroundColor(kToolbar);
  bookmark_bar_->SetVisible(false);
  CefBoxLayoutSettings bookmark_layout;
  bookmark_layout.horizontal = true;
  bookmark_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  bookmark_layout.inside_border_insets =
      CefInsets(kBookmarkTop, kBookmarkInset, kBookmarkBottom, kBookmarkInset);
  bookmark_layout.between_child_spacing = kBookmarkGap;
  bookmark_bar_->SetToBoxLayout(bookmark_layout);
  contents_ = CefPanel::CreatePanel(this);
  body_ = CefPanel::CreatePanel(this);
  devtools_slot_ = CefPanel::CreatePanel(this);
  devtools_separator_ = CefPanel::CreatePanel(this);
  rail_space_ = CefPanel::CreatePanel(this);
  rail_space_->SetID(19);
  rail_space_->SetVisible(false);
  body_->AddChildView(contents_);
  body_->AddChildView(devtools_separator_);
  body_->AddChildView(devtools_slot_);
  devtools_separator_->SetVisible(false);
  devtools_slot_->SetVisible(false);
  devtools_slot_->SetToFillLayout();
  root_->AddChildView(rail_space_);
  root_->AddChildView(main_);
  rail_space_->SetToFillLayout();
  root_->SetBackgroundColor(kToolbar);
  tabstrip_->SetBackgroundColor(kFrame);
  toolbar_->SetBackgroundColor(kToolbar);
  contents_->SetBackgroundColor(shell_style::surface);
  for (auto panel : {tabstrip_, toolbar_, bookmark_bar_, body_})
    main_->AddChildView(panel);
  CefBoxLayoutSettings vertical;
  vertical.horizontal = false;
  vertical.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  main_->SetToBoxLayout(vertical)->SetFlexForView(body_, 1);
  auto row = vertical;
  row.horizontal = true;
  root_->SetToBoxLayout(row)->SetFlexForView(main_, 1);
  CefBoxLayoutSettings horizontal;
  horizontal.horizontal = true;
  horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_START;
  auto body_layout = horizontal;
  body_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  body_->SetToBoxLayout(body_layout)->SetFlexForView(contents_, 1);
  horizontal.inside_border_insets = CefInsets(0, 8, 0, 0);
  auto strip_layout = tabstrip_->SetToBoxLayout(horizontal);
  horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  horizontal.inside_border_insets = CefInsets(7, 8, 7, 8);
  horizontal.between_child_spacing = 4;
  auto toolbar_layout = toolbar_->SetToBoxLayout(horizontal);
  contents_->SetToFillLayout();
  // FillLayout also stretches CEF's internal overlay z-order reference View.
  // Only the Shell root consumes space; overlay references keep zero height.
  CefBoxLayoutSettings window_layout;
  window_layout.horizontal = false;
  window_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  auto layout = window_->SetToBoxLayout(window_layout);
  window_->AddChildView(root_);
  layout->SetFlexForView(root_, 1);
  diagnostic_("native_chrome_panels");
  for (const auto& [id, name] : std::vector<std::pair<int, const char*>>{
           {201, "새 탭"}, {901, "최소화"}, {902, "최대화 또는 복원"}, {903, "창 닫기"}})
    Button(id, name, tabstrip_);
  for (const auto& [id, name] :
       std::vector<std::pair<int, const char*>>{{301, "뒤로"}, {302, "앞으로"}, {303, "새로고침"}})
    Button(id, name, toolbar_);
  auto spacer = CefPanel::CreatePanel(this);
  spacer->SetID(14);
  tabstrip_->AddChildViewAt(spacer, 1);
  strip_layout->SetFlexForView(spacer, 1);
  auto split_button = CefMenuButton::CreateMenuButton(this, "");
  split_button->SetID(317);
  split_button->SetInsets(CefInsets());
  split_button->SetBackgroundColor(0);
  split_button->SetInkDropEnabled(false);
  split_button->SetFocusable(true);
  split_button->SetVisible(false);
  split_button->SetAccessibleName("분할 보기에서 탭 열기");
  toolbar_->AddChildView(split_button);
  controls_[317] = split_button;
  auto address_gap = CefPanel::CreatePanel(this);
  address_gap->SetID(15);
  toolbar_->AddChildView(address_gap);
  location_ = CefPanel::CreatePanel(this);
  location_->SetID(18);
  toolbar_->AddChildView(location_);
  toolbar_layout->SetFlexForView(location_, 1);
  location_->SetToFillLayout();
  location_->SetBackgroundColor(0);
  location_background_ = CefLabelButton::CreateLabelButton(this, "");
  location_background_->SetID(802);
  location_background_->SetInsets(CefInsets());
  location_background_->SetMinimumSize(CefSize(1, 1));
  location_background_->SetEnabled(false);
  location_background_->SetFocusable(false);
  location_background_->SetInkDropEnabled(false);
  location_background_->SetBackgroundColor(0);
  location_->AddChildView(location_background_);
  location_row_ = CefPanel::CreatePanel(this);
  location_row_->SetID(180);
  location_row_->SetBackgroundColor(0);
  location_->AddChildView(location_row_);
  CefBoxLayoutSettings location_layout;
  location_layout.horizontal = true;
  location_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  auto address_layout = location_row_->SetToBoxLayout(location_layout);
  auto leading = Button(kSiteControls, "사이트 정보 및 권한", location_row_);
  leading->SetEnabled(false);
  leading->SetFocusable(false);
  omnibox_ = CefTextfield::CreateTextfield(field_delegate);
  diagnostic_("native_chrome_controls");
  omnibox_->SetID(31);
  omnibox_->SetAccessibleName("주소 입력 또는 검색");
  omnibox_->SetFontList("Segoe UI, 14px");
  omnibox_->SetBackgroundColor(0);
  // CEF154 SetInsets replaces the Textfield border and removes its default FocusRing.
  omnibox_->SetInsets(CefInsets(0, 0, 0, 8));
  location_row_->AddChildView(omnibox_);
  address_layout->SetFlexForView(omnibox_, 1);
  auto bookmark = Button(305, "이 페이지를 북마크에 추가 (Ctrl+D)", location_row_);
  bookmark->SetEnabled(false);
  auto trailing = Button(315, "", location_row_);
  trailing->SetEnabled(false);
  trailing->SetFocusable(false);
  auto download_slot = CefPanel::CreatePanel(this);
  download_slot->SetID(8360);
  download_slot->SetToFillLayout();
  toolbar_->AddChildView(download_slot);
  auto downloads = Button(306, "최근 다운로드", download_slot);
  downloads->SetEnabled(false);
  auto badge_row = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings badge_layout;
  badge_layout.horizontal = true;
  badge_layout.main_axis_alignment = CEF_AXIS_ALIGNMENT_END;
  badge_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_START;
  badge_layout.inside_border_insets = CefInsets(3, 0, 0, 1);
  badge_row->SetToBoxLayout(badge_layout);
  download_slot->AddChildView(badge_row);
  badge_row->SetBackgroundColor(0);
  download_badge_ = CefLabelButton::CreateLabelButton(this, " ");
  download_badge_->SetEnabled(false);
  download_badge_->SetFocusable(false);
  download_badge_->SetFontList("Segoe UI, Bold 9px");
  download_badge_->SetMinimumSize(CefSize(12, 11));
  download_badge_->SetMaximumSize(CefSize(12, 11));
  badge_row->AddChildView(download_badge_);
  download_badge_->SetInsets(CefInsets());
  download_badge_->SetVisible(false);
  diagnostic_("native_page_controls_begin");
  for (const auto& [id, label] : std::vector<std::pair<int, const char*>>{
           {307, "−"}, {309, "100%"}, {310, "+"}, {311, "찾기"}}) {
    auto b = Button(id, label, toolbar_);
    b->SetText(label);
    b->SetFontList("Segoe UI, 13px");
  }
  controls_.at(307)->SetAccessibleName("축소 (Ctrl+−)");
  controls_.at(309)->SetAccessibleName("기본 배율 (Ctrl+0)");
  controls_.at(310)->SetAccessibleName("확대 (Ctrl++)");
  controls_.at(311)->SetAccessibleName("페이지에서 찾기 (Ctrl+F)");
  find_row_ = CefPanel::CreatePanel(this);
  diagnostic_("native_find_row_created");
  find_row_->SetID(16);
  find_row_->SetBackgroundColor(shell_style::popup);
  find_row_->SetToBoxLayout(horizontal);
  const auto dc = GetDC(nullptr);
  const auto font =
      CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                  CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  if (dc && font) {
    const auto previous = SelectObject(dc, font);
    TEXTMETRICW metrics{};
    if (GetTextMetricsW(dc, &metrics))
      find_text_width_ = 30 * metrics.tmAveCharWidth + 8;
    SelectObject(dc, previous);
  }
  if (font)
    DeleteObject(font);
  if (dc)
    ReleaseDC(nullptr, dc);
  find_field_ = CefTextfield::CreateTextfield(field_delegate);
  diagnostic_("native_find_field_created");
  find_field_->SetID(32);
  find_field_->SetAccessibleName("페이지에서 찾기");
  find_field_->SetFontList("Segoe UI, Medium 13px");
  find_field_->SetInsets(CefInsets(0, 4, 0, 4));
  find_field_->SetBackgroundColor(shell_style::popup);
  find_row_->AddChildView(find_field_);
  find_result_ = CefLabelButton::CreateLabelButton(this, "0 / 0");
  diagnostic_("native_find_result_created");
  find_result_->SetEnabled(false);
  find_result_->SetFocusable(false);
  find_result_->SetInsets(CefInsets());
  find_result_->SetBackgroundColor(shell_style::popup);
  for (int state = 0; state < 4; ++state)
    find_result_->SetTextColor(static_cast<cef_button_state_t>(state), shell_style::muted);
  find_result_->SetFontList("Segoe UI, 13px");
  find_row_->AddChildView(find_result_);
  find_separator_ = CefPanel::CreatePanel(this);
  find_separator_->SetID(25);
  find_separator_->SetBackgroundColor(shell_style::separator);
  find_row_->AddChildView(find_separator_);
  for (const auto& [id, label] : std::vector<std::pair<int, const char*>>{
           {704, "대소문자 구분"}, {701, "이전 결과"}, {702, "다음 결과"}, {703, "찾기 닫기"}}) {
    auto b = Button(id, label, find_row_);
    b->SetMinimumSize(CefSize(shell_style::control, shell_style::control));
    b->SetMaximumSize(CefSize(shell_style::control, shell_style::control));
  }
  controls_.at(701)->SetAccessibleName("이전 결과 (Shift+Enter)");
  controls_.at(702)->SetAccessibleName("다음 결과 (Enter)");
  controls_.at(703)->SetAccessibleName("찾기 닫기 (Esc)");
  controls_.at(704)->SetText("Aa");
  controls_.at(704)->SetFontList("Segoe UI, 13px");
  controls_.at(704)->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
  controls_.at(704)->SetTooltipText("대소문자 구분");
  diagnostic_("native_find_controls_ready");
  for (int id : {307, 309, 310, 311})
    controls_.at(id)->SetVisible(false);
  if (private_mode_) {
    controls_.at(305)->SetVisible(false);
    auto indicator = CefLabelButton::CreateLabelButton(this, "시크릿 모드");
    indicator->SetID(kNewPrivateWindow);
    indicator->SetFocusable(false);
    indicator->SetEnabled(false);
    indicator->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::ink);
    indicator->SetBackgroundColor(shell_style::field);
    indicator->SetFontList("Malgun Gothic, 12px");
    indicator->SetInsets(CefInsets(0, 8, 0, 8));
    toolbar_->AddChildView(indicator);
    private_indicator_ = indicator;
  }
  for (const auto& [id, label, parent] :
       std::vector<std::tuple<int, const char*, CefRefPtr<CefPanel>>>{
           {312, "브라우저 메뉴", toolbar_}, {202, "모든 탭", tabstrip_}}) {
    auto b = CefMenuButton::CreateMenuButton(this, "");
    b->SetID(id);
    b->SetFontList("Segoe UI, 18px");
    b->SetAccessibleName(label);
    b->SetTooltipText(label);
    b->SetBackgroundColor(0);
    b->SetInkDropEnabled(false);
    b->SetTextColor(CEF_BUTTON_STATE_NORMAL, shell_style::ink);
    parent->AddChildView(b);
    controls_[id] = b;
  }
  tabstrip_->ReorderChildView(controls_.at(202), 0);
  caption_space_ = CefPanel::CreatePanel(this);
  caption_space_->SetID(17);
  caption_space_->SetBackgroundColor(kToolbar);
  caption_space_->SetVisible(false);
  toolbar_->AddChildView(caption_space_);
  // Keep navigation below every lazily created Find/Suggestions/Download overlay.
  CreateVertical();
  ready_ = true;
  diagnostic_("native_chrome_ready");
  Theme();
  diagnostic_("native_chrome_theme");
  Layout();
  diagnostic_("native_chrome_layout");
  if (!InstallCaptionHook())
    throw std::runtime_error("caption integration failed");
}
NativeChrome::~NativeChrome() {
  if (drawing_token_)
    Gdiplus::GdiplusShutdown(drawing_token_);
}
CefRefPtr<CefLabelButton> NativeChrome::Button(int id,
                                               const std::string& name,
                                               CefRefPtr<CefPanel> parent) {
  auto button = CefLabelButton::CreateLabelButton(this, "");
  button->SetID(id);
  button->SetInsets(CefInsets());
  button->SetMinimumSize(CefSize());
  if (id == 201)
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
  button->SetBackgroundColor(0);
  button->SetInkDropEnabled(false);
  button->SetTextColor(CEF_BUTTON_STATE_NORMAL, shell_style::ink);
  button->SetTextColor(CEF_BUTTON_STATE_HOVERED, shell_style::ink);
  button->SetTextColor(CEF_BUTTON_STATE_PRESSED, shell_style::ink);
  button->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::muted);
  button->SetAccessibleName(name);
  // Caption controls must not blur/cancel a page's active IME composition.
  button->SetFocusable((id < 901 || id > 903) && id != 204);
  parent->AddChildView(button);
  controls_[id] = button;
  return button;
}
void NativeChrome::Project(const browser::Snapshot& state,
                           browser::WorkspaceId workspace,
                           bool pending) {
  projected_workspace_ = workspace;
  const bool was_ready = ready_;
  const bool was_vertical = vertical_;
  // Attaching children can synchronously reenter native theme/layout callbacks.
  ready_ = false;
  const bool animate = tabs_initialized_ && window_->IsVisible() && MotionEnabled();
  if (drag_tab_ && (!state.tabs.count(drag_tab_) ||
                    state.tabs.at(drag_tab_).runtime.state == browser::RuntimeState::Closing))
    CancelTabDrag();
  std::vector<browser::TabId> ids;
  browser::TabId active;
  if (const auto it = state.workspaces.find(workspace); it != state.workspaces.end()) {
    ids = it->second.tabs;
    active = it->second.active_tab;
    SetVertical(it->second.tab_mode == browser::TabMode::Vertical);
  }
  for (auto it = tabs_.begin(); it != tabs_.end();) {
    if (std::find(ids.begin(), ids.end(), it->first) != ids.end()) {
      ++it;
      continue;
    }
    for (auto b : {it->second.select, it->second.close}) {
      actions_.erase(b->GetID());
      controls_.erase(b->GetID());
    }
    if (animate && it->second.panel->IsVisible()) {
      auto& tab = it->second;
      const auto position = std::find(order_.begin(), order_.end(), it->first);
      tab.closing_predecessor = position != order_.begin() && position != order_.end()
                                    ? *std::prev(position)
                                    : browser::TabId{};
      tab.panel->SetEnabled(false);
      tab.close->SetVisible(false);
      tab.from_bounds = tab.panel->GetBounds();
      if (vertical_)
        tab.from_bounds.y += vertical_offset_;
      tab.target_bounds = tab.from_bounds;
      if (vertical_)
        tab.target_bounds.height = 1;
      else
        tab.target_bounds.width = 1;
      tab.placement.finish(0);
      tab.placement.retarget(1, 200, shell_motion::Curve::Out, shell_motion::now_ms());
      retired_tabs_.push_back(std::move(tab));
    } else
      it->second.panel->GetParentView()->AsPanel()->RemoveChildView(it->second.panel);
    it = tabs_.erase(it);
  }
  for (auto id : ids) {
    if (!tabs_.count(id)) {
      auto& tab = tabs_[id];
      tab.id = id;
      tab.panel = CefPanel::CreatePanel(this);
      tab.panel->SetID(next_button_++);
      CefBoxLayoutSettings horizontal;
      horizontal.horizontal = true;
      horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
      tab.panel->SetToBoxLayout(horizontal);
      (vertical_ ? vertical_list_ : tabstrip_)->AddChildView(tab.panel);
      const auto surface = CefPanel::CreatePanel(nullptr);
      surface->SetToFillLayout();
      tab.panel->AddChildView(surface);
      tab.art = CefLabelButton::CreateLabelButton(this, "");
      tab.art->SetInsets(CefInsets());
      tab.art->SetMinimumSize(CefSize());
      tab.art->SetBackgroundColor(0);
      tab.art->SetEnabled(false);
      tab.art->SetFocusable(false);
      surface->AddChildView(tab.art);
      tab.select = Button(next_button_++, "Select tab", surface);
      tab.select->SetFontList("Segoe UI, 13px");
      tab.select->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
      tab.close = Button(next_button_++, "탭 닫기", tab.panel);
      tab.panel->GetLayout()->AsBoxLayout()->SetFlexForView(surface, 1);
      actions_[tab.select->GetID()] = {id, false};
      actions_[tab.close->GetID()] = {id, true};
    }
    auto& tab = tabs_.at(id);
    const auto& model = state.tabs.at(id);
    if (preview_tab_ == id && (tab.generation != model.runtime.generation || tab.url != model.url ||
                               tab.loading != model.runtime.loading))
      HideTabPreview();
    tab.split = model.split_group.has_value();
    tab.generation = model.runtime.generation;
    if (tab.url != model.url)
      tab.resource_key.clear();
    tab.url = model.url;
    tab.split_badge.clear();
    tab.split_peer = {};
    tab.split_side = 0;
    if (model.split_group) {
      const auto& group = state.splits.at(*model.split_group);
      tab.split_peer = group.first_tab == id ? group.second_tab : group.first_tab;
      tab.split_side = group.first_tab == id ? -1 : 1;
      tab.split_badge = std::to_wstring(group.id.value) + (group.first_tab == id ? L"L" : L"R");
    }
    tab.live = model.runtime.state == browser::RuntimeState::LiveVisible ||
               model.runtime.state == browser::RuntimeState::LiveHidden;
    tab.unloaded = model.runtime.state == browser::RuntimeState::Dormant ||
                   model.runtime.state == browser::RuntimeState::Discarded;
    const std::string title = model.title.empty() ? "새 탭" : model.title;
    tab.title = CefString(title).ToWString();
    tab.active = id == active;
    tab.foreground = tab.active || (tab.split_peer && tab.split_peer == active);
    tab.loading = model.runtime.loading;
    tab.media_playing = model.runtime.audible;
    if (tab.favicon_url != model.favicon) {
      tab.favicon_url = model.favicon;
      tab.favicon = nullptr;
      tab.resource_key.clear();
    }
    const auto relation =
        tab.split ? (tab.split_side < 0 ? " · Split view, left pane" : " · Split view, right pane")
                  : "";
    const auto label = title + relation + (tab.unloaded ? " · 로드되지 않음" : "") +
                       (tab.media_playing ? " · 미디어 재생 중" : "");
    tab.select->SetAccessibleName((tab.active ? "현재 탭 · " : "") + label);
    tab.close->SetAccessibleName("닫기 · " + title);
    tab.close->SetEnabled(!pending && model.runtime.state != browser::RuntimeState::Closing);
  }
  order_ = std::move(ids);
  if (pending || (drag_tab_ && (drag_order_ != order_ ||
                                (!floating_window_ && !floating_pending_ && !preview_controller_ &&
                                 active != drag_target_tab_) ||
                                (split_preview_side_ && !SplitDropValid()))))
    CancelTabDrag();
  if (active != active_tab_) {
    reveal_active_ = true;
    active_tab_ = active;
    const auto it = std::find(order_.begin(), order_.end(), active);
    if (it != order_.end())
      first_visible_ = static_cast<std::size_t>(it - order_.begin());
  }
  if (!vertical_ && !dragging_)
    for (std::size_t i = 0; i < order_.size(); ++i)
      if (!tabstrip_->GetChildViewAt(static_cast<int>(i) + 1)->IsSame(tabs_.at(order_[i]).panel))
        tabstrip_->ReorderChildView(tabs_.at(order_[i]).panel, static_cast<int>(i) + 1);
  bool back = false, forward = false;
  loading_ = false;
  if (state.tabs.count(active)) {
    const auto& tab = state.tabs.at(active);
    back = tab.runtime.can_go_back;
    forward = tab.runtime.can_go_forward;
    loading_ = tab.runtime.loading;
    window_->SetTitle((tab.title.empty() ? "새 탭" : tab.title) + " — Cytochrome");
  }
  controls_.at(301)->SetEnabled(back && !pending);
  controls_.at(302)->SetEnabled(forward && !pending);
  controls_.at(303)->SetEnabled(static_cast<bool>(active) && !pending);
  controls_.at(303)->SetAccessibleName(loading_ ? "로드 중지" : "새로고침");
  controls_.at(201)->SetEnabled(!pending);
  UpdateSplitToolbar(pending);
  ready_ = was_ready;
  const auto client = window_->GetClientAreaBoundsInScreen();
  if (vertical_ && was_vertical && !window_->IsFullscreen() &&
      root_->GetSize() == CefSize(client.width, client.height)) {
    LayoutVertical();
    for (int id : {201, 204, 901, 902, 903, 301, 302, 303, 305, 306, 312, 317, kSiteControls, 315})
      PaintControl(id);
  } else
    Layout();
  tabs_initialized_ = true;
  if (!vertical_pending_)
    StepVerticalMotion();
  if (divider_)
    divider_->SetEnabled(!pending);
  LayoutSplitFocus();
  if (!vertical_ && dragging_)
    LayoutHorizontalTabs();
  if (!pending)
    UpdateTabPreview();
}
CefSize NativeChrome::GetMinimumSize(CefRefPtr<CefView> view) {
  return view->GetID() == 18
             ? CefSize(vertical_ ? shell_style::vertical_location_min : shell_style::location_min,
                       shell_style::control)
             : CefSize();
}
CefSize NativeChrome::GetPreferredSize(CefRefPtr<CefView> view) {
  if (agent_chip_ && view->IsSame(agent_chip_))
    return CefSize(116, shell_style::control);
  if (devtools_separator_ && view->IsSame(devtools_separator_))
    return CefSize(5, 5);
  if (devtools_slot_ && view->IsSame(devtools_slot_)) {
    const auto size = body_->GetSize();
    return CefSize(std::clamp(devtools_width_, 1, std::max(1, size.width - 180)),
                   std::clamp(devtools_height_, 1, std::max(1, size.height - 120)));
  }
  const int id = view->GetID();
  if (id == 8300)
    return CefSize(browser::split_resize_area, 32);
  if (id == 8305)
    return CefSize(browser::split_resize_area, 1);
  if (!vertical_ && std::any_of(retired_tabs_.begin(), retired_tabs_.end(),
                                [&](const auto& tab) { return tab.panel->IsSame(view); }))
    // A zero width invokes CEF's preferred-size fallback to the old child width.
    return CefSize(1, kTabHeight);
  if (id == 11)
    return CefSize(1, kTabHeight);
  if (id == 12)
    return CefSize(1, kToolbarHeight);
  if (id == 13)
    return CefSize(1, kBookmarkBarHeight);
  if (id == 14)
    return CefSize(0, kTabHeight);
  if (id == 15)
    return CefSize(4, shell_style::control);
  if (id == 17)
    return CefSize(shell_style::caption_gap, kToolbarHeight);
  if (id == 18)
    return GetMinimumSize(view);
  if (id == 19)
    return CefSize(
        std::clamp(static_cast<int>(std::lround(reserved_width_.at(motion_sample_time_))),
                   shell_style::vertical_rail,
                   std::max(shell_style::vertical_rail,
                            window_->GetClientAreaBoundsInScreen().width - 480)),
        1);
  if (id == 21)
    return CefSize(1, shell_style::vertical_header);
  if (id == 24)
    return CefSize(1, 1);
  if (id == 25)
    return CefSize(1, 20);
  if (id == 22 && vertical_)
    return vertical_content_size_;
  if (id == 204)
    return CefSize(32, 32);
  if (id == kSiteControls && view->IsEnabled())
    return CefSize(shell_style::control + 8, shell_style::control);
  if (id == kSiteControls || id == 315)
    return CefSize(shell_style::location_inset, shell_style::control);
  if (id == 16)
    return CefSize(1, shell_style::find_height);
  if (id == 307 || id == 310)
    return CefSize(28, 34);
  if (id == 309 || id == 311)
    return CefSize(52, 34);
  if (id == 201 && vertical_)
    return CefSize(vertical_list_->GetSize().width - 2 * shell_style::vertical_new_tab_inset,
                   shell_style::vertical_new_tab_height);
  if (id == 202 || id == 201)
    return CefSize(32, kTabHeight);
  if (id == 312 || id == 317)
    return CefSize(shell_style::control, shell_style::control);
  if (id == kNewPrivateWindow)
    return CefSize(102, shell_style::control);
  if (id >= 901 && id <= 903)
    return CefSize(46, vertical_ ? kToolbarHeight : kTabHeight);
  if ((id >= 301 && id <= 303) || id == 305)
    return CefSize(shell_style::control, shell_style::control);
  if (id == 306 || id == 8360)
    return CefSize(shell_style::control, shell_style::control);
  if (id == 6200)
    return CefSize(1, 40);
  if (id >= 64000 && id < 65000)
    return CefSize(1, shell_style::download_progress);
  if (id >= 65000 && id < 70000) {
    const auto index = static_cast<std::size_t>(id - 65000);
    if (index < download_items_.size()) {
      const auto& item = download_items_[index];
      const double ratio =
          item.total > 0
              ? std::clamp(static_cast<double>(item.received) / static_cast<double>(item.total),
                           0.0, 1.0)
              : 0.3;
      return CefSize(
          std::max(1, static_cast<int>(download_rows_[index].track->GetSize().width * ratio)),
          shell_style::download_progress);
    }
  }
  if (id == 6201) {
    int height = download_items_.empty() ? 52 : 0;
    for (const auto& row : download_rows_)
      height += GetPreferredSize(row.panel).height;
    return CefSize(1, std::max(1, height));
  }
  if (id >= 70000) {
    const auto index = static_cast<std::size_t>(id - 70000);
    return CefSize(1, index < download_items_.size() &&
                              download_items_[index].state == browser::DownloadState::InProgress
                          ? shell_style::download_row
                          : 52);
  }
  if (id >= 5200 && id < 5208)
    return CefSize(1, shell_style::row);
  if (id >= 1000 && view->AsPanel()) {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(),
                                 [&](const auto& item) { return item.second.panel->IsSame(view); });
    const int width = it != tabs_.end() && it->second.ideal_bounds.width > 0
                          ? it->second.ideal_bounds.width
                          : tab_width_;
    return CefSize(width, vertical_ ? shell_style::split_vertical_height : kTabHeight);
  }
  if (actions_.count(id)) {
    const auto& tab = tabs_.at(actions_.at(id).first);
    const int width = std::max(1, tab.panel->GetSize().width);
    return CefSize(actions_.at(id).second
                       ? shell_style::tab_close
                       : std::max(1, width - (tab.close->IsVisible() ? shell_style::tab_close : 0)),
                   vertical_ ? shell_style::split_vertical_height : kTabHeight);
  }
  for (const auto& tab : retired_tabs_)
    if (tab.select->IsSame(view))
      return CefSize(std::max(1, tab.panel->GetSize().width),
                     vertical_ ? shell_style::split_vertical_height : kTabHeight);
  return CefSize();
}
void NativeChrome::Paint(TabView& tab) {
  if (!tab.select || !tab.close)
    return;
  const bool closing = !tab.panel->IsEnabled();
  const int width = std::max(1, tab.panel->GetSize().width);
  const int height = vertical_ ? shell_style::split_vertical_height : kTabHeight;
  const bool compact = vertical_ && width < 64;
  const bool show_close = !closing && !compact && width >= 64 &&
                          (!vertical_ || tab.foreground || tab.hover || tab.close->HasFocus());
  if (tab.close->IsVisible() != show_close) {
    tab.close->SetVisible(show_close);
    tab.panel->InvalidateLayout();
    tab.panel->Layout();
  }
  const auto key =
      std::to_string(shell_style::dark_mode) + "/" + CefString(tab.title).ToString() + "/" +
      std::to_string(tab.foreground) + std::to_string(tab.active) + "/" +
      std::to_string(tab.split_side) + "/" + std::to_string(tab.loading) +
      std::to_string(tab.unloaded) + std::to_string(tab.media_playing) + "/" +
      std::to_string(width) + "/" + std::to_string(scale_) + "/" + std::to_string(tab.left_active) +
      std::to_string(tab.right_active) + std::to_string(vertical_) + std::to_string(tab.dragged) +
      std::to_string(closing) + std::to_string(show_close) + std::to_string(tab.hover) +
      std::to_string(tab.close_hover) + std::to_string(keyboard_focus_ && tab.select->HasFocus());
  if (key == tab.resource_key)
    return;
  ++tab_image_builds_;
  const int internal_icon =
      tab.url == browser::bookmarks_url ? 809 : tab.url == browser::history_url ? 810 :
      tab.url == browser::downloads_url ? 811 :
      browser::settings_document(tab.url) || browser::site_permissions_page(tab.url) ? 812 :
      tab.url == browser::userscripts_url ? 813 :
      browser::view_source_url(tab.url) ? 814 : 0;
  const auto favicon = tab.url == browser::newtab_url ? CefRefPtr<CefImage>{} : tab.favicon;
  const auto select =
      Image(std::max(1, width - (show_close ? shell_style::tab_close : 0)), height, scale_, 100,
            tab.foreground, tab.hover ? 1.0f : 0.0f, false, tab.title, width, true, tab.loading,
            favicon, false, 0, tab.left_active, tab.right_active, vertical_, tab.dragged,
            (keyboard_focus_ && tab.select->HasFocus()), compact, !show_close, -1, tab.split_side,
            0, 0x14000000, 0, internal_icon, tab.unloaded, tab.media_playing);
  CefRefPtr<CefImage> close[2];
  if (show_close)
    for (int hover = 0; hover < 2; ++hover)
      close[hover] = Image(shell_style::tab_close, height, scale_, 101, tab.foreground,
                           tab.hover ? 1.0f : 0.0f, false, tab.title, width, true, tab.loading,
                           tab.favicon, hover != 0, 0, tab.left_active, tab.right_active, vertical_,
                           tab.dragged, false, false, false, -1, tab.split_side);
  if (select->IsEmpty() || (show_close && (close[0]->IsEmpty() || close[1]->IsEmpty())))
    return;
  tab.resource_key = key;
  const int left = TabTitleLeft(vertical_, tab.split_side);
  const int trailing = TabTitleTrailing(tab.media_playing, compact, width);
  tab.select->GetParentView()->SetBackgroundColor(
      TabFill(vertical_, tab.foreground, tab.dragged, tab.hover ? 1.0f : 0.0f));
  tab.select->SetInsets({vertical_ ? 0 : shell_style::tab_top, left, 0,
                        trailing - (show_close ? shell_style::tab_close : 0)});
  const auto text = !compact && width > left + trailing ? CefString(tab.title) : CefString{};
  if (tab.select->GetText() != text)
    tab.select->SetText(text);
  tab.select->SetEnabledTextColors(shell_style::ink);
  tab.art->SetImage(CEF_BUTTON_STATE_DISABLED, select);
  for (int state = 0; state < 4; ++state) {
    const auto button_state = static_cast<cef_button_state_t>(state);
    if (show_close)
      tab.close->SetImage(button_state, close[state == 1 || state == 2 ? 1 : 0]);
  }
}
void NativeChrome::Favicon(browser::TabId id, const std::string& url, CefRefPtr<CefImage> image) {
  const auto it = tabs_.find(id);
  if (it == tabs_.end() || it->second.favicon_url != url)
    return;
  if (image && it->second.favicon && image->IsSame(it->second.favicon))
    return;
  it->second.favicon = image;
  it->second.resource_key.clear();
  Paint(it->second);
  for (auto& pane : pane_decorations_)
    if (pane.tab == id)
      pane.key.clear();
  LayoutSplitFocus();
}
void NativeChrome::PaintControl(int id) {
  if (id == kAgentControl) {
    PaintAgentControl();
    return;
  }
  const auto button = controls_.at(id);
  const auto size = button->GetSize();
  if (!size.width || !size.height)
    return;
  if (id == 704) {
    const auto state = button->GetState();
    const float tint = state == CEF_BUTTON_STATE_HOVERED || state == CEF_BUTTON_STATE_PRESSED ? .12f : 0;
    button->SetBackgroundColor(Blend(shell_style::popup, match_case_ ? shell_style::focus : shell_style::ink,
                                     (match_case_ ? .22f : 0) + tint));
    return;
  }
  if (id == 306 && download_count_) {
    download_badge_->SetBackgroundColor(kToolbar);
    download_badge_->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::ink);
  }
  if (id == 317) {
    const auto group = split_current_ ? split_current_() : std::nullopt;
    const auto side = group ? (group->active_tab == group->first_tab ? -1 : 1) : 0;
    for (int state = 0; state < 4; ++state) {
      const bool enabled = button->IsEnabled() && state != CEF_BUTTON_STATE_DISABLED;
      const auto ink = ThemeColor(window_,
                                  !enabled ? CEF_ColorToolbarButtonIconDisabled
                                  : group  ? CEF_ColorToolbarActionItemEngaged
                                           : CEF_ColorToolbarButtonIcon,
                                  !enabled ? shell_style::disabled
                                  : group  ? shell_style::split_primary
                                           : shell_style::ink);
      const auto layer =
          ThemeColor(window_,
                     state == CEF_BUTTON_STATE_PRESSED ? CEF_ColorSysStateRippleNeutralOnSubtle
                                                       : CEF_ColorSysStateHoverOnSubtle,
                     state == CEF_BUTTON_STATE_PRESSED ? 0x1f000000 : 0x14000000);
      button->SetImage(
          static_cast<cef_button_state_t>(state),
          Image(size.width, size.height, scale_, id, group.has_value(),
                state == CEF_BUTTON_STATE_HOVERED || state == CEF_BUTTON_STATE_PRESSED ? 1.0f : 0,
                false, {}, 0, enabled, false, nullptr, false, 0, false, false, false, false, false,
                false, false, -1, side, ink, layer));
    }
    return;
  }
  const auto last = std::min(
      order_.size(),
      first_visible_ +
          std::max(1, (root_->GetSize().width - kHorizontalTabOverhead) / shell_style::tab_min));
  const bool left_active = last > first_visible_ && order_[last - 1] == active_tab_;
  const bool right_active = first_visible_ < order_.size() && order_[first_visible_] == active_tab_;
  for (int state = 0; state < 4; ++state)
    button->SetImage(
        static_cast<cef_button_state_t>(state),
        Image(size.width, size.height, scale_, id == 303 && loading_ ? 308 : id,
              (id == 305 && bookmarked_) || (id == 204 && vertical_pinned_) ||
                  (id == 306 && downloads_ && downloads_->IsVisible()),
              state == 2   ? 1.0f
              : state == 1 ? 0.55f
                           : 0.0f,
              window_->IsMaximized(), {}, tab_width_, button->IsEnabled(), false, nullptr, false,
              id == 306 ? download_count_ : 0, id == 201 && left_active && !vertical_,
              id == 202 && right_active && !vertical_, vertical_, false,
              (keyboard_focus_ && button->HasFocus()), false, false,
              id == 306 ? download_percent_ : -1, 0, 0, 0x14000000, omnibox_surface_));
}
void NativeChrome::Layout() {
  if (!ready_ || !window_ || laying_out_)
    return;
  laying_out_ = true;
  const auto layout_started = shell_motion::now_ms();
  ++layout_count_;
  scale_ = window_->GetDisplay()->GetDeviceScaleFactor();
  const auto client = window_->GetClientAreaBoundsInScreen();
  const int width = client.width, height = client.height;
  const bool frame_changed = snap_tabs_ || layout_size_ != CefSize(width, height);
  if (layout_size_ != CefSize(width, height)) {
    HideLoginPanel();
    snap_tabs_ = true;
    layout_size_ = CefSize(width, height);
  }
  const bool full = window_->IsFullscreen();
  const int toolbar_width = width - (vertical_ && !full ? GetPreferredSize(rail_space_).width : 0);
  const bool compact_toolbar = vertical_ && toolbar_width < 520;
  if (compact_toolbar_ != compact_toolbar) {
    compact_toolbar_ = compact_toolbar;
    CefBoxLayoutSettings bar;
    bar.horizontal = true;
    bar.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
    bar.inside_border_insets = CefInsets(0, compact_toolbar ? 4 : 8, 0, 0);
    bar.between_child_spacing = compact_toolbar ? 0 : 4;
    toolbar_->SetToBoxLayout(bar)->SetFlexForView(location_, 1);
  }
  if (full)
    CancelTabDrag();
  root_->SetBounds(CefRect(0, 0, width, height));
  tabstrip_->SetVisible(!full && !vertical_);
  rail_space_->SetVisible(vertical_ && !full);
  const bool navigation_shown = vertical_ && !full && !vertical_panel_->IsDrawn();
  if ((full || !vertical_) && vertical_overlay_ && vertical_overlay_->IsVisible())
    vertical_overlay_->SetVisible(false);
  toolbar_->SetVisible(!full);
  bookmark_bar_->SetVisible(!full && bookmark_bar_visible_ && !bookmark_rows_.empty());
  const int count = std::max(1, static_cast<int>(order_.size()));
  const int capacity = std::max(1, (width - kHorizontalTabOverhead) / shell_style::tab_min);
  int shown = std::min(count, capacity);
  first_visible_ = std::min(first_visible_, order_.size() > static_cast<std::size_t>(shown)
                                                ? order_.size() - shown
                                                : std::size_t{0});
  const auto active = std::find(order_.begin(), order_.end(), active_tab_);
  if (active != order_.end()) {
    const auto index = static_cast<std::size_t>(active - order_.begin());
    if (index < first_visible_)
      first_visible_ = index;
    else if (index >= first_visible_ + shown)
      first_visible_ = index - shown + 1;
  }
  if (!vertical_) {
    // Overflow clips whole split collections, including either boundary member.
    if (first_visible_ > 0 && tabs_.at(order_[first_visible_]).split_side > 0) {
      --first_visible_;
      ++shown;
    }
    const auto last = std::min(order_.size(), first_visible_ + shown);
    if (last > 0 && last < order_.size() && tabs_.at(order_[last - 1]).split_peer == order_[last])
      ++shown;
    const int previous_width = tab_width_;
    int units = 0;
    for (std::size_t i = first_visible_; i < std::min(order_.size(), first_visible_ + shown); ++i)
      units += tabs_.at(order_[i]).split ? 1 : 2;
    tab_width_ =
        shell_style::tab_cell_width((width - kHorizontalTabOverhead) * 2, std::max(1, units));
    if (tab_width_ != previous_width || snap_tabs_) {
      // BoxLayout caches its proposal; changing the delegate's width is not invalidation.
      for (auto& [id, tab] : tabs_)
        tab.panel->InvalidateLayout();
      for (auto& tab : retired_tabs_)
        tab.panel->InvalidateLayout();
      tabstrip_->InvalidateLayout();
    }
  }
  for (std::size_t i = 0; i < order_.size(); ++i) {
    auto& tab = tabs_.at(order_[i]);
    if (!vertical_)
      tab.panel->SetVisible(i >= first_visible_ && i < first_visible_ + shown);
    tab.left_active = i > first_visible_ && tabs_.at(order_[i - 1]).foreground &&
                      tabs_.at(order_[i - 1]).split_peer != order_[i];
    tab.right_active = i + 1 < first_visible_ + shown && i + 1 < order_.size() &&
                       tabs_.at(order_[i + 1]).foreground &&
                       tabs_.at(order_[i + 1]).split_peer != order_[i];
  }
  root_->Layout();
  main_->Layout();
  body_->Layout();
  if (vertical_)
    LayoutVertical();
  tabstrip_->Layout();
  toolbar_->Layout();
  PaintAgentControl();
  LayoutBookmarkBar();
  location_->Layout();
  location_row_->Layout();
  const auto ideal = TabBounds(order_);
  for (auto id : order_) {
    auto& tab = tabs_.at(id);
    if (dragging_ && DragMember(id) && floating_window_ && !source_window_drag_)
      tab.panel->SetVisible(attached_target_.get() == this);
    if (!tab.panel->IsVisible())
      continue;
    if (!vertical_) {
      // A native layout may be observing an in-flight/clipped rectangle.
      tab.ideal_bounds = ideal.at(id);
    } else
      Paint(tab);
  }
  if (!vertical_)
    LayoutHorizontalTabs();
  UpdateCaption();
  const auto key = std::to_string(width) + "/" + std::to_string(scale_) + "/" +
                   std::to_string(window_->IsMaximized()) + "/" + std::to_string(loading_) + "/" +
                   std::to_string(find_visible_) + "/" +
                   std::to_string(controls_.at(301)->IsEnabled()) +
                   std::to_string(controls_.at(302)->IsEnabled()) + "/" +
                   std::to_string(active_tab_.value) + "/" + std::to_string(first_visible_) + "/" +
                   std::to_string(order_.size()) + "/" + std::to_string(vertical_) +
                   std::to_string(vertical_pinned_) + std::to_string(vertical_preview_);
  const bool controls_changed = control_key_ != key;
  if (controls_changed) {
    control_key_ = key;
    for (int id : {201, 202, 901, 902, 903, 301, 302, 303, 305, 306, 312, 317, kSiteControls, 315})
      PaintControl(id);
  }
  if (find_overlay_ && find_overlay_->IsValid()) {
    const auto content = contents_->GetBoundsInScreen();
    const auto address = location_->GetBoundsInScreen();
    const int w = std::min(find_text_width_ + 217 + shell_style::control + shell_style::find_button_gap,
                           std::max(1, content.width - 16));
    const bool rtl = (GetWindowLongPtr(caption_hwnd_, GWL_EXSTYLE) & WS_EX_LAYOUTRTL) != 0;
    const int left = content.x - client.x + 8;
    // Match FindBarHost's location-bar edge; keep its shadow inside the content clip.
    const int right =
        std::min(content.x + content.width - 8, address.x + address.width + 3) - client.x;
    const CefRect bounds(rtl ? left : std::max(left, right - w), content.y - client.y, w,
                         shell_style::find_height + shell_style::find_popup_top +
                             shell_style::find_popup_bottom);
    const bool bounds_changed = find_anchor_ != bounds;
    find_anchor_ = bounds;
    LayoutBubble(find_frame_, find_row_, bounds);
    PositionFind(shell_motion::now_ms());
    LayoutFind();
    if (bounds_changed || controls_changed)
      for (int id : {701, 702, 703, 704})
        PaintControl(id);
  }
  if (suggestions_ && suggestions_->IsValid()) {
    if (full) {
      HideSuggestions();
    } else {
      const auto box = location_->GetBoundsInScreen();
      const auto origin = window_->GetClientAreaBoundsInScreen();
      const int top = box.y - origin.y + box.height;
      const int available_rows = std::max(
          0, (height - top - shell_style::suggestion_bottom - 2 * shell_style::popup_padding) /
                 shell_style::row);
      const int visible_rows = std::min(available_rows, static_cast<int>(suggestion_row_count_));
      if (visible_rows == 0 || box.width <= 2 * shell_style::popup_padding) {
        HideSuggestions();
      } else {
        const CefRect bounds(box.x - origin.x, top, box.width, visible_rows * shell_style::row +
                                shell_style::suggestion_bottom + 2 * shell_style::popup_padding);
        if (suggestions_->GetBounds() != bounds)
          suggestions_->SetBounds(bounds);
        for (std::size_t i = 0; i < suggestion_rows_.size(); ++i)
          if (suggestion_rows_[i].panel->IsVisible() != (static_cast<int>(i) < visible_rows))
            suggestion_rows_[i].panel->SetVisible(static_cast<int>(i) < visible_rows);
        LayoutBubble(suggestion_frame_, suggestion_panel_, bounds);
        LayoutSuggestions();
      }
    }
  }
  if (downloads_ && downloads_->IsValid()) {
    if (full)
      HideDownloads();
    else {
      const auto box = controls_.at(306)->GetBoundsInScreen();
      const int w = std::min(shell_style::download_width + 6, width - 16);
      const int top = box.y + box.height - client.y + 4;
      int rows_height = download_items_.empty() ? 52 : 0;
      for (const auto& row : download_rows_)
        rows_height += GetPreferredSize(row.panel).height;
      const int list_height = std::max(
          1, std::min({shell_style::download_scroll_max,
                       height - top - 2 * shell_style::download_header - 17, rows_height}));
      const CefRect bounds(std::clamp(box.x + box.width - client.x - w, 8, width - w - 8), top, w,
                           list_height + 2 * shell_style::download_header + 16);
      const auto previous = download_anchor_;
      const bool resized = previous.width != w || previous.height != bounds.height;
      download_anchor_ = bounds;
      PositionPopup(downloads_, bounds, download_motion_, shell_motion::now_ms());
      LayoutBubble(download_frame_, download_panel_, bounds);
      LayoutDownloads();
      // ScrollView's viewport catches up after its overlay Widget resizes.
      if (resized)
        CefPostTask(TID_UI, base::BindOnce(
                                [](CefRefPtr<NativeChrome> chrome) { chrome->LayoutDownloads(); },
                                CefRefPtr<NativeChrome>(this)));
    }
  }
  LayoutBookmarkEditor();
  if (navigation_shown) {
    const auto focused = window_->GetFocusedView();
    // Widget::Show raises an overlay, even when its creation preceded the bubbles.
    for (auto overlay : {find_overlay_, suggestions_, downloads_, bookmark_editor_})
      if (overlay && overlay->IsValid() && overlay->IsVisible())
        overlay->SetVisible(true);
    if (focused && !focused->HasFocus())
      focused->RequestFocus();
  }
  PositionNotice();
  laying_out_ = false;
  snap_tabs_ = false;
  RefreshOmnibox();
  // Resize/mode changes can move the navigation away from a stationary pointer.
  if (vertical_preview_ || vertical_hover_suppressed_) {
    POINT point;
    if (GetCursorPos(&point))
      HoverVertical(point);
  }
  if (frame_changed)
    diagnostic_("shell_frame_layout");
  layout_work_max_ = std::max(layout_work_max_, shell_motion::now_ms() - layout_started);
}
void NativeChrome::UpdateCaption() {
  const auto client = window_->GetClientAreaBoundsInScreen();
  const int width = client.width;
  std::vector<CefDraggableRegion> regions;
  CefDraggableRegion caption;
  const auto blank = caption_space_->GetBoundsInScreen();
  caption.bounds = vertical_
                       ? CefRect(blank.x - client.x, blank.y - client.y, blank.width, blank.height)
                       : CefRect(0, 0, width, kTabHeight);
  caption.draggable = true;
  regions.push_back(caption);
  auto exclude = [&](CefRect bounds) {
    CefDraggableRegion region;
    region.bounds = bounds;
    region.draggable = false;
    regions.push_back(region);
  };
  for (auto id : order_) {
    auto& tab = tabs_.at(id);
    if (!tab.panel->IsVisible())
      continue;
    const auto b = tab.panel->GetBounds();
    if (vertical_)
      continue;
    if (window_->IsMaximized()) {
      exclude(b);  // Condensed frame: preserve the upper-edge acquisition target.
    } else {
      // Chromium hit path: square bottom, rounded top and full separator width.
      for (int y = shell_style::tab_top; y < kTabHeight; ++y) {
        const float dy =
            std::max(0.0f, shell_style::tab_top_radius - (y - shell_style::tab_top + 0.5f));
        const int inset = static_cast<int>(std::ceil(
            shell_style::tab_top_radius -
            std::sqrt(shell_style::tab_top_radius * shell_style::tab_top_radius - dy * dy)));
        exclude(CefRect(b.x + inset, b.y + y, b.width - 2 * inset, 1));
      }
    }
  }
  for (int id : {201, 202, 901, 902, 903})
    if (controls_.at(id)->IsVisible() && controls_.at(id)->GetParentView()->IsSame(tabstrip_))
      exclude(controls_.at(id)->GetBounds());
  window_->SetDraggableRegions(window_->IsFullscreen() ? std::vector<CefDraggableRegion>()
                                                       : regions);
}
void NativeChrome::SetVertical(bool vertical) {
  if (vertical_ == vertical)
    return;
  CancelTabDrag();
  ClearRetiredTabs();
  panel_initialized_ = false;
  reserved_width_.finish(vertical_pinned_ ? shell_style::vertical_expanded
                                          : shell_style::vertical_rail);
  snap_tabs_ = true;
  const bool was_ready = ready_;
  vertical_target_ = vertical_offset_;
  rows_moving_ = false;
  reorder_wait_ = false;
  ready_ = false;
  vertical_ = vertical;
  vertical_preview_ = false;
  vertical_hover_suppressed_ = false;
  reveal_active_ = true;
  const auto move = [&](CefRefPtr<CefView> view, CefRefPtr<CefPanel> parent) {
    view->GetParentView()->AsPanel()->RemoveChildView(view);
    parent->AddChildView(view);
  };
  move(controls_.at(201), vertical ? vertical_list_ : tabstrip_);
  for (int id : {901, 902, 903})
    move(controls_.at(id), vertical ? toolbar_ : tabstrip_);
  caption_space_->SetVisible(vertical);
  CefBoxLayoutSettings bar;
  bar.horizontal = true;
  bar.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  bar.inside_border_insets = vertical ? CefInsets(0, 8, 0, 0) : CefInsets(7, 8, 7, 8);
  bar.between_child_spacing = 4;
  toolbar_->SetToBoxLayout(bar)->SetFlexForView(location_, 1);
  location_->InvalidateLayout();
  for (int id : {901, 902, 903})
    controls_.at(id)->InvalidateLayout();
  for (auto& [id, tab] : tabs_) {
    move(tab.panel, vertical ? vertical_list_ : tabstrip_);
    tab.close->SetVisible(!vertical || vertical_pinned_);
    tab.resource_key.clear();
    tab.hover = tab.close_hover = tab.dragged = false;
    tab.fresh = true;
    tab.placement.finish(1);
  }
  controls_.at(202)->SetVisible(!vertical);
  for (const auto& [id, button] : controls_)
    if (button->IsEnabled())
      button->SetState(CEF_BUTTON_STATE_NORMAL);
  if (!vertical) {
    // Keep the flexible caption spacer after every Tab and New Tab control.
    tabstrip_->ReorderChildView(controls_.at(201), 1);
    tabstrip_->ReorderChildView(tabstrip_->GetViewForID(14), 2);
    for (int id : {901, 902, 903})
      tabstrip_->ReorderChildView(controls_.at(id),
                                  static_cast<int>(tabstrip_->GetChildViewCount()) - 1);
  }
  control_key_.clear();
  ready_ = was_ready;
  diagnostic_(vertical ? "vertical_mode_projected" : "horizontal_mode_projected");
  if (!vertical)
    CefPostTask(
        TID_UI,
        base::BindOnce(
            [](CefRefPtr<NativeChrome> self) {
              if (!self->ready_ || self->vertical_ || self->menu_open_)
                return;
              POINT point{};
              GetCursorPos(&point);
              const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
              const auto button = self->controls_.at(202);
              const auto b = button->GetBoundsInScreen();
              const bool hover =
                  GetAncestor(WindowFromPoint(point), GA_ROOTOWNER) == self->caption_hwnd_ &&
                  p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height;
              // Recompute after showing and laying out the hidden MenuButton.
              if (button->IsEnabled())
                button->SetState(hover ? CEF_BUTTON_STATE_HOVERED : CEF_BUTTON_STATE_NORMAL);
            },
            CefRefPtr<NativeChrome>(this)));
}
bool NativeChrome::MotionEnabled() const {
  return !reduced_motion_;
}
void NativeChrome::RefreshMotionPreference() {
  BOOL enabled = TRUE;
  reduced_motion_ = prefer_reduced_motion_ ||
                    (SystemParametersInfo(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && !enabled);
}
void NativeChrome::StartPanelMotion(bool pinned) {
  const bool expanded = vertical_pinned_ || vertical_preview_;
  const int width = expanded ? shell_style::vertical_expanded : shell_style::vertical_rail;
  if (!panel_initialized_) {
    panel_width_.finish(vertical_overlay_->GetBounds().width);
    panel_initialized_ = true;
  }
  const auto now = shell_motion::now_ms();
  motion_sample_time_ = now;
  panel_width_.retarget(
      width, MotionEnabled() ? (pinned ? (expanded ? 400 : 350) : (expanded ? 250 : 200)) : 0,
      shell_motion::Curve::Emphasized, now);
  if (pinned)
    reserved_width_.retarget(
        vertical_pinned_ ? shell_style::vertical_expanded : shell_style::vertical_rail,
        MotionEnabled() ? (vertical_pinned_ ? 400 : 350) : 0, shell_motion::Curve::Emphasized, now);
}
void NativeChrome::PlaceTab(TabView& tab, CefRect target, bool direct) {
  const auto now = shell_motion::now_ms();
  if (vertical_ && !tab.fresh) {
    tab.from_bounds.width = target.width;
    tab.target_bounds.width = target.width;
  }
  if (tab.fresh) {
    tab.fresh = false;
    tab.from_bounds = target;
    if (tabs_initialized_ && order_.size() > 1 && window_->IsVisible() && MotionEnabled() &&
        !direct) {
      if (vertical_)
        tab.from_bounds.height = 1;
      else
        tab.from_bounds.width = shell_style::tab_overlap;
    }
    tab.target_bounds = tab.from_bounds;
    tab.placement.finish(1);
  }
  auto current = [&] {
    const double t = tab.placement.at(now);
    auto lerp = [t](int a, int b) { return a + static_cast<int>(std::lround((b - a) * t)); };
    return CefRect(lerp(tab.from_bounds.x, tab.target_bounds.x),
                   lerp(tab.from_bounds.y, tab.target_bounds.y),
                   lerp(tab.from_bounds.width, tab.target_bounds.width),
                   lerp(tab.from_bounds.height, tab.target_bounds.height));
  };
  if (target != tab.target_bounds) {
    tab.from_bounds = current();
    tab.target_bounds = target;
    tab.placement.finish(0);
    tab.placement.retarget(1, 200, shell_motion::Curve::Out, now);
  }
  if (direct || !MotionEnabled())
    tab.placement.finish(1);
  auto bounds = current();
  tab.row_y = bounds.y;
  if (vertical_)
    bounds.y -= vertical_offset_;
  if (tab.panel->GetBounds() != bounds) {
    tab.panel->SetBounds(bounds);
    tab.select->InvalidateLayout();
    tab.panel->InvalidateLayout();
    tab.panel->Layout();
  }
  if (vertical_ && !tab.panel->IsEnabled())
    Paint(tab);
}
void NativeChrome::ClearRetiredTabs() {
  for (auto& tab : retired_tabs_)
    if (const auto parent = tab.panel->GetParentView())
      parent->AsPanel()->RemoveChildView(tab.panel);
  retired_tabs_.clear();
}
std::map<browser::TabId, CefRect> NativeChrome::TabBounds(
    const std::vector<browser::TabId>& order) const {
  std::map<browser::TabId, CefRect> result;
  if (!vertical_) {
    const auto all_tabs = controls_.at(202)->GetBounds();
    int left = all_tabs.x + all_tabs.width;
    for (std::size_t i = 0; i < std::min(first_visible_, order.size()); ++i)
      left -=
          tabs_.at(order[i]).split
              ? (tabs_.at(order[i]).split_side < 0 ? tab_width_ / 2 : tab_width_ - tab_width_ / 2)
              : tab_width_;
    for (auto id : order) {
      const auto& tab = tabs_.at(id);
      const int width = tab.split
                            ? (tab.split_side < 0 ? tab_width_ / 2 : tab_width_ - tab_width_ / 2)
                            : tab_width_;
      result[id] = CefRect(left, 0, width, kTabHeight);
      left += width;
    }
    return result;
  }
  const int host_width = vertical_panel_ ? vertical_panel_->GetSize().width : 48;
  const bool expanded = host_width >= 64;
  const int width = expanded ? std::max(1, host_width - 16) : 32;
  const int left = 8;
  constexpr int row = shell_style::split_vertical_height, gap = shell_style::split_member_gap;
  int top = 0;
  for (std::size_t i = 0; i < order.size(); ++i) {
    const auto id = order[i];
    const bool pair = i + 1 < order.size() && tabs_.at(id).split_peer == order[i + 1];
    if (pair && host_width >= shell_style::vertical_pair_min_width) {
      const int first = (width - gap) / 2;
      result[id] = CefRect(left, top, first, row);
      result[order[++i]] = CefRect(left + first + gap, top, width - first - gap, row);
    } else {
      result[id] = CefRect(left, top, width, row);
      if (pair) {
        top += row + gap;
        result[order[++i]] = CefRect(left, top, width, row);
      }
    }
    top += row + gap;
  }
  return result;
}
int NativeChrome::VerticalContentHeight() const {
  int bottom = 0;
  for (const auto& [id, bounds] : TabBounds(order_))
    bottom = std::max(bottom, bounds.y + bounds.height);
  return bottom + shell_style::vertical_new_tab_gap + shell_style::vertical_new_tab_height +
         shell_style::vertical_new_tab_bottom;
}
int NativeChrome::VerticalScrollLimit() const {
  return std::max(0, VerticalContentHeight() - vertical_viewport_height_);
}
void NativeChrome::LayoutHorizontalTabs() {
  const auto original = TabBounds(order_);
  const auto projected = dragging_ ? TabBounds(drag_preview_order_) : original;
  for (auto id : order_) {
    auto& tab = tabs_.at(id);
    if (dragging_ && DragMember(id) && floating_window_ && !source_window_drag_)
      tab.panel->SetVisible(attached_target_.get() == this);
    if (tab.ideal_bounds.width != original.at(id).width) {
      tab.panel->InvalidateLayout();
      tabstrip_->InvalidateLayout();
    }
    tab.ideal_bounds = original.at(id);
    if (!tab.panel->IsVisible())
      continue;
    auto target = projected.at(id);
    tab.dragged = DragMember(id);
    if (tab.dragged) {
      target = original.at(id);
      target.x += drag_top_ - original.at(drag_tab_).x;
    }
    PlaceTab(tab, target, tab.dragged || snap_tabs_);
  }
  auto button = controls_.at(201);
  auto bounds = button->GetBounds();
  const auto all_tabs = controls_.at(202)->GetBounds();
  int right = all_tabs.x + all_tabs.width;
  for (const auto& [id, tab] : tabs_)
    if (tab.panel->IsVisible()) {
      const auto b = tab.panel->GetBounds();
      right = std::max(right, b.x + b.width);
    }
  for (auto& tab : retired_tabs_) {
    auto predecessor = tab.closing_predecessor;
    for (std::size_t i = 0; predecessor && !tabs_.count(predecessor) && i < retired_tabs_.size();
         ++i) {
      const auto previous =
          std::find_if(retired_tabs_.begin(), retired_tabs_.end(),
                       [&](const auto& retired) { return retired.id == predecessor; });
      predecessor =
          previous == retired_tabs_.end() ? browser::TabId{} : previous->closing_predecessor;
    }
    auto target = tab.target_bounds;
    target.x = tabs_.count(predecessor)
                   ? original.at(predecessor).x + original.at(predecessor).width
                   : all_tabs.x + all_tabs.width;
    // Cells have no geometric overlap; the shared concave foot is painted inside each cell.
    target.width = 1;
    tabstrip_->ReorderChildView(tab.panel, 1);
    PlaceTab(tab, target);
    const auto b = tab.panel->GetBounds();
    right = std::max(right, b.x + b.width);
  }
  bounds.x = right;
  if (button->GetBounds() != bounds)
    button->SetBounds(bounds);
  RaiseDraggedTabs();
  for (auto id : order_)
    if (tabs_.at(id).panel->IsVisible())
      Paint(tabs_.at(id));
  for (auto& tab : retired_tabs_)
    Paint(tab);
}
void NativeChrome::RaiseDraggedTabs() {
  if (!dragging_ || !tabs_.count(drag_tab_))
    return;
  const auto parent = vertical_ ? vertical_list_ : tabstrip_;
  std::vector<CefRefPtr<CefPanel>> members;
  for (auto id : order_)
    if (DragMember(id))
      members.push_back(tabs_.at(id).panel);
  int last = -1;
  for (int i = 0; i < static_cast<int>(parent->GetChildViewCount()); ++i) {
    const auto child = parent->GetChildViewAt(i);
    if (child->AsPanel() && child->GetID() >= 1000)
      last = i;
  }
  // Raise the unit in pane order; skip already-correct order to avoid layout churn.
  for (int i = static_cast<int>(members.size()) - 1; i >= 0; --i) {
    const int position = last - static_cast<int>(members.size()) + 1 + i;
    if (position >= 0 && !parent->GetChildViewAt(position)->IsSame(members[i]))
      parent->ReorderChildView(members[i], position);
  }
}
void NativeChrome::CreateVertical() {
  vertical_panel_ = CefPanel::CreatePanel(this);
  vertical_panel_->SetID(20);
  vertical_header_ = CefPanel::CreatePanel(this);
  vertical_header_->SetID(21);
  vertical_list_ = CefPanel::CreatePanel(this);
  vertical_list_->SetID(22);
  CefBoxLayoutSettings rows;
  rows.horizontal = false;
  rows.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  rows.inside_border_insets = CefInsets(0, 4, 0, 4);
  vertical_list_->SetToBoxLayout(rows);
  vertical_scroll_ = CefScrollView::CreateScrollView(static_cast<CefPanelDelegate*>(this));
  vertical_scroll_->SetID(24);
  vertical_scroll_->SetBackgroundColor(kFrame);
  vertical_list_->SetBackgroundColor(kFrame);
  vertical_scroll_->SetContentView(vertical_list_);
  for (CefRefPtr<CefView> panel :
       {CefRefPtr<CefView>(vertical_header_), CefRefPtr<CefView>(vertical_scroll_)})
    vertical_panel_->AddChildView(panel);
  CefBoxLayoutSettings column;
  column.horizontal = false;
  column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  vertical_panel_->SetToBoxLayout(column)->SetFlexForView(vertical_scroll_, 1);
  column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_START;
  column.inside_border_insets = CefInsets(4, 8, 4, 8);
  column.between_child_spacing = 8;
  vertical_header_->SetToBoxLayout(column);
  vertical_host_ = CefPanel::CreatePanel(this);
  vertical_host_->SetID(26);
  vertical_host_->SetBackgroundColor(kFrame);
  vertical_host_->SetToFillLayout();
  vertical_host_->AddChildView(vertical_panel_);
  vertical_overlay_ = window_->AddOverlayView(vertical_host_, CEF_DOCKING_MODE_CUSTOM, false);
  if (!vertical_overlay_ || !vertical_overlay_->IsValid())
    throw std::runtime_error("vertical navigation overlay hosting failed");
  vertical_panel_->SetBackgroundColor(kFrame);
  Button(204, "탭 목록 고정 또는 접기", vertical_header_);
}
void NativeChrome::LayoutVertical() {
  if (window_->IsFullscreen())
    return;
  const auto client = window_->GetClientAreaBoundsInScreen();
  const CefRect body(0, 0, client.width, client.height);
  vertical_body_bounds_ = body;
  const bool expanded = vertical_pinned_ || vertical_preview_;
  const int available = std::min(shell_style::vertical_expanded,
                                 std::max(shell_style::vertical_rail, body.width - 480));
  if (!panel_initialized_) {
    panel_width_.finish(expanded ? available : shell_style::vertical_rail);
    panel_initialized_ = true;
  }
  if (!MotionEnabled())
    panel_width_.finish(panel_width_.target);
  const int width = std::clamp(static_cast<int>(std::lround(panel_width_.at(motion_sample_time_))),
                               shell_style::vertical_rail, available);
  // A stable host avoids reparenting from nested CEF button/visibility callbacks.
  // ScrollView must see the new content height before laying out a shorter viewport.
  vertical_viewport_height_ = std::max(1, body.height - shell_style::vertical_header);
  const CefSize list_size(width, vertical_viewport_height_);
  vertical_content_size_ = list_size;
  if (vertical_list_->GetSize() != list_size) {
    vertical_list_->SetSize(list_size);
  }
  const CefRect overlay_bounds(body.x, body.y, width, body.height);
  if (vertical_overlay_->GetBounds() != overlay_bounds)
    vertical_overlay_->SetBounds(overlay_bounds);
  if (!vertical_overlay_->IsVisible()) {
    vertical_overlay_->SetVisible(true);
    for (auto bubble : {find_overlay_, suggestions_, downloads_})
      if (bubble && bubble->IsValid() && bubble->IsVisible())
        bubble->SetVisible(true);
  }
  // Explicit virtual-content sizing must invalidate ScrollView's overflow indicators too.
  vertical_scroll_->InvalidateLayout();
  vertical_panel_->Layout();
  vertical_viewport_height_ = vertical_scroll_->GetSize().height;
  const int limit = VerticalScrollLimit();
  const int old_offset = vertical_offset_, old_target = vertical_target_;
  vertical_offset_ = std::clamp(vertical_offset_, 0, limit);
  vertical_target_ = std::clamp(vertical_target_, 0, limit);
  if (old_offset != vertical_offset_ || old_target != vertical_target_) {
    vertical_from_ = vertical_offset_;
    scroll_started_ = shell_motion::now_ms();
  }
  if (reveal_active_) {
    rows_moving_ = false;
    const auto rectangles = TabBounds(order_);
    if (rectangles.count(active_tab_)) {
      const auto active = rectangles.at(active_tab_);
      const int offset = active.y < vertical_offset_ ? active.y
                         : active.y + active.height > vertical_offset_ + vertical_viewport_height_
                             ? active.y + active.height - vertical_viewport_height_
                             : vertical_offset_;
      vertical_offset_ = std::clamp(offset, 0, limit);
    }
    reveal_active_ = false;
    vertical_target_ = vertical_offset_;
  }
  // Keep resources at the expanded size; native viewport clips the moving edge.
  tab_width_ = available - 16;
  controls_.at(204)->SetTooltipText(vertical_pinned_ ? "탭 목록 접기" : "탭 목록 고정");
  const auto rectangles = TabBounds(order_);
  for (std::size_t i = 0; i < order_.size(); ++i) {
    auto& tab = tabs_.at(order_[i]);
    tab.ideal_bounds = rectangles.at(order_[i]);
    if (!dragging_ && !vertical_list_->GetChildViewAt(static_cast<int>(i))->IsSame(tab.panel))
      vertical_list_->ReorderChildView(tab.panel, static_cast<int>(i));
  }
  if (!vertical_list_->GetChildViewAt(static_cast<int>(order_.size()))->IsSame(controls_.at(201)))
    vertical_list_->ReorderChildView(controls_.at(201), static_cast<int>(order_.size()));
  // CEF154 has no scroll-to/reveal API. The native viewport clips positioned rows;
  // the Shell owns only their pixel offset, without changing focus to reveal a tab.
  vertical_header_->Layout();
  LayoutVerticalRows();
  if (!panel_frame_)
    for (int id : {201, 204})
      PaintControl(id);
}
void NativeChrome::SetDevToolsView(CefRefPtr<CefView> view, std::string side) {
  if (devtools_view_ == view && devtools_side_ == side)
    return;
  if (devtools_view_ != view) {
    if (devtools_view_) {
      const auto parent = devtools_view_->GetParentView();
      if (parent && parent->IsSame(devtools_slot_))
        devtools_slot_->RemoveChildView(devtools_view_);
    }
    devtools_view_ = view;
    if (view)
      devtools_slot_->AddChildView(view);
  }
  if (!view && resizing_devtools_) {
    resizing_devtools_ = false;
    if (GetCapture() == caption_hwnd_)
      ReleaseCapture();
  }
  devtools_side_ = std::move(side);
  devtools_slot_->SetVisible(!!view);
  devtools_separator_->SetVisible(!!view);
  devtools_separator_->SetBackgroundColor(kToolbar);
  body_->ReorderChildView(devtools_side_ == "left" ? devtools_slot_ : contents_, 0);
  body_->ReorderChildView(devtools_separator_, 1);
  CefBoxLayoutSettings layout;
  layout.horizontal = devtools_side_ != "bottom";
  layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  body_->SetToBoxLayout(layout)->SetFlexForView(contents_, 1);
  Layout();
}

bool NativeChrome::DevToolsPointer(UINT message, POINT screen) {
  if (!devtools_view_ || (message != WM_MOUSEMOVE && message != WM_LBUTTONDOWN &&
                         message != WM_LBUTTONUP))
    return false;
  const auto pointer = CefDisplay::ConvertScreenPointFromPixels(CefPoint(screen.x, screen.y));
  const auto separator = devtools_separator_->GetBoundsInScreen();
  const bool hit = pointer.x >= separator.x && pointer.x < separator.x + separator.width &&
                   pointer.y >= separator.y && pointer.y < separator.y + separator.height &&
                   !BubbleHit(screen);
  const bool vertical = devtools_side_ != "bottom";
  if (message == WM_LBUTTONDOWN && hit) {
    SetCapture(caption_hwnd_);
    resizing_devtools_ = GetCapture() == caption_hwnd_;
    return resizing_devtools_;
  }
  if (message == WM_LBUTTONUP && resizing_devtools_) {
    resizing_devtools_ = false;
    if (GetCapture() == caption_hwnd_)
      ReleaseCapture();
    return true;
  }
  if (message != WM_MOUSEMOVE || (!hit && !resizing_devtools_))
    return false;
  SetCursor(LoadCursor(nullptr, vertical ? IDC_SIZEWE : IDC_SIZENS));
  if (resizing_devtools_) {
    const auto bounds = body_->GetBoundsInScreen();
    const int size = vertical ? bounds.width : bounds.height;
    const int position = vertical ? pointer.x - bounds.x : pointer.y - bounds.y;
    auto& extent = vertical ? devtools_width_ : devtools_height_;
    const int minimum = std::clamp(size / 2, 1, 160);
    const int next = std::clamp(devtools_side_ == "left" ? position : size - position,
                                minimum, std::max(minimum, size - 180));
    if (extent != next) {
      extent = next;
      devtools_slot_->InvalidateLayout();
      body_->Layout();
    }
  }
  return true;
}

void NativeChrome::OnLayoutChanged(CefRefPtr<CefView> view, const CefRect& bounds) {
  if (!ready_)
    return;
  if (find_overlay_ && find_visible_ && !laying_out_ && view->IsSame(find_row_))
    LayoutFind();
  if (downloads_ && download_panel_ && !laying_out_ && !laying_downloads_ &&
      (view->IsSame(download_panel_) || view->IsSame(download_list_) || view->GetID() >= 70000))
    LayoutDownloads();
  // Window restore can finish the native body layout after our size callback.
  if (vertical_ && !laying_out_ && view->IsSame(root_) &&
      root_->GetBounds() != vertical_body_bounds_) {
    laying_out_ = true;
    LayoutVertical();
    laying_out_ = false;
  }
  if (view->IsSame(contents_) && bounds != content_bounds_) {
    ++content_resize_count_;
    content_bounds_ = bounds;
    diagnostic_("shell_content_bounds_changed");
    LayoutSplitFocus();
  }
  if (vertical_ && view->GetID() == 22)
    LayoutVerticalRows();
  else if (!vertical_ && view->GetID() == 11 && !laying_out_) {
    LayoutHorizontalTabs();
    UpdateCaption();
  }
}
void NativeChrome::LayoutVerticalRows() {
  if (!ready_ || !vertical_list_)
    return;
  for (auto& tab : retired_tabs_)
    PlaceTab(tab, tab.target_bounds);
  const auto original = TabBounds(order_);
  const auto projected = dragging_ ? TabBounds(drag_preview_order_) : original;
  const auto bounds = vertical_list_->GetBounds();
  int bottom = -vertical_offset_;
  for (auto id : order_) {
    auto& tab = tabs_.at(id);
    tab.ideal_bounds = original.at(id);
    const bool pointer = DragMember(id);
    tab.dragged = pointer;
    auto target = projected.at(id);
    if (pointer) {
      target = original.at(id);
      target.y += drag_top_ + vertical_offset_ - original.at(drag_tab_).y;
    }
    PlaceTab(tab, target, pointer || snap_tabs_);
    const auto current = tab.panel->GetBounds();
    tab.panel->SetVisible(
        current.y < bounds.height && current.y + current.height > 0 &&
        !(pointer && floating_window_ && !source_window_drag_ && attached_target_.get() != this));
    if (tab.panel->IsVisible())
      Paint(tab);
    bottom = std::max(bottom, current.y + current.height);
  }
  for (const auto& tab : retired_tabs_) {
    const auto b = tab.panel->GetBounds();
    bottom = std::max(bottom, b.y + b.height);
  }
  bottom += shell_style::vertical_new_tab_gap;
  const auto button = controls_.at(201);
  const auto previous = button->GetSize();
  button->SetBounds(CefRect(shell_style::vertical_new_tab_inset, bottom,
                            std::max(0, bounds.width - 2 * shell_style::vertical_new_tab_inset),
                            shell_style::vertical_new_tab_height));
  button->SetVisible(bottom < bounds.height && bottom + shell_style::vertical_new_tab_height > 0);
  if (button->GetSize() != previous)
    PaintControl(201);
  RaiseDraggedTabs();
  RefreshTabHover();
}
void NativeChrome::ScrollVertical(int pixels, bool cancel_drag) {
  if (!vertical_ || !pixels)
    return;
  if (cancel_drag)
    CancelTabDrag();
  if ((pixels > 0 && vertical_target_ < vertical_offset_) ||
      (pixels < 0 && vertical_target_ > vertical_offset_))
    vertical_target_ = vertical_offset_;
  vertical_target_ = std::clamp(vertical_target_ + pixels, 0, VerticalScrollLimit());
  vertical_offset_ = shell_style::scroll_position(vertical_offset_, vertical_target_, 16);
  vertical_from_ = vertical_offset_;
  scroll_started_ = shell_motion::now_ms();
  LayoutVerticalRows();
  if (!vertical_pending_)
    StepVerticalMotion();
  diagnostic_("vertical_tabs_scrolled");
}
void NativeChrome::StepVerticalMotion() {
  vertical_pending_ = false;
  if (!ready_ || !window_ || !window_->IsValid())
    return;
  if (window_->IsFullscreen()) {
    vertical_target_ = vertical_offset_;
    panel_width_.finish(panel_width_.target);
    reserved_width_.finish(reserved_width_.target);
    for (auto& [id, tab] : tabs_)
      tab.placement.finish(1);
    return;
  }
  const auto now = shell_motion::now_ms();
  // Keep reentrant preferred-size/layout queries on this presentation frame.
  motion_sample_time_ = now;
  if (split_preview_dwell_.side)
    UpdateSplitPreview(split_preview_pointer_, false);
  const bool rich = MotionEnabled();
  if (!rich) {
    vertical_offset_ = vertical_target_;
    panel_width_.finish(panel_width_.target);
    reserved_width_.finish(reserved_width_.target);
    find_reveal_.finish(find_visible_ ? 0 : kPopupOffset);
    download_motion_.finish(0);
    split_preview_reveal_.finish(split_preview_closing_ ? 0 : 1);
  }
  if (menu_open_)
    vertical_target_ = vertical_offset_;
  if (vertical_ && vertical_offset_ != vertical_target_)
    vertical_offset_ = shell_style::scroll_position(
        vertical_from_, vertical_target_,
        static_cast<int>(std::min<ULONGLONG>(now - scroll_started_, shell_style::scroll_duration)));
  const bool panel = panel_width_.moving(now) || reserved_width_.moving(now);
  if (vertical_) {
    if (panel || panel_frame_) {
      panel_frame_ = panel;
      if (rail_space_->GetSize().width != GetPreferredSize(rail_space_).width) {
        // BoxLayout caches preferred sizes; invalidate the moving reservation each frame.
        rail_space_->InvalidateLayout();
        root_->InvalidateLayout();
        Layout();
      } else
        LayoutVertical();
    } else if (!reorder_wait_)
      LayoutVerticalRows();
  } else if (!reorder_wait_) {
    LayoutHorizontalTabs();
    UpdateCaption();
  }
  for (auto it = retired_tabs_.begin(); it != retired_tabs_.end();) {
    if (vertical_)
      PlaceTab(*it, it->target_bounds);
    if (!it->placement.moving(now)) {
      it->panel->GetParentView()->AsPanel()->RemoveChildView(it->panel);
      it = retired_tabs_.erase(it);
    } else
      ++it;
  }
  rows_moving_ = !retired_tabs_.empty();
  for (const auto& [id, tab] : tabs_)
    rows_moving_ |= tab.placement.moving(now);
  PositionFind(now);
  PositionPopup(downloads_, download_anchor_, download_motion_, now);
  PositionPopup(bookmark_editor_, bookmark_anchor_, bookmark_motion_, now);
  LayoutSplitFocus();
  const bool moving = panel || rows_moving_ || vertical_offset_ != vertical_target_ ||
                      find_reveal_.moving(now) || download_motion_.moving(now) ||
                      bookmark_motion_.moving(now) ||
                      split_preview_reveal_.moving(now) || split_preview_dwell_.side;
  const auto work_ms = shell_motion::now_ms() - now;
  motion_work_max_ = std::max(motion_work_max_, work_ms);
  if (!moving || reorder_wait_) {
    if (motion_last_tick_)
      diagnostic_("shell_motion_settled");
    motion_last_tick_ = 0;
    return;
  }
  ++motion_frames_;
  diagnostic_("shell_motion_frame");
  if (motion_last_tick_ && now >= motion_last_tick_)
    motion_max_gap_ = std::max(motion_max_gap_, now - motion_last_tick_);
  motion_last_tick_ = now;
  vertical_pending_ = CefPostDelayedTask(
      TID_UI, base::BindOnce(&NativeChrome::StepVerticalMotion, CefRefPtr<NativeChrome>(this)),
      shell_motion::frame_delay_ms(work_ms));
  if (!vertical_pending_) {
    reduced_motion_ = true;
    StepVerticalMotion();
    diagnostic_("shell_motion_schedule_failed");
  }
}
void NativeChrome::HoverVertical(POINT point) {
  if (!ready_ || !vertical_ || vertical_pinned_ || menu_open_ || laying_out_ || !vertical_panel_ ||
      !vertical_panel_->IsDrawn())
    return;
  const auto cursor = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  const auto b = vertical_panel_->GetBoundsInScreen();
  const bool inside =
      cursor.x >= b.x && cursor.x < b.x + b.width && cursor.y >= b.y && cursor.y < b.y + b.height;
  if (vertical_hover_suppressed_) {
    if (!inside)
      vertical_hover_suppressed_ = false;
    return;
  }
  if (inside == vertical_preview_)
    return;
  vertical_preview_ = inside;
  StartPanelMotion(false);
  LayoutVertical();
  if (!vertical_pending_)
    StepVerticalMotion();
  diagnostic_(inside ? "vertical_preview_opened" : "vertical_preview_closed");
}
browser::TabId NativeChrome::TabAtPreviewPointer() const {
  POINT pointer{};
  if (!ready_ || !read_tab_preview_ || !window_ || window_->IsFullscreen() ||
      !window_->IsEnabled() || !window_->IsActive() || menu_open() || drag_tab_ || split_drag_ ||
      GetKeyState(VK_LBUTTON) < 0 || GetKeyState(VK_RBUTTON) < 0 || GetKeyState(VK_MBUTTON) < 0 ||
      !GetCursorPos(&pointer) ||
      GetAncestor(WindowFromPoint(pointer), GA_ROOTOWNER) != caption_hwnd_)
    return {};
  const auto strip = vertical_ ? CefRefPtr<CefView>(vertical_scroll_) : CefRefPtr<CefView>(tabstrip_);
  if (!TabHit(strip, pointer))
    return {};
  const auto eligible = [](const TabView& tab) {
    return !tab.loading && (tab.live || tab.unloaded) ? tab.id : browser::TabId{};
  };
  if (const auto active = tabs_.find(active_tab_);
      active != tabs_.end() && TabHit(active->second.panel, pointer))
    return eligible(active->second);
  for (auto id : order_)
    if (TabHit(tabs_.at(id).panel, pointer))
      return eligible(tabs_.at(id));
  return {};
}
void NativeChrome::UpdateTabPreview() {
  const auto tab = TabAtPreviewPointer();
  if (tab == preview_tab_)
    return;
  HideTabPreview();
  if (!tab)
    return;
  preview_tab_ = tab;
  const auto serial = tab_preview_serial_;
  CefPostDelayedTask(TID_UI, base::BindOnce(
      [](CefRefPtr<NativeChrome> chrome, browser::TabId id, std::uint64_t serial) {
        if (chrome->tab_preview_serial_ != serial)
          return;
        if (chrome->TabAtPreviewPointer() != id) {
          chrome->HideTabPreview();
          return;
        }
        chrome->read_tab_preview_(id, [chrome, id, serial](CefRefPtr<CefImage> image, std::int64_t memory) {
          chrome->ShowTabPreview(id, serial, std::move(image), memory);
        });
        chrome->WatchTabPreview(serial);
      }, CefRefPtr<NativeChrome>(this), tab, serial), 450);
}
void NativeChrome::HideTabPreview() {
  if (!preview_tab_)
    return;
  preview_tab_ = {};
  ++tab_preview_serial_;
  if (tab_preview_ && tab_preview_->IsValid())
    tab_preview_->Destroy();
  tab_preview_ = nullptr;
}
void NativeChrome::WatchTabPreview(std::uint64_t serial) {
  if (tab_preview_serial_ != serial)
    return;
  if (TabAtPreviewPointer() != preview_tab_) {
    HideTabPreview();
    return;
  }
  CefPostDelayedTask(TID_UI, base::BindOnce(&NativeChrome::WatchTabPreview,
                                           CefRefPtr<NativeChrome>(this), serial), 120);
}
void NativeChrome::ShowTabPreview(browser::TabId id, std::uint64_t serial,
                                  CefRefPtr<CefImage> thumbnail, std::int64_t memory_bytes) {
  if (tab_preview_serial_ != serial || TabAtPreviewPointer() != id)
    return;
  const auto& tab = tabs_.at(id);
  const auto client = window_->GetClientAreaBoundsInScreen();
  const auto anchor = tab.panel->GetBoundsInScreen();
  constexpr int gap = 4;
  const auto rail = vertical_ ? vertical_panel_->GetBoundsInScreen() : CefRect{};
  const int left = vertical_ ? rail.x + rail.width - client.x + gap : anchor.x - client.x;
  const int top = anchor.y - client.y + (vertical_ ? 0 : anchor.height + gap);
  const int width = std::min(300, vertical_ ? client.width - left - gap : client.width - 2 * gap);
  if (width < 170 || client.height - top < 72)
    return;
  const int available = vertical_ ? client.height - 2 * gap : client.height - top - gap;
  const int preview_height = thumbnail && thumbnail->GetWidth()
      ? std::clamp(static_cast<int>((width - 24) * thumbnail->GetHeight() / thumbnail->GetWidth()),
                   0, std::min(168, std::max(0, available - 94)))
      : 0;
  std::wstring status;
  if (memory_bytes > 0) {
    const auto tenths = static_cast<long long>(std::llround(memory_bytes / 104857.6));
    status = L"렌더러 메모리  " + std::to_wstring(tenths / 10) + L"." +
             std::to_wstring(tenths % 10) + L" MB";
  } else if (tab.unloaded) {
    status = L"로드되지 않은 탭";
  }
  const int height = (status.empty() ? 74 : 94) + preview_height;
  if (height > available)
    return;
  CefURLParts parts;
  const auto host = CefParseURL(tab.url, parts) ? CefString(&parts.host).ToWString() : L"";
  const auto title = tab.title.empty() ? L"새 탭" : tab.title.substr(0, 256);
  const auto image = TabHoverImage({width, height}, scale_, thumbnail, preview_height, !status.empty());
  if (!image)
    return;
  auto card = CefLabelButton::CreateLabelButton(this, "");
  if (!card)
    return;
  card->SetEnabled(false);
  card->SetFocusable(false);
  card->SetInsets(CefInsets());
  card->SetBackgroundColor(0);
  card->SetAccessibleName(title + L" " + host + L" " + status);
  card->SetImage(CEF_BUTTON_STATE_DISABLED, image);
  card->SetImage(CEF_BUTTON_STATE_NORMAL, image);
  auto frame = CefPanel::CreatePanel(nullptr);
  frame->SetToFillLayout();
  frame->AddChildView(card);
  auto labels = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings column;
  column.inside_border_insets = CefInsets(10, 12, 0, 12);
  column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  labels->SetToBoxLayout(column);
  frame->AddChildView(labels);
  const auto line = [&](const CefString& text, const char* font, unsigned color, int height) {
    auto label = CefLabelButton::CreateLabelButton(this, text);
    label->SetEnabled(false);
    label->SetFocusable(false);
    label->SetFontList(font);
    label->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    label->SetMinimumSize(CefSize(1, height));
    label->SetMaximumSize(CefSize(0, height));
    labels->AddChildView(label);
    label->SetInsets(CefInsets());
    label->SetBackgroundColor(text.empty() ? 0 : shell_style::popup);
    label->SetTextColor(CEF_BUTTON_STATE_DISABLED, color);
    return label;
  };
  const auto heading = line(title, "Segoe UI, 14px", shell_style::ink, 33);
  const auto domain = line(host.empty() ? L" " : host, "Segoe UI, 12px", shell_style::muted, 18);
  CefRefPtr<CefLabelButton> memory;
  if (!status.empty()) {
    line("", "Segoe UI, 12px", shell_style::muted, 7 + preview_height);
    memory = line(status, "Segoe UI, 12px", shell_style::muted, 18);
  }
  tab_preview_ = window_->AddOverlayView(frame, CEF_DOCKING_MODE_CUSTOM, false);
  frame->SetBackgroundColor(0);
  labels->SetBackgroundColor(0);
  for (const auto& label : {heading, domain, memory})
    if (label)
      label->SetBackgroundColor(shell_style::popup);
  if (!tab_preview_ || !tab_preview_->IsValid())
    return;
  tab_preview_->SetBounds({std::clamp(left, gap, client.width - width - gap),
                           std::clamp(top, gap, client.height - height - gap), width, height});
  tab_preview_->SetVisible(true);
  diagnostic_(preview_height ? "tab_hover_preview_image" : "tab_hover_preview_details");
  if (memory_bytes > 0)
    diagnostic_("tab_hover_preview_memory");
}
void NativeChrome::RefreshTabHover() {
  if (!ready_ || !vertical_ || !window_ || !window_->IsValid())
    return;
  POINT point{};
  const bool cursor = GetCursorPos(&point) != FALSE;
  const auto hit = cursor ? WindowFromPoint(point) : nullptr;
  const bool owned = cursor && caption_hwnd_ && !drag_tab_ && !menu_open_ && window_->IsEnabled() &&
                     (hit == caption_hwnd_ || IsChild(caption_hwnd_, hit));
  int hovered = 0;
  if (owned && vertical_list_)
    for (int i = static_cast<int>(vertical_list_->GetChildViewCount()); i > 0; --i) {
      const auto row = vertical_list_->GetChildViewAt(i - 1);
      if (TabHit(row, point)) {
        hovered = row->GetID();
        break;
      }
    }
  for (auto& [id, tab] : tabs_) {
    const bool hover =
        hovered == tab.panel->GetID() || (tab.split_peer && tabs_.count(tab.split_peer) &&
                                          hovered == tabs_.at(tab.split_peer).panel->GetID());
    const bool close = hover && TabHit(tab.close, point);
    const bool dragged = DragMember(id);
    if (tab.hover != hover || tab.close_hover != close || tab.dragged != dragged) {
      tab.dragged = dragged;
      tab.hover = hover;
      tab.close_hover = close;
      Paint(tab);
    }
  }
  const auto button = controls_.at(201);
  if (button->IsEnabled()) {
    const auto state = button->GetState();
    const auto desired =
        hovered == 201 ? (state == CEF_BUTTON_STATE_PRESSED ? state : CEF_BUTTON_STATE_HOVERED)
                       : CEF_BUTTON_STATE_NORMAL;
    if (state != desired)
      button->SetState(desired);
  }
}
CefRefPtr<CefDictionaryValue> NativeChrome::Geometry() const {
  auto result = CefDictionaryValue::Create();
  auto list = CefListValue::Create();
  const auto origin = window_->GetClientAreaBoundsInScreen();
  auto add = [&](const char* name, CefRefPtr<CefView> view, browser::TabId tab = {}) {
    if (!view || !view->IsVisible())
      return;
    auto value = CefDictionaryValue::Create();
    const auto b = view->GetBoundsInScreen();
    value->SetString("name", name);
    if (tab)
      value->SetDouble("tab", static_cast<double>(tab.value));
    value->SetInt("id", view->GetID());
    value->SetInt("x", b.x - origin.x);
    value->SetInt("y", b.y - origin.y);
    value->SetInt("width", b.width);
    value->SetInt("height", b.height);
    value->SetBool("drawn", view->IsDrawn());
    value->SetBool("enabled", view->IsEnabled());
    if (view->AsButton()) {
      value->SetBool("focused", view->HasFocus());
      value->SetBool("focusable", view->IsFocusable());
    }
    list->SetDictionary(list->GetSize(), value);
  };
  add("tabstrip", tabstrip_);
  add("root", root_);
  add("main", main_);
  add("rail_reservation", rail_space_);
  add("toolbar", toolbar_);
  add("bookmark_bar", bookmark_bar_);
  add("bookmark_overflow", bookmark_overflow_);
  add("bookmark_name", bookmark_name_);
  add("bookmark_address", bookmark_address_);
  add("bookmark_done", bookmark_editor_panel_ ? bookmark_editor_panel_->GetViewForID(kBookmarkDone) : nullptr);
  add("bookmark_remove", bookmark_editor_panel_ ? bookmark_editor_panel_->GetViewForID(kBookmarkRemove) : nullptr);
  for (const auto& item : bookmark_buttons_)
    add("bookmark", item.button);
  add("location", location_);
  if (tab_preview_ && tab_preview_->IsValid() && tab_preview_->IsVisible())
    add("tab_hover_preview", tab_preview_->GetContentsView(), preview_tab_);
  add("site_controls", controls_.at(kSiteControls));
  add("edit", omnibox_);
  add("contents", contents_);
  add("split_divider", divider_host_);
  add("split_resize_handle", divider_);
  for (const auto& pane : pane_decorations_) {
    for (auto edge : pane.edges)
      add("pane_outline", edge, pane.tab);
    add("pane_mini_toolbar", pane.toolbar, pane.tab);
    add("pane_mini_domain", pane.domain, pane.tab);
    add("pane_mini_close", pane.close, pane.tab);
  }
  result->SetBool("split_dragging", static_cast<bool>(split_drag_));
  if (vertical_) {
    add("vertical_tabs", vertical_panel_);
    add("vertical_header", vertical_header_);
    add("tab_viewport", vertical_scroll_);
  }
  add("caption_drag", caption_space_);
  for (int id : {201, 202, 204, 301, 302, 303, 305, 306, 312, 317, 901, 902, 903})
    add("button", controls_.at(id));
  for (auto id : order_) {
    const auto& tab = tabs_.at(id);
    if (tab.panel->IsVisible()) {
      add("tab", tab.panel, id);
      add("tab_select", tab.select, id);
      add("tab_close", tab.close, id);
      auto animation = CefDictionaryValue::Create();
      animation->SetDouble("tab", static_cast<double>(id.value));
      animation->SetBool("unloaded", tab.unloaded);
      animation->SetDouble("progress", tab.placement.at(shell_motion::now_ms()));
      animation->SetInt("target_x", tab.target_bounds.x);
      animation->SetInt("target_width", tab.target_bounds.width);
      const auto parent = vertical_ ? vertical_list_ : tabstrip_;
      for (int i = 0; i < static_cast<int>(parent->GetChildViewCount()); ++i)
        if (parent->GetChildViewAt(i)->IsSame(tab.panel))
          animation->SetInt("paint_index", i);
      result->SetDictionary("motion_" + std::to_string(id.value), animation);
    }
  }
  for (const auto& tab : retired_tabs_) {
    add("retiring_tab", tab.panel, tab.id);
    add("retiring_tab_select", tab.select, tab.id);
    auto animation = CefDictionaryValue::Create();
    animation->SetDouble("progress", tab.placement.at(shell_motion::now_ms()));
    animation->SetInt("target_x", tab.target_bounds.x);
    animation->SetInt("target_width", tab.target_bounds.width);
    const auto parent = vertical_ ? vertical_list_ : tabstrip_;
    for (int i = 0; i < static_cast<int>(parent->GetChildViewCount()); ++i)
      if (parent->GetChildViewAt(i)->IsSame(tab.panel))
        animation->SetInt("paint_index", i);
    result->SetDictionary("retiring_motion_" + std::to_string(tab.id.value), animation);
  }
  result->SetBool("dark_palette", shell_style::dark_mode);
  result->SetBool("rail_native_overlay",
                  vertical_ && vertical_panel_->GetParentView()->IsSame(vertical_host_));
  result->SetInt("reserved_rail_width", rail_space_->GetSize().width);
  if (suggestions_)
    add("suggestions", suggestion_panel_);
  if (login_overlay_) {
    add("login_panel", login_panel_);
    for (const auto& action : login_rows_)
      add(("login_action_" + std::to_string(action->GetID() - 9500)).c_str(), action);
  }
  if (find_overlay_ && find_visible_) {
    add("find", find_row_);
    add("find_edit", find_field_);
    add("find_count", find_result_);
    add("find_separator", find_separator_);
    for (int id : {701, 702, 703, 704})
      add("find_button", controls_.at(id));
  }
  if (downloads_) {
    add("downloads", download_panel_);
    add("downloads_header", download_title_);
    add("downloads_empty", download_empty_);
    add("downloads_scroll", download_scroll_);
    add("downloads_all", download_all_);
    add("downloads_close", download_close_);
    for (const auto& row : download_rows_) {
      add("download_row", row.panel);
      add("download_icon", row.icon);
      add("download_name", row.name);
      add("download_status", row.status);
      add("download_action", row.cancel);
      add("download_progress", row.track);
    }
  }
  add("split_preview", split_preview_view_);
  add("split_preview_icon", split_preview_icon_);
  add("split_preview_label", split_preview_label_);
  result->SetList("views", list);
  result->SetDouble("scale", scale_);
  result->SetInt("split_presentation_version", 2);
  result->SetBool("tab_mode_in_menu", true);
  result->SetInt("pane_outline_radius", shell_style::split_outline_radius);
  result->SetBool("native_content_rounded_clip", false);
  result->SetBool("maximized", window_->IsMaximized());
  result->SetBool("fullscreen", window_->IsFullscreen());
  result->SetBool("vertical", vertical_);
  result->SetBool("vertical_pinned", vertical_pinned_);
  result->SetBool("vertical_preview", vertical_preview_);
  result->SetBool("vertical_hover_suppressed", vertical_hover_suppressed_);
  result->SetInt("vertical_offset", vertical_offset_);
  result->SetInt("vertical_target", vertical_target_);
  result->SetDouble("tab_image_builds", static_cast<double>(tab_image_builds_));
  result->SetDouble("motion_frames", static_cast<double>(motion_frames_));
  result->SetDouble("motion_max_gap_ms", static_cast<double>(motion_max_gap_));
  result->SetDouble("motion_work_max_ms", static_cast<double>(motion_work_max_));
  result->SetDouble("layout_work_max_ms", static_cast<double>(layout_work_max_));
  result->SetDouble("content_resize_count", static_cast<double>(content_resize_count_));
  result->SetBool("omnibox_hover", omnibox_hover_);
  result->SetBool("omnibox_focus", omnibox_focus_);
  result->SetDouble("omnibox_surface", omnibox_surface_);
  result->SetDouble("omnibox_edit_background", omnibox_->GetBackgroundColor());
  result->SetDouble("omnibox_native_hover", omnibox_->GetThemeColor(CEF_ColorTextfieldHover));
  if (find_field_->IsDrawn())
    result->SetDouble("find_native_hover", find_field_->GetThemeColor(CEF_ColorTextfieldHover));
  result->SetDouble("omnibox_text_length", omnibox_->GetText().length());
  const auto selection = omnibox_->GetSelectedRange();
  result->SetDouble("omnibox_selection_from", static_cast<double>(selection.from));
  result->SetDouble("omnibox_selection_to", static_cast<double>(selection.to));
  result->SetBool("motion_pending", vertical_pending_);
  result->SetDouble("retired_fill_repairs", static_cast<double>(retired_fill_repairs_));
  result->SetBool("reduced_motion", reduced_motion_);
  result->SetDouble("preview_width", vertical_ ? vertical_panel_->GetSize().width
                                               : panel_width_.at(shell_motion::now_ms()));
  result->SetInt("vertical_pair_min_width", shell_style::vertical_pair_min_width);
  result->SetDouble("find_reveal_offset", find_reveal_.at(shell_motion::now_ms()));
  result->SetInt("vertical_viewport_height", vertical_viewport_height_);
  const auto clip = vertical_scroll_->GetVisibleContentRect();
  result->SetInt("vertical_clip_width", clip.width);
  result->SetInt("vertical_clip_height", clip.height);
  result->SetInt("vertical_content_width", vertical_content_size_.width);
  result->SetInt("vertical_content_height", vertical_content_size_.height);
  result->SetBool("vertical_native_hscroll", vertical_scroll_->HasHorizontalScrollbar());
  result->SetBool("vertical_native_vscroll", vertical_scroll_->HasVerticalScrollbar());
  result->SetInt("tab_cell_width", tab_width_);
  result->SetInt("tab_count", static_cast<int>(order_.size()));
  result->SetInt("download_percent", download_percent_);
  result->SetBool("tab_dragging", dragging_);
  result->SetBool("menu_open", menu_open_);
  result->SetBool("login_panel_open", login_panel_open());
  result->SetString("drag_state", attached_target_ || preview_controller_ ? "attached_preview"
                                  : source_window_drag_                   ? "source_window_drag"
                                  : floating_pending_                     ? "floating_preparing"
                                  : floating_window_                      ? "floating_live"
                                  : dragging_                             ? "attached_drag"
                                  : drag_tab_                             ? "pressed"
                                                                          : "idle");
  result->SetDouble("drag_session", static_cast<double>(drag_sequence_));
  result->SetDouble("window_move_count", static_cast<double>(drag_window_moves_));
  result->SetDouble("window_move_work_max_ms", static_cast<double>(drag_window_work_max_));
  if (drag_tab_) {
    result->SetInt("cursor_x", drag_pointer_.x);
    result->SetInt("cursor_y", drag_pointer_.y);
    result->SetInt("grab_x", drag_window_grab_.x);
    result->SetInt("grab_y", drag_window_grab_.y);
    result->SetString("capture_hwnd",
                      std::to_string(reinterpret_cast<std::uintptr_t>(GetCapture())));
    const auto native = [&](const char* name, HWND hwnd) {
      if (!hwnd)
        return;
      auto state = CefDictionaryValue::Create();
      state->SetString("hwnd", std::to_string(reinterpret_cast<std::uintptr_t>(hwnd)));
      state->SetBool("visible", IsWindowVisible(hwnd));
      wchar_t type[128]{};
      GetClassNameW(hwnd, type, 128);
      state->SetString("class", CefString(type));
      RECT b{};
      if (GetWindowRect(hwnd, &b)) {
        state->SetInt("x", b.left);
        state->SetInt("y", b.top);
        state->SetInt("width", b.right - b.left);
        state->SetInt("height", b.bottom - b.top);
      }
      result->SetDictionary(name, state);
    };
    native("source_window", caption_hwnd_);
    native("floating_window", floating_window_ ? floating_window_->GetWindowHandle() : nullptr);
    if (floating_window_ && !source_window_drag_)
      if (const auto b = FloatingTabBounds(floating_window_)) {
        auto tab = CefDictionaryValue::Create();
        const auto tl = CefDisplay::ConvertScreenPointToPixels(CefPoint(b->x, b->y));
        const auto br =
            CefDisplay::ConvertScreenPointToPixels(CefPoint(b->x + b->width, b->y + b->height));
        tab->SetInt("x", tl.x);
        tab->SetInt("y", tl.y);
        tab->SetInt("width", br.x - tl.x);
        tab->SetInt("height", br.y - tl.y);
        tab->SetDouble("grab_ratio_x",
                       static_cast<double>(drag_tab_grab_.x) / std::max(1, drag_tab_size_.width));
        tab->SetDouble("grab_ratio_y",
                       static_cast<double>(drag_tab_grab_.y) / std::max(1, drag_tab_size_.height));
        result->SetDictionary("floating_tab", tab);
      }
    native("ghost_window", nullptr);
  }
  result->SetBool("tab_capture", drag_tab_ && GetCapture() == caption_hwnd_);
  result->SetDouble("drag_source_tab", static_cast<double>(drag_tab_.value));
  result->SetDouble("drag_target_tab", static_cast<double>(drag_target_tab_.value));
  result->SetBool("split_button_pinned", split_button_pinned_);
  result->SetBool("split_menu_open", split_menu_open_);
  result->SetInt("split_preview_pending_side", split_preview_dwell_.side);
  result->SetBool("split_preview_closing", split_preview_closing_);
  result->SetInt("split_preview_side", split_preview_side_);
  result->SetBool("split_preview_visible",
                  split_preview_ && split_preview_->IsValid() && split_preview_->IsVisible());
  result->SetInt("drag_top", drag_top_);
  result->SetInt("drop_position", static_cast<int>(drop_position_));
  return result;
}
void NativeChrome::OnButtonPressed(CefRefPtr<CefButton> button) {
  const int command = button->GetID();
  if (command == kAgentControl) {
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<NativeChrome> self) {
      self->ShowAgentMenu();
    }, CefRefPtr<NativeChrome>(this)));
    return;
  }
  if (command >= kBookmarkDone && command <= kBookmarkDismiss) {
    CefPostTask(TID_UI, base::BindOnce(
        [](CefRefPtr<NativeChrome> self, CefRefPtr<CefOverlayController> editor, int selected) {
          if (editor != self->bookmark_editor_)
            return;
          if (selected == kBookmarkDismiss)
            self->HideBookmarkEditor();
          else
            self->FinishBookmarkEditor(selected == kBookmarkRemove);
        }, CefRefPtr<NativeChrome>(this), bookmark_editor_, command));
    return;
  }
  if (command == kBookmarkOverflow) {
    const auto rows = bookmark_rows_;
    const auto open = bookmark_action_;
    const auto action = action_;
    CefRefPtr<NativeMenuDelegate> delegate =
        new NativeMenuDelegate([rows, open, action](int selected) {
          if (selected == kBookmarksManager)
            action(selected);
          else if (selected >= kBookmarkFirst &&
                   static_cast<std::size_t>(selected - kBookmarkFirst) < rows.size())
            open(BookmarkCommand::Open, rows[selected - kBookmarkFirst]);
        }, [](CefRefPtr<CefMenuModel>) {});
    auto menu = CefMenuModel::CreateMenuModel(delegate);
    std::map<int, CefRefPtr<CefImage>> icons;
    for (std::size_t i = bookmark_visible_count_; i < rows.size(); ++i) {
      const int id = kBookmarkFirst + static_cast<int>(i);
      auto label = CefString(rows[i].title.empty() ? rows[i].url : rows[i].title).ToWString();
      for (std::size_t at = 0; (at = label.find(L'&', at)) != std::wstring::npos; at += 2)
        label.insert(at, 1, L'&');
      menu->AddItem(id, label);
      const auto favicon = bookmark_buttons_[i].icon;
      icons.emplace(id, favicon ? favicon : Image(16, 16, scale_, 808, false, 0, false));
    }
    menu->AddSeparator();
    menu->AddItem(kBookmarksManager, "북마크 관리자");
    StyleMenu(menu);
    const auto bounds = button->GetBoundsInScreen();
    ShowShellMenu(window_, MotionEnabled(), menu, delegate, CefPoint(bounds.x + bounds.width, bounds.y + bounds.height),
                  CEF_MENU_ANCHOR_TOPRIGHT, {}, std::move(icons));
    return;
  }
  if (command >= kBookmarkFirst &&
      static_cast<std::size_t>(command - kBookmarkFirst) < bookmark_rows_.size()) {
    bookmark_action_(GetKeyState(VK_CONTROL) < 0 ? BookmarkCommand::NewTab : BookmarkCommand::Open,
                     bookmark_rows_[command - kBookmarkFirst]);
    return;
  }
  const auto login_index = static_cast<std::size_t>(button->GetID() - 9500);
  if (login_index < login_rows_.size() && login_action_) {
    diagnostic_("login_panel_action");
    auto action = std::move(login_action_);
    HideLoginPanel();
    action(login_index);
    return;
  }
  diagnostic_("native_button_pressed");
  const int id = button->GetID();
  for (const auto& pane : pane_decorations_)
    if (pane.overlay && pane.overlay->IsVisible() && tabs_.count(pane.tab) &&
        (button->IsSame(pane.close) || button->IsSame(pane.domain))) {
      if (tab_action_ && tabs_.at(pane.tab).close->IsEnabled())
        tab_action_(pane.tab, button->IsSame(pane.close) ? TabIntent::Close : TabIntent::Select);
      return;
    }
  if (id == 8300) {
    const auto group = split_current_ ? split_current_() : std::nullopt;
    if (group && split_resize_)
      split_resize_(group->id, 0.5, true);
    return;
  }
  if (downloads_ && (id == 6002 || id == 316)) {
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<NativeChrome> chrome, int command) {
                              if (chrome->action_)
                                chrome->action_(command);
                            },
                            CefRefPtr<NativeChrome>(this), id));
    return;
  }
  if (id == 204) {
    CancelTabDrag();
    POINT pointer{};
    const auto bounds = vertical_panel_->GetBoundsInScreen();
    const bool got_pointer = GetCursorPos(&pointer) != FALSE;
    const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(pointer.x, pointer.y));
    const bool hover = got_pointer && p.x >= bounds.x && p.x < bounds.x + bounds.width &&
                       p.y >= bounds.y && p.y < bounds.y + bounds.height;
    vertical_pinned_ = !vertical_pinned_;
    vertical_preview_ = !vertical_pinned_ && hover;
    vertical_hover_suppressed_ = !vertical_pinned_ && !hover;
    StartPanelMotion(true);
    rail_space_->InvalidateLayout();
    body_->InvalidateLayout();
    Layout();
    if (action_)
      action_(204);
    if (!vertical_pending_)
      StepVerticalMotion();
    diagnostic_(vertical_pinned_ ? "vertical_tabs_pinned" : "vertical_tabs_collapsed");
    return;
  }
  if (id >= 60000 && id < 70000) {
    const auto index = static_cast<std::size_t>(id - 60000);
    if (index < download_items_.size() && download_cancel_ &&
        !browser::download_terminal(download_items_[index].state))
      download_cancel_(download_items_[index].id);
    return;
  }
  if ((id >= 5000 && id < 5008) || (id >= 5010 && id < 5018)) {
    if (suggestion_action_)
      suggestion_action_(static_cast<std::size_t>(id % 10), id < 5010);
    return;
  }
  if (actions_.count(id)) {
    const auto [tab, close] = actions_.at(id);
    if (tab_action_)
      tab_action_(tab, close ? TabIntent::Close : TabIntent::Select);
  } else if (action_)
    action_(id == 303 && loading_ ? 308 : id);
}

void NativeChrome::AgentActivity(const CefString& status, const CefString& detail,
                                 bool taking_over, bool stopped, bool working) {
  const bool created = !agent_chip_;
  if (created) {
    int index = 0;
    for (; index < static_cast<int>(toolbar_->GetChildViewCount()); ++index)
      if (toolbar_->GetChildViewAt(index)->IsSame(private_indicator_))
        break;
    toolbar_->RemoveChildView(private_indicator_);
    private_indicator_ = nullptr;
    agent_chip_ = CefPanel::CreatePanel(this);
    agent_chip_->SetToFillLayout();
    toolbar_->AddChildViewAt(agent_chip_, index);
    agent_chip_art_ = CefLabelButton::CreateLabelButton(this, "");
    agent_chip_art_->SetFocusable(false);
    agent_chip_art_->SetEnabled(false);
    agent_chip_art_->SetBackgroundColor(0);
    agent_chip_art_->SetInsets(CefInsets());
    agent_chip_->AddChildView(agent_chip_art_);
    const auto button = Button(kAgentControl, "에이전트", agent_chip_);
    button->SetFontList("Malgun Gothic, 12px");
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
  }
  agent_status_ = status;
  agent_detail_ = detail;
  agent_taking_over_ = taking_over;
  agent_stopped_ = stopped;
  agent_working_ = working;
  const auto button = controls_.at(kAgentControl);
  const CefString caption = stopped ? "중지됨" : taking_over ? "직접 조작 중"
                                  : working ? "에이전트 작업 중" : "에이전트";
  if (button->GetText() != caption)
    button->SetText(caption);
  button->SetAccessibleName(L"에이전트 · " + status.ToWString());
  button->SetTooltipText(status);
  if (created)
    Layout();
  PaintAgentControl();
}

void NativeChrome::PaintAgentControl() {
  if (!agent_chip_art_)
    return;
  const auto button = controls_.at(kAgentControl);
  const auto state = button->GetState();
  const auto size = agent_chip_->GetSize();
  if (size.IsEmpty())
    return;
  const bool highlight = agent_working_ || agent_taking_over_;
  const auto ink = highlight ? shell_style::focus : shell_style::ink;
  const float hover = state == CEF_BUTTON_STATE_PRESSED ? 1.0f
                     : state == CEF_BUTTON_STATE_HOVERED ? .6f : 0.0f;
  const auto fill = Blend(shell_style::field, ink, (highlight ? .14f : 0) + .17f * hover);
  if (agent_chip_->GetBackgroundColor() != fill)
    agent_chip_->SetBackgroundColor(fill);
  const auto key = std::tuple<float, cef_color_t, cef_color_t, cef_button_state_t, bool>{
      scale_, kToolbar, ink, state, highlight};
  if (key == agent_chip_key_ && agent_chip_art_->GetImage(CEF_BUTTON_STATE_DISABLED))
    return;
  agent_chip_key_ = key;
  button->SetEnabledTextColors(ink);
  agent_chip_art_->SetImage(CEF_BUTTON_STATE_DISABLED,
                           Image(size.width, size.height, scale_, kAgentControl, false, 0, false));
}

void NativeChrome::ShowAgentMenu() {
  if (!ready_ || menu_open() || !agent_chip_)
    return;
  auto owner = CefRefPtr<NativeChrome>(this);
  auto delegate = new NativeMenuDelegate(
      [owner, taking_over = agent_taking_over_](int command) {
        if (owner->action_ && !owner->agent_stopped_ &&
            (command == kAgentStop ||
             (command == kAgentTakeover && owner->agent_taking_over_ == taking_over)))
          owner->action_(command);
      },
      [owner](CefRefPtr<CefMenuModel> model) { owner->MenuClosed(model); });
  const auto model = CefMenuModel::CreateMenuModel(delegate);
  model->AddItem(1, agent_status_);
  model->SetEnabled(1, false);
  if (!agent_detail_.empty()) {
    model->AddItem(2, agent_detail_);
    model->SetEnabled(2, false);
  }
  if (!agent_stopped_) {
    model->AddSeparator();
    model->AddItem(kAgentTakeover, agent_taking_over_ ? "계속하기" : "직접 조작");
    model->AddItem(kAgentStop, "중지");
  }
  StyleMenu(model);
  menu_open_ = true;
  active_menu_model_ = model;
  const auto bounds = agent_chip_->GetBoundsInScreen();
  menu_window_ = ShowShellMenu(window_, MotionEnabled(), model, delegate,
                              CefPoint(bounds.x + bounds.width, bounds.y + bounds.height),
                              CEF_MENU_ANCHOR_TOPRIGHT);
}
std::string NativeChrome::SplitMenuKey() const {
  const auto group = split_current_ ? split_current_() : std::nullopt;
  std::string key = std::to_string(active_tab_.value);
  if (group)
    key += "/" + std::to_string(group->id.value) + "/" + std::to_string(group->first_tab.value) +
           "/" + std::to_string(group->second_tab.value) + "/" + std::to_string(group->ratio);
  for (const auto id : order_)
    key += "/" + std::to_string(id.value) + ":" + std::to_string(tabs_.at(id).generation) +
           std::to_string(tabs_.at(id).live) + std::to_string(tabs_.at(id).split) +
           std::to_string(tabs_.at(id).close->IsEnabled());
  return key;
}
void NativeChrome::CancelSplitMenu() {
  ++split_menu_serial_;
  if (split_menu_open_ && menu_window_ && !menu_window_->IsClosed())
    menu_window_->Close();
  split_menu_open_ = false;
  split_menu_model_ = nullptr;
  split_menu_lock_ = nullptr;
}
void NativeChrome::UpdateSplitToolbar(bool pending) {
  split_toolbar_pending_ = pending;
  if (pending || split_menu_key_ != SplitMenuKey())
    CancelSplitMenu();
  const auto group = split_current_ ? split_current_() : std::nullopt;
  auto button = controls_.at(317);
  button->SetVisible(split_button_pinned_ || group.has_value());
  bool eligible = false;
  if (!group && split_valid_)
    for (const auto id : order_)
      eligible |= split_valid_(active_tab_, id);
  button->SetEnabled(!pending && (group.has_value() || eligible));
  const std::string name =
      group ? (group->active_tab == group->first_tab ? "분할 보기 정렬 · 왼쪽 활성"
                                                     : "분할 보기 정렬 · 오른쪽 활성")
            : "분할 보기에서 탭 열기";
  button->SetAccessibleName(name);
  button->SetTooltipText(!group && !eligible ? "함께 볼 수 있는 열린 탭이 없습니다" : name);
  const auto button_key =
      name + std::to_string(button->IsVisible()) + std::to_string(button->IsEnabled());
  if (button_key != split_button_key_) {
    split_button_key_ = button_key;
    control_key_.clear();
  }
}
void NativeChrome::OnMenuButtonPressed(CefRefPtr<CefMenuButton> button,
                                       const CefPoint& point,
                                       CefRefPtr<CefMenuButtonPressedLock> pressed_lock) {
  diagnostic_(button->GetID() == 202 ? "shell_menu_button_tabs" : "shell_menu_button_other");
  HideSuggestions();
  HideDownloads();
  if (button->GetID() == 317) {
    if (split_menu_open_) {
      CancelSplitMenu();
      return;
    }
    const auto group = split_current_ ? split_current_() : std::nullopt;
    const auto source = active_tab_;
    std::vector<browser::TabId> partners;
    if (!group && split_valid_)
      for (const auto id : order_)
        if (split_valid_(source, id) && partners.size() < 900)
          partners.push_back(id);
    if (!group && partners.empty())
      return;
    const auto serial = ++split_menu_serial_;
    const auto key = SplitMenuKey();
    split_menu_key_ = key;
    const CefRefPtr<NativeChrome> self(this);
    auto delegate = new NativeMenuDelegate(
        [self, serial, key, group, source, partners](int command) {
          CefPostTask(
              TID_UI,
              base::BindOnce(
                  [](CefRefPtr<NativeChrome> self, std::uint64_t serial, std::string key,
                     std::optional<browser::SplitGroup> group, browser::TabId source,
                     std::vector<browser::TabId> partners, int command) {
                    if (!self->ready_ || serial != self->split_menu_serial_ ||
                        key != self->SplitMenuKey())
                      return;
                    if (group && self->tab_action_) {
                      const auto target = command == 27002 ? group->second_tab : group->first_tab;
                      if (command == 27000)
                        self->tab_action_(target, TabIntent::RemoveSplit);
                      else if (command == 27001 || command == 27002)
                        self->tab_action_(target, TabIntent::Close);
                      else if (command == 27003)
                        self->tab_action_(target, TabIntent::SwapSplit);
                    } else if (!group && command >= 27100 &&
                               static_cast<std::size_t>(command - 27100) < partners.size()) {
                      const auto partner = partners[command - 27100];
                      if (self->split_create_ && self->split_valid_ &&
                          self->split_valid_(source, partner))
                        self->split_create_(source, partner, {});
                    }
                  },
                  self, serial, key, group, source, partners, command));
        },
        [self, serial](CefRefPtr<CefMenuModel> model) {
          self->MenuClosed(model);
          if (serial == self->split_menu_serial_) {
            self->split_menu_open_ = false;
            self->split_menu_model_ = nullptr;
            self->split_menu_lock_ = nullptr;
          }
        });
    auto model = CefMenuModel::CreateMenuModel(delegate);
    if (group) {
      model->AddItem(27000, "분할 보기 해제");
      model->AddSeparator();
      model->AddItem(27001, "왼쪽 보기 닫기");
      model->AddItem(27002, "오른쪽 보기 닫기");
      model->AddSeparator();
      model->AddItem(27003, "보기 위치 바꾸기");
    } else {
      // shortcut: existing-live partner picker; replace when new-tab split creation is specified.
      for (std::size_t i = 0; i < partners.size(); ++i)
        model->AddItem(27100 + static_cast<int>(i), CefString(tabs_.at(partners[i]).title));
    }
    StyleMenu(model);
    split_menu_model_ = model;
    split_menu_lock_ = pressed_lock;
    split_menu_open_ = true;
    const auto bounds = button->GetBoundsInScreen();
    active_menu_model_ = model;
    menu_window_ =
        ShowShellMenu(window_, MotionEnabled(), model, delegate, CefPoint(bounds.x, bounds.y + bounds.height));
    return;
  }
  CancelSplitMenu();
  auto model = CefMenuModel::CreateMenuModel(this);
  menu_tabs_.clear();
  std::map<int, CefRefPtr<CefImage>> icons;
  if (button->GetID() == 202) {
    menu_tabs_ = order_;
    for (std::size_t i = 0; i < menu_tabs_.size(); ++i) {
      const auto& tab = tabs_.at(menu_tabs_[i]);
      model->AddCheckItem(8000 + static_cast<int>(i), CefString(tab.title));
      model->SetChecked(8000 + static_cast<int>(i), tab.active);
    }
    model->AddSeparator();
    model->AddItem(3, "현재 탭 닫기\tCtrl+W");
  } else {
    model->AddItem(201, "새 탭\tCtrl+T");
    if (private_available_) {
      if (!private_mode_) {
        model->AddItem(kNewBrowserWindow, "새 창");
        model->SetAccelerator(kNewBrowserWindow, 'N', false, true, false);
      }
      model->AddItem(kNewPrivateWindow, "새 시크릿 창");
      model->SetAccelerator(kNewPrivateWindow, 'N', true, true, false);
    }
    if (list_workspaces_) {
      auto workspaces = model->AddSubMenu(kWorkspaceMenu, "워크스페이스");
      workspaces->AddItem(kNameWorkspace, "이 창 이름 지정…");
      workspaces->AddItem(kNewWorkspace, "새 워크스페이스…");
      menu_workspaces_ = list_workspaces_();
      if (!menu_workspaces_.empty()) {
        workspaces->AddSeparator();
        for (std::size_t i = 0; i < menu_workspaces_.size() &&
                                i < kSavedWorkspaceEnd - kSavedWorkspaceFirst; ++i) {
          const auto& [id, name] = menu_workspaces_[i];
          std::string label;
          for (const auto c : name) {
            if (c == '&')
              label += '&';
            label += c;
          }
          const auto command = kSavedWorkspaceFirst + static_cast<int>(i);
          workspaces->AddCheckItem(command, label);
          workspaces->SetChecked(command, id == projected_workspace_);
        }
      }
      StyleMenu(workspaces);
    }
    if (private_cookie_blocking_) {
      model->AddCheckItem(kPrivateCookieBlocking, "서드 파티 쿠키 차단");
      model->SetChecked(kPrivateCookieBlocking, *private_cookie_blocking_);
    }
    model->AddItem(203, vertical_ ? "가로 탭 사용" : "세로 탭 사용");
    if (vertical_)
      model->AddItem(204, vertical_pinned_ ? "탭 목록 접기" : "탭 목록 고정");
    model->AddSeparator();
    model->AddItem(311, "페이지에서 찾기…\tCtrl+F");
    model->AddItem(kShellZoomRow, zoom_label_);
    model->SetEnabled(kShellZoomRow, controls_.at(309)->IsEnabled());
    if (recent_history_) {
      auto history = model->AddSubMenu(335, "방문 기록");
      icons.emplace(335, Image(16, 16, scale_, 810, false, 0, false));
      history->AddItem(335, "방문 기록 열기");
      history->SetAccelerator(335, 'H', false, true, false);
      menu_history_ = recent_history_();
      if (!menu_history_.empty()) {
        history->AddSeparator();
        for (int index = 0; index < static_cast<int>(menu_history_.size()); ++index) {
          const auto& visit = menu_history_[index];
          auto title = CefString(visit.title.empty() ? visit.url : visit.title).ToWString();
          std::wstring display;
          for (wchar_t c : title.substr(0, 100)) {
            if (c >= 32 && c != 127 && (c < 0x202a || c > 0x202e) && (c < 0x2066 || c > 0x2069)) {
              if (c == L'&')
                display += L'&';
              display += c;
            }
          }
          const int command = kRecentHistoryFirst + index;
          history->AddItem(command, CefString(display.empty() ? L"방문한 페이지" : display));
          if (auto icon = history_icon_(visit.url))
            icons.emplace(command, icon);
        }
      }
      StyleMenu(history);
    }
    model->AddItem(316, "다운로드\tCtrl+J");
    icons.emplace(316, Image(16, 16, scale_, 811, false, 0, false));
    if (bookmark_action_) {
      auto bookmarks = model->AddSubMenu(kBookmarksManager, "북마크");
      icons.emplace(kBookmarksManager, Image(16, 16, scale_, 809, false, 0, false));
      bookmarks->AddCheckItem(kToggleBookmarkBar, "북마크바 표시");
      bookmarks->SetChecked(kToggleBookmarkBar, bookmark_bar_visible_);
      bookmarks->AddItem(kBookmarksManager, "북마크 관리자");
      bookmarks->SetAccelerator(kBookmarksManager, 'O', true, true, false);
      StyleMenu(bookmarks);
    }
    model->AddItem(336, "인쇄…");
    model->SetAccelerator(336, 'P', false, true, false);
    model->AddCheckItem(28000, "분할 보기 버튼 고정");
    model->SetChecked(28000, split_button_pinned_);
    model->AddSeparator();
    model->AddItem(334, "개발자 도구");
    model->SetAccelerator(334, VK_F12, false, false, false);
    model->AddItem(kTaskManager, "작업 관리자");
    model->SetAccelerator(kTaskManager, VK_ESCAPE, true, false, false);
    if (!private_mode_) {
      model->AddItem(318, "설정");
      icons.emplace(318, Image(16, 16, scale_, 812, false, 0, false));
      model->AddItem(330, "사용자 스크립트");
      icons.emplace(330, Image(16, 16, scale_, 813, false, 0, false));
      model->AddItem(331, "워크스페이스 메모\tCtrl+Shift+M");
      model->AddCheckItem(333, "활성 탭 진단 기록");
      model->SetChecked(333, debug_capture_);
      model->AddItem(332, "진단 파일 내보내기\tCtrl+Shift+F12");
    }
    model->AddItem(903, "창 닫기\tAlt+F4");
  }
  StyleMenu(model);
  menu_open_ = true;
  const CefRefPtr<NativeChrome> self(this);
  const auto menu_tabs = menu_tabs_;
  active_menu_model_ = model;
  menu_lock_ = pressed_lock;
  const auto bounds = button->GetBoundsInScreen();
  menu_window_ = ShowShellMenu(
      window_, MotionEnabled(), model, this,
      CefPoint(button->GetID() == 202 ? bounds.x : bounds.x + bounds.width,
               bounds.y + bounds.height),
      button->GetID() == 202 ? CEF_MENU_ANCHOR_TOPLEFT : CEF_MENU_ANCHOR_TOPRIGHT,
      button->GetID() == 202
          ? std::function<void(int, POINT)>([self, menu_tabs](int command, POINT point) {
              if (command >= 8000 && static_cast<std::size_t>(command - 8000) < menu_tabs.size())
                self->TabMenu(menu_tabs[command - 8000], point);
            })
          : std::function<void(int, POINT)>{}, std::move(icons));
}
void NativeChrome::SetSiteControlsAvailable(bool available) {
  auto button = controls_.at(kSiteControls);
  if (button->IsEnabled() == available)
    return;
  button->SetEnabled(available);
  button->SetFocusable(available);
  location_row_->InvalidateLayout();
  Layout();
  PaintControl(kSiteControls);
}

void NativeChrome::ShowSiteMenu(bool secure, std::function<void(CefRefPtr<CefMenuModel>)> populate,
                               std::function<void(int)> execute) {
  if (!ready_ || menu_open())
    return;
  auto delegate = new NativeMenuDelegate(
      std::move(execute),
      [self = CefRefPtr<NativeChrome>(this)](CefRefPtr<CefMenuModel> model) {
        self->MenuClosed(model);
      });
  auto model = CefMenuModel::CreateMenuModel(delegate);
  populate(model);
  StyleMenu(model);
  menu_open_ = true;
  active_menu_model_ = model;
  const auto anchor = controls_.at(kSiteControls)->GetBoundsInScreen();
  menu_window_ = ShowShellMenu(
      window_, MotionEnabled(), model, delegate, CefPoint(anchor.x, anchor.y + anchor.height),
      CEF_MENU_ANCHOR_TOPLEFT, {},
      {{kSiteConnection, Image(16, 16, scale_, secure ? 815 : 818, false, 0, false)},
       {kOpenSiteSettings, Image(16, 16, scale_, 812, false, 0, false)}},
      kOpenSiteSettings);
}

void NativeChrome::ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) {
  if (command == kNameWorkspace || command == kNewWorkspace) {
    if (name_workspace_)
      name_workspace_(command == kNewWorkspace);
    return;
  }
  if (command >= kSavedWorkspaceFirst && command < kSavedWorkspaceEnd) {
    const auto index = static_cast<std::size_t>(command - kSavedWorkspaceFirst);
    if (open_workspace_ && index < menu_workspaces_.size())
      open_workspace_(menu_workspaces_[index].first);
    return;
  }
  if (command >= kRecentHistoryFirst && command < kRecentHistoryFirst + 8) {
    const auto index = static_cast<std::size_t>(command - kRecentHistoryFirst);
    if (open_link_ && index < menu_history_.size())
      open_link_(menu_history_[index].url);
    return;
  }
  if (command == 28000) {
    split_button_pinned_ = !split_button_pinned_;
    UpdateSplitToolbar(split_toolbar_pending_);
    Layout();
    if (action_)
      action_(28000);
    return;
  }
  if (command == 204) {
    OnButtonPressed(controls_.at(204));
    return;
  }
  if (command >= 8000) {
    const auto index = static_cast<std::size_t>(command - 8000);
    if (index < menu_tabs_.size() && tab_action_)
      tab_action_(menu_tabs_[index], TabIntent::Select);
  } else if (command == 3 && active_tab_ && tab_action_)
    tab_action_(active_tab_, TabIntent::Close);
  else if (action_)
    action_(command);
}
bool NativeChrome::ShowLoginPanel(const CefRect& anchor,
                                  const std::string& title,
                                  const std::string& site,
                                  const std::string& account,
                                  const std::vector<std::string>& choices,
                                  std::function<void(std::size_t)> action) {
  HideLoginPanel();
  if (!window_ || !window_->IsActive() || window_->IsFullscreen() || menu_open() || choices.empty())
    return false;
  const auto bounds = window_->GetClientAreaBoundsInScreen();
  const bool field = anchor.width > 0;
  if (!field && choices.size() != 3)
    return false;
  const auto toolbar = controls_.at(312)->GetBoundsInScreen();
  const int width = std::min(field ? std::clamp(anchor.width, 236, 356) : 354, bounds.width - 16);
  const int below = field ? anchor.y + anchor.height - bounds.y : toolbar.y + toolbar.height - bounds.y;
  const int above = field ? anchor.y - bounds.y : toolbar.y - bounds.y;
  const int room = std::max(bounds.height - below - 8, above - 8);
  constexpr int heading_height = 34;
  constexpr int account_row_height = 36;
  constexpr int picker_insets = 2 * shell_style::popup_padding + heading_height;
  const int count = field ? std::min({static_cast<int>(choices.size()), 6,
                                      (room - picker_insets) / account_row_height})
                          : static_cast<int>(choices.size());
  const int height = field ? picker_insets + account_row_height * count : 232;
  if (width < (field ? 174 : 256) || count < 1 || height > bounds.height - 16)
    return false;
  const int left = field ? anchor.x - bounds.x : toolbar.x + toolbar.width - width - bounds.x;
  const int top =
      below + height + 8 <= bounds.height ? below + 4 : above - height - 4;
  const int inner = width - 2 * shell_style::popup_padding;
  login_panel_ = CefPanel::CreatePanel(nullptr);
  login_offer_ = !field;
  CefBoxLayoutSettings column;
  column.horizontal = false;
  column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  login_panel_->SetToBoxLayout(column);
  std::vector<CefRefPtr<CefLabelButton>> labels;
  auto label = [&](CefRefPtr<CefPanel> parent, std::string_view value, int height,
                   const char* font, int index = -1, int fixed_width = 0) {
    auto text = CefString(std::string(value)).ToWString();
    std::erase_if(text, [](wchar_t c) {
      return c < 32 || c == 127 || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
    });
    if (text.empty() && index >= 0)
      text = L"저장된 계정";
    auto button = CefLabelButton::CreateLabelButton(this, text.substr(0, 100));
    if (index >= 0)
      button->SetID(9500 + index);
    button->SetFocusable(false);
    button->SetEnabled(index >= 0);
    button->SetInkDropEnabled(false);
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    button->SetFontList(font);
    button->SetMinimumSize(CefSize(std::max(1, fixed_width), height));
    button->SetMaximumSize(CefSize(fixed_width, height));
    parent->AddChildView(button);
    button->SetInsets(CefInsets(0, 10, 0, 10));
    labels.push_back(button);
    return button;
  };
  const auto heading =
      label(login_panel_, title, heading_height, field ? "Segoe UI, 13px" : "Segoe UI, Bold 15px");
  CefRefPtr<CefLabelButton> origin, divider;
  if (field) {
    for (int i = 0; i < count; ++i)
      login_rows_.push_back(label(login_panel_, choices[i], account_row_height, "Segoe UI, 14px", i));
  } else {
    auto gap = [&](int height) { return label(login_panel_, {}, height, "Segoe UI, 12px"); };
    auto row = [&](bool actions) {
      auto panel = CefPanel::CreatePanel(nullptr);
      CefBoxLayoutSettings horizontal;
      horizontal.horizontal = true;
      if (actions) {
        horizontal.main_axis_alignment = CEF_AXIS_ALIGNMENT_END;
        horizontal.inside_border_insets = CefInsets(0, 0, 0, 10);
        horizontal.between_child_spacing = 8;
      }
      panel->SetToBoxLayout(horizontal);
      login_panel_->AddChildView(panel);
      return panel;
    };
    origin = label(login_panel_, site, 22, "Segoe UI, 13px");
    gap(12);
    const auto username = row(false);
    label(username, "사용자 이름", 28, "Segoe UI, 13px", -1, 112);
    label(username, account, 28, "Segoe UI, 14px", -1, inner - 112);
    gap(4);
    const auto password = row(false);
    label(password, "비밀번호", 28, "Segoe UI, 13px", -1, 112);
    label(password, "••••••••", 28, "Segoe UI, 15px", -1, inner - 112);
    gap(16);
    const auto buttons = row(true);
    const auto dismiss = label(buttons, choices[1], 34, "Segoe UI, 14px", 1, 68);
    auto primary_slot = CefPanel::CreatePanel(nullptr);
    primary_slot->SetToFillLayout();
    buttons->AddChildView(primary_slot);
    login_primary_art_ = CefLabelButton::CreateLabelButton(this, "");
    login_primary_art_->SetFocusable(false);
    primary_slot->AddChildView(login_primary_art_);
    const auto primary = label(primary_slot, choices[0], 34, "Segoe UI, Bold 14px", 0, 94);
    primary->SetAccessibleName(choices[0]);
    login_primary_image_ = Image(94, 34, scale_, 804, false, 0, false);
    login_primary_art_->SetInsets(CefInsets());
    login_rows_ = {primary, dismiss};
    for (const auto& button : login_rows_)
      button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    gap(10);
    divider = gap(1);
    gap(3);
    login_rows_.push_back(label(login_panel_, choices[2], 24, "Segoe UI, 12px", 2));
  }
  login_frame_ = CreateBubble(login_panel_);
  login_overlay_ = window_->AddOverlayView(login_frame_.host, CEF_DOCKING_MODE_CUSTOM, false);
  if (!login_overlay_ || !login_overlay_->IsValid()) {
    HideLoginPanel();
    return false;
  }
  login_overlay_->SetBounds(CefRect(std::clamp(left, 8, bounds.width - width - 8),
                                    std::clamp(top, 8, bounds.height - height - 8), width, height));
  LayoutBubble(login_frame_, login_panel_, login_overlay_->GetBounds());
  login_action_ = std::move(action);
  login_overlay_->SetVisible(true);
  // Views assigns defaults when an overlay attaches to the native widget.
  LayoutBubble(login_frame_, login_panel_, login_overlay_->GetBounds());
  for (const auto& button : labels) {
    button->SetBackgroundColor(shell_style::popup);
    for (int state = 0; state < 4; ++state)
      button->SetTextColor(static_cast<cef_button_state_t>(state),
                           button == origin || (field && button == heading) ? shell_style::muted
                                                                           : shell_style::ink);
  }
  const auto key_icon = Image(field ? 26 : 25, 22, scale_, 803, false, 0, false);
  if (field) {
    for (const auto& button : login_rows_)
      button->SetImage(CEF_BUTTON_STATE_NORMAL, key_icon);
  } else {
    heading->SetImage(CEF_BUTTON_STATE_DISABLED, key_icon);
    divider->SetBackgroundColor(shell_style::popup_border);
  }
  for (std::size_t i = 0; i < login_rows_.size(); ++i)
    PaintLoginAction(i);
  return true;
}
void NativeChrome::PaintLoginAction(std::size_t index) {
  const auto& button = login_rows_[index];
  const bool highlighted = static_cast<int>(index) == login_selection_ ||
                           button->GetState() == CEF_BUTTON_STATE_HOVERED ||
                           button->GetState() == CEF_BUTTON_STATE_PRESSED;
  if (login_offer_ && index == 0) {
    button->SetBackgroundColor(0);
    button->GetParentView()->SetBackgroundColor(highlighted ? shell_style::selection : shell_style::focus);
    login_primary_art_->SetBackgroundColor(0);
    login_primary_art_->SetInsets(CefInsets());
    login_primary_art_->SetImage(CEF_BUTTON_STATE_NORMAL, login_primary_image_);
    for (int state = 0; state < 4; ++state)
      button->SetTextColor(static_cast<cef_button_state_t>(state),
          highlighted ? shell_style::selection_text
                      : shell_style::dark_mode ? shell_style::popup : shell_style::content);
    return;
  }
  button->SetBackgroundColor(highlighted ? shell_style::popup_hover : shell_style::popup);
  button->SetEnabledTextColors(login_offer_ && index == 2 ? shell_style::muted : shell_style::ink);
}
void NativeChrome::HideLoginPanel() {
  login_action_ = {};
  if (login_overlay_ && login_overlay_->IsValid())
    login_overlay_->Destroy();
  login_overlay_ = nullptr;
  login_panel_ = nullptr;
  login_frame_ = {};
  login_primary_image_ = nullptr;
  login_primary_art_ = nullptr;
  login_rows_.clear();
  login_selection_ = -1;
  login_pressed_ = -1;
}
bool NativeChrome::LoginPanelKey(int key) {
  if (login_rows_.empty())
    return false;
  if (key == VK_DOWN || key == VK_UP) {
    const int previous = login_selection_;
    const auto count = static_cast<int>(login_rows_.size());
    login_selection_ = login_selection_ < 0 ? (key == VK_UP ? count - 1 : 0)
                                           : (login_selection_ + (key == VK_UP ? -1 : 1) + count) % count;
    if (previous >= 0)
      PaintLoginAction(previous);
    PaintLoginAction(login_selection_);
    return true;
  }
  if (key == VK_RETURN && login_selection_ >= 0) {
    OnButtonPressed(login_rows_[login_selection_]);
    return true;
  }
  const bool escape = key == VK_ESCAPE;
  HideLoginPanel();
  if (escape)
    diagnostic_("login_panel_dismissed");
  return escape;
}
void NativeChrome::EnableSplit(SplitAction create,
                               SplitResize resize,
                               std::function<std::optional<browser::SplitGroup>()> current,
                               std::function<bool(browser::TabId, browser::TabId)> valid) {
  split_create_ = std::move(create);
  split_resize_ = std::move(resize);
  split_current_ = std::move(current);
  split_valid_ = std::move(valid);
  divider_ = CefLabelButton::CreateLabelButton(this, "");
  divider_->SetID(8300);
  divider_->SetInsets(CefInsets());
  divider_->SetAccessibleName("분할 영역 크기 조절 · 왼쪽/오른쪽 화살표 · Enter로 같은 너비");
  divider_->SetTooltipText("드래그로 크기 조절 · 두 번 클릭하면 같은 너비");
  divider_->SetBackgroundColor(kFrame);
  divider_->SetFocusable(true);
  divider_host_ = CefPanel::CreatePanel(this);
  divider_host_->SetID(8305);
  divider_host_->SetBackgroundColor(shell_style::split_background);
  CefBoxLayoutSettings handle_layout;
  handle_layout.horizontal = false;
  handle_layout.main_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  handle_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  divider_host_->SetToBoxLayout(handle_layout);
  divider_host_->SetVisible(false);
  divider_host_->AddChildView(divider_);
  contents_->AddChildView(divider_host_);
}
void NativeChrome::PaintDivider() {
  if (!divider_ || !divider_->IsValid())
    return;
  divider_host_->Layout();
  const auto size = divider_->GetSize();
  if (size.width < 1 || size.height < 1)
    return;
  const auto image = Image(size.width, size.height, scale_, 8300,
                           divider_hover_ || split_drag_ || divider_->HasFocus(), 0, false);
  for (int state = 0; state < 4; ++state)
    divider_->SetImage(static_cast<cef_button_state_t>(state), image);
  divider_->SetBackgroundColor(shell_style::split_background);
}
void NativeChrome::LayoutPaneDecoration(int index,
                                        const browser::SplitGroup& group,
                                        const CefRect& pane,
                                        bool highlighted) {
  auto& decoration = pane_decorations_[index];
  decoration.tab = index == 0 ? group.first_tab : group.second_tab;
  if (!tabs_.count(decoration.tab) || pane.width < 16 || pane.height < 16)
    return;
  auto& tab = tabs_.at(decoration.tab);
  const bool active = decoration.tab == group.active_tab;
  const auto foreground = ThemeColor(window_, CEF_ColorMultiContentsViewMiniToolbarForeground,
                                     shell_style::split_mini_foreground);
  const auto outline = ThemeColor(window_,
                                  highlighted ? CEF_ColorMultiContentsViewHighlightContentOutline
                                  : active    ? CEF_ColorMultiContentsViewActiveContentOutline
                                              : CEF_ColorMultiContentsViewInactiveContentOutline,
                                  highlighted ? shell_style::split_highlight
                                  : active    ? shell_style::split_outline_active
                                              : shell_style::split_outline_inactive);
  if (!decoration.overlay) {
    for (int edge = 0; edge < 4; ++edge) {
      auto view = CefLabelButton::CreateLabelButton(this, "");
      view->SetID(8400 + index * 4 + edge);
      view->SetInsets(CefInsets());
      view->SetEnabled(false);
      view->SetFocusable(false);
      view->SetBounds(CefRect(0, 0, 1, 1));
      decoration.edges[edge] = view;
      decoration.outline[edge] = window_->AddOverlayView(view, CEF_DOCKING_MODE_CUSTOM, false);
    }
    decoration.toolbar = CefPanel::CreatePanel(this);
    decoration.toolbar->SetID(8340 + index * 10);
    decoration.toolbar->SetBackgroundColor(0);
    decoration.toolbar->SetBounds(CefRect(0, 0, 1, 1));
    decoration.toolbar->SetToFillLayout();
    decoration.row = CefPanel::CreatePanel(nullptr);
    decoration.row->SetBackgroundColor(0);
    decoration.surface = CefLabelButton::CreateLabelButton(this, "");
    decoration.surface->SetID(8339 + index * 10);
    decoration.surface->SetInsets(CefInsets());
    decoration.surface->SetEnabled(false);
    decoration.surface->SetFocusable(false);
    decoration.surface->SetBackgroundColor(0);
    decoration.domain = CefLabelButton::CreateLabelButton(this, "");
    decoration.domain->SetID(8341 + index * 10);
    decoration.domain->SetInsets(CefInsets());
    decoration.domain->SetFocusable(false);
    decoration.domain->SetFontList("Segoe UI, 13px");
    decoration.domain->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    decoration.domain->SetBackgroundColor(shell_style::split_background);
    decoration.domain->SetMinimumSize(CefSize(0, 24));
    decoration.domain->SetMaximumSize(CefSize(162, 24));
    decoration.close = CefLabelButton::CreateLabelButton(this, "");
    decoration.close->SetID(8342 + index * 10);
    decoration.close->SetInsets(CefInsets());
    decoration.close->SetAccessibleName("분할 영역 닫기");
    decoration.close->SetTooltipText("이 탭 닫기");
    decoration.close->SetFocusable(true);
    decoration.close->SetMinimumSize(CefSize(24, 24));
    decoration.close->SetMaximumSize(CefSize(24, 24));
    decoration.toolbar->AddChildView(decoration.surface);
    decoration.toolbar->AddChildView(decoration.row);
    decoration.row->AddChildView(decoration.domain);
    decoration.row->AddChildView(decoration.close);
    decoration.overlay = window_->AddOverlayView(decoration.toolbar, CEF_DOCKING_MODE_CUSTOM, true);
  }
  constexpr int inset = browser::split_container_inset;
  const CefRect edges[4] = {
      CefRect(pane.x, pane.y, pane.width, inset),
      CefRect(pane.x, pane.y + pane.height - inset, pane.width, inset),
      CefRect(pane.x, pane.y + inset, inset, pane.height - 2 * inset),
      CefRect(pane.x + pane.width - inset, pane.y + inset, inset, pane.height - 2 * inset)};
  CefURLParts parts;
  std::string domain = "Page";
  if (CefParseURL(tab.url, parts)) {
    domain = CefString(&parts.host).ToString();
    if (domain.empty())
      domain = CefString(&parts.scheme).ToString() == "file" ? "File" : "Page";
    const auto port = CefString(&parts.port).ToString();
    if (!port.empty() && port != "80" && port != "443")
      domain += ":" + port;
  }
  const auto key =
      std::to_string(pane.width) + "/" + std::to_string(pane.height) + "/" +
      std::to_string(scale_) + "/" + std::to_string(active) + std::to_string(highlighted) + "/" +
      std::to_string(decoration.close->GetState()) + std::to_string(decoration.close->HasFocus()) +
      "/" + domain + "/" + tab.favicon_url + "/" + std::to_string(foreground) + "/" +
      std::to_string(outline);
  const bool dirty = key != decoration.key;
  decoration.key = key;
  for (int edge = 0; edge < 4; ++edge) {
    if (decoration.outline[edge]->GetBounds() != edges[edge])
      decoration.outline[edge]->SetBounds(edges[edge]);
    if (dirty) {
      const auto image =
          Image(edges[edge].width, edges[edge].height, scale_, 8400 + edge, active,
                highlighted ? 1.0f : 0.0f, false, {}, pane.width, true, false, nullptr, false,
                pane.height, false, false, false, false, false, false, false, -1, 0, outline);
      for (int state = 0; state < 4; ++state)
        decoration.edges[edge]->SetImage(static_cast<cef_button_state_t>(state), image);
      decoration.edges[edge]->SetBackgroundColor(shell_style::split_background);
    }
    if (!decoration.outline[edge]->IsVisible())
      decoration.outline[edge]->SetVisible(true);
  }
  decoration.domain->SetVisible(!active);
  decoration.domain->SetText(domain);
  decoration.domain->SetAccessibleName("분할 영역으로 이동 · " + domain);
  decoration.domain->SetTooltipText(tab.url);
  decoration.close->SetEnabled(tab.close->IsEnabled());
  if (dirty) {
    const auto icon =
        Image(16, 16, scale_, 8351, false, 0, false, {}, 0, true, false, tab.favicon, false, 0,
              false, false, false, false, false, false, false, -1, 0, foreground);
    for (int state = 0; state < 4; ++state)
      decoration.domain->SetImage(static_cast<cef_button_state_t>(state), icon);
  }
  const int domain_width = active ? 0
                                  : std::min({162, std::max(0, pane.width - 49),
                                              decoration.domain->GetPreferredSize().width});
  const int toolbar_width = active ? 37 : std::min(pane.width - 8, 16 + domain_width + 6 + 24 + 1);
  const int toolbar_height = std::min(37, pane.height - 8);
  const CefRect toolbar(pane.x + pane.width - toolbar_width, pane.y + pane.height - toolbar_height,
                        toolbar_width, toolbar_height);
  if (decoration.overlay->GetBounds() != toolbar)
    decoration.overlay->SetBounds(toolbar);
  if (dirty) {
    CefBoxLayoutSettings row;
    row.horizontal = true;
    row.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
    row.inside_border_insets = CefInsets(12, active ? 12 : 16, 1, 1);
    row.between_child_spacing = 6;
    decoration.row->SetToBoxLayout(row)->SetFlexForView(decoration.domain, 1);
  }
  decoration.toolbar->Layout();
  decoration.row->Layout();
  if (dirty) {
    const auto surface =
        Image(toolbar_width, toolbar_height, scale_, 8350, active, 0, false, {},
              active ? 0 : decoration.domain->GetSize().width, true, false, nullptr, false, 0,
              false, false, false, false, false, false, false, -1, 0, outline);
    for (int state = 0; state < 4; ++state) {
      const auto button_state = static_cast<cef_button_state_t>(state);
      decoration.surface->SetImage(button_state, surface);
      decoration.domain->SetTextColor(button_state, foreground);
      decoration.close->SetImage(
          button_state,
          Image(
              24, 24, scale_, 8352, active,
              state == CEF_BUTTON_STATE_HOVERED || state == CEF_BUTTON_STATE_PRESSED ? 1.0f : 0.0f,
              false, {}, 0, true, false, nullptr, false, 0, false, false, false, false, false,
              false, false, -1, 0, foreground));
    }
  }
  if (decoration.overlay->IsVisible() != !highlighted)
    decoration.overlay->SetVisible(!highlighted);
}
void NativeChrome::LayoutSplitFocus() {
  LayoutSplitPreview();
  if (!split_current_ || laying_split_ || !window_ || !window_->IsValid())
    return;
  laying_split_ = true;
  const auto group = split_current_();
  if (split_drag_ && (!group || group->id != split_drag_ || !divider_->IsEnabled()))
    CancelSplitDrag(false);
  const auto active = tabs_.find(active_tab_);
  const bool newtab = active != tabs_.end() && active->second.url == browser::newtab_url;
  contents_->SetBackgroundColor(group ? shell_style::split_background
                                     : newtab ? shell_style::frame : shell_style::surface);
  if (group) {
    const auto content = contents_->GetBoundsInScreen();
    const auto client = window_->GetClientAreaBoundsInScreen();
    const auto layout = browser::split_pane_layout(content.width, content.height, group->ratio);
    for (int i = 0; i < 2; ++i) {
      const auto& pane = layout.containers[i];
      const auto tab = i == 0 ? group->first_tab : group->second_tab;
      const bool highlighted = tab == group->active_tab && suggestions_ &&
                               suggestions_->IsValid() && suggestions_->IsVisible();
      LayoutPaneDecoration(i, *group,
                           CefRect(content.x - client.x + pane.x, content.y - client.y + pane.y,
                                   pane.width, pane.height),
                           highlighted);
    }
    PaintDivider();
  } else {
    for (auto& pane : pane_decorations_) {
      for (auto overlay : pane.outline)
        if (overlay && overlay->IsValid() && overlay->IsVisible())
          overlay->SetVisible(false);
      if (pane.overlay && pane.overlay->IsValid() && pane.overlay->IsVisible())
        pane.overlay->SetVisible(false);
    }
  }
  laying_split_ = false;
}

bool NativeChrome::SplitDropValid() const {
  if (!drag_tab_ || !drag_target_tab_ || drag_tab_ == drag_target_tab_ ||
      active_tab_ != drag_target_tab_ || !tabs_.count(drag_tab_) ||
      !tabs_.count(drag_target_tab_) || !split_valid_ || !window_ || !window_->IsActive() ||
      !window_->IsEnabled() || window_->IsFullscreen() || menu_open_ || split_drag_ ||
      GetCapture() != caption_hwnd_)
    return false;
  const auto& a = tabs_.at(drag_tab_);
  const auto& b = tabs_.at(drag_target_tab_);
  return a.live && b.live && !a.split && !b.split && a.generation == drag_source_generation_ &&
         b.generation == drag_target_generation_ && split_valid_(drag_tab_, drag_target_tab_);
}

void NativeChrome::HideSplitPreview(bool immediate) {
  split_preview_dwell_ = {};
  if (!immediate && split_preview_side_ && split_preview_ && split_preview_->IsVisible() &&
      MotionEnabled()) {
    if (!split_preview_closing_) {
      split_preview_closing_ = true;
      split_preview_reveal_.retarget(0, shell_style::split_preview_duration,
                                     shell_motion::Curve::Emphasized, shell_motion::now_ms());
      if (!vertical_pending_)
        StepVerticalMotion();
    }
    return;
  }
  if (split_preview_ && split_preview_->IsValid() && split_preview_->IsVisible())
    split_preview_->SetVisible(false);
  if (split_preview_side_)
    diagnostic_("split_preview_hidden");
  split_preview_side_ = 0;
  split_preview_closing_ = false;
  split_preview_reveal_.finish(1);
}

void NativeChrome::LayoutSplitPreview() {
  if (!split_preview_side_ || !split_preview_ || !split_preview_->IsValid())
    return;
  if (!SplitDropValid()) {
    HideSplitPreview();
    return;
  }
  const auto content = contents_->GetBoundsInScreen();
  const auto client = window_->GetClientAreaBoundsInScreen();
  constexpr int padding = shell_style::split_preview_padding;
  const int full_width = std::min(content.width, std::clamp(content.width / 5, 120, 360));
  const double reveal = split_preview_reveal_.at(shell_motion::now_ms());
  if (split_preview_closing_ && reveal <= 0) {
    HideSplitPreview();
    return;
  }
  const int width = std::max(2 * padding + 1, static_cast<int>(std::lround(full_width * reveal)));
  const int height = content.height;
  if (height <= 2 * padding || width > content.width) {
    HideSplitPreview();
    return;
  }
  const CefSize size(width - 2 * padding, height - 2 * padding);
  const int label_width = split_preview_label_->GetPreferredSize().width;
  const bool show_label = size.width - 20 >= label_width;
  if (split_preview_size_ != size) {
    split_preview_size_ = size;
    const auto surface = Image(size.width, size.height, scale_, 8301, false, 0, false, {},
                               show_label ? label_width : 0);
    const auto icon = Image(24, 24, scale_, 8302, false, 0, false);
    for (int state = 0; state < 4; ++state) {
      const auto button_state = static_cast<cef_button_state_t>(state);
      split_preview_view_->SetImage(button_state, surface);
      split_preview_icon_->SetImage(button_state, icon);
      split_preview_label_->SetTextColor(button_state, shell_style::split_primary);
    }
  }
  const CefRect bounds(content.x - client.x + (split_preview_side_ < 0 ? 0 : content.width - width),
                       content.y - client.y, width, height);
  if (split_preview_->GetBounds() != bounds)
    split_preview_->SetBounds(bounds);
  split_preview_icon_->SetVisible(width >= 60);
  split_preview_label_->SetVisible(show_label);
  split_preview_panel_->SetBackgroundColor(0);
  split_preview_view_->SetBackgroundColor(0);
  split_preview_icon_->SetBackgroundColor(0);
  split_preview_label_->SetBackgroundColor(shell_style::split_preview_surface);
  split_preview_panel_->Layout();
  split_preview_group_->Layout();
}
void NativeChrome::UpdateSplitPreview(POINT point, bool schedule) {
  split_preview_pointer_ = point;
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  if (vertical_ && vertical_preview_ && !vertical_pinned_) {
    const auto b = vertical_panel_->GetBoundsInScreen();
    const auto from =
        CefDisplay::ConvertScreenPointFromPixels(CefPoint(drag_start_.x, drag_start_.y));
    const bool leaving_rail =
        from.x < b.x + shell_style::vertical_rail && p.x >= b.x + shell_style::vertical_rail + 8;
    if (leaving_rail || p.x < b.x || p.x >= b.x + b.width || p.y < b.y || p.y >= b.y + b.height) {
      // A hover Widget must not cover the content's left drop zone during capture.
      vertical_preview_ = false;
      vertical_hover_suppressed_ = true;
      panel_width_.finish(shell_style::vertical_rail);
      LayoutVertical();
    }
  }
  const auto content = contents_->GetBoundsInScreen();
  const auto panel = vertical_panel_->GetBoundsInScreen();
  const bool covered = vertical_ && vertical_preview_ && p.x >= panel.x &&
                       p.x < panel.x + panel.width && p.y >= panel.y &&
                       p.y < panel.y + panel.height;
  bool os_target = false;
  if (window_->IsMaximized()) {
    const auto display = CefDisplay::GetDisplayNearestPoint(p, false);
    if (display) {
      const auto work = display->GetWorkArea();
      const int edge = std::max(32, work.width * 14 / 1000);
      os_target = p.x - work.x < edge || p.x - work.x > work.width - edge;
    }
  }
  const int side = dragging_ && SplitDropValid() && !BubbleHit(point) && !covered && !os_target
                       ? browser::split_drop_side(content.width, content.height, p.x - content.x,
                                                  p.y - content.y)
                       : 0;
  if (!side) {
    HideSplitPreview(false);
    return;
  }
  if (split_preview_closing_)
    HideSplitPreview();
  if (side == split_preview_side_)
    return;
  if (!split_preview_side_ &&
      !split_preview_dwell_.update(side, p.x, p.y, shell_motion::now_ms())) {
    if (schedule && !vertical_pending_)
      StepVerticalMotion();
    return;
  }
  split_preview_dwell_ = {};
  if (!split_preview_) {
    split_preview_panel_ = CefPanel::CreatePanel(this);
    split_preview_panel_->SetID(8304);
    split_preview_panel_->SetBounds(CefRect(0, 0, 1, 1));
    split_preview_panel_->SetBackgroundColor(0);
    split_preview_panel_->SetInsets(CefInsets(8, 8, 8, 8));
    split_preview_panel_->SetToFillLayout();
    split_preview_group_ = CefPanel::CreatePanel(nullptr);
    split_preview_group_->SetBackgroundColor(0);
    CefBoxLayoutSettings group_layout;
    group_layout.horizontal = false;
    group_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
    group_layout.inside_border_insets = CefInsets(24, 10, 0, 10);
    split_preview_group_->SetToBoxLayout(group_layout);
    split_preview_view_ = CefLabelButton::CreateLabelButton(this, "");
    split_preview_icon_ = CefLabelButton::CreateLabelButton(this, "");
    split_preview_label_ = CefLabelButton::CreateLabelButton(this, "분할 보기 만들기");
    int id = 8301;
    for (auto view : {split_preview_view_, split_preview_icon_, split_preview_label_}) {
      if (!view) {
        diagnostic_("split_preview_create_failed");
        CancelTabDrag();
        return;
      }
      view->SetID(id++);
      view->SetInsets(CefInsets());
      view->SetEnabled(false);
      view->SetFocusable(false);
      view->SetBackgroundColor(0);
    }
    split_preview_icon_->SetMinimumSize(CefSize(24, 24));
    split_preview_icon_->SetMaximumSize(CefSize(24, 24));
    split_preview_label_->SetMinimumSize(CefSize(1, 20));
    split_preview_label_->SetMaximumSize(CefSize(0, 20));
    split_preview_panel_->AddChildView(split_preview_view_);
    split_preview_panel_->AddChildView(split_preview_group_);
    split_preview_group_->AddChildView(split_preview_icon_);
    split_preview_group_->AddChildView(split_preview_label_);
    split_preview_label_->SetFontList("Segoe UI, 13px");
    split_preview_label_->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    split_preview_ = window_->AddOverlayView(split_preview_panel_, CEF_DOCKING_MODE_CUSTOM, false);
    if (!split_preview_ || !split_preview_->IsValid()) {
      diagnostic_("split_preview_create_failed");
      CancelTabDrag();
      return;
    }
  }
  split_preview_side_ = side;
  split_preview_size_ = {};
  split_preview_reveal_.finish(0);
  split_preview_reveal_.retarget(1, MotionEnabled() ? shell_style::split_preview_duration : 0,
                                 shell_motion::Curve::Emphasized, shell_motion::now_ms());
  LayoutSplitPreview();
  if (split_preview_side_ != side)
    return;
  split_preview_->SetVisible(true);
  if (!SplitDropValid()) {
    CancelTabDrag();
    diagnostic_("split_preview_cancelled_capture");
    return;
  }
  diagnostic_(side < 0 ? "split_preview_left" : "split_preview_right");
  if (schedule && !vertical_pending_)
    StepVerticalMotion();
}
bool NativeChrome::CancelSplitDrag(bool restore) {
  if (!split_drag_)
    return false;
  const auto id = split_drag_;
  split_drag_ = {};
  if (window_)
    window_->RemoveAccelerator(4601);
  if (GetCapture() == caption_hwnd_)
    ReleaseCapture();
  if (restore && split_resize_)
    split_resize_(id, split_drag_ratio_, true);
  diagnostic_("split_drag_ended");
  return true;
}
bool NativeChrome::SplitPointer(UINT message, POINT point) {
  if (!ready_ || !divider_ || !window_ || !window_->IsEnabled() || menu_open_)
    return false;
  const auto group = split_current_();
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  const auto b = divider_host_->GetBoundsInScreen();
  const bool hit = group && divider_->IsDrawn() && divider_->IsEnabled() && !BubbleHit(point) &&
                   p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height;
  if (message == WM_MOUSEMOVE) {
    divider_hover_ = hit;
    PaintDivider();
  }
  if (message == WM_LBUTTONDBLCLK && hit) {
    CancelSplitDrag(false);
    split_resize_(group->id, 0.5, true);
    return true;
  }
  if (message == WM_LBUTTONDOWN && hit && !drag_tab_) {
    split_drag_ = group->id;
    split_drag_ratio_ = group->ratio;
    divider_->RequestFocus();
    window_->SetAccelerator(4601, VK_ESCAPE, false, false, false, true);
    SetCapture(caption_hwnd_);
    if (GetCapture() != caption_hwnd_) {
      CancelSplitDrag(false);
      diagnostic_("split_drag_capture_failed");
    } else
      diagnostic_("split_drag_started");
    return true;
  }
  if (message == WM_MOUSEMOVE && (hit || split_drag_))
    SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
  if (split_drag_ && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
    if (!group || group->id != split_drag_ || !divider_->IsEnabled()) {
      CancelSplitDrag(false);
      return true;
    }
    const auto content = contents_->GetBoundsInScreen();
    const auto id = split_drag_;
    const double ratio = browser::split_pane_ratio(content.width, p.x - content.x);
    const bool commit = message == WM_LBUTTONUP;
    if (commit)
      CancelSplitDrag(false);
    split_resize_(id, ratio, commit);
    return true;
  }
  return hit && message == WM_MOUSEMOVE;
}
void NativeChrome::TabMenu(browser::TabId tab, POINT point) {
  if (!tabs_.count(tab) || !tabs_.at(tab).panel->IsEnabled())
    return;
  CancelSplitMenu();
  std::vector<browser::TabId> partners;
  if (split_create_ && !tabs_.at(tab).split && tabs_.at(tab).live)
    for (const auto id : order_)
      if (id != tab && !tabs_.at(id).split && tabs_.at(id).live)
        partners.push_back(id);
  CefRefPtr<NativeChrome> self = this;
  const auto generation = tabs_.at(tab).generation;
  auto delegate = new NativeMenuDelegate(
      [self, tab, generation, partners](int command) {
        CefPostTask(
            TID_UI,
            base::BindOnce(
                [](CefRefPtr<NativeChrome> self, browser::TabId tab, std::int64_t generation,
                   std::vector<browser::TabId> partners, int command) {
                  if (!self->ready_ || !self->tabs_.count(tab) ||
                      self->tabs_.at(tab).generation != generation ||
                      !self->tabs_.at(tab).panel->IsEnabled() || !self->tab_action_)
                    return;
                  if (command == 11) {
                    if (self->action_)
                      self->action_(203);
                  } else if (command >= 101 && command < 101 + static_cast<int>(partners.size())) {
                    const auto partner = partners[command - 101];
                    if (self->split_create_ && self->split_valid_ &&
                        self->split_valid_(tab, partner))
                      self->split_create_(tab, partner, {});
                  } else {
                    self->tab_action_(tab, command == 1    ? TabIntent::Reload
                                           : command == 2  ? TabIntent::MoveLeft
                                           : command == 3  ? TabIntent::MoveRight
                                           : command == 4  ? TabIntent::ToggleMuted
                                           : command == 6  ? TabIntent::RemoveSplit
                                           : command == 7  ? TabIntent::SwapSplit
                                           : command == 9  ? TabIntent::MoveWindow
                                           : command == 10 ? TabIntent::DetachWindow
                                           : command == 12 ? TabIntent::Duplicate
                                                           : TabIntent::Close);
                  }
                },
                self, tab, generation, partners, command));
      },
      [self](CefRefPtr<CefMenuModel> model) {
        self->MenuClosed(model);
        POINT pointer;
        if (self->ready_ && GetCursorPos(&pointer))
          self->HoverVertical(pointer);
      });
  auto menu = CefMenuModel::CreateMenuModel(delegate);
  menu->AddItem(1, "새로고침");
  menu->AddItem(12, "같은 페이지를 새 탭에서 열기");
  menu->AddItem(2, vertical_ ? "탭 위로 이동" : "탭 왼쪽으로 이동");
  menu->AddItem(3, vertical_ ? "탭 아래로 이동" : "탭 오른쪽으로 이동");
  menu->AddItem(4, "탭 음소거 켜기/끄기");
  menu->AddItem(9, "다음 창으로 이동");
  menu->AddItem(10, "새 창으로 이동");
  if (split_create_ && tabs_.at(tab).split) {
    menu->AddItem(6, "분할 보기 해제");
    menu->AddItem(7, "좌우 위치 바꾸기");
  } else if (split_create_ && tabs_.at(tab).live) {
    auto choices = menu->AddSubMenu(8, "다른 탭과 분할 보기");
    for (std::size_t i = 0; i < partners.size(); ++i) {
      std::wstring title;
      for (const auto c : tabs_.at(partners[i]).title.substr(0, 80))
        if (c >= 32) {
          title += c;
          if (c == L'&')
            title += L'&';
        }
      choices->AddItem(101 + static_cast<int>(i), CefString(title));
    }
    menu->SetEnabled(8, !partners.empty());
    StyleMenu(choices);
  }
  menu->AddSeparator();
  menu->AddItem(11, vertical_ ? "가로 탭 사용" : "세로 탭 사용");
  menu->AddItem(5, "탭 닫기\tCtrl+W");
  StyleMenu(menu);
  menu_open_ = true;
  active_menu_model_ = menu;
  menu_window_ =
      ShowShellMenu(window_, MotionEnabled(), menu, delegate,
                    CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y)));
}
void NativeChrome::OnButtonStateChanged(CefRefPtr<CefButton> button) {
  if (!ready_)
    return;
  const int id = button->GetID();
  if (id == kAgentControl) {
    PaintAgentControl();
    return;
  }
  if (id >= kBookmarkFirst && static_cast<std::size_t>(id - kBookmarkFirst) < bookmark_buttons_.size()) {
    const auto& item = bookmark_buttons_[static_cast<std::size_t>(id - kBookmarkFirst)];
    const auto state = button->GetState();
    const bool pressed = state == CEF_BUTTON_STATE_PRESSED;
    const bool hovered = state == CEF_BUTTON_STATE_HOVERED;
    item.slot->SetBackgroundColor(pressed ? kHover : hovered ? shell_style::tab_hover : kToolbar);
    item.art->SetVisible(pressed || hovered);
    return;
  }
  if (const auto art = bookmark_action_art_.find(id); art != bookmark_action_art_.end()) {
    const auto state = button->GetState();
    const auto fill = id == kBookmarkDone ? shell_style::selection : shell_style::popup_hover;
    const auto ink = id == kBookmarkDone ? shell_style::selection_text : shell_style::ink;
    const float tint = state == CEF_BUTTON_STATE_PRESSED ? .14f
                       : state == CEF_BUTTON_STATE_HOVERED ? .084f : 0;
    button->GetParentView()->SetBackgroundColor(Blend(fill, ink, tint));
    return;
  }
  if (id == 704) {
    PaintControl(id);
    return;
  }
  if (id == kBookmarkOverflow) {
    const auto state = button->GetState();
    button->SetBackgroundColor(state == CEF_BUTTON_STATE_PRESSED ? shell_style::popup_pressed
                                    : state == CEF_BUTTON_STATE_HOVERED ? shell_style::popup_hover
                                                                        : 0);
    return;
  }
  const int login_index = button->GetID() - 9500;
  if (login_index >= 0 && static_cast<std::size_t>(login_index) < login_rows_.size()) {
    PaintLoginAction(login_index);
    return;
  }
  if (button->GetID() == 8342 || button->GetID() == 8352) {
    LayoutSplitFocus();
    return;
  }
  if (vertical_ &&
      (actions_.count(button->GetID()) || button->GetID() == 201 || button->GetID() == 204)) {
    POINT point;
    if (GetCursorPos(&point))
      HoverVertical(point);
  }
  if ((button->GetID() >= 5000 && button->GetID() < 5008) ||
      (button->GetID() >= 5010 && button->GetID() < 5018)) {
    const auto index = static_cast<std::size_t>(button->GetID() % 10);
    if (index < suggestion_rows_.size()) {
      auto& row = suggestion_rows_[index];
      row.hovered = false;
      for (auto part : {row.icon, row.title, row.separator, row.description, row.remove})
        row.hovered |= part->IsVisible() && (part->GetState() == CEF_BUTTON_STATE_HOVERED ||
                                             part->GetState() == CEF_BUTTON_STATE_PRESSED);
      PaintSuggestion(index);
    }
    return;
  }
  if (!actions_.count(button->GetID()))
    return;
  const auto tab_id = actions_.at(button->GetID()).first;
  if (!tabs_.count(tab_id))
    return;
  if (vertical_) {
    RefreshTabHover();
    return;
  }
  auto& tab = tabs_.at(tab_id);
  const auto hovered = [](cef_button_state_t state) {
    return state == CEF_BUTTON_STATE_HOVERED || state == CEF_BUTTON_STATE_PRESSED;
  };
  tab.hover = hovered(tab.select->GetState()) || hovered(tab.close->GetState());
  Paint(tab);
  if (tab.split_peer && tabs_.count(tab.split_peer)) {
    auto& peer = tabs_.at(tab.split_peer);
    peer.hover = tab.hover || hovered(peer.select->GetState()) || hovered(peer.close->GetState());
    Paint(peer);
  }
}
void NativeChrome::Theme() {
  if (!window_)
    return;
  const unsigned native = window_->GetThemeColor(CEF_ColorPrimaryBackground);
  const bool dark = private_mode_ || theme_override_.value_or(
      native != 0xffff0000 &&
      299 * ((native >> 16) & 255) + 587 * ((native >> 8) & 255) + 114 * (native & 255) < 128000);
  shell_style::SetDarkMode(dark);
  if (painted_dark_ != dark) {
    painted_dark_ = dark;
    control_key_.clear();
    location_painted_size_ = {};
    for (auto& [id, tab] : tabs_)
      tab.resource_key.clear();
    find_frame_.painted_size = download_frame_.painted_size = suggestion_frame_.painted_size = {};
    HideLoginPanel();
  }
  window_->SetThemeColor(CEF_ColorTextfieldBackground, kOmnibox);
  // shortcut: CEF154's hover override includes Find; use a per-view switch when publicly available.
  window_->SetThemeColor(CEF_ColorTextfieldHover, 0);
  window_->SetThemeColor(CEF_ColorTextfieldForeground, shell_style::ink);
  window_->SetThemeColor(CEF_ColorTextfieldSelectionForeground, shell_style::selection_text);
  window_->SetThemeColor(CEF_ColorTextfieldSelectionBackground, shell_style::selection);
  window_->SetThemeColor(CEF_ColorTextfieldForegroundPlaceholder, shell_style::muted);
  window_->SetThemeColor(CEF_ColorFocusableBorderFocused, shell_style::focus);
  // Preserve native light/dark policy; override only Shell roles, not page color scheme.
  for (const auto& [role, color] : std::vector<std::pair<int, unsigned>>{
           {CEF_ColorToolbar, shell_style::surface},
           {CEF_ColorNewTabPageBackground, shell_style::frame},
           {CEF_ColorMenuBackground, shell_style::popup},
           {CEF_ColorMenuBorder, shell_style::popup_border},
           {CEF_ColorMenuSeparator, shell_style::separator},
           {CEF_ColorMenuItemForeground, shell_style::ink},
           {CEF_ColorMenuItemForegroundDisabled, shell_style::disabled},
           {CEF_ColorMenuItemForegroundSecondary, shell_style::muted},
           {CEF_ColorMenuItemForegroundSelected, shell_style::ink},
           {CEF_ColorMenuItemBackgroundSelected, shell_style::popup_hover},
           {CEF_ColorMenuIcon, shell_style::muted},
           {CEF_ColorMenuIconDisabled, shell_style::disabled},
           {CEF_ColorToolbarActionItemEngaged, shell_style::split_primary},
           {CEF_ColorToolbarButtonIcon, shell_style::ink},
           {CEF_ColorToolbarButtonIconDisabled, shell_style::disabled},
           {CEF_ColorSysStateHoverOnSubtle, dark ? 0x1afdfcfb : 0x14000000},
           {CEF_ColorSysStateRippleNeutralOnSubtle, dark ? 0x29fdfcfb : 0x1f000000},
           {CEF_ColorMultiContentsViewActiveContentOutline, shell_style::split_outline_active},
           {CEF_ColorMultiContentsViewInactiveContentOutline, shell_style::split_outline_inactive},
           {CEF_ColorMultiContentsViewHighlightContentOutline, shell_style::split_highlight},
           {CEF_ColorMultiContentsViewMiniToolbarForeground, shell_style::split_mini_foreground}})
    window_->SetThemeColor(role, color);
}
void NativeChrome::ApplySettings(std::optional<bool> dark,
                                 bool reduce_motion,
                                 bool pin_rail,
                                 bool pin_split) {
  const bool color_changed = theme_override_ != dark;
  theme_override_ = dark;
  prefer_reduced_motion_ = reduce_motion;
  RefreshMotionPreference();
  if (color_changed) {
    HideBookmarkEditor();
    Theme();
    window_->ThemeChanged();
  }
  if (vertical_pinned_ != pin_rail) {
    vertical_pinned_ = pin_rail;
    vertical_preview_ = false;
    StartPanelMotion(true);
  }
  if (split_button_pinned_ != pin_split) {
    split_button_pinned_ = pin_split;
    UpdateSplitToolbar(split_toolbar_pending_);
  }
  Layout();
}
void NativeChrome::OnThemeChanged(CefRefPtr<CefView> view) {
  const int id = view->GetID();
  const bool tab_panel =
      std::any_of(
          tabs_.begin(), tabs_.end(),
          [&](const auto& item) { return item.second.panel && item.second.panel->IsSame(view); }) ||
      std::any_of(retired_tabs_.begin(), retired_tabs_.end(),
                  [&](const auto& tab) { return tab.panel && tab.panel->IsSame(view); });
  view->SetBackgroundColor(
      id == 8340 || id == 8350 || id == 8304 || id == 18 || id == 180 || id == 802 ? 0
      : id == 8341 || id == 8351      ? shell_style::split_background
      : view.get() == notice_.get()   ? 0
      : view.get() == contents_.get() ? shell_style::surface
      : id == 25                      ? shell_style::separator
      : id == 16 || id == 27 || id == 32 || (id >= 6200 && id < 6220) || id >= 70000
          ? shell_style::popup
      : id >= 65000 && id < 70000   ? shell_style::progress
      : (id >= 64000 && id < 65000) ? shell_style::field
      : view->AsButton()            ? 0
      : id == 11 || id == 14 || (id >= 19 && id <= 24) || id == 26 || tab_panel ? kFrame
                                                                                : kToolbar);
  if (controls_.count(id) || actions_.count(id))
    view->SetInsets(CefInsets());
  if (id == 18 || id == 180 || id == 802)
    location_painted_size_ = {};
  if (actions_.count(id))
    tabs_.at(actions_.at(id).first).resource_key.clear();
  control_key_.clear();
}
void NativeChrome::OnFocus(CefRefPtr<CefView> view) {
  if (!ready_)
    return;
  RefreshOmnibox();
  const auto id = view->GetID();
  if (id == 8300 || id == 8342 || id == 8352) {
    PaintDivider();
    LayoutSplitFocus();
    return;
  }
  if (actions_.count(id)) {
    auto& tab = tabs_.at(actions_.at(id).first);
    if (view->HasFocus())
      diagnostic_(tab.id == active_tab_ ? "shell_active_tab_focused" : "shell_inactive_tab_focused");
    tab.resource_key.clear();
    Paint(tab);
  } else if (controls_.count(id))
    PaintControl(id);
}
void NativeChrome::RestorePointerFocus() {
  const auto button = pointer_button_;
  pointer_button_ = nullptr;
  if (button && button->IsValid() && button->GetParentView())
    button->SetFocusable(true);
}
void NativeChrome::ClearKeyboardFocus() {
  if (!keyboard_focus_)
    return;
  keyboard_focus_ = false;
  for (auto& [id, tab] : tabs_)
    Paint(tab);
  for (const auto& [id, button] : controls_)
    PaintControl(id);
}
void NativeChrome::ClearTabContextFocus() {
  ClearKeyboardFocus();
  const auto focused = window_->GetFocusedView();
  if (focused && focused->AsButton()) {
    // Views stores the focused button when an owned popup activates.
    window_->SetFocusable(true);
    window_->RequestFocus();
  }
}
void NativeChrome::SuppressPageExitFocus() {
  if (!caption_hwnd_ || !window_)
    return;
  if (!page_exit_focus_colors_) {
    page_exit_focus_colors_ = std::pair{window_->GetThemeColor(CEF_ColorFocusableBorderFocused),
                                       window_->GetThemeColor(CEF_ColorWindowBackground)};
    const auto backdrop = window_->GetThemeColor(CEF_ColorDialogBackground);
    // Views enforces contrast against the window color even for a transparent accent.
    window_->SetThemeColor(CEF_ColorFocusableBorderFocused, backdrop);
    window_->SetThemeColor(CEF_ColorWindowBackground,
                          shell_style::dark_mode ? 0xffffffff : 0xff000000);
  }
  page_exit_popup_ = nullptr;
  page_exit_focus_deadline_ = GetTickCount64() + 500;
}
void NativeChrome::RestorePageExitFocus() {
  if (!page_exit_focus_colors_)
    return;
  const auto [border, background] = *page_exit_focus_colors_;
  page_exit_focus_colors_.reset();
  page_exit_popup_ = nullptr;
  if (window_ && window_->IsValid() && !window_->IsClosed()) {
    window_->SetThemeColor(CEF_ColorFocusableBorderFocused, border);
    window_->SetThemeColor(CEF_ColorWindowBackground, background);
    window_->ThemeChanged();
  }
}
void NativeChrome::UpdatePageExitFocus() {
  if (!page_exit_focus_colors_)
    return;
  const bool modal = caption_hwnd_ && !IsWindowEnabled(caption_hwnd_);
  if (!page_exit_popup_ && modal) {
    const HWND popup = GetLastActivePopup(caption_hwnd_);
    if (popup != caption_hwnd_ && IsWindowVisible(popup) &&
        GetAncestor(popup, GA_ROOTOWNER) == caption_hwnd_)
      page_exit_popup_ = popup;
  }
  if (page_exit_popup_ ? !modal || !IsWindowVisible(page_exit_popup_)
                        : !modal && GetTickCount64() >= page_exit_focus_deadline_)
    RestorePageExitFocus();
}
void NativeChrome::SuppressPointerFocus(POINT pixels) {
  RestorePointerFocus();
  const auto point = CefDisplay::ConvertScreenPointFromPixels(CefPoint(pixels.x, pixels.y));
  const auto suppress = [&](CefRefPtr<CefButton> button) {
    if (!button || !button->IsDrawn() || !button->IsEnabled() || !button->IsFocusable())
      return false;
    const int id = button->GetID();
    if ((actions_.count(id) || (id == 201 && vertical_)) && !TabHit(button, pixels))
      return false;
    const auto b = button->GetBoundsInScreen();
    if (point.x < b.x || point.x >= b.x + b.width || point.y < b.y || point.y >= b.y + b.height)
      return false;
    // Disabling the focused button can advance focus to the next button.
    // A pointer action within Find keeps its input focused instead.
    if (id >= 701 && id <= 704 && find_visible_ && find_field_->IsEnabled() &&
        !find_field_->HasFocus())
      find_field_->RequestFocus();
    pointer_button_ = button;
    button->SetFocusable(false);
    if (!CefPostTask(TID_UI, base::BindOnce(&NativeChrome::RestorePointerFocus,
                                            CefRefPtr<NativeChrome>(this)))) {
      RestorePointerFocus();
      diagnostic_("pointer_focus_restore_schedule_failed");
    }
    return true;
  };
  if (suppress(download_close_))
    return;
  for (const auto& [id, button] : controls_)
    if (suppress(button))
      break;
}
void NativeChrome::OnBlur(CefRefPtr<CefView> view) {
  OnFocus(view);
}
bool NativeChrome::OmniboxHit(POINT point) const {
  if (!location_ || !location_->IsDrawn())
    return false;
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  const auto b = location_->GetBoundsInScreen();
  if (p.x < b.x || p.x >= b.x + b.width || p.y < b.y || p.y >= b.y + b.height)
    return false;
  const double r = std::min({shell_style::location_radius, b.width / 2, b.height / 2});
  const double dx = p.x - std::clamp<double>(p.x, b.x + r, b.x + b.width - r);
  const double dy = p.y - std::clamp<double>(p.y, b.y + r, b.y + b.height - r);
  return dx * dx + dy * dy <= r * r;
}
void NativeChrome::RefreshOmnibox() {
  if (!ready_ || !omnibox_)
    return;
  POINT point{};
  bool hover = GetCursorPos(&point) && OmniboxHit(point);
  const auto site = controls_.at(kSiteControls);
  if (hover && site->IsEnabled() && site->IsDrawn()) {
    const auto cursor = CefDisplay::ConvertScreenPointFromPixels({point.x, point.y});
    const auto bounds = site->GetBoundsInScreen();
    hover = cursor.x < bounds.x || cursor.x >= bounds.x + bounds.width ||
            cursor.y < bounds.y || cursor.y >= bounds.y + bounds.height;
  }
  const bool focus = omnibox_->HasFocus();
  const unsigned color = ThemeColor(window_,
                                    focus   ? CEF_ColorOmniboxResultsBackground
                                    : hover ? CEF_ColorLocationBarBackgroundHovered
                                            : CEF_ColorLocationBarBackground,
                                    focus ? shell_style::popup : kOmnibox);
  const auto size = location_->GetSize();
  if (color == omnibox_surface_ && hover == omnibox_hover_ && focus == omnibox_focus_ &&
      location_painted_size_ == size && location_painted_scale_ == scale_)
    return;
  omnibox_hover_ = hover;
  omnibox_focus_ = focus;
  omnibox_surface_ = color;
  location_->SetBackgroundColor(color);
  if (size.width > 0 && size.height > 0) {
    const auto image = Image(size.width, size.height, scale_, 802, false, 0, false, {}, 0, false,
                             false, nullptr, false, 0, false, false, false, false, focus, false,
                             false, -1, 0, 0, 0x14000000, color);
    for (int state = 0; state < 4; ++state)
      location_background_->SetImage(static_cast<cef_button_state_t>(state), image);
    location_painted_size_ = size;
    location_painted_scale_ = scale_;
  }
  for (int id : {kSiteControls, 305, 315})
    PaintControl(id);
}
NativeChrome::BubbleFrame NativeChrome::CreateBubble(CefRefPtr<CefPanel> content) {
  BubbleFrame frame;
  frame.host = CefPanel::CreatePanel(nullptr);
  frame.host->SetBackgroundColor(0);
  frame.inset = CefPanel::CreatePanel(nullptr);
  frame.surface = CefLabelButton::CreateLabelButton(this, "");
  const bool find = content->IsSame(find_row_);
  frame.surface->SetID(find ? 800 : 801);
  frame.surface->SetInsets(CefInsets());
  frame.surface->SetMinimumSize(CefSize(1, 1));
  frame.surface->SetEnabled(false);
  frame.surface->SetFocusable(false);
  frame.surface->SetInkDropEnabled(false);
  frame.surface->SetBackgroundColor(0);
  frame.host->AddChildView(frame.surface);
  frame.inset->SetBackgroundColor(0);
  frame.host->AddChildView(frame.inset);
  CefBoxLayoutSettings layout;
  layout.horizontal = false;
  layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  const int padding = shell_style::popup_padding;
  layout.inside_border_insets =
      CefInsets(find ? shell_style::find_popup_top : padding, padding,
                find ? shell_style::find_popup_bottom : padding, padding);
  auto box = frame.inset->SetToBoxLayout(layout);
  frame.inset->AddChildView(content);
  box->SetFlexForView(content, 1);
  return frame;
}
void NativeChrome::LayoutBubble(BubbleFrame& frame, CefRefPtr<CefPanel> content, CefRect bounds) {
  if (!frame.host)
    return;
  const CefSize size(bounds.width, bounds.height);
  if (bounds.width <= 6 || bounds.height <= 7)
    return;
  if (frame.painted_size != size || frame.scale != scale_) {
    frame.painted_size = size;
    frame.scale = scale_;
    const auto image =
        Image(size.width, size.height, scale_, frame.surface->GetID(), false, 0, false);
    for (int state = 0; state < 4; ++state)
      frame.surface->SetImage(static_cast<cef_button_state_t>(state), image);
  }
  const CefRect local(0, 0, bounds.width, bounds.height);
  if (frame.host->GetBackgroundColor())
    frame.host->SetBackgroundColor(0);
  if (frame.inset->GetBackgroundColor())
    frame.inset->SetBackgroundColor(0);
  if (frame.surface->GetBackgroundColor())
    frame.surface->SetBackgroundColor(0);
  if (content->GetBackgroundColor() != shell_style::popup)
    content->SetBackgroundColor(shell_style::popup);
  if (frame.host->GetBounds() != local)
    frame.host->SetBounds(local);
  frame.host->Layout();
  frame.inset->Layout();
  content->Layout();
}
void NativeChrome::LayoutFind() {
  if (find_field_->GetBackgroundColor() != shell_style::popup)
    find_field_->SetBackgroundColor(shell_style::popup);
  if (!find_field_->GetText().empty())
    find_field_->ApplyTextColor(shell_style::ink, CefRange());
  if (find_result_->GetBackgroundColor() != shell_style::popup)
    find_result_->SetBackgroundColor(shell_style::popup);
  find_result_->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::muted);
  const int width = find_row_->GetSize().width;
  const int height = find_row_->GetSize().height;
  int x = width - 7 - shell_style::control;
  for (int id : {703, 702, 701, 704}) {
    controls_.at(id)->SetBounds(
        CefRect(x, (height - 32) / 2, shell_style::control, shell_style::control));
    x -= shell_style::control + shell_style::find_button_gap;
  }
  const int separator = x + shell_style::control - 3;
  find_separator_->SetBounds(CefRect(separator, (height - 22) / 2, 1, 22));
  const int count =
      std::min(std::max(1, find_result_->IsVisible() ? find_result_->GetPreferredSize().width : 1),
               std::max(1, separator - 60));
  find_result_->SetBounds(CefRect(separator - 10 - count, (height - 24) / 2, count, 24));
  find_field_->SetBounds(CefRect(7, (height - 32) / 2, std::max(1, separator - count - 27), 32));
}

void NativeChrome::PositionFind(ULONGLONG now) {
  if (!find_overlay_ || !find_overlay_->IsValid() || find_anchor_.IsEmpty())
    return;
  const bool visible = (find_visible_ || find_reveal_.moving(now)) && !window_->IsFullscreen();
  if (visible)
    PositionPopup(find_overlay_, find_anchor_, find_reveal_, now);
  if (find_overlay_->IsVisible() != visible)
    find_overlay_->SetVisible(visible);
}

void NativeChrome::PositionPopup(CefRefPtr<CefOverlayController> overlay,
                                 CefRect bounds, const shell_motion::Value& motion,
                                 ULONGLONG now) {
  if (!overlay || !overlay->IsValid() || bounds.IsEmpty())
    return;
  bounds.y += static_cast<int>(std::lround(motion.at(now)));
  if (overlay->GetBounds() != bounds)
    overlay->SetBounds(bounds);
}

void NativeChrome::PositionNotice() {
  if (!notice_overlay_ || !notice_overlay_->IsValid())
    return;
  const auto area = window_->GetClientAreaBoundsInScreen();
  const int width = std::min({420, area.width - 2 * kToastMargin, notice_width_});
  if (width < 80 || window_->IsFullscreen()) {
    notice_overlay_->SetVisible(false);
    return;
  }
  const int shift = static_cast<int>(std::lround(notice_motion_.at(shell_motion::now_ms())));
  const CefRect bounds(area.width - width - kToastMargin,
      std::max(0, area.height - kToastHeight - kToastMargin + shift), width, kToastHeight);
  const auto background = ThemeColor(window_, CEF_ColorToastBackgroundProminent, shell_style::popup);
  const auto foreground = ThemeColor(window_, CEF_ColorToastForeground, shell_style::ink);
  const auto paint = std::tuple{width, scale_, background, foreground};
  if (notice_paint_ != paint) {
    const auto image = Image(width, kToastHeight, scale_, kToastImage, false, 0, false,
        CefString(notice_text_).ToWString(), 0, true, false, nullptr, false, 0, false,
        false, false, false, false, false, false, -1, 0, foreground, 0, background);
    notice_art_->SetImage(CEF_BUTTON_STATE_DISABLED, image);
    notice_->SetTextColor(CEF_BUTTON_STATE_DISABLED, foreground);
    notice_->SetBackgroundColor(background);
    notice_paint_ = paint;
  }
  if (notice_overlay_->GetBounds() != bounds)
    notice_overlay_->SetBounds(bounds);
  if (!notice_overlay_->IsVisible())
    notice_overlay_->SetVisible(true);
}

void NativeChrome::StepNotice(std::uint64_t serial) {
  if (serial != notice_serial_ || !notice_overlay_ || !notice_overlay_->IsValid())
    return;
  if (!MotionEnabled())
    notice_motion_.finish(notice_motion_.target);
  PositionNotice();
  if (notice_motion_.moving(shell_motion::now_ms())) {
    if (CefPostDelayedTask(TID_UI, base::BindOnce(&NativeChrome::StepNotice,
                            CefRefPtr<NativeChrome>(this), serial), 16))
      return;
    notice_motion_.finish(notice_motion_.target);
    PositionNotice();
  }
  if (notice_motion_.target == kToastShift)
    Notice("");
}

void NativeChrome::Notice(const std::string& message) {
  if (!window_ || !ready_)
    return;
  if (!message.empty() && notice_text_ == message && notice_motion_.target == 0)
    return;
  const auto serial = ++notice_serial_;
  if (message.empty()) {
    if (notice_overlay_ && notice_overlay_->IsValid()) {
      notice_overlay_->Destroy();
      diagnostic_("shell_notice_closed");
    }
    notice_overlay_ = nullptr;
    notice_ = notice_art_ = nullptr;
    notice_text_.clear();
    return;
  }
  if (!notice_) {
    auto toast = CefPanel::CreatePanel(nullptr);
    toast->SetToFillLayout();
    notice_art_ = CefLabelButton::CreateLabelButton(this, "");
    notice_art_->SetFocusable(false);
    notice_art_->SetEnabled(false);
    toast->AddChildView(notice_art_);
    notice_ = CefLabelButton::CreateLabelButton(this, message);
    notice_->SetFocusable(false);
    notice_->SetEnabled(false);
    notice_->SetFontList("Malgun Gothic, 14px");
    notice_->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    CefBoxLayoutSettings line;
    line.inside_border_insets = CefInsets(6, 40, 8, 16);
    auto text = CefPanel::CreatePanel(nullptr);
    text->SetToBoxLayout(line);
    text->AddChildView(notice_);
    text->GetLayout()->AsBoxLayout()->SetFlexForView(notice_, 1);
    toast->AddChildView(text);
    notice_overlay_ = window_->AddOverlayView(toast, CEF_DOCKING_MODE_CUSTOM, false);
    toast->SetBackgroundColor(0);
    text->SetBackgroundColor(0);
    notice_art_->SetBackgroundColor(0);
    notice_art_->SetInsets(CefInsets());
    notice_->SetBackgroundColor(0);
    notice_->SetInsets(CefInsets());
    notice_motion_.finish(kToastShift);
  }
  notice_text_ = message;
  notice_paint_ = {};
  notice_->SetText(message);
  notice_width_ = std::max(80, notice_->GetPreferredSize().width + 56);
  notice_->SetAccessibleName(message);
  notice_motion_.retarget(0, MotionEnabled() ? 300 : 0, shell_motion::Curve::Out,
                          shell_motion::now_ms());
  StepNotice(serial);
  if (notice_overlay_ && notice_overlay_->IsValid() && notice_overlay_->IsVisible())
    diagnostic_("shell_notice_shown");
  CefPostDelayedTask(TID_UI, base::BindOnce(
      [](CefRefPtr<NativeChrome> self, std::uint64_t expected) {
        if (self->notice_serial_ != expected)
          return;
        self->notice_motion_.retarget(kToastShift, self->MotionEnabled() ? 150 : 0,
            shell_motion::Curve::FastOutLinearIn, shell_motion::now_ms());
        self->StepNotice(expected);
      }, CefRefPtr<NativeChrome>(this), serial), 4000);
}
void NativeChrome::NavigationNotice(bool uncertain, int error) {
  const std::string unknown = "페이지 이동을 확인할 수 없습니다.";
  const std::string failed = "페이지를 열 수 없습니다.";
  const auto message = uncertain ? unknown : error && error != ERR_ABORTED ? failed : std::string{};
  if (message == navigation_notice_)
    return;
  if (!message.empty() || (!navigation_notice_.empty() && notice_text_ == navigation_notice_))
    Notice(message);
  navigation_notice_ = message;
}
void NativeChrome::PageTools(browser::TabId tab, const browser::PageToolsState& p, bool enabled) {
  const bool changed = find_visible_ != p.visible;
  find_visible_ = p.visible;
  if (changed) {
    if (p.visible && (!find_overlay_ || !find_overlay_->IsVisible()))
      find_reveal_.finish(kPopupOffset);
    find_reveal_.retarget(
        p.visible ? 0 : kPopupOffset,
        MotionEnabled() && (p.visible || find_tab_ == tab) ? (p.visible ? kPopupOpenMs : kPopupCloseMs) : 0,
        p.visible ? shell_motion::Curve::Out : shell_motion::Curve::FastOutLinearIn,
        shell_motion::now_ms());
  }
  if (p.visible && !find_overlay_) {
    find_frame_ = CreateBubble(find_row_);
    find_overlay_ = window_->AddOverlayView(find_frame_.host, CEF_DOCKING_MODE_CUSTOM, true);
    if (!find_overlay_ || !find_overlay_->IsValid())
      throw std::runtime_error("Find overlay hosting failed");
  }
  find_field_->SetEnabled(enabled);
  if (find_tab_ != tab ||
      (!find_field_->HasFocus() && find_field_->GetText().ToString() != p.query))
    find_field_->SetText(p.query);
  find_tab_ = tab;
  const auto result = p.busy            ? "찾는 중…"
                      : p.query.empty() ? ""
                      : p.count == 0    ? "일치하는 항목 없음"
                                     : std::to_string(p.ordinal) + " / " + std::to_string(p.count);
  find_result_->SetText(result);
  find_result_->SetAccessibleName(result);
  find_result_->SetVisible(!p.query.empty());
  const bool case_changed = match_case_ != p.match_case || controls_.at(704)->IsEnabled() != enabled;
  match_case_ = p.match_case;
  controls_.at(704)->SetEnabled(enabled);
  controls_.at(704)->SetAccessibleName(match_case_ ? "대소문자 구분 켜짐" : "대소문자 구분 꺼짐");
  if (case_changed)
    PaintControl(704);
  for (int id : {701, 702}) {
    const bool was_enabled = controls_.at(id)->IsEnabled();
    controls_.at(id)->SetEnabled(enabled && !p.query.empty() && p.count > 0);
    if (was_enabled != controls_.at(id)->IsEnabled())
      PaintControl(id);
  }
  for (int id : {703, 307, 309, 310, 311})
    controls_.at(id)->SetEnabled(enabled);
  const int percentage = static_cast<int>(std::lround(100 * std::pow(1.2, p.zoom_level)));
  controls_.at(309)->SetText(p.zoom_known ? std::to_string(percentage) + "%" : "—");
  controls_.at(309)->SetAccessibleName(p.zoom_known ? "페이지 배율 " + std::to_string(percentage) +
                                                          "% · 기본 배율 (Ctrl+0)"
                                                    : "페이지 배율 확인 불가 · 기본 배율 (Ctrl+0)");
  controls_.at(309)->SetTooltipText("페이지 배율 초기화 (Ctrl+0)");
  zoom_label_ = p.zoom_known ? std::to_string(percentage) + "%" : "—";
  if (menu_window_ && !menu_window_->IsClosed()) {
    if (auto reset = menu_window_->GetViewForID(kShellZoomResetButton)) {
      auto button = reset->AsButton()->AsLabelButton();
      if (button->GetText() != zoom_label_) {
        button->SetText(zoom_label_);
        button->SetAccessibleName("현재 배율 " + zoom_label_ + " · 기본 배율 (Ctrl+0)");
      }
      menu_window_->GetViewForID(307)->SetEnabled(enabled && (!p.zoom_known || percentage > 25));
      reset->SetEnabled(enabled);
      menu_window_->GetViewForID(310)->SetEnabled(enabled && (!p.zoom_known || percentage < 500));
    }
  }
  controls_.at(312)->SetTooltipText("브라우저 메뉴 · 배율 " + zoom_label_);
  if (changed || p.visible)
    Layout();
  if (!vertical_pending_)
    StepVerticalMotion();
}
bool NativeChrome::InstallCaptionHook() {
  const auto hwnd = window_->GetWindowHandle();
  DWORD pid = 0;
  if (!hwnd || GetWindowThreadProcessId(hwnd, &pid) != GetCurrentThreadId() ||
      pid != GetCurrentProcessId())
    return false;
  const auto input_hook = shared_input_hook_ ? shared_input_hook_
                                             : SetWindowsHookExW(WH_GETMESSAGE, InputProc, nullptr,
                                                                 GetCurrentThreadId());
  if (!input_hook)
    return false;
  if (!SetWindowSubclass(hwnd, CaptionProc, reinterpret_cast<UINT_PTR>(this),
                         reinterpret_cast<DWORD_PTR>(this))) {
    if (!shared_input_hook_ && !UnhookWindowsHookEx(input_hook))
      diagnostic_("caption_hook_remove_failed");
    return false;
  }
  caption_hwnd_ = hwnd;
  caption_lifetime_ = this;
  input_hook_ = input_hook;
  shared_input_hook_ = input_hook;
  input_owners_.push_back(this);
  diagnostic_("caption_hook_installed");
  return true;
}
void NativeChrome::RemoveCaptionHook() {
  if (!caption_hwnd_)
    return;
  if (input_owners_.size() == 1 && shared_input_hook_ && !UnhookWindowsHookEx(shared_input_hook_)) {
    diagnostic_("caption_hook_remove_failed");
    return;
  }
  input_hook_ = nullptr;
  input_owners_.erase(std::remove(input_owners_.begin(), input_owners_.end(), this),
                      input_owners_.end());
  if (input_owners_.empty())
    shared_input_hook_ = nullptr;
  if (!RemoveWindowSubclass(caption_hwnd_, CaptionProc, reinterpret_cast<UINT_PTR>(this)) &&
      IsWindow(caption_hwnd_)) {
    diagnostic_("caption_hook_remove_failed");
    return;
  }
  caption_hwnd_ = nullptr;
  diagnostic_("caption_hook_removed");
  caption_lifetime_ = nullptr;
}
LRESULT CALLBACK NativeChrome::InputProc(int code, WPARAM remove, LPARAM context) {
  CefRefPtr<NativeChrome> self;
  if (code >= 0 && remove == PM_REMOVE) {
    auto* message = reinterpret_cast<MSG*>(context);
    if ((message->message == WM_KEYDOWN || message->message == WM_SYSKEYDOWN) &&
        ShellMenuKey(message->hwnd, static_cast<int>(message->wParam), GetKeyState(VK_SHIFT) < 0,
                     GetKeyState(VK_MENU) < 0)) {
      message->message = WM_NULL;
      return CallNextHookEx(nullptr, code, remove, context);
    }
    if (message->message == WM_RBUTTONUP && ShellMenuContext(message->pt)) {
      message->message = WM_NULL;
      return CallNextHookEx(nullptr, code, remove, context);
    }
    for (auto* owner : input_owners_)
      if (!owner->preview_controller_ && (owner->drag_tab_ || owner->split_drag_)) {
        self = owner;
        break;
      }
    if (!self)
      for (auto* owner : input_owners_)
        if (message->hwnd == owner->caption_hwnd_ || IsChild(owner->caption_hwnd_, message->hwnd) ||
            GetAncestor(message->hwnd, GA_ROOTOWNER) == owner->caption_hwnd_) {
          self = owner;
          break;
        }
  }
  if (self && self->page_exit_focus_colors_) {
    const auto* message = reinterpret_cast<MSG*>(context);
    if (message->message == WM_KEYDOWN && message->wParam == VK_TAB) {
      self->UpdatePageExitFocus();
      if (self->page_exit_popup_ &&
          GetAncestor(message->hwnd, GA_ROOT) == self->page_exit_popup_)
        self->RestorePageExitFocus();
    }
  }
  if (self && self->read_tab_preview_) {
    const auto* message = reinterpret_cast<MSG*>(context);
    switch (message->message) {
      case WM_MOUSEMOVE:
      case WM_NCMOUSEMOVE:
      case WM_MOUSELEAVE:
      case WM_NCMOUSELEAVE:
        self->UpdateTabPreview();
        break;
      case WM_LBUTTONDOWN:
      case WM_RBUTTONDOWN:
      case WM_MBUTTONDOWN:
      case WM_NCLBUTTONDOWN:
      case WM_NCRBUTTONDOWN:
      case WM_MOUSEWHEEL:
      case WM_KEYDOWN:
      case WM_SYSKEYDOWN:
        self->HideTabPreview();
        break;
    }
  }
  if (self && self->ready_ && self->menu_open_) {
    auto* message = reinterpret_cast<MSG*>(context);
    if (GetAncestor(message->hwnd, GA_ROOT) == self->caption_hwnd_) {
      if (message->message == WM_LBUTTONDOWN) {
        self->ClearKeyboardFocus();
        self->SuppressPointerFocus(message->pt);
      } else if (message->message == WM_RBUTTONDOWN || message->message == WM_RBUTTONDBLCLK ||
                 message->message == WM_NCRBUTTONDOWN || message->message == WM_NCRBUTTONDBLCLK) {
        if (self->SurfaceContextMenu(message->pt, false)) {
          self->ClearTabContextFocus();
          // The next release belongs to the root surface, even while the old menu is closing.
          if (self->menu_window_ && !self->menu_window_->IsClosed())
            self->menu_window_->Close();
          message->message = WM_NULL;
          return CallNextHookEx(nullptr, code, remove, context);
        }
      }
    }
  }
  if (code >= 0 && remove == PM_REMOVE && self && self->ready_ && !self->menu_open_ &&
      self->window_ && self->window_->IsEnabled() && !self->window_->IsFullscreen()) {
    auto* message = reinterpret_cast<MSG*>(context);
    const auto event = message->message;
    if (self->native_window_moving_ && event == WM_KEYDOWN && message->wParam == VK_ESCAPE)
      self->native_window_cancelled_ = true;
    const bool right_down = event == WM_RBUTTONDOWN || event == WM_RBUTTONDBLCLK ||
                            event == WM_NCRBUTTONDOWN || event == WM_NCRBUTTONDBLCLK;
    const bool pointer_down = right_down || event == WM_LBUTTONDOWN || event == WM_LBUTTONDBLCLK ||
                              event == WM_MBUTTONDOWN || event == WM_MBUTTONDBLCLK;
    if (event == WM_LBUTTONDBLCLK)
      self->diagnostic_("native_double_pointer_down");
    if (pointer_down)
      self->ClearKeyboardFocus();
    else if (event == WM_KEYDOWN && message->wParam == VK_TAB)
      self->keyboard_focus_ = true;
    if (pointer_down && !right_down)
      self->SuppressPointerFocus(message->pt);
    const bool owned = message->hwnd == self->caption_hwnd_ ||
                       IsChild(self->caption_hwnd_, message->hwnd) ||
                       GetAncestor(message->hwnd, GA_ROOTOWNER) == self->caption_hwnd_;
    if (owned && event == WM_KEYDOWN && message->wParam == VK_DELETE &&
        GetKeyState(VK_SHIFT) < 0 && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 &&
        self->omnibox_->HasFocus() && self->suggestion_action_ && self->selected_suggestion_ >= 0) {
      const auto index = static_cast<std::size_t>(self->selected_suggestion_);
      if (index < self->suggestion_row_count_ && self->suggestion_rows_[index].removable) {
        self->suggestion_action_(index, false);
        // Views otherwise handles Shift+Delete as Cut before the result can be removed.
        message->message = WM_NULL;
        return CallNextHookEx(nullptr, code, remove, context);
      }
    }
    if (owned && self->bookmark_editor_) {
      const auto key = message->wParam;
      const bool in_field = self->bookmark_name_->HasFocus() ||
                            (self->bookmark_address_ && self->bookmark_address_->HasFocus());
      if (event == WM_KEYDOWN && (key == VK_ESCAPE || (key == VK_RETURN && in_field))) {
        const HWND focus = GetFocus();
        const HIMC ime = focus ? ImmGetContext(focus) : nullptr;
        const bool composing = ime && ImmGetCompositionStringW(ime, GCS_COMPSTR, nullptr, 0) > 0;
        if (ime)
          ImmReleaseContext(focus, ime);
        if (!composing) {
          if (key == VK_ESCAPE)
            self->HideBookmarkEditor();
          else
            self->FinishBookmarkEditor(false);
          message->message = WM_NULL;
          return CallNextHookEx(nullptr, code, remove, context);
        }
      }
      if (pointer_down) {
        const auto b = self->bookmark_editor_->GetBoundsInScreen();
        const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(message->pt.x, message->pt.y));
        if (p.x < b.x || p.x >= b.x + b.width || p.y < b.y || p.y >= b.y + b.height)
          self->HideBookmarkEditor();
      }
    }
    if (owned && self->login_panel_open()) {
      if (event == WM_KEYDOWN && self->LoginPanelKey(static_cast<int>(message->wParam))) {
        message->message = WM_NULL;
        return CallNextHookEx(nullptr, code, remove, context);
      }
      if (pointer_down || event == WM_LBUTTONUP) {
        const auto point = CefDisplay::ConvertScreenPointFromPixels(CefPoint(message->pt.x, message->pt.y));
        const auto inside = [&](const CefRect& b) {
          return point.x >= b.x && point.x < b.x + b.width && point.y >= b.y && point.y < b.y + b.height;
        };
        const auto row = std::find_if(self->login_rows_.begin(), self->login_rows_.end(),
            [&](const auto& button) { return button->IsDrawn() && inside(button->GetBoundsInScreen()); });
        const int index = row == self->login_rows_.end() ? -1 :
            static_cast<int>(row - self->login_rows_.begin());
        if (event == WM_LBUTTONDOWN)
          self->login_pressed_ = index;
        else if (event == WM_LBUTTONUP && index >= 0 && index == self->login_pressed_) {
          auto button = *row;
          CefPostTask(TID_UI, base::BindOnce(
              [](CefRefPtr<NativeChrome> chrome, CefRefPtr<CefLabelButton> selected) {
                if (std::find(chrome->login_rows_.begin(), chrome->login_rows_.end(), selected) !=
                    chrome->login_rows_.end())
                  chrome->OnButtonPressed(selected);
              }, self, button));
        }
        if (event == WM_LBUTTONUP)
          self->login_pressed_ = -1;
        if (index >= 0 || inside(self->login_overlay_->GetBoundsInScreen())) {
          message->message = WM_NULL;
          return CallNextHookEx(nullptr, code, remove, context);
        }
        if (pointer_down)
          self->HideLoginPanel();
      }
    }
    if (owned && event == WM_LBUTTONDOWN) {
      const auto p =
          CefDisplay::ConvertScreenPointFromPixels(CefPoint(message->pt.x, message->pt.y));
      for (int id : {202, 312}) {
        const auto button = self->controls_.at(id);
        const auto b = button->GetBoundsInScreen();
        if (button->IsDrawn() && p.x >= b.x && p.x < b.x + b.width && p.y >= b.y &&
            p.y < b.y + b.height)
          self->diagnostic_(id == 202 ? "shell_menu_pointer_tabs" : "shell_menu_pointer_browser");
      }
    }
    if (owned && right_down) {
      bool strip_hit = self->SurfaceContextMenu(message->pt, false);
      for (const auto& [id, tab] : self->tabs_)
        strip_hit |= self->TabHit(tab.panel, message->pt);
      if (strip_hit)
        self->ClearTabContextFocus();
      bool context_hit = self->OmniboxHit(message->pt) || strip_hit;
      if (self->find_visible_) {
        const auto p =
            CefDisplay::ConvertScreenPointFromPixels(CefPoint(message->pt.x, message->pt.y));
        const auto b = self->find_field_->GetBoundsInScreen();
        context_hit |= p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height;
      }
      if (context_hit) {
        // Changing focusability here could move focus to another button before the menu opens.
        // Consume both halves; a missing release leaves Views' mouse handler stuck.
        message->message = WM_NULL;
        return CallNextHookEx(nullptr, code, remove, context);
      }
      if (event == WM_RBUTTONDOWN || event == WM_RBUTTONDBLCLK)
        self->SuppressPointerFocus(message->pt);
    }
    if (owned && event == WM_LBUTTONUP && self->omnibox_pointer_press_) {
      self->omnibox_pointer_press_ = false;
      self->omnibox_->RequestFocus();
      message->message = WM_NULL;
      return CallNextHookEx(nullptr, code, remove, context);
    }
    if (pointer_down)
      self->omnibox_pointer_press_ = false;
    if (owned && (event == WM_MOUSEMOVE || event == WM_MOUSELEAVE || pointer_down)) {
      self->RefreshOmnibox();
      if ((event == WM_LBUTTONDOWN || event == WM_LBUTTONDBLCLK) && self->OmniboxHit(message->pt)) {
        const auto p =
            CefDisplay::ConvertScreenPointFromPixels(CefPoint(message->pt.x, message->pt.y));
        const auto inside = [&](CefRefPtr<CefView> view) {
          const auto b = view->GetBoundsInScreen();
          return p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height;
        };
        bool button = false;
        for (int id : {kSiteControls, 305, 315})
          button |= self->controls_.at(id)->IsEnabled() && inside(self->controls_.at(id));
        if (!button && (!self->omnibox_->HasFocus() || !inside(self->omnibox_))) {
          self->omnibox_pointer_press_ = true;
          const bool first = !self->omnibox_->HasFocus();
          self->omnibox_->RequestFocus();
          if (first)
            self->omnibox_->SelectAll(false);
          self->RefreshOmnibox();
          message->message = WM_NULL;
        }
      }
    }
    if ((event == WM_SYSKEYDOWN || event == WM_KEYDOWN) && message->wParam == VK_F4) {
      self->diagnostic_(event == WM_SYSKEYDOWN ? "input_f4_syskeydown" : "input_f4_keydown");
      self->diagnostic_(
          owned ? (message->hwnd == self->caption_hwnd_ ? "input_f4_root" : "input_f4_owned_child")
                : "input_f4_foreign");
      self->diagnostic_(GetKeyState(VK_MENU) < 0 ? "input_f4_alt_pressed"
                                                 : "input_f4_alt_released");
      self->diagnostic_((message->lParam & (1LL << 29)) != 0 ? "input_f4_alt_context"
                                                             : "input_f4_no_alt_context");
      const auto focused = self->window_->GetFocusedView();
      self->diagnostic_(self->find_field_ && self->find_field_->HasFocus() ? "input_f4_focus_find"
                        : self->omnibox_ && self->omnibox_->HasFocus() ? "input_f4_focus_omnibox"
                        : focused && focused->AsBrowserView()          ? "input_f4_focus_content"
                                                                       : "input_f4_focus_shell");
      self->diagnostic_(!self->vertical_          ? "input_f4_horizontal"
                        : self->vertical_pinned_  ? "input_f4_rail_pinned"
                        : self->vertical_preview_ ? "input_f4_rail_hover"
                                                  : "input_f4_rail_collapsed");
    }
    if (owned && self->find_visible_ && self->find_field_->HasFocus() && event == WM_KEYDOWN &&
        ((message->wParam == 'V' && GetKeyState(VK_CONTROL) < 0) ||
         (message->wParam == VK_INSERT && GetKeyState(VK_SHIFT) < 0))) {
      CefPostTask(TID_UI, base::BindOnce(
                              [](CefRefPtr<NativeChrome> chrome) {
                                if (chrome->action_)
                                  chrome->action_(705);
                              },
                              self));
      message->message = WM_NULL;
    }
    if (owned && SystemCloseKey(event, message->wParam, message->lParam)) {
      // CEF Views can consume Root F4 before DefWindowProc produces SC_CLOSE.
      if ((message->lParam & (1LL << 30)) == 0) {
        PostMessage(self->caption_hwnd_, WM_SYSCOMMAND, SC_CLOSE, 0);
        self->diagnostic_("input_f4_forwarded_close");
      }
      message->message = WM_NULL;
    }
    if (owned && event == WM_RBUTTONUP && self->OmniboxHit(message->pt)) {
      self->AddressMenu(message->pt);
      message->message = WM_NULL;
      return CallNextHookEx(nullptr, code, remove, context);
    }
    if (owned && event == WM_KEYDOWN &&
        (self->find_visible_ || (self->downloads_ && self->downloads_->IsVisible()))) {
      const bool control = GetKeyState(VK_CONTROL) < 0;
      const bool shift = GetKeyState(VK_SHIFT) < 0;
      const int key = static_cast<int>(message->wParam);
      const int accelerator = PopupAccelerator(key, control, shift, GetKeyState(VK_MENU) < 0);
      if (accelerator) {
        CefPostTask(TID_UI, base::BindOnce(
                                [](CefRefPtr<NativeChrome> chrome, int id) {
                                  if (chrome->action_)
                                    chrome->action_(10000 + id);
                                },
                                self, accelerator));
        message->message = WM_NULL;
      }
    }
    if (self->downloads_ && self->downloads_->IsVisible()) {
      const auto p =
          CefDisplay::ConvertScreenPointFromPixels(CefPoint(message->pt.x, message->pt.y));
      const auto inside = [&](CefRect b) {
        return p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height;
      };
      if ((pointer_down && !inside(self->downloads_->GetBoundsInScreen()) &&
           !inside(self->controls_.at(306)->GetBoundsInScreen())) ||
          (owned && event == WM_KEYDOWN && message->wParam == VK_ESCAPE)) {
        const bool escape = event == WM_KEYDOWN;
        CefPostTask(TID_UI, base::BindOnce(
                                [](CefRefPtr<NativeChrome> chrome, bool focus) {
                                  if (chrome->action_)
                                    chrome->action_(focus ? 6002 : 6003);
                                },
                                self, escape));
        if (escape)
          message->message = WM_NULL;
      } else if (owned && event == WM_MOUSEMOVE) {
        for (auto& row : self->download_rows_) {
          const bool hovered = inside(row.panel->GetBoundsInScreen()) &&
                               inside(self->download_scroll_->GetBoundsInScreen());
          if (row.hovered != hovered) {
            row.hovered = hovered;
            row.panel->SetBackgroundColor(hovered ? shell_style::popup_hover : shell_style::popup);
          }
        }
      }
    }
    if (owned && event == WM_KEYDOWN && self->divider_ && self->divider_->HasFocus() &&
        (message->wParam == VK_LEFT || message->wParam == VK_RIGHT)) {
      const auto group = self->split_current_();
      if (group) {
        const auto size = self->contents_->GetSize();
        const auto panes = browser::split_pane_layout(size.width, size.height, group->ratio);
        self->split_resize_(
            group->id,
            browser::split_pane_ratio(
                size.width, panes.divider.x + panes.divider.width / 2 +
                                (message->wParam == VK_LEFT ? -shell_style::split_keyboard_step
                                                            : shell_style::split_keyboard_step)),
            true);
        message->message = WM_NULL;
      }
    }
    if ((self->drag_tab_ || self->split_drag_) && event == WM_KEYDOWN &&
        message->wParam == VK_ESCAPE) {
      self->CancelTabDrag();
      self->diagnostic_("tab_drag_cancel_escape");
      message->message = WM_NULL;
    } else if (owned &&
               (event == WM_LBUTTONDOWN || event == WM_LBUTTONUP || event == WM_MOUSEMOVE ||
                event == WM_RBUTTONUP || event == WM_LBUTTONDBLCLK)) {
      // The captured source HWND can move after this message was queued.
      const POINT point = message->pt;
      if (event == WM_LBUTTONDOWN && self->order_.size() == 1 &&
          self->TabHit(self->tabs_.at(self->order_.front()).select, point) &&
          !self->TabHit(self->tabs_.at(self->order_.front()).close, point)) {
        PostMessage(self->caption_hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(point.x, point.y));
        message->message = WM_NULL;
        return CallNextHookEx(nullptr, code, remove, context);
      }
      if (event == WM_LBUTTONDOWN || event == WM_LBUTTONUP)
        self->diagnostic_(message->hwnd == self->caption_hwnd_ ? "tab_pointer_root_button"
                                                               : "tab_pointer_child_button");
      if (event == WM_RBUTTONUP && self->find_visible_) {
        const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
        const auto b = self->find_field_->GetBoundsInScreen();
        if (p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height) {
          self->FindMenu(point);
          message->message = WM_NULL;
        }
      }
      // Consume only owned Tab gestures, so CEF cannot dispatch the same click/capture again.
      if (self->SplitPointer(event, point) || self->TabPointer(event, point))
        message->message = WM_NULL;
    }
    if (!self->vertical_ || !self->vertical_panel_->IsDrawn())
      return CallNextHookEx(nullptr, code, remove, context);
    // Root-hosted collapsed/pinned rails also own wheel input; hover tracking is overlay-only.
    if (event != WM_MOUSEWHEEL &&
        (!self->vertical_overlay_ || !self->vertical_overlay_->IsVisible()))
      return CallNextHookEx(nullptr, code, remove, context);
    if ((event == WM_MOUSEMOVE || event == WM_NCMOUSEMOVE || event == WM_MOUSELEAVE ||
         event == WM_NCMOUSELEAVE) &&
        owned) {
      if (event == WM_MOUSEMOVE || event == WM_NCMOUSEMOVE) {
        // Overlay Widgets receive their own input; track the actual recipient, not just the root.
        TRACKMOUSEEVENT tracking{
            sizeof(TRACKMOUSEEVENT),
            static_cast<DWORD>(TME_LEAVE | (event == WM_NCMOUSEMOVE ? TME_NONCLIENT : 0)),
            message->hwnd, 0};
        if (!TrackMouseEvent(&tracking))
          self->diagnostic_("vertical_leave_tracking_failed");
      }
      POINT point;
      if (GetCursorPos(&point)) {
        const bool before = self->vertical_preview_;
        self->HoverVertical(point);
        if (before != self->vertical_preview_)
          self->diagnostic_(message->hwnd == self->caption_hwnd_ ? "vertical_hover_root_event"
                                                                 : "vertical_hover_child_event");
        self->RefreshTabHover();
      }
    }
    if (message->message == WM_MOUSEWHEEL && owned) {
      const auto p = CefDisplay::ConvertScreenPointFromPixels(
          CefPoint(static_cast<short>(LOWORD(message->lParam)),
                   static_cast<short>(HIWORD(message->lParam))));
      const auto b = self->vertical_panel_->GetBoundsInScreen();
      const POINT point{static_cast<short>(LOWORD(message->lParam)),
                        static_cast<short>(HIWORD(message->lParam))};
      if (p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height &&
          !self->BubbleHit(point)) {
        // CEF overlay input can bypass the main HWND procedure; consume before dispatch.
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        const int distance = lines == WHEEL_PAGESCROLL ? self->vertical_viewport_height_
                                                       : static_cast<int>(lines) * 16;
        self->wheel_remainder_ += GET_WHEEL_DELTA_WPARAM(message->wParam) * distance;
        const int pixels = self->wheel_remainder_ / WHEEL_DELTA;
        self->wheel_remainder_ %= WHEEL_DELTA;
        self->ScrollVertical(-pixels);
        message->message = WM_NULL;
      }
    }
  }
  return CallNextHookEx(nullptr, code, remove, context);
}
bool NativeChrome::TabHit(CefRefPtr<CefView> view, POINT point) const {
  if (!view || !view->IsDrawn() || !view->IsEnabled() || BubbleHit(point))
    return false;
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  const auto contains = [&](CefRect b) {
    return p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height;
  };
  return contains(view->GetBoundsInScreen()) &&
         (!vertical_ || contains(vertical_scroll_->GetBoundsInScreen()));
}
bool NativeChrome::BubbleHit(POINT point) const {
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  for (auto overlay : {suggestions_, find_overlay_, downloads_, bookmark_editor_}) {
    if (!overlay || !overlay->IsValid() || !overlay->IsVisible())
      continue;
    const auto b = overlay->GetBoundsInScreen();
    if (p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height)
      return true;
  }
  return false;
}
bool NativeChrome::SurfaceContextMenu(POINT point, bool show) {
  if (!ready_ || (show && menu_open_) || !window_ || !window_->IsEnabled() || BubbleHit(point))
    return false;
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  const auto hit = [&](CefRefPtr<CefView> view) {
    if (!view || !view->IsDrawn())
      return false;
    const auto b = view->GetBoundsInScreen();
    return p.x >= b.x && p.y >= b.y && p.x < b.x + b.width && p.y < b.y + b.height;
  };
  const bool bookmarks = bookmark_action_ && hit(bookmark_bar_);
  if (!bookmarks && !hit(vertical_ ? vertical_panel_ : tabstrip_))
    return false;
  if (!show)
    return true;
  browser::Bookmark row;
  if (bookmarks)
    for (std::size_t i = 0; i < bookmark_visible_count_; ++i)
      if (hit(bookmark_buttons_[i].button)) {
        row = bookmark_rows_[i];
        break;
      }
  CefRefPtr<NativeChrome> self = this;
  auto delegate = new NativeMenuDelegate(
      [self, row](int command) {
        if (!self->ready_)
          return;
        if (command >= 1 && command <= 5 && self->bookmark_action_) {
          static constexpr BookmarkCommand commands[] = {BookmarkCommand::NewTab,
              BookmarkCommand::NewWindow, BookmarkCommand::Edit, BookmarkCommand::Remove,
              BookmarkCommand::Add};
          self->bookmark_action_(commands[command - 1], row);
        } else if (command == 204)
          self->OnButtonPressed(self->controls_.at(204));
        else if (self->action_)
          self->action_(command);
      },
      [self](CefRefPtr<CefMenuModel> model) { self->MenuClosed(model); });
  auto menu = CefMenuModel::CreateMenuModel(delegate);
  if (bookmarks) {
    if (row.id) {
      menu->AddItem(1, "새 탭에서 열기");
      menu->AddItem(2, "새 창에서 열기");
      menu->AddSeparator();
      menu->AddItem(3, "수정…");
      menu->AddItem(4, "삭제");
      menu->AddSeparator();
    }
    menu->AddItem(5, "페이지 추가…");
    menu->AddItem(kBookmarksManager, "북마크 관리자 열기");
    menu->AddCheckItem(kToggleBookmarkBar, "북마크바 표시");
    menu->SetChecked(kToggleBookmarkBar, bookmark_bar_visible_);
  } else {
    menu->AddItem(201, "새 탭\tCtrl+T");
    menu->AddItem(10000 + kReopenTabAccelerator, "닫은 탭 다시 열기");
    menu->SetAccelerator(10000 + kReopenTabAccelerator, 'T', true, true, false);
    menu->AddSeparator();
    menu->AddItem(203, vertical_ ? "가로 탭 표시" : "세로 탭 표시");
    if (vertical_)
      menu->AddItem(204, vertical_pinned_ ? "탭 목록 접기" : "탭 목록 고정");
    menu->AddSeparator();
    menu->AddItem(903, "창 닫기\tAlt+F4");
  }
  StyleMenu(menu);
  menu_open_ = true;
  active_menu_model_ = menu;
  menu_window_ = ShowShellMenu(window_, MotionEnabled(), menu, delegate, p);
  return true;
}
bool NativeChrome::TabPointer(UINT message, POINT point) {
  if (!ready_ || !window_ || !window_->IsEnabled() || menu_open_)
    return false;
  if (message == WM_RBUTTONUP) {
    for (auto id : order_)
      if (TabHit(tabs_.at(id).panel, point)) {
        TabMenu(id, point);
        return true;
      }
    return SurfaceContextMenu(point, true);
  }
  if (message == WM_LBUTTONDOWN && !drag_tab_)
    for (auto id : order_) {
      if (!TabHit(tabs_.at(id).select, point))
        continue;
      if (order_.size() == 1)
        return false;  // A singleton is native caption, never an attached tab drag.
      drag_tab_ = id;
      drag_target_tab_ = active_tab_;
      drag_source_generation_ = tabs_.at(id).generation;
      drag_target_generation_ = tabs_.count(active_tab_) ? tabs_.at(active_tab_).generation : 0;
      vertical_target_ = vertical_offset_;
      drag_origin_ = vertical_ ? tabs_.at(id).panel->GetBounds().y + vertical_offset_
                               : tabs_.at(id).panel->GetBounds().x;
      drag_start_ = point;
      const auto pressed = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
      const auto tab_bounds = tabs_.at(id).panel->GetBoundsInScreen();
      drag_tab_grab_ = CefPoint(pressed.x - tab_bounds.x, pressed.y - tab_bounds.y);
      drag_tab_size_ = CefSize(tab_bounds.width, tab_bounds.height);
      ++drag_sequence_;
      drag_window_moves_ = drag_window_work_max_ = 0;
      drag_pointer_ = point;
      GetWindowRect(caption_hwnd_, &drag_window_bounds_);
      drag_window_grab_ = {point.x - drag_window_bounds_.left, point.y - drag_window_bounds_.top};
      drag_order_ = order_;
      drag_preview_order_ = order_;
      window_->SetAccelerator(4601, VK_ESCAPE, false, false, false, true);
      SetCapture(caption_hwnd_);
      if (GetCapture() != caption_hwnd_) {
        diagnostic_("tab_drag_capture_failed");
        CancelTabDrag();
        return false;
      }
      diagnostic_("tab_drag_pending");
      return true;
    }
  if (drag_tab_ && message == WM_MOUSEMOVE) {
    UpdateTabDrag(point);
    return true;
  }
  if (drag_tab_ && message == WM_LBUTTONUP) {
    UpdateTabDrag(point);
    if (!drag_tab_)
      return true;
    const auto id = drag_tab_;
    const bool drag = dragging_;
    if (drag && external_drag_) {
      const bool valid = external_valid_ && drag_order_ == order_;
      const auto destination =
          external_target_ ? external_target_->projected_workspace_ : browser::WorkspaceId{};
      auto index = attached_target_   ? attached_target_->drop_position_
                   : external_detach_ ? 0
                                      : external_index_;
      if (attached_target_ && attached_target_.get() != this &&
          attached_target_->tabs_.at(id).split_side > 0 && index > 0)
        --index;  // Move inserts the whole pair; reorder positions name the grabbed member.
      const bool floating = floating_pending_ || floating_window_;
      const bool source_window = source_window_drag_;
      if (floating && valid && !attached_target_)
        SettleDragWindow();
      floating_pending_ = false;
      floating_window_ = nullptr;
      CancelTabDrag(!valid);
      if (source_window) {
        if (valid && floating_drag_)
          floating_drag_(FloatingAction::WindowSettled, id, destination, index, point);
        if (valid && destination && destination != projected_workspace_ && transfer_drop_)
          transfer_drop_(id, destination, index, point);
      } else if (floating && floating_drag_) {
        floating_drag_(valid ? FloatingAction::Drop : FloatingAction::Cancel, id, destination,
                       index, point);
      } else if (valid && transfer_drop_) {
        diagnostic_("tab_drag_cross_window_drop");
        transfer_drop_(id, destination, index, point);
      } else {
        diagnostic_("tab_drag_cross_window_cancelled");
        Notice("이 위치에는 탭을 놓을 수 없습니다.");
      }
      return true;
    }
    if (drag && split_preview_side_ && !split_preview_closing_ && drag_order_ == order_ &&
        SplitDropValid()) {
      const auto target = drag_target_tab_;
      const int side = split_preview_side_;
      CancelTabDrag();
      diagnostic_(side < 0 ? "split_drag_drop_left" : "split_drag_drop_right");
      split_create_(side < 0 ? id : target, side < 0 ? target : id, id);
      return true;
    }
    const auto position = drop_position_;
    const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
    const auto b =
        (vertical_ ? CefRefPtr<CefView>(vertical_scroll_) : CefRefPtr<CefView>(tabstrip_))
            ->GetBoundsInScreen();
    CefRect marker;
    const bool valid = drag_order_ == order_ && p.x >= b.x && p.x < b.x + b.width && p.y >= b.y &&
                       p.y < b.y + b.height && !BubbleHit(point) &&
                       (vertical_ || ExternalDropIndex(point, marker, true).has_value());
    const bool changed = drag && valid && drag_preview_order_ != order_;
    const bool clicked = TabHit(tabs_.at(id).select, point);
    if (drag)
      diagnostic_(changed ? "tab_drag_drop_changed"
                  : valid ? "tab_drag_drop_unchanged"
                          : "tab_drag_drop_outside");
    const bool commit = changed && reorder_;
    reorder_wait_ = commit;
    CancelTabDrag(!reorder_wait_);
    if (commit) {
      reorder_(id, position);
      // The existing reorder action posts first; resume only after its projection.
      if (reorder_wait_ && !CefPostTask(TID_UI, base::BindOnce(&NativeChrome::FinishTabReorder,
                                                               CefRefPtr<NativeChrome>(this))))
        FinishTabReorder();
    } else if (!drag && clicked && tab_action_)
      tab_action_(id, TabIntent::Select);
    return true;
  }
  return false;
}
void NativeChrome::FinishTabReorder() {
  reorder_wait_ = false;
  if (!ready_)
    return;
  rows_moving_ = true;
  if (!vertical_pending_)
    StepVerticalMotion();
}
bool NativeChrome::CancelTabDrag(bool restore) {
  if (preview_controller_)
    return preview_controller_->CancelTabDrag(restore);
  ClearAttachedPreview();
  const bool source_window = source_window_drag_;
  const auto source_tab = drag_tab_;
  source_window_drag_ = false;
  const bool floating = floating_pending_ || floating_window_;
  floating_pending_ = false;
  floating_window_ = nullptr;
  if (floating && !source_window && floating_drag_)
    floating_drag_(FloatingAction::Cancel, drag_tab_, {}, 0, {});
  ClearExternalDrag();
  HideSplitPreview();
  if (split_drag_)
    return CancelSplitDrag(restore);
  if (!drag_tab_)
    return false;
  const bool horizontal_drag = !vertical_ && dragging_;
  if (dragging_) {
    if (vertical_ && tabs_.count(drag_tab_))
      tabs_.at(drag_tab_).row_y = drag_top_ + vertical_offset_;
    // Cancellation must restart motion even if the held drag had already settled.
    rows_moving_ = true;
  }
  drag_tab_ = {};
  drag_target_tab_ = {};
  drag_source_generation_ = drag_target_generation_ = 0;
  if (window_)
    window_->RemoveAccelerator(4601);
  dragging_ = false;
  drag_order_.clear();
  drag_preview_order_.clear();
  if (horizontal_drag && restore)
    for (std::size_t i = 0; i < order_.size(); ++i)
      tabstrip_->ReorderChildView(tabs_.at(order_[i]).panel, static_cast<int>(i) + 1);
  if (GetCapture() == caption_hwnd_)
    ReleaseCapture();
  if (source_window && restore) {
    SetWindowPlacement(caption_hwnd_, &source_placement_);
    if (floating_drag_)
      floating_drag_(FloatingAction::WindowCancelled, source_tab, {}, 0, drag_pointer_);
  }
  diagnostic_("tab_drag_ended");
  if (restore) {
    if (vertical_ && vertical_list_ && vertical_list_->IsValid()) {
      if (ready_)
        LayoutVertical();
      else
        LayoutVerticalRows();
    } else if (!vertical_)
      LayoutHorizontalTabs();
    POINT point;
    if (GetCursorPos(&point))
      HoverVertical(point);
    if (rows_moving_ && !vertical_pending_)
      StepVerticalMotion();
    RefreshTabHover();
  }
  return true;
}

bool NativeChrome::DragMember(browser::TabId tab) const {
  return dragging_ && tabs_.count(drag_tab_) &&
         (tab == drag_tab_ || tab == tabs_.at(drag_tab_).split_peer);
}
void NativeChrome::EnableTransfer(TransferEligibility eligibility, TransferDrop drop) {
  transfer_eligibility_ = std::move(eligibility);
  transfer_drop_ = std::move(drop);
}
std::optional<std::size_t> NativeChrome::ExternalDropIndex(POINT point,
                                                           CefRect& indicator,
                                                           bool attached) {
  if (!ready_ || !window_ || !window_->IsEnabled() || menu_open_ || window_->IsFullscreen() ||
      !projected_workspace_ || BubbleHit(point))
    return {};
  const auto strip_view =
      vertical_ ? CefRefPtr<CefView>(vertical_scroll_) : CefRefPtr<CefView>(tabstrip_);
  if (!strip_view || !strip_view->IsDrawn())
    return {};
  const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  auto strip = strip_view->GetBoundsInScreen();
  if (!vertical_) {
    // The whole caption row accepts insertion, except actual click controls.
    for (const auto& [id, control] : controls_) {
      if (!control->IsDrawn() || (actions_.count(id) && (attached || !actions_.at(id).second)))
        continue;
      const auto b = control->GetBoundsInScreen();
      if (p.x >= b.x && p.x < b.x + b.width && p.y >= b.y && p.y < b.y + b.height)
        return {};
    }
  }
  if (strip.width < 2 || strip.height < 2 || p.x < strip.x || p.x >= strip.x + strip.width ||
      p.y < strip.y || p.y >= strip.y + strip.height)
    return {};
  if (vertical_) {
    // Edge autoscroll belongs to the held drag; wheel scrolling still cancels it.
    if (p.y < strip.y + 20)
      ScrollVertical(-12, false);
    else if (p.y >= strip.y + strip.height - 20)
      ScrollVertical(12, false);
  }
  const int pointer = vertical_ ? p.y : p.x;
  int edge = vertical_ ? strip.y : strip.x;
  std::size_t index = 0;
  for (std::size_t i = 0; i < order_.size();) {
    const auto& tab = tabs_.at(order_[i]);
    const bool pair = i + 1 < order_.size() && tab.split_peer == order_[i + 1];
    if (!tab.panel->IsDrawn() && (!pair || !tabs_.at(order_[i + 1]).panel->IsDrawn())) {
      i += pair ? 2 : 1;
      continue;
    }
    auto b = tab.panel->GetBoundsInScreen();
    if (pair) {
      const auto other = tabs_.at(order_[i + 1]).panel->GetBoundsInScreen();
      if (!tab.panel->IsDrawn()) {
        b = other;
      } else if (tabs_.at(order_[i + 1]).panel->IsDrawn()) {
        b.width = std::max(b.x + b.width, other.x + other.width) - std::min(b.x, other.x);
        b.height = std::max(b.y + b.height, other.y + other.height) - std::min(b.y, other.y);
        b.x = std::min(b.x, other.x);
        b.y = std::min(b.y, other.y);
      }
    }
    const int begin = vertical_ ? b.y : b.x;
    const int end = begin + (vertical_ ? b.height : b.width);
    if (pointer < begin + (end - begin) / 2) {
      edge = begin;
      index = i;
      break;
    }
    edge = end;
    i += pair ? 2 : 1;
    index = i;
  }
  edge = std::clamp(edge, vertical_ ? strip.y : strip.x,
                    vertical_ ? strip.y + strip.height - 2 : strip.x + strip.width - 2);
  indicator = vertical_ ? CefRect(strip.x + 4, edge, std::max(2, strip.width - 8), 2)
                        : CefRect(edge, strip.y + 6, 2, std::max(2, strip.height - 12));
  return index;
}
CefRefPtr<CefDictionaryValue> NativeChrome::CaptionDropProbe() {
  const auto result = CefDictionaryValue::Create();
  if (!ready_ || vertical_)
    return result;
  auto probe = [&](CefRefPtr<CefView> view, double fraction) -> std::optional<std::size_t> {
    if (!view || !view->IsDrawn())
      return {};
    const auto b = view->GetBoundsInScreen();
    const auto p = CefDisplay::ConvertScreenPointToPixels(
        CefPoint(b.x + static_cast<int>(b.width * fraction), b.y + b.height / 2));
    CefRect marker;
    return ExternalDropIndex({p.x, p.y}, marker);
  };
  const auto rows = CefListValue::Create();
  for (const auto id : order_) {
    const auto& tab = tabs_.at(id);
    if (!tab.select->IsDrawn())
      continue;
    const auto row = CefDictionaryValue::Create();
    row->SetDouble("tab", static_cast<double>(id.value));
    row->SetInt("before", static_cast<int>(probe(tab.select, .25).value_or(99999)));
    row->SetInt("after", static_cast<int>(probe(tab.select, .75).value_or(99999)));
    row->SetBool("close_rejected", !tab.close->IsDrawn() || !probe(tab.close, .5));
    rows->SetDictionary(rows->GetSize(), row);
  }
  result->SetList("tabs", rows);
  result->SetInt("caption",
                 static_cast<int>(probe(tabstrip_->GetViewForID(14), .5).value_or(99999)));
  result->SetBool("plus_rejected", !probe(controls_.at(201), .5));
  bool controls = true;
  for (int id : {202, 901, 902, 903})
    if (controls_.at(id)->IsDrawn())
      controls &= !probe(controls_.at(id), .5);
  result->SetBool("controls_rejected", controls);
  return result;
}
void NativeChrome::ShowDropIndicator(const CefRect& screen_bounds) {
  if (!transfer_indicator_) {
    auto line = CefPanel::CreatePanel(nullptr);
    line->SetEnabled(false);
    line->SetFocusable(false);
    line->SetBackgroundColor(shell_style::focus);
    transfer_indicator_ = window_->AddOverlayView(line, CEF_DOCKING_MODE_CUSTOM, false);
  }
  CefPoint local(screen_bounds.x, screen_bounds.y);
  if (!transfer_indicator_ || !window_->ConvertPointFromScreen(local))
    return;
  transfer_indicator_->SetBounds(
      CefRect(local.x, local.y, screen_bounds.width, screen_bounds.height));
  transfer_indicator_->SetVisible(true);
}
void NativeChrome::ClearExternalDrag() {
  if (external_target_ && external_target_->transfer_indicator_ &&
      external_target_->transfer_indicator_->IsValid())
    external_target_->transfer_indicator_->SetVisible(false);
  external_target_ = nullptr;
  external_drag_ = external_valid_ = external_detach_ = false;
  SetCursor(LoadCursorW(nullptr, IDC_ARROW));
}
bool NativeChrome::UpdateExternalDrag(POINT point) {
  if (!transfer_drop_ || !transfer_eligibility_)
    return false;
  drag_pointer_ = point;
  auto hit = WindowFromPoint(point);
  auto root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
  const auto floating_hwnd = floating_window_ ? floating_window_->GetWindowHandle() : nullptr;
  if (floating_hwnd &&
      (root == floating_hwnd || (hit && GetAncestor(hit, GA_ROOTOWNER) == floating_hwnd))) {
    // Resolve the visible window beneath our moving presentation in Z order.
    root = GetWindow(floating_hwnd, GW_HWNDNEXT);
    for (; root; root = GetWindow(root, GW_HWNDNEXT)) {
      RECT bounds{};
      if (IsWindowVisible(root) && !IsIconic(root) && GetWindowRect(root, &bounds) &&
          PtInRect(&bounds, point) && GetAncestor(root, GA_ROOTOWNER) != floating_hwnd &&
          !(GetWindowLongPtr(root, GWL_EXSTYLE) & WS_EX_TRANSPARENT))
        break;
    }
    hit = root;
  }
  const auto owner = hit ? GetAncestor(hit, GA_ROOTOWNER) : nullptr;
  if (!floating_pending_ && !floating_window_ &&
      (root == caption_hwnd_ || owner == caption_hwnd_)) {
    const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
    const auto strip =
        (vertical_ ? CefRefPtr<CefView>(vertical_scroll_) : CefRefPtr<CefView>(tabstrip_))
            ->GetBoundsInScreen();
    UpdateSplitPreview(point);
    const bool near_strip = p.x >= strip.x - 32 && p.x < strip.x + strip.width + 32 &&
                            p.y >= strip.y - 32 && p.y < strip.y + strip.height + 32;
    if (near_strip || split_preview_dwell_.side || split_preview_side_) {
      ClearExternalDrag();
      return false;
    }
    root = nullptr;
    hit = nullptr;
  }
  if (external_target_ && external_target_->transfer_indicator_ &&
      external_target_->transfer_indicator_->IsValid())
    external_target_->transfer_indicator_->SetVisible(false);
  external_target_ = nullptr;
  external_drag_ = true;
  external_valid_ = external_detach_ = false;
  std::string reason;
  bool feather = false;
  for (auto* candidate : input_owners_) {
    if ((candidate == this && !floating_window_) ||
        (candidate->caption_hwnd_ != root && candidate->caption_hwnd_ != owner))
      continue;
    feather = true;
    candidate->HoverVertical(point);
    CefRect marker;
    const auto index =
        candidate->ExternalDropIndex(point, marker, candidate == attached_target_.get());
    if (index) {
      external_target_ = candidate;
      external_index_ = *index;
      reason = candidate == this
                   ? std::string{}
                   : transfer_eligibility_(drag_tab_, candidate->projected_workspace_);
      external_valid_ = reason.empty();
      if (external_valid_ && candidate != attached_target_.get())
        candidate->ShowDropIndicator(marker);
    } else {
      const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
      const auto body = candidate->contents_->GetBoundsInScreen();
      // Content means detach, never insertion; controls/toolbars remain rejected.
      if (!candidate->BubbleHit(point) && p.x >= body.x && p.x < body.x + body.width &&
          p.y >= body.y && p.y < body.y + body.height)
        feather = false;
    }
    break;
  }
  if (!feather) {
    MONITORINFO monitor{sizeof(MONITORINFO)};
    const auto display = MonitorFromPoint(point, MONITOR_DEFAULTTONULL);
    // Work-area exclusion keeps taskbars/system edge surfaces out of tab detach.
    if (display && GetMonitorInfoW(display, &monitor) && PtInRect(&monitor.rcWork, point)) {
      reason = transfer_eligibility_(drag_tab_, {});
      external_valid_ = external_detach_ = reason.empty();
    }
  }
  HideSplitPreview();
  if (!floating_window_ && !floating_pending_ && external_valid_ && tabs_.count(drag_tab_)) {
    const auto unit = tabs_.at(drag_tab_).split_peer ? 2U : 1U;
    if (order_.size() == unit) {
      BeginSourceWindowDrag(point);
      if (!source_window_drag_) {
        CancelTabDrag();
        Notice("창을 이동할 수 없어 탭을 그대로 유지했습니다.");
        return true;
      }
    }
  }
  if (!floating_window_ && !floating_pending_ && external_valid_ && floating_drag_) {
    floating_pending_ = true;
    if (!floating_drag_(FloatingAction::Begin, drag_tab_, {}, 0, point))
      floating_pending_ = false;
  }
  if (floating_window_) {
    if (external_valid_ && external_target_) {
      if (floating_drag_)
        floating_drag_(FloatingAction::Preview, drag_tab_, external_target_->projected_workspace_,
                       external_index_, point);
      if (attached_target_ && attached_target_ == external_target_)
        attached_target_->UpdateAttachedTab(point);
    } else {
      if (floating_drag_)
        floating_drag_(FloatingAction::Move, drag_tab_, {}, 0, point);
      if (!attached_target_ && !floating_pending_)
        PositionFloating(floating_window_);
    }
  }
  SetCursor(LoadCursorW(nullptr, external_valid_ ? IDC_ARROW : IDC_NO));
  diagnostic_(external_valid_
                  ? (external_detach_ ? "tab_drag_detach_preview" : "tab_drag_window_preview")
                  : "tab_drag_window_rejected");
  return true;
}
void NativeChrome::ClearAttachedPreview() {
  auto target = attached_target_;
  attached_target_ = nullptr;
  if (target && target.get() != this) {
    target->preview_controller_ = nullptr;
    target->CancelTabDrag();
  }
}
void NativeChrome::AttachmentReady(CefRefPtr<NativeChrome> target) {
  if (!drag_tab_)
    return;
  ClearAttachedPreview();
  attached_target_ = target;
  if (target && target.get() != this) {
    target->preview_controller_ = this;
    target->drag_tab_ = drag_tab_;
    target->dragging_ = true;
    target->drag_order_ = target->order_;
    target->drag_preview_order_ = target->order_;
    target->drag_start_ = drag_pointer_;
    target->drag_tab_grab_ = drag_tab_grab_;
    target->drag_tab_size_ = drag_tab_size_;
  }
  if (target && floating_window_ && floating_window_->GetWindowHandle() != target->caption_hwnd_)
    floating_window_->Hide();
  if (!target && floating_window_) {
    PositionFloating(floating_window_);
    floating_window_->Show();
  }
  if (target)
    target->UpdateAttachedTab(drag_pointer_);
  if (target && target->transfer_indicator_)
    target->transfer_indicator_->SetVisible(false);
  if (IsWindowVisible(caption_hwnd_))
    window_->Activate();
  SetCapture(caption_hwnd_);
  floating_pending_ = false;
  if (GetCapture() != caption_hwnd_)
    CancelTabDrag();
  else if (GetAsyncKeyState(VK_LBUTTON) >= 0)
    TabPointer(WM_LBUTTONUP, drag_pointer_);
  diagnostic_(target ? "tab_drag_attached_preview" : "tab_drag_refloating");
}
void NativeChrome::FloatingReady(CefRefPtr<CefWindow> window) {
  if (!drag_tab_ || !floating_pending_) {
    if (floating_drag_)
      floating_drag_(FloatingAction::Cancel, {}, {}, 0, {});
    return;
  }
  floating_window_ = window;
  PositionFloating(window);
  window_->Activate();
  SetWindowPos(window->GetWindowHandle(), HWND_TOP, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  SetCapture(caption_hwnd_);
  floating_pending_ = false;
  if (GetCapture() != caption_hwnd_)
    CancelTabDrag();
  else {
    diagnostic_("tab_drag_floating_browser_ready");
    // A quick physical release can precede the deferred Views handoff.
    if (GetAsyncKeyState(VK_LBUTTON) >= 0) {
      POINT point{};
      if (GetCursorPos(&point))
        TabPointer(WM_LBUTTONUP, point);
      else
        CancelTabDrag();
    }
  }
}

CefPoint NativeChrome::TabGrab(CefSize size) const {
  return CefPoint(ScaleGrab(drag_tab_grab_.x, drag_tab_size_.width, size.width),
                  ScaleGrab(drag_tab_grab_.y, drag_tab_size_.height, size.height));
}
std::optional<CefRect> NativeChrome::FloatingTabBounds(CefRefPtr<CefWindow> window) const {
  for (const auto* owner : input_owners_)
    if (owner->caption_hwnd_ == window->GetWindowHandle() && owner->tabs_.count(drag_tab_))
      return owner->tabs_.at(drag_tab_).panel->GetBoundsInScreen();
  return {};
}
void NativeChrome::PositionFloating(CefRefPtr<CefWindow> window) {
  RECT bounds{};
  const auto hwnd = window->GetWindowHandle();
  if (!GetWindowRect(hwnd, &bounds))
    return;
  const int old_width = std::max<LONG>(1, drag_window_bounds_.right - drag_window_bounds_.left);
  const int width = bounds.right - bounds.left;
  POINT grab{static_cast<LONG>(static_cast<long long>(drag_window_grab_.x) * width / old_width),
             drag_window_grab_.y};
  if (!source_window_drag_)
    if (const auto b = FloatingTabBounds(window)) {
      const auto offset = TabGrab(CefSize(b->width, b->height));
      const auto point =
          CefDisplay::ConvertScreenPointToPixels(CefPoint(b->x + offset.x, b->y + offset.y));
      grab = {point.x - bounds.left, point.y - bounds.top};
    }
  const auto before = shell_motion::now_ms();
  // Screen physical pixels; do not clamp a moving window to the source/work area.
  SetWindowPos(hwnd, HWND_TOP, drag_pointer_.x - grab.x, drag_pointer_.y - grab.y, 0, 0,
               SWP_NOSIZE | SWP_NOACTIVATE);
  const auto after = shell_motion::now_ms();
  ++drag_window_moves_;
  if (after >= before)
    drag_window_work_max_ = std::max(drag_window_work_max_, after - before);
}

void NativeChrome::BeginSourceWindowDrag(POINT point) {
  if (!GetWindowPlacement(caption_hwnd_, &source_placement_))
    return;
  source_window_drag_ = true;
  floating_window_ = window_;
  drag_pointer_ = point;
  if (floating_drag_)
    floating_drag_(FloatingAction::WindowBegin, drag_tab_, {}, 0, point);
  floating_pending_ = true;
  if (IsZoomed(caption_hwnd_))
    ShowWindow(caption_hwnd_, SW_RESTORE);
  floating_pending_ = false;
  if (IsZoomed(caption_hwnd_)) {
    diagnostic_("tab_drag_source_restore_failed");
    CancelTabDrag();
    return;
  }
  PositionFloating(window_);
  SetCapture(caption_hwnd_);
  if (GetCapture() != caption_hwnd_)
    CancelTabDrag();
  else
    diagnostic_("tab_drag_source_window");
}

void NativeChrome::SettleDragWindow() {
  if (!floating_window_)
    return;
  MONITORINFO monitor{sizeof(MONITORINFO)};
  const auto display = MonitorFromPoint(drag_pointer_, MONITOR_DEFAULTTONEAREST);
  RECT bounds{};
  const auto hwnd = floating_window_->GetWindowHandle();
  if (!display || !GetMonitorInfoW(display, &monitor) || !GetWindowRect(hwnd, &bounds))
    return;
  const LONG caption = std::max<LONG>(32, static_cast<LONG>(32 * scale_));
  const LONG x =
      std::clamp(bounds.left, monitor.rcWork.left - (bounds.right - bounds.left) + caption,
                 monitor.rcWork.right - caption);
  const LONG y = std::clamp(bounds.top, monitor.rcWork.top, monitor.rcWork.bottom - caption);
  SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
}
void NativeChrome::UpdateTabDrag(POINT point) {
  if (!drag_tab_ || !tabs_.count(drag_tab_) || drag_order_ != order_)
    return;
  const auto from =
      CefDisplay::ConvertScreenPointFromPixels(CefPoint(drag_start_.x, drag_start_.y));
  const auto to = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  if (!dragging_) {
    if (std::hypot(to.x - from.x, to.y - from.y) <= 10)
      return;
    dragging_ = true;
    diagnostic_("tab_drag_started");
  }
  const auto source =
      static_cast<std::size_t>(std::find(order_.begin(), order_.end(), drag_tab_) - order_.begin());
  const auto strip =
      (vertical_ ? CefRefPtr<CefView>(vertical_scroll_) : CefRefPtr<CefView>(tabstrip_))
          ->GetBoundsInScreen();
  drop_position_ = source;
  drag_preview_order_ = order_;
  if (UpdateExternalDrag(point)) {
    if (vertical_)
      LayoutVerticalRows();
    else
      LayoutHorizontalTabs();
    return;
  }
  UpdateSplitPreview(point);
  UpdateAttachedTab(point);
}
void NativeChrome::UpdateAttachedTab(POINT point) {
  if (!drag_tab_)
    return;
  const auto to = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
  const auto strip =
      (vertical_ ? CefRefPtr<CefView>(vertical_scroll_) : CefRefPtr<CefView>(tabstrip_))
          ->GetBoundsInScreen();
  const auto original = TabBounds(order_);
  const auto source_bounds = original.at(drag_tab_);
  const auto grab = TabGrab(CefSize(source_bounds.width, source_bounds.height));
  drag_top_ = vertical_ ? source_bounds.y - vertical_offset_ : source_bounds.x;
  CefRect marker;
  const bool inside = to.x >= strip.x && to.x < strip.x + strip.width && to.y >= strip.y &&
                      to.y < strip.y + strip.height &&
                      (vertical_ || ExternalDropIndex(point, marker, true).has_value());
  if (inside) {
    const int pointer = vertical_ ? to.y - strip.y + vertical_offset_ : to.x - strip.x;
    const auto peer = tabs_.at(drag_tab_).split_peer;
    std::size_t insertion = 0;
    for (std::size_t i = 0; i < order_.size();) {
      const auto id = order_[i];
      const bool pair = i + 1 < order_.size() && tabs_.at(id).split_peer == order_[i + 1];
      const std::size_t count = pair ? 2 : 1;
      auto b = original.at(id);
      if (pair) {
        const auto other = original.at(order_[i + 1]);
        b.width = std::max(b.x + b.width, other.x + other.width) - b.x;
        b.height = std::max(b.y + b.height, other.y + other.height) - b.y;
      }
      if (id != drag_tab_ && id != peer) {
        const int center = vertical_ ? b.y + b.height / 2 : b.x + b.width / 2;
        if (pointer < center)
          break;
        insertion += count;
      }
      i += count;
    }
    const std::size_t member_offset = tabs_.at(drag_tab_).split_side > 0 ? 1 : 0;
    drop_position_ = std::min(insertion + member_offset, order_.size() - 1);
    drag_preview_order_ = reorder_preview_(drag_tab_, drop_position_);
    if (vertical_)
      drag_top_ = std::clamp(to.y - strip.y - grab.y, 1 - source_bounds.height,
                             std::max(0, strip.height - 1));
    else
      drag_top_ =
          std::clamp(to.x - strip.x - grab.x, 0, std::max(0, strip.width - source_bounds.width));
  }
  if (vertical_)
    LayoutVerticalRows();
  else
    LayoutHorizontalTabs();
  if (!vertical_pending_)
    StepVerticalMotion();
}

void NativeChrome::ShowAddressMenu() {
  if (!omnibox_ || !omnibox_->HasFocus())
    return;
  const auto b = omnibox_->GetBoundsInScreen();
  const auto point = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x, b.y + b.height));
  AddressMenu({point.x, point.y});
}

void NativeChrome::ShowPageMenu(CefRefPtr<CefMenuModel> source,
                                CefRefPtr<CefRunContextMenuCallback> callback,
                                CefPoint point) {
  CancelSplitMenu();
  const CefRefPtr<NativeChrome> self(this);
  const auto completed = std::make_shared<bool>(false);
  auto delegate = new NativeMenuDelegate(
      [callback, completed](int command) {
        if (!*completed) {
          *completed = true;
          callback->Continue(command, EVENTFLAG_NONE);
        }
      },
      [self, callback, completed](CefRefPtr<CefMenuModel> model) {
        if (!*completed) {
          *completed = true;
          callback->Cancel();
        }
        self->MenuClosed(model);
      });
  auto model = CopyShellMenuModel(source, delegate);
  active_menu_model_ = model;
  menu_open_ = true;
  menu_window_ = ShowShellMenu(window_, MotionEnabled(), model, delegate, point);
}

void NativeChrome::FindMenu(POINT point) {
  CancelSplitMenu();
  HideSuggestions();
  const CefRefPtr<NativeChrome> self(this);
  const auto tab = find_tab_;
  auto delegate = new NativeMenuDelegate(
      [self, tab](int command) {
        if (!self->ready_ || !self->find_visible_ || self->find_tab_ != tab ||
            !self->find_field_->IsEnabled())
          return;
        if (command == CEF_TFC_PASTE && self->action_)
          self->action_(705);
        else if (command > CEF_TFC_UNKNOWN && command < CEF_TFC_NUM_VALUES &&
                 self->find_field_->IsCommandEnabled(
                     static_cast<cef_text_field_commands_t>(command)))
          self->find_field_->ExecuteCommand(static_cast<cef_text_field_commands_t>(command));
      },
      [self](CefRefPtr<CefMenuModel> model) { self->MenuClosed(model); });
  auto model = CefMenuModel::CreateMenuModel(delegate);
  TextMenu(model, find_field_);
  menu_open_ = true;
  active_menu_model_ = model;
  menu_window_ =
      ShowShellMenu(window_, MotionEnabled(), model, delegate,
                    CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y)));
}
void NativeChrome::AddressMenu(POINT point) {
  CancelSplitMenu();
  HideSuggestions();
  const auto tab = active_tab_;
  std::string clipboard;
  if (OpenClipboard(caption_hwnd_)) {
    const auto handle = GetClipboardData(CF_UNICODETEXT);
    const auto bytes = handle ? GlobalSize(handle) : 0;
    if (bytes && bytes <= 32770) {
      if (const auto text = static_cast<const wchar_t*>(GlobalLock(handle))) {
        const auto length = wcsnlen(text, bytes / sizeof(wchar_t));
        if (length < bytes / sizeof(wchar_t))
          clipboard = CefString(std::wstring(text, length)).ToString();
        GlobalUnlock(handle);
      }
    }
    CloseClipboard();
  }
  const auto input = browser::classify_input(clipboard);
  const CefRefPtr<NativeChrome> self(this);
  auto delegate = new NativeMenuDelegate(
      [self, tab, input](int command) {
        if (!self->ready_ || !self->omnibox_->IsEnabled() || self->active_tab_ != tab)
          return;
        if (command == 4600 && input.kind != browser::InputKind::Invalid && self->paste_)
          self->paste_(input.text);
        else if (command > CEF_TFC_UNKNOWN && command < CEF_TFC_NUM_VALUES &&
                 self->omnibox_->IsCommandEnabled(static_cast<cef_text_field_commands_t>(command)))
          self->omnibox_->ExecuteCommand(static_cast<cef_text_field_commands_t>(command));
      },
      [self](CefRefPtr<CefMenuModel> model) { self->MenuClosed(model); });
  auto model = CefMenuModel::CreateMenuModel(delegate);
  TextMenu(model, omnibox_);
  model->AddSeparator();
  model->AddItem(4600,
                 input.kind == browser::InputKind::Search ? "붙여넣고 검색" : "붙여넣고 이동");
  model->SetEnabled(4600, input.kind != browser::InputKind::Invalid);
  menu_open_ = true;
  active_menu_model_ = model;
  menu_window_ =
      ShowShellMenu(window_, MotionEnabled(), model, delegate,
                    CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y)));
}

LRESULT CALLBACK NativeChrome::CaptionProc(HWND hwnd,
                                           UINT message,
                                           WPARAM wparam,
                                           LPARAM lparam,
                                           UINT_PTR,
                                           DWORD_PTR context) {
  CefRefPtr<NativeChrome> self = reinterpret_cast<NativeChrome*>(context);
  if (message == WM_SYSCOMMAND && (wparam & 0xfff0) == SC_CLOSE)
    self->diagnostic_("caption_system_close");
  if (message == WM_CLOSE)
    self->diagnostic_("caption_wm_close");
  if (message == WM_SETTINGCHANGE) {
    self->RefreshMotionPreference();
    if (!self->vertical_pending_)
      self->StepVerticalMotion();
  }
  if (message == WM_NCDESTROY) {
    self->CancelTabDrag();
    self->RemoveCaptionHook();
  }
  auto contains = [](CefRefPtr<CefView> view, POINT point) {
    if (!view || !view->IsVisible() || !view->IsEnabled())
      return false;
    const auto b = view->GetBoundsInScreen();
    const auto tl = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x, b.y));
    const auto br = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x + b.width, b.y + b.height));
    RECT rect{tl.x, tl.y, br.x, br.y};
    return PtInRect(&rect, point) != FALSE;
  };
  if (message == WM_NCLBUTTONDOWN && wparam == HTCAPTION && self->order_.size() == 1 &&
      !self->native_window_moving_ && self->ready_ && !self->menu_open_) {
    POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
    const auto tab = self->order_.front();
    if (self->TabHit(self->tabs_.at(tab).select, point) &&
        !self->TabHit(self->tabs_.at(tab).close, point)) {
      self->native_window_moving_ = true;
      self->native_window_cancelled_ = false;
      if (self->floating_drag_)
        self->floating_drag_(FloatingAction::WindowBegin, tab, {}, 0, point);
      // DefWindowProc owns capture, restore/Snap and cancellation for this move.
      const auto result = DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, lparam);
      self->native_window_moving_ = false;
      GetCursorPos(&point);
      const bool cancelled =
          self->native_window_cancelled_ || (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
      CefRefPtr<NativeChrome> target;
      std::size_t index = 0;
      if (!cancelled && self->transfer_eligibility_ && self->transfer_drop_) {
        auto root = GetAncestor(WindowFromPoint(point), GA_ROOTOWNER);
        if (root == hwnd)
          for (root = GetWindow(hwnd, GW_HWNDNEXT); root; root = GetWindow(root, GW_HWNDNEXT)) {
            RECT bounds{};
            if (IsWindowVisible(root) && !IsIconic(root) && GetWindowRect(root, &bounds) &&
                PtInRect(&bounds, point) &&
                !(GetWindowLongPtr(root, GWL_EXSTYLE) & WS_EX_TRANSPARENT))
              break;
          }
        root = root ? GetAncestor(root, GA_ROOTOWNER) : nullptr;
        for (auto* candidate : input_owners_) {
          if (candidate == self.get() || candidate->caption_hwnd_ != root)
            continue;
          CefRect marker;
          const auto drop = candidate->ExternalDropIndex(point, marker);
          if (drop && self->transfer_eligibility_(tab, candidate->projected_workspace_).empty()) {
            target = candidate;
            index = *drop;
          }
          break;
        }
      }
      const auto workspace = target ? target->projected_workspace_ : browser::WorkspaceId{};
      if (self->floating_drag_)
        self->floating_drag_(
            cancelled ? FloatingAction::WindowCancelled : FloatingAction::WindowSettled, tab,
            workspace, index, point);
      if (target)
        self->transfer_drop_(tab, workspace, index, point);
      return result;
    }
  }
  if (message == WM_KEYDOWN && wparam == VK_ESCAPE && self->CancelTabDrag())
    return 0;
  if (message == WM_CAPTURECHANGED && GetCapture() != self->caption_hwnd_)
    self->resizing_devtools_ = false;
  if (!self->floating_pending_ &&
      ((message == WM_CAPTURECHANGED && GetCapture() != self->caption_hwnd_) ||
       message == WM_CANCELMODE || (message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)))
    if (self->CancelTabDrag())
      self->diagnostic_(message == WM_ACTIVATE ? "tab_drag_cancel_focus"
                                               : "tab_drag_cancel_capture");
  if (message == WM_DPICHANGED || message == WM_ENTERSIZEMOVE || message == WM_SIZE) {
    for (auto* owner : input_owners_)
      if ((owner == self.get() || owner->external_target_.get() == self.get()) &&
          !(message == WM_SIZE && owner->source_window_drag_ && owner->floating_pending_))
        owner->CancelTabDrag();
  }
  if (self->window_ && !self->window_->IsFullscreen()) {
    POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_MOUSEMOVE ||
        message == WM_RBUTTONUP)
      ClientToScreen(hwnd, &point);
    if (message == WM_MOUSEMOVE) {
      TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tracking);
      self->HoverVertical(point);
    } else if (message == WM_MOUSELEAVE || message == WM_NCMOUSEMOVE) {
      GetCursorPos(&point);
      self->HoverVertical(point);
    }
    if (self->DevToolsPointer(message, point) ||
        self->SplitPointer(message, point) || self->TabPointer(message, point))
      return 0;
    if ((message == WM_CONTEXTMENU || message == WM_RBUTTONUP) && self->omnibox_ &&
        ((lparam == -1 && self->omnibox_->HasFocus()) || contains(self->omnibox_, point))) {
      if (lparam == -1) {
        const auto b = self->omnibox_->GetBoundsInScreen();
        const auto p = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x, b.y + b.height));
        point = {p.x, p.y};
      }
      self->AddressMenu(point);
      return 0;
    }
  }
  if ((message == WM_CONTEXTMENU || message == WM_RBUTTONUP || message == WM_NCRBUTTONUP) && self->window_ &&
      !self->window_->IsFullscreen()) {
    POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
    if (message == WM_RBUTTONUP)
      ClientToScreen(hwnd, &point);
    if (lparam == -1)
      GetCursorPos(&point);
    for (const auto& [id, tab] : self->tabs_) {
      if (!tab.panel->IsVisible())
        continue;
      const auto b = tab.panel->GetBoundsInScreen();
      const auto tl = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x, b.y));
      const auto br =
          CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x + b.width, b.y + b.height));
      RECT rect{tl.x, tl.y, br.x, br.y};
      if (PtInRect(&rect, point) && self->TabHit(tab.panel, point)) {
        self->TabMenu(id, point);
        return 0;
      }
    }
    if (self->SurfaceContextMenu(point, true))
      return 0;
  }
  if (message == WM_NCHITTEST) {
    const auto original = DefSubclassProc(hwnd, message, wparam, lparam);
    if ((original != HTCLIENT && original != HTCAPTION) || !self->window_ ||
        self->window_->IsFullscreen() || self->window_->IsMinimized())
      return original;
    const auto b = self->controls_.at(902)->GetBoundsInScreen();
    const auto tl = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x, b.y));
    const auto br = CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x + b.width, b.y + b.height));
    RECT rect{tl.x, tl.y, br.x, br.y};
    POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
    if (PtInRect(&rect, point))
      return HTMAXBUTTON;
    for (int id : {201, 202, 901, 903})
      if (contains(self->controls_.at(id), point))
        return HTCLIENT;
    if (self->order_.size() == 1 &&
        self->TabHit(self->tabs_.at(self->order_.front()).select, point) &&
        !self->TabHit(self->tabs_.at(self->order_.front()).close, point))
      return HTCAPTION;
    return original;
  }
  return DefSubclassProc(hwnd, message, wparam, lparam);
}
void NativeChrome::Detach() {
  Notice("");
  recent_history_ = {};
  list_workspaces_ = {};
  open_workspace_ = {};
  name_workspace_ = {};
  menu_workspaces_.clear();
  open_link_ = {};
  if (menu_window_ && !menu_window_->IsClosed())
    menu_window_->Close();
  menu_window_ = nullptr;
  menu_lock_ = nullptr;
  CancelSplitMenu();
  CancelTabDrag();
  if (transfer_indicator_ && transfer_indicator_->IsValid())
    transfer_indicator_->Destroy();
  transfer_indicator_ = nullptr;
  transfer_eligibility_ = {};
  transfer_drop_ = {};
  if (split_preview_ && split_preview_->IsValid())
    split_preview_->Destroy();
  split_preview_ = nullptr;
  split_preview_view_ = nullptr;
  for (auto& pane : pane_decorations_) {
    for (auto overlay : pane.outline)
      if (overlay && overlay->IsValid())
        overlay->Destroy();
    if (pane.overlay && pane.overlay->IsValid())
      pane.overlay->Destroy();
    pane = {};
  }
  split_preview_panel_ = nullptr;
  split_preview_group_ = nullptr;
  split_preview_icon_ = split_preview_label_ = nullptr;
  divider_ = nullptr;
  divider_host_ = nullptr;
  split_current_ = {};
  split_valid_ = {};
  split_create_ = {};
  split_resize_ = {};
  ready_ = false;
  RestorePointerFocus();
  ClearRetiredTabs();
  RemoveCaptionHook();
  HideDownloads();
  HideSuggestions();
  HideTabPreview();
  read_tab_preview_ = {};
  HideBookmarkEditor();
  if (vertical_overlay_ && vertical_overlay_->IsValid())
    vertical_overlay_->Destroy();
  vertical_overlay_ = nullptr;
  vertical_host_ = nullptr;
  vertical_panel_ = nullptr;
  vertical_scroll_ = nullptr;
  vertical_header_ = nullptr;
  vertical_list_ = nullptr;
  devtools_view_ = nullptr;
  devtools_slot_ = nullptr;
  devtools_separator_ = nullptr;
  body_ = nullptr;
  rail_space_ = nullptr;
  if (find_overlay_ && find_overlay_->IsValid())
    find_overlay_->Destroy();
  find_overlay_ = nullptr;
  find_frame_ = {};
  find_row_ = nullptr;
  find_field_ = nullptr;
  find_result_ = nullptr;
  action_ = {};
  tab_action_ = {};
  reorder_ = {};
  reorder_preview_ = {};
  paste_ = {};
  window_ = nullptr;
  root_ = nullptr;
  main_ = nullptr;
  caption_space_ = nullptr;
  tabstrip_ = nullptr;
  toolbar_ = nullptr;
  bookmark_bar_ = nullptr;
  agent_chip_ = nullptr;
  agent_chip_art_ = nullptr;
  private_indicator_ = nullptr;
  bookmark_overflow_ = nullptr;
  bookmark_buttons_.clear();
  bookmark_action_ = {};
  location_ = nullptr;
  contents_ = nullptr;
  omnibox_ = nullptr;
  location_background_ = nullptr;
  location_row_ = nullptr;
  notice_ = notice_art_ = nullptr;
  tabs_.clear();
  controls_.clear();
  actions_.clear();
}

void NativeChrome::SetBookmarkBar(bool visible) {
  if (bookmark_bar_visible_ == visible)
    return;
  bookmark_bar_visible_ = visible;
  Layout();
}
void NativeChrome::SetBookmarks(
    std::vector<browser::Bookmark> rows,
    const std::function<CefRefPtr<CefImage>(const std::string&)>& icon) {
  bookmark_bar_->RemoveAllChildViews();
  bookmark_buttons_.clear();
  bookmark_paint_ = {};
  const bool visibility_changed = bookmark_rows_.empty() != rows.empty();
  bookmark_rows_ = std::move(rows);
  const auto make_button = [&](CefRefPtr<CefPanel> parent, int id, const CefString& label) {
    auto button = CefLabelButton::CreateLabelButton(this, label);
    button->SetID(id);
    button->SetFontList("Malgun Gothic, 13px");
    button->SetInsets(CefInsets(0, 7, 0, 7));
    button->SetBackgroundColor(0);
    button->SetInkDropEnabled(false);
    button->SetFocusable(true);
    parent->AddChildView(button);
    button->SetInsets(CefInsets(0, 7, 0, 7));
    return button;
  };
  for (std::size_t i = 0; i < bookmark_rows_.size(); ++i) {
    const auto& row = bookmark_rows_[i];
    const auto label = row.title.empty() ? row.url : row.title;
    auto slot = CefPanel::CreatePanel(nullptr);
    slot->SetToFillLayout();
    bookmark_bar_->AddChildView(slot);
    slot->SetBackgroundColor(0);
    auto art = CefLabelButton::CreateLabelButton(this, "");
    art->SetFocusable(false);
    art->SetInkDropEnabled(false);
    slot->AddChildView(art);
    art->SetInsets(CefInsets());
    art->SetVisible(false);
    auto button = make_button(slot, kBookmarkFirst + static_cast<int>(i), label);
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    button->SetAccessibleName(label);
    button->SetTooltipText(label + "\n" + row.url);
    const auto favicon = icon(row.url);
    button->SetImage(CEF_BUTTON_STATE_NORMAL,
                     Image(16, 16, scale_, 808, false, 0, false, {}, 0, true, false, favicon));
    const int width = std::clamp(button->GetPreferredSize().width + 4, 48, 176);
    button->SetMinimumSize(CefSize(width, 0));
    button->SetMaximumSize(CefSize(width, kBookmarkBarHeight));
    bookmark_buttons_.push_back({slot, button, art, favicon, width});
  }
  const auto spacer = CefPanel::CreatePanel(this);
  spacer->SetBackgroundColor(kToolbar);
  bookmark_bar_->AddChildView(spacer);
  bookmark_bar_->GetLayout()->AsBoxLayout()->SetFlexForView(spacer, 1);
  bookmark_overflow_ = make_button(bookmark_bar_, kBookmarkOverflow, "»");
  bookmark_overflow_->SetMinimumSize(CefSize(kBookmarkOverflowWidth, 0));
  bookmark_overflow_->SetMaximumSize(CefSize(kBookmarkOverflowWidth, kBookmarkBarHeight));
  bookmark_overflow_->SetAccessibleName("북마크 더 보기");
  if (visibility_changed)
    Layout();
  else
    LayoutBookmarkBar();
}
void NativeChrome::LayoutBookmarkBar() {
  if (!bookmark_overflow_ || !bookmark_bar_->IsVisible())
    return;
  const auto paint_key = std::pair{scale_, shell_style::dark_mode};
  if (bookmark_paint_ != paint_key) {
    bookmark_paint_ = paint_key;
    constexpr int height = kBookmarkBarHeight - kBookmarkTop - kBookmarkBottom;
    for (auto& item : bookmark_buttons_) {
      const auto favicon = Image(16, 16, scale_, 808, false, 0, false, {}, 0, true, false,
                                 item.icon);
      for (const auto state : {CEF_BUTTON_STATE_NORMAL, CEF_BUTTON_STATE_HOVERED,
                               CEF_BUTTON_STATE_PRESSED}) {
        item.button->SetImage(state, favicon);
        item.button->SetTextColor(state, shell_style::ink);
      }
      item.button->SetInsets(CefInsets(0, 7, 0, 7));
      item.art->SetImage(CEF_BUTTON_STATE_NORMAL,
                        Image(item.width, height, scale_, 817, false, 1, false));
      OnButtonStateChanged(item.button);
    }
  }
  const int available = bookmark_bar_->GetSize().width - 2 * kBookmarkInset;
  int needed = 0;
  for (const auto& item : bookmark_buttons_)
    needed += item.width + kBookmarkGap;
  const bool overflow = !bookmark_buttons_.empty() && needed > available;
  const int limit = available - (overflow ? kBookmarkOverflowWidth + kBookmarkGap : 0);
  int used = 0;
  bookmark_visible_count_ = 0;
  for (const auto& item : bookmark_buttons_) {
    used += item.width + kBookmarkGap;
    const bool fits = used <= limit;
    item.slot->SetVisible(fits);
    if (fits)
      ++bookmark_visible_count_;
  }
  bookmark_overflow_->SetVisible(overflow);
  bookmark_bar_->Layout();
}
void NativeChrome::BookmarkState(bool enabled, bool marked) {
  const bool changed = controls_.at(305)->IsEnabled() != enabled || bookmarked_ != marked;
  bookmarked_ = marked;
  controls_.at(305)->SetEnabled(enabled);
  if (changed)
    PaintControl(305);
  controls_.at(305)->SetAccessibleName(marked ? "이 북마크 수정 (Ctrl+D)"
                                              : "이 페이지를 북마크에 추가 (Ctrl+D)");
  controls_.at(305)->SetTooltipText(marked ? "이 북마크 수정" : "이 페이지를 북마크에 추가");
}
void NativeChrome::ShowBookmarkEditor(
    const browser::Bookmark& row, bool added, bool edit_url, CefRefPtr<CefImage> icon,
    std::function<bool(std::string, std::string, bool)> complete) {
  if (!ready_ || window_->IsFullscreen())
    return;
  HideBookmarkEditor();
  bookmark_complete_ = std::move(complete);
  const auto panel = [](bool horizontal, CefInsets padding, int spacing) {
    auto view = CefPanel::CreatePanel(nullptr);
    view->SetBackgroundColor(0);
    CefBoxLayoutSettings settings;
    settings.horizontal = horizontal;
    settings.cross_axis_alignment = horizontal ? CEF_AXIS_ALIGNMENT_CENTER : CEF_AXIS_ALIGNMENT_STRETCH;
    settings.inside_border_insets = padding;
    settings.between_child_spacing = spacing;
    view->SetToBoxLayout(settings);
    return view;
  };
  const auto label = [&](const CefString& caption, int id, int width, int height) {
    auto view = CefLabelButton::CreateLabelButton(this, caption);
    view->SetID(id);
    view->SetFontList(id == 0 && height == 30 ? "Segoe UI, 17px" : "Segoe UI, 13px");
    view->SetInsets(CefInsets(0, 6, 0, 6));
    view->SetMinimumSize(CefSize(width, height));
    view->SetEnabled(id != 0);
    view->SetFocusable(id != 0);
    view->SetInkDropEnabled(id != 0);
    view->SetBackgroundColor(0);
    for (int state = 0; state < 4; ++state)
      view->SetTextColor(static_cast<cef_button_state_t>(state), shell_style::ink);
    return view;
  };
  bookmark_editor_panel_ = panel(false, CefInsets(10, 12, 10, 12), 8);
  auto top = panel(true, CefInsets(), 8);
  auto logo = label("", 0, 27, 28);
  logo->SetImage(CEF_BUTTON_STATE_DISABLED, Image(16, 16, scale_, icon ? 808 : 809,
      false, 0, false, {}, 0, true, false, icon));
  top->AddChildView(logo);
  auto title = label(added ? "북마크 추가됨" : row.id ? "북마크 수정" : "북마크 추가", 0, 0, 30);
  title->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
  top->AddChildView(title);
  top->GetLayout()->AsBoxLayout()->SetFlexForView(title, 1);
  auto dismiss = label("", kBookmarkDismiss, 30, 30);
  dismiss->SetInsets(CefInsets());
  for (int state = 0; state < 4; ++state)
    dismiss->SetImage(static_cast<cef_button_state_t>(state),
                      Image(30, 30, scale_, 703, false, state == 2 ? 1.0f : state == 1 ? .55f : 0, false));
  dismiss->SetAccessibleName("북마크 편집기 닫기");
  top->AddChildView(dismiss);
  bookmark_editor_panel_->AddChildView(top);
  const auto field = [&](const CefString& caption, const std::string& text) {
    auto line = panel(true, CefInsets(), 8);
    line->AddChildView(label(caption, 0, 46, 32));
    auto input = CefTextfield::CreateTextfield(nullptr);
    input->SetAccessibleName(caption);
    input->SetFontList("Segoe UI, 14px");
    input->SetBackgroundColor(shell_style::field);
    input->SetText(text);
    input->SetFocusable(true);
    line->AddChildView(input);
    line->GetLayout()->AsBoxLayout()->SetFlexForView(input, 1);
    bookmark_editor_panel_->AddChildView(line);
    return input;
  };
  bookmark_name_ = field("이름", row.title);
  if (edit_url) {
    bookmark_address_ = field("주소", row.url);
  } else {
    auto location = panel(true, CefInsets(), 8);
    location->AddChildView(label("저장 위치", 0, 46, 32));
    location->AddChildView(label("북마크바", 0, 0, 32));
    bookmark_editor_panel_->AddChildView(location);
  }
  auto footer = panel(true, CefInsets(4, 0, 0, 0), 8);
  auto spacer = CefPanel::CreatePanel(nullptr);
  spacer->SetBackgroundColor(0);
  footer->AddChildView(spacer);
  footer->GetLayout()->AsBoxLayout()->SetFlexForView(spacer, 1);
  const auto action = [&](int id, const wchar_t* caption) {
    auto slot = CefPanel::CreatePanel(nullptr);
    slot->SetToFillLayout();
    footer->AddChildView(slot);
    slot->SetBackgroundColor(0);
    auto art = CefLabelButton::CreateLabelButton(this, "");
    art->SetFocusable(false);
    art->SetInkDropEnabled(false);
    slot->AddChildView(art);
    art->SetInsets(CefInsets());
    bookmark_action_art_[id] = art;
    art->SetImage(CEF_BUTTON_STATE_NORMAL, Image(70, 36, scale_, 816, false, 0, false));
    auto button = label(caption, id, 70, 36);
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    button->SetMaximumSize(CefSize(70, 36));
    button->SetInkDropEnabled(false);
    slot->AddChildView(button);
    button->SetInsets(CefInsets());
    for (int state = 0; state < 4; ++state)
      button->SetTextColor(static_cast<cef_button_state_t>(state),
                           id == kBookmarkDone ? shell_style::selection_text : shell_style::ink);
    OnButtonStateChanged(button);
  };
  action(kBookmarkDone, row.id ? L"완료" : L"저장");
  if (row.id)
    action(kBookmarkRemove, L"삭제");
  bookmark_editor_panel_->AddChildView(footer);
  bookmark_frame_ = CreateBubble(bookmark_editor_panel_);
  bookmark_editor_ = window_->AddOverlayView(bookmark_frame_.host, CEF_DOCKING_MODE_CUSTOM, true);
  if (!bookmark_editor_ || !bookmark_editor_->IsValid()) {
    HideBookmarkEditor();
    return;
  }
  bookmark_motion_.finish(MotionEnabled() ? -kPopupOffset : 0);
  bookmark_motion_.retarget(0, kPopupOpenMs, shell_motion::Curve::Out, shell_motion::now_ms());
  LayoutBookmarkEditor();
  bookmark_editor_->SetVisible(true);
  for (int id : {kBookmarkDone, kBookmarkRemove})
    if (auto button = bookmark_editor_panel_->GetViewForID(id))
      OnButtonStateChanged(button->AsButton());
  bookmark_name_->RequestFocus();
  bookmark_name_->SelectAll(false);
  StepVerticalMotion();
  diagnostic_("bookmark_editor_opened");
}
void NativeChrome::LayoutBookmarkEditor() {
  if (!bookmark_editor_)
    return;
  if (window_->IsFullscreen()) {
    HideBookmarkEditor();
    return;
  }
  const auto star = controls_.at(305)->GetBoundsInScreen();
  const auto client = window_->GetClientAreaBoundsInScreen();
  const int width = std::min(402, std::max(1, client.width - 16));
  const int right = star.x + star.width - client.x;
  bookmark_anchor_ = CefRect(std::max(8, right - width), star.y + star.height - client.y + 5,
                             width, 204);
  PositionPopup(bookmark_editor_, bookmark_anchor_, bookmark_motion_, shell_motion::now_ms());
  LayoutBubble(bookmark_frame_, bookmark_editor_panel_, bookmark_anchor_);
}
void NativeChrome::FinishBookmarkEditor(bool remove) {
  if (!bookmark_complete_)
    return;
  const auto complete = bookmark_complete_;
  const auto address = bookmark_address_ ? bookmark_address_->GetText().ToString() : "";
  if (complete(bookmark_name_->GetText().ToString(), address, remove))
    HideBookmarkEditor();
}
void NativeChrome::HideBookmarkEditor() {
  bookmark_action_art_.clear();
  bookmark_complete_ = {};
  if (bookmark_editor_ && bookmark_editor_->IsValid()) {
    bookmark_editor_->Destroy();
    diagnostic_("bookmark_editor_closed");
  }
  bookmark_editor_ = nullptr;
  bookmark_frame_ = {};
  bookmark_anchor_ = {};
  bookmark_motion_.finish(0);
  bookmark_editor_panel_ = nullptr;
  bookmark_name_ = bookmark_address_ = nullptr;
}
void NativeChrome::HideSuggestions() {
  suggestion_action_ = {};
  if (suggestions_ && suggestions_->IsValid()) {
    suggestions_->Destroy();
    diagnostic_("suggestions_host_destroyed");
  }
  suggestions_ = nullptr;
  suggestion_frame_ = {};
  suggestion_panel_ = nullptr;
  suggestion_rows_.clear();
  suggestion_row_count_ = 0;
  selected_suggestion_ = -1;
  if (ready_)
    LayoutSplitFocus();
}
void NativeChrome::SelectSuggestion(int selected) {
  if (!suggestions_ || selected == selected_suggestion_)
    return;
  const auto previous = std::exchange(selected_suggestion_, selected);
  for (int index : {previous, selected})
    if (index >= 0 && static_cast<std::size_t>(index) < suggestion_row_count_)
      PaintSuggestion(index);
}
void NativeChrome::PaintSuggestion(std::size_t index) {
  auto& row = suggestion_rows_[index];
  const bool selected = static_cast<int>(index) == selected_suggestion_;
  const auto background = selected ? shell_style::suggestion_selected : shell_style::suggestion_hover;
  const int width = row.panel->GetSize().width;
  const bool visible = width > 24 && (selected || row.hovered);
  row.panel->SetBackgroundColor(visible ? background : shell_style::suggestion_surface);
  if (row.art->IsVisible() != visible)
    row.art->SetVisible(visible);
  const auto paint = std::tuple{width, scale_, shell_style::suggestion_surface, selected};
  if (visible && row.paint != paint) {
    row.paint = paint;
    row.art->SetImage(CEF_BUTTON_STATE_NORMAL,
        Image(width, shell_style::row, scale_, 5305, selected, 0, false));
  }
}
void NativeChrome::LayoutSuggestions() {
  // Hosting/theme attachment resets the Panel background, including its bottom inset.
  suggestion_panel_->SetBackgroundColor(shell_style::suggestion_surface);
  suggestion_panel_->Layout();
  for (std::size_t index = 0; index < suggestion_rows_.size(); ++index) {
    auto& row = suggestion_rows_[index];
    if (!row.panel->IsVisible())
      continue;
    const int remove = row.removable ? 32 : 0;
    const int width = std::max(0, row.panel->GetSize().width - remove);
    const int text_x = std::min(width, shell_style::suggestion_text_x);
    const auto columns = shell_style::suggestion_widths(
        width - text_x - shell_style::suggestion_right, row.title_width,
        row.has_description ? row.description_width : 0);
    auto size = [](CefRefPtr<CefLabelButton> part, int width) {
      part->SetVisible(width > 0);
      if (width > 0) {
        part->SetMinimumSize(CefSize(width, shell_style::row));
        part->SetMaximumSize(CefSize(width, shell_style::row));
      }
    };
    size(row.icon, text_x);
    row.icon->SetInsets(CefInsets(0, 4, 0, 0));
    size(row.title, columns.description ? columns.title : width - text_x);
    size(row.separator, columns.separator);
    // The final visible text component owns the remaining row hit area.
    size(row.description,
         columns.description ? width - text_x - columns.title - columns.separator : 0);
    size(row.remove, remove);
    row.panel->Layout();
    PaintSuggestion(index);
  }
}
void NativeChrome::Suggestions(const std::vector<browser::Suggestion>& rows,
                               int selected,
                               SuggestionAction action,
                               bool retain_tail) {
  if (rows.empty() || !window_ || window_->IsFullscreen()) {
    HideSuggestions();
    return;
  }
  if (!suggestions_) {
    suggestion_panel_ = CefPanel::CreatePanel(nullptr);
    CefBoxLayoutSettings vertical;
    vertical.horizontal = false;
    vertical.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    vertical.inside_border_insets = CefInsets(0, 0, shell_style::suggestion_bottom, 0);
    suggestion_panel_->SetToBoxLayout(vertical);
    suggestion_panel_->SetBackgroundColor(shell_style::suggestion_surface);
    // Nonactivating and tightly bounded: only visible result rows intercept input.
    suggestion_frame_ = CreateBubble(suggestion_panel_);
    suggestions_ = window_->AddOverlayView(suggestion_frame_.host, CEF_DOCKING_MODE_CUSTOM, false);
    if (!suggestions_ || !suggestions_->IsValid())
      throw std::runtime_error("suggestion hosting failed");
    diagnostic_("suggestions_host_created");
  }
  suggestion_action_ = {};
  suggestion_row_count_ = retain_tail ? std::max(suggestion_row_count_, rows.size()) : rows.size();
  const auto previous_selection = std::exchange(selected_suggestion_, selected);
  if (previous_selection >= 0 && static_cast<std::size_t>(previous_selection) < suggestion_rows_.size())
    PaintSuggestion(previous_selection);
  while (suggestion_rows_.size() < rows.size()) {
    SuggestionRow row;
    row.panel = CefPanel::CreatePanel(this);
    row.panel->SetID(5200 + static_cast<int>(suggestion_rows_.size()));
    CefBoxLayoutSettings horizontal;
    horizontal.horizontal = true;
    horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    row.panel->SetToFillLayout();
    row.art = CefLabelButton::CreateLabelButton(this, "");
    row.art->SetFocusable(false);
    row.art->SetInkDropEnabled(false);
    row.art->SetVisible(false);
    row.panel->AddChildView(row.art);
    row.art->SetInsets(CefInsets());
    row.content = CefPanel::CreatePanel(nullptr);
    row.content->SetToBoxLayout(horizontal);
    row.panel->AddChildView(row.content);
    auto part = [&](const std::string& text, bool secondary) {
      auto b = CefLabelButton::CreateLabelButton(this, text);
      b->SetID(5000 + static_cast<int>(suggestion_rows_.size()));
      b->SetFocusable(false);
      b->SetInkDropEnabled(false);
      b->SetFontList("Segoe UI, 14px");
      b->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
      for (int state = 0; state < 4; ++state)
        b->SetTextColor(static_cast<cef_button_state_t>(state),
                        secondary ? shell_style::suggestion_url : shell_style::ink);
      row.content->AddChildView(b);
      b->SetInsets(CefInsets());
      return b;
    };
    row.icon = part("", false);
    row.icon->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    row.icon->SetInsets(CefInsets(0, 4, 0, 0));
    row.title = part(" ", false);
    row.separator = part("—", true);
    row.separator->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    row.description = part(" ", true);
    row.remove = part("×", false);
    row.remove->SetID(5010 + static_cast<int>(suggestion_rows_.size()));
    row.remove->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    row.remove->SetAccessibleName("최근 검색어 삭제");
    row.remove->SetTooltipText("최근 검색어 삭제 (Shift+Delete)");
    row.remove->SetVisible(false);
    suggestion_rows_.push_back(row);
    suggestion_panel_->AddChildView(row.panel);
  }
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const auto& row = rows[i];
    std::string sources;
    if (row.open_tab)
      sources += "열린 탭 · ";
    if (row.bookmark)
      sources += "북마크 · ";
    if (row.history)
      sources += "방문 기록 · ";
    if (sources.empty())
      sources = row.search ? "검색 · " : "이동 · ";
    auto& view = suggestion_rows_[i];
    const bool input = row.search || (!row.history && !row.bookmark && !row.open_tab);
    const auto title = input || row.title.empty() ? row.text : row.title;
    auto address = input ? std::string{} : row.text.substr(row.text.find("://") + 3);
    if (row.match != "exact" && row.match != "prefix")
      address.resize(std::min(address.size(), address.find_first_of("?#")));
    const auto description = input ? row.title : row.text == title ? std::string{} : address;
    view.title->SetText(title.empty() ? " " : title);
    // Pinned CEF rejects empty SetText; hidden content must not keep a previous URL.
    view.description->SetText(description.empty() ? " " : description);
    view.has_description = !description.empty();
    view.removable = row.match == "recent-search";
    view.panel->SetBackgroundColor(0);
    view.content->SetBackgroundColor(0);
    view.art->SetBackgroundColor(0);
    for (auto part : {view.icon, view.title, view.separator, view.description, view.remove})
      part->SetBackgroundColor(0);
    for (auto part : {view.title, view.description}) {
      part->SetMinimumSize(CefSize());
      part->SetMaximumSize(CefSize());
    }
    view.title_width = view.title->GetPreferredSize().width;
    view.description_width = view.description->GetPreferredSize().width;
    view.icon_id = row.search      ? 5300
                   : row.open_tab   ? 5301
                   : row.bookmark ? 5302
                   : row.history  ? 808
                                  : 5304;
    auto icon = !input && history_icon_ ? history_icon_(row.text) : nullptr;
    icon = icon ? Image(16, 16, scale_, 8351, false, 0, false, {}, 0, true, false, icon)
                : Image(16, 16, scale_, view.icon_id, false, 0, false);
    for (int state = 0; state < 4; ++state)
      view.icon->SetImage(static_cast<cef_button_state_t>(state), icon);
    for (auto part : {view.icon, view.title, view.separator, view.description}) {
      part->SetAccessibleName(sources + title + (description.empty() ? "" : ", " + description));
      part->SetTooltipText(sources + title + "\n" + description +
                           "\n↑ / ↓ 선택 · 입력 끝에서 → 채우기 · Enter 열기");
    }
    PaintSuggestion(i);
  }
  suggestion_action_ = std::move(action);
  Layout();
  if (suggestions_ && !suggestions_->IsVisible())
    suggestions_->SetVisible(true);
  LayoutSplitFocus();
}

void NativeChrome::DownloadIndicator(const std::vector<browser::DownloadItem>& items,
                                     bool enabled) {
  auto button = controls_.at(306);
  const auto active = std::count_if(items.begin(), items.end(), [](const auto& x) {
    return x.observable && !browser::download_terminal(x.state);
  });
  double received = 0, total = 0;
  bool unknown = false;
  for (const auto& item : items) {
    if (!item.observable || browser::download_terminal(item.state))
      continue;
    unknown |= item.total <= 0;
    received += static_cast<double>(item.received);
    total += static_cast<double>(std::max<std::int64_t>(0, item.total));
  }
  const int percent =
      unknown || !total ? -1 : static_cast<int>(100 * std::clamp(received / total, 0.0, 1.0));
  const bool changed =
      download_count_ != active || download_percent_ != percent || button->IsEnabled() != enabled;
  download_count_ = static_cast<int>(active);
  download_percent_ = percent;
  button->SetEnabled(enabled);
  if (changed) {
    PaintControl(306);
    download_badge_->SetVisible(active != 0);
    if (active)
      download_badge_->SetText(active > 9 ? "9+" : std::to_string(active));
  }
  button->SetAccessibleName(active ? "다운로드 " + std::to_string(active) + "개 진행 중"
                                   : "다운로드");
  button->SetTooltipText("다운로드");
}
void NativeChrome::HideDownloads() {
  if (downloads_ && downloads_->IsValid())
    downloads_->Destroy();
  downloads_ = nullptr;
  download_motion_.finish(0);
    bookmark_motion_.finish(0);
  download_anchor_ = {};
  download_frame_ = {};
  download_panel_ = download_list_ = nullptr;
  download_scroll_ = nullptr;
  download_items_.clear();
  download_rows_.clear();
  download_empty_ = download_title_ = download_all_ = download_close_ = nullptr;
  download_cancel_ = {};
  if (window_ && controls_.count(306))
    PaintControl(306);
}
void NativeChrome::Downloads(const std::vector<browser::DownloadItem>& items,
                             std::function<void(browser::DownloadId)> cancel) {
  if (!window_ || window_->IsFullscreen())
    return;
  download_items_ = items;
  download_cancel_ = std::move(cancel);
  auto label = [&](const std::string& text, bool secondary) {
    auto b = CefLabelButton::CreateLabelButton(this, text);
    b->SetFontList(secondary ? "Segoe UI, 11px" : "Segoe UI, 13px");
    b->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    b->SetInsets(CefInsets());
    b->SetBackgroundColor(0);
    b->SetEnabled(false);
    b->SetFocusable(false);
    for (int state = 0; state < 4; ++state)
      b->SetTextColor(static_cast<cef_button_state_t>(state),
                      secondary ? shell_style::muted : shell_style::ink);
    return b;
  };
  if (!downloads_) {
    if (MotionEnabled()) {
      download_motion_.finish(-kPopupOffset);
      download_motion_.retarget(0, kPopupOpenMs, shell_motion::Curve::Out, shell_motion::now_ms());
    }
    download_panel_ = CefPanel::CreatePanel(this);
    download_panel_->SetID(27);
    download_panel_->SetBackgroundColor(shell_style::popup);
    CefBoxLayoutSettings vertical;
    vertical.horizontal = false;
    vertical.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    auto panel_layout = download_panel_->SetToBoxLayout(vertical);
    auto header = CefPanel::CreatePanel(this);
    header->SetID(6200);
    header->SetBackgroundColor(shell_style::popup);
    CefBoxLayoutSettings horizontal;
    horizontal.horizontal = true;
    horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
    horizontal.inside_border_insets = CefInsets(4, 15, 4, 11);
    auto header_layout = header->SetToBoxLayout(horizontal);
    download_panel_->AddChildView(header);
    download_title_ = label("최근 다운로드", false);
    download_title_->SetFontList("Segoe UI, Medium 16px");
    header->AddChildView(download_title_);
    header_layout->SetFlexForView(download_title_, 1);
    download_close_ = label("", false);
    download_close_->SetID(6002);
    download_close_->SetAccessibleName("닫기");
    download_close_->SetEnabled(true);
    download_close_->SetFocusable(true);
    download_close_->SetInkDropEnabled(false);
    download_close_->SetMinimumSize(CefSize(28, 28));
    download_close_->SetMaximumSize(CefSize(28, 28));
    header->AddChildView(download_close_);
    download_all_ = label("전체 다운로드 보기", false);
    download_all_->SetID(316);
    download_all_->SetAccessibleName("전체 다운로드 보기 (Ctrl+J)");
    download_all_->SetEnabled(true);
    download_all_->SetFocusable(true);
    download_all_->SetInkDropEnabled(true);
    download_all_->SetMinimumSize(CefSize(1, 40));
    download_all_->SetMaximumSize(CefSize(0, 40));
    download_all_->SetInsets(CefInsets(0, 15, 0, 15));
    download_scroll_ = CefScrollView::CreateScrollView(nullptr);
    download_scroll_->SetBackgroundColor(shell_style::popup);
    download_panel_->AddChildView(download_scroll_);
    panel_layout->SetFlexForView(download_scroll_, 1);
    download_panel_->AddChildView(download_all_);
    download_list_ = CefPanel::CreatePanel(this);
    download_list_->SetID(6201);
    download_list_->SetBackgroundColor(shell_style::popup);
    download_list_->SetToBoxLayout(vertical);
    download_scroll_->SetContentView(download_list_);
    download_empty_ = label("다운로드한 파일이 여기에 표시됩니다.", true);
    download_empty_->SetMinimumSize(CefSize(1, 52));
    download_empty_->SetMaximumSize(CefSize(0, 52));
    download_empty_->SetInsets(CefInsets(0, 15, 0, 15));
    download_list_->AddChildView(download_empty_);
    download_frame_ = CreateBubble(download_panel_);
    downloads_ = window_->AddOverlayView(download_frame_.host, CEF_DOCKING_MODE_CUSTOM, true);
    if (!downloads_ || !downloads_->IsValid())
      throw std::runtime_error("Download overlay hosting failed");
  }
  download_empty_->SetVisible(items.empty());
  while (download_rows_.size() < items.size()) {
    const auto i = download_rows_.size();
    DownloadRow row;
    row.panel = CefPanel::CreatePanel(this);
    row.panel->SetID(70000 + static_cast<int>(i));
    row.panel->SetBackgroundColor(shell_style::popup);
    CefBoxLayoutSettings vertical;
    vertical.horizontal = false;
    vertical.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    vertical.inside_border_insets = CefInsets(8, 15, 8, 15);
    vertical.between_child_spacing = 8;
    row.panel->SetToBoxLayout(vertical);
    row.top = CefPanel::CreatePanel(nullptr);
    row.top->SetBackgroundColor(0);
    CefBoxLayoutSettings horizontal;
    horizontal.horizontal = true;
    horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
    horizontal.between_child_spacing = 12;
    auto top_layout = row.top->SetToBoxLayout(horizontal);
    row.panel->AddChildView(row.top);
    row.text = CefPanel::CreatePanel(nullptr);
    row.text->SetBackgroundColor(0);
    CefBoxLayoutSettings text_layout;
    text_layout.horizontal = false;
    text_layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    row.text->SetToBoxLayout(text_layout);
    row.icon = label("", false);
    row.name = label("", false);
    row.name->SetFontList("Segoe UI, Medium 13px");
    row.status = label("", true);
    row.cancel = label("", false);
    row.cancel->SetID(60000 + static_cast<int>(i));
    row.cancel->SetEnabled(true);
    row.cancel->SetFocusable(true);
    row.cancel->SetInkDropEnabled(false);
    row.icon->SetMinimumSize(CefSize(28, 28));
    row.icon->SetMaximumSize(CefSize(28, 28));
    row.name->SetMinimumSize(CefSize(1, 20));
    row.name->SetMaximumSize(CefSize(0, 20));
    row.status->SetMinimumSize(CefSize(1, 16));
    row.status->SetMaximumSize(CefSize(0, 16));
    row.cancel->SetMinimumSize(CefSize(28, 28));
    row.cancel->SetMaximumSize(CefSize(28, 28));
    row.top->AddChildView(row.icon);
    row.top->AddChildView(row.text);
    row.top->AddChildView(row.cancel);
    top_layout->SetFlexForView(row.text, 1);
    row.text->AddChildView(row.name);
    row.text->AddChildView(row.status);
    row.track = CefPanel::CreatePanel(this);
    row.track->SetID(64000 + static_cast<int>(i));
    row.track->SetBackgroundColor(shell_style::field);
    CefBoxLayoutSettings progress_layout;
    progress_layout.horizontal = true;
    row.track->SetToBoxLayout(progress_layout);
    row.progress = CefPanel::CreatePanel(this);
    row.progress->SetID(65000 + static_cast<int>(i));
    row.progress->SetBackgroundColor(shell_style::progress);
    row.track->AddChildView(row.progress);
    row.panel->AddChildView(row.track);
    download_list_->AddChildView(row.panel);
    download_rows_.push_back(std::move(row));
  }
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto& item = items[i];
    auto& row = download_rows_[i];
    const auto name = item.destination.empty()
                          ? item.suggested_name
                          : item.destination.substr(item.destination.find_last_of("/\\") + 1);
    const auto full = browser::download_text(item);
    auto status = full.substr(0, full.find('\n'));
    const auto separator = status.find(" · ");
    if (separator != std::string::npos)
      status.erase(0, separator + std::string(" · ").size());
    row.name->SetText(name);
    row.name->SetAccessibleName(name);
    row.name->SetTooltipText(name);
    row.status->SetText(status);
    row.status->SetAccessibleName(status);
    row.status->SetTooltipText(full);
    row.cancel->SetAccessibleName(item.observable ? "취소 · " + name
                                                  : "취소 요청 · 상태 확인 불가 · " + name);
    row.cancel->SetTooltipText(item.observable ? "취소" : "취소 요청 (상태 확인 불가)");
    row.cancel->SetVisible(!browser::download_terminal(item.state));
    row.cancel->SetEnabled(!item.cancel_requested);
    row.track->SetVisible(item.observable && item.state == browser::DownloadState::InProgress);
    row.progress->SetVisible(item.total <= 0 || item.received > 0);
    row.panel->InvalidateLayout();
  }
  Layout();
  if (!downloads_->IsVisible()) {
    downloads_->SetVisible(true);
    if (keyboard_focus_)
      download_all_->RequestFocus();
    StepVerticalMotion();
  }
  PaintControl(306);
}
void NativeChrome::LayoutDownloads() {
  if (!download_panel_ || !download_scroll_ || laying_downloads_)
    return;
  laying_downloads_ = true;
  download_panel_->Layout();
  download_title_->GetParentView()->AsPanel()->Layout();
  int content_height = download_items_.empty() ? 52 : 0;
  for (const auto& row : download_rows_)
    content_height += GetPreferredSize(row.panel).height;
  const int width = std::max(1, download_scroll_->GetVisibleContentRect().width);
  download_list_->SetSize(CefSize(width, std::max(1, content_height)));
  download_list_->Layout();
  for (std::size_t i = 0; i < download_rows_.size(); ++i) {
    auto& row = download_rows_[i];
    row.panel->Layout();
    row.top->Layout();
    row.text->Layout();
    row.track->Layout();
    PaintDownloadRow(i);
  }
  for (int state = 0; state < 4; ++state)
    download_close_->SetImage(static_cast<cef_button_state_t>(state),
                              Image(28, 28, scale_, 703, false,
                                    state == 1   ? 0.55f
                                    : state == 2 ? 1.0f
                                                 : 0,
                                    false));
  laying_downloads_ = false;
}
void NativeChrome::PaintDownloadRow(std::size_t index) {
  if (index >= download_rows_.size())
    return;
  auto& row = download_rows_[index];
  const auto& item = download_items_.at(index);
  const int icon = item.state == browser::DownloadState::Completed     ? 5401
                   : item.state == browser::DownloadState::Interrupted ? 5402
                   : item.state == browser::DownloadState::Cancelled   ? 5403
                                                                       : 5400;
  const auto image = Image(28, 28, scale_, icon, false, 0, false);
  for (int state = 0; state < 4; ++state) {
    row.icon->SetImage(static_cast<cef_button_state_t>(state), image);
    row.cancel->SetImage(
        static_cast<cef_button_state_t>(state),
        Image(28, 28, scale_, 703, false,
              state == 1   ? 0.55f
              : state == 2 ? 1.0f
                           : 0,
              false, {}, 0, row.cancel->IsEnabled(), false, nullptr, false, 0, false, false, false,
              false, keyboard_focus_ && row.cancel->HasFocus()));
  }
}
