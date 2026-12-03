#include "native_menu.h"
#include "include/base/cef_callback.h"
#include "style.h"
#include "motion.h"

#include "include/views/cef_box_layout.h"
#include "include/views/cef_button_delegate.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_scroll_view.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_textfield_delegate.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"

#include <dwmapi.h>
#include <objidl.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <tuple>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#pragma warning(push)
#pragma warning(disable : 4458)
#include <gdiplus.h>
#pragma warning(pop)

namespace {
constexpr int kMenuRowHeight = 32;
constexpr int kZoomRowHeight = 40;
constexpr int kZoomTitle = 28102;
constexpr int kDividerLine = 28103;
constexpr int kMenuShortcut = 40000;
constexpr int kLabelInset = 28;
constexpr int kEndInset = 16;
constexpr int kAcceleratorGap = 16;

class Menu;
std::vector<Menu*> menus;
struct Family {
  HWND parent = nullptr;
  CefRefPtr<CefWindow> parent_window;
  CefRefPtr<CefMenuModel> model;
  CefRefPtr<CefMenuModelDelegate> delegate;
  std::function<void(int, POINT)> context;
  std::map<int, CefRefPtr<CefImage>> icons;
  int open_page_command = -1;
  std::vector<CefRefPtr<CefWindow>> windows;
  bool closing = false;
  bool notified = false;
  bool restore_focus = false;
  bool animate = false;
  std::function<void()> after_close;
  void Close() {
    if (closing)
      return;
    closing = true;
    const auto owned = windows;
    for (const auto& window : owned)
      if (!window->IsClosed())
        window->Close();
  }
};
std::vector<std::weak_ptr<Family>> families;
std::wstring label(CefRefPtr<CefMenuModel> model, int index) {
  const auto raw = model->GetLabelAt(index).ToWString();
  std::wstring result;
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == L'&') {
      if (i + 1 < raw.size() && raw[i + 1] == L'&')
        ++i;
      else
        continue;
    }
    result += raw[i];
  }
  return result;
}
std::wstring shortcut(CefRefPtr<CefMenuModel> model, int index) {
  int key = 0;
  bool shift = false, control = false, alt = false;
  if (!model->GetAcceleratorAt(index, key, shift, control, alt))
    return {};
  std::wstring text = control ? L"Ctrl+" : L"";
  if (alt)
    text += L"Alt+";
  if (shift)
    text += L"Shift+";
  if (key >= VK_F1 && key <= VK_F24)
    return text + L"F" + std::to_wstring(key - VK_F1 + 1);
  if (key == VK_ESCAPE)
    return text + L"Esc";
  return text + (key == VK_OEM_MINUS ? L"−" : key == VK_OEM_PLUS ? L"+" : std::wstring(1, key));
}
CefRefPtr<CefImage> RowImage(int width,
                             int height,
                             double scale,
                             bool enabled,
                             bool selected,
                             bool checked,
                             bool submenu,
                             bool opens_page,
                             CefRefPtr<CefImage> favicon) {
  const int pw = static_cast<int>(std::ceil(width * scale));
  const int ph = static_cast<int>(std::ceil(height * scale));
  std::vector<unsigned char> bytes(pw * ph * 4);
  Gdiplus::Bitmap bitmap(pw, ph, pw * 4, PixelFormat32bppPARGB, bytes.data());
  Gdiplus::Graphics g(&bitmap);
  g.ScaleTransform(static_cast<float>(scale), static_cast<float>(scale));
  g.Clear(Gdiplus::Color(0));
  if (selected && enabled) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath corners;
    corners.AddRectangle(Gdiplus::Rect(-1, -1, width + 2, height + 2));
    corners.StartFigure();
    corners.AddArc(0, 0, 8, 8, 180, 90);
    corners.AddArc(width - 8, 0, 8, 8, 270, 90);
    corners.AddArc(width - 8, height - 8, 8, 8, 0, 90);
    corners.AddArc(0, height - 8, 8, 8, 90, 90);
    corners.CloseFigure();
    Gdiplus::SolidBrush fill{Gdiplus::Color(shell_style::popup)};
    g.FillPath(&fill, &corners);
  }
  if (favicon) {
    int icon_width = 0, icon_height = 0;
    const auto pixels = favicon->GetAsBitmap(static_cast<float>(scale), CEF_COLOR_TYPE_BGRA_8888,
        CEF_ALPHA_TYPE_PREMULTIPLIED, icon_width, icon_height);
    if (pixels && icon_width > 0 && icon_height > 0) {
      std::vector<unsigned char> icon(pixels->GetSize());
      pixels->GetData(icon.data(), icon.size(), 0);
      Gdiplus::Bitmap image(icon_width, icon_height, icon_width * 4, PixelFormat32bppPARGB,
                            icon.data());
      g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
      g.DrawImage(&image, 6, (height - 16) / 2, 16, 16);
    }
  }
  Gdiplus::Pen pen(Gdiplus::Color(enabled ? shell_style::ink : shell_style::disabled), 1.4f);
  g.TranslateTransform(0, (height - kMenuRowHeight) / 2.0f);
  if (checked) {
    Gdiplus::PointF points[3]{{10, 16}, {13, 19}, {19, 12}};
    g.DrawLines(&pen, points, 3);
  }
  if (opens_page) {
    const float x = width - 23.0f;
    Gdiplus::PointF box[]{{x + 5, 11}, {x, 11}, {x, 22}, {x + 11, 22}, {x + 11, 17}};
    Gdiplus::PointF arrow[]{{x + 7, 10}, {x + 12, 10}, {x + 12, 15}};
    g.DrawLines(&pen, box, 5);
    g.DrawLines(&pen, arrow, 3);
    g.DrawLine(&pen, x + 5, 17.0f, x + 12, 10.0f);
  } else if (submenu) {
    g.DrawLine(&pen, width - 17.0f, 12.0f, width - 13.0f, 16.0f);
    g.DrawLine(&pen, width - 13.0f, 16.0f, width - 17.0f, 20.0f);
  }
  auto image = CefImage::CreateImage();
  g.Flush(Gdiplus::FlushIntentionSync);
  if (!image->AddBitmap(static_cast<float>(scale), pw, ph, CEF_COLOR_TYPE_BGRA_8888,
                        CEF_ALPHA_TYPE_PREMULTIPLIED, bytes.data(), bytes.size()))
    return nullptr;
  return image;
}
class ShellDialog final : public CefWindowDelegate, public CefButtonDelegate,
                          public CefTextfieldDelegate {
 public:
  ShellDialog(CefRefPtr<CefWindow> parent,
              const CefString& title,
              std::vector<CefString> detail,
              const CefString& accept,
              const CefString& cancel,
              std::function<void(bool)> complete,
              std::function<void(std::string)> name_complete = {},
              const CefString& name = {})
      : parent_(parent), title_(title), detail_(std::move(detail)), accept_(accept),
        cancel_(cancel), complete_(std::move(complete)), name_complete_(std::move(name_complete)),
        name_(name) {}

  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  bool CanResize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow>) override { return false; }
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* menu, bool*) override {
    *menu = false;
    return parent_;
  }
  bool IsWindowModalDialog(CefRefPtr<CefWindow>) override { return true; }
  void OnThemeChanged(CefRefPtr<CefView> view) override {
    if (view->AsButton() && view->AsButton()->IsEnabled())
      view->SetBackgroundColor(0);
    else if (!view->AsTextfield())
      view->SetBackgroundColor(shell_style::popup);
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    if (view->GetID() == 3)
      return CefSize(kWidth - 48, 36);
    if (view->GetID() == 4)
      return CefSize(96, 36);
    return CefSize();
  }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override {
    const auto parent = parent_->GetBoundsInScreen();
    return CefRect(parent.x + (parent.width - kWidth) / 2, parent.y + 72, kWidth,
                   122 + 22 * static_cast<int>(detail_.size()) + (name_complete_ ? 40 : 0));
  }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window;
    window->SetTitle(title_);
    window->SetBackgroundColor(shell_style::popup);
    CefBoxLayoutSettings content;
    content.horizontal = false;
    content.inside_border_insets = CefInsets(20, 24, 20, 24);
    content.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    content.between_child_spacing = 4;
    window->SetToBoxLayout(content);
    window->AddChildView(Text(title_, 28, "Malgun Gothic, 17px"));
    for (const auto& line : detail_)
      window->AddChildView(Text(line, 18, "Malgun Gothic, 13px"));
    if (name_complete_) {
      input_ = CefTextfield::CreateTextfield(this);
      input_->SetAccessibleName("워크스페이스 이름");
      input_->SetPlaceholderText("워크스페이스 이름");
      input_->SetFontList("Segoe UI, 14px");
      input_->SetID(3);
      if (!name_.empty())
        input_->SetText(name_);
      window->AddChildView(input_);
    }
    auto actions = CefPanel::CreatePanel(this);
    actions->SetBackgroundColor(shell_style::popup);
    CefBoxLayoutSettings footer;
    footer.horizontal = true;
    footer.inside_border_insets = CefInsets(10, 0, 0, 0);
    footer.main_axis_alignment = CEF_AXIS_ALIGNMENT_END;
    footer.between_child_spacing = 8;
    actions->SetToBoxLayout(footer);
    auto primary = Action(actions, accept_, true);
    CefRefPtr<CefLabelButton> cancel;
    if (!cancel_.empty()) {
      cancel = Action(actions, cancel_, false);
    }
    window->AddChildView(actions);
    const DWORD corner = 2;
    DwmSetWindowAttribute(window->GetWindowHandle(), static_cast<DWMWINDOWATTRIBUTE>(33), &corner,
                          sizeof(corner));
    if (cancel)
      window->SetFocusable(true);
    window->Show();
    OnButtonStateChanged(primary);
    if (cancel) {
      OnButtonStateChanged(cancel);
      window->RequestFocus();
      primary->SetFocusable(true);
      cancel->SetFocusable(true);
      if (input_) {
        input_->RequestFocus();
        input_->SelectAll(false);
      }
    } else {
      primary->RequestFocus();
    }
  }
  bool OnKeyEvent(CefRefPtr<CefWindow> window, const CefKeyEvent& event) override {
    if (event.type != KEYEVENT_RAWKEYDOWN)
      return false;
    if (event.windows_key_code == VK_ESCAPE) {
      window->Close();
      return true;
    }
    if (event.windows_key_code == VK_RETURN) {
      accepted_ = (input_ && input_->HasFocus()) || window->GetViewForID(1)->HasFocus();
      if (accepted_ && input_)
        name_ = input_->GetText();
      window->Close();
      return true;
    }
    return false;
  }
  void OnButtonPressed(CefRefPtr<CefButton> button) override {
    accepted_ = button->GetID() == 1;
    if (accepted_ && input_)
      name_ = input_->GetText();
    window_->Close();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override {
    window_ = nullptr;
    parent_ = nullptr;
    if (name_complete_) {
      if (accepted_)
        CefPostTask(TID_UI, base::BindOnce([](std::function<void(std::string)> complete,
                                           std::string name) {
          complete(std::move(name));
        }, std::move(name_complete_), name_.ToString()));
      input_ = nullptr;
      return;
    }
    CefPostTask(TID_UI, base::BindOnce([](std::function<void(bool)> complete, bool accepted) {
      complete(accepted);
    }, std::move(complete_), accepted_));
  }

 private:
  static constexpr int kWidth = 448;
  CefRefPtr<CefLabelButton> Text(const CefString& text, int height, const char* font) {
    auto label = CefLabelButton::CreateLabelButton(this, text);
    label->SetEnabled(false);
    label->SetFocusable(false);
    label->SetFontList(font);
    label->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    label->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::ink);
    label->SetInsets(CefInsets());
    label->SetBackgroundColor(shell_style::popup);
    label->SetMinimumSize(CefSize(1, height));
    label->SetMaximumSize(CefSize(0, height));
    return label;
  }
  CefRefPtr<CefLabelButton> Action(CefRefPtr<CefPanel> actions, const CefString& text,
                                   bool primary) {
    constexpr int width = 96, height = 36, inset = 2;
    const int id = primary ? 1 : 2;
    auto slot = CefPanel::CreatePanel(this);
    slot->SetToFillLayout();
    slot->SetID(4);

    // Only the middle of the pill needs a native background under its text.
    auto background = CefPanel::CreatePanel(this);
    CefBoxLayoutSettings padding;
    padding.horizontal = false;
    padding.inside_border_insets = CefInsets(6, 12, 6, 12);
    padding.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    auto background_layout = background->SetToBoxLayout(padding);
    auto fill = CefPanel::CreatePanel(nullptr);
    background->AddChildView(fill);
    background_layout->SetFlexForView(fill, 1);
    slot->AddChildView(background);
    action_surface_[id - 1] = fill;

    auto art = CefLabelButton::CreateLabelButton(this, "");
    art->SetFocusable(false);
    art->SetInkDropEnabled(false);
    slot->AddChildView(art);
    action_art_[id - 1] = art;
    auto button = CefLabelButton::CreateLabelButton(this, text);
    button->SetID(id);
    button->SetFontList("Malgun Gothic, 13px");
    button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
    button->SetAccessibleName(text);
    button->SetFocusable(cancel_.empty());
    button->SetInkDropEnabled(false);
    slot->AddChildView(button);
    actions->AddChildView(slot);
    background->SetBackgroundColor(shell_style::popup);
    art->SetBackgroundColor(0);
    art->SetInsets(CefInsets());
    button->SetBackgroundColor(0);
    button->SetInsets(CefInsets());

    const auto scale = window_->GetDisplay()->GetDeviceScaleFactor();
    const int pw = static_cast<int>(std::ceil(width * scale));
    const int ph = static_cast<int>(std::ceil(height * scale));
    for (const auto state : {CEF_BUTTON_STATE_NORMAL, CEF_BUTTON_STATE_HOVERED,
                             CEF_BUTTON_STATE_PRESSED}) {
      std::vector<unsigned char> bytes(pw * ph * 4);
      Gdiplus::Bitmap bitmap(pw, ph, pw * 4, PixelFormat32bppPARGB, bytes.data());
      Gdiplus::Graphics draw(&bitmap);
      draw.ScaleTransform(scale, scale);
      draw.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      draw.ExcludeClip(Gdiplus::Rect(13, 7, width - 26, height - 14));
      constexpr int diameter = height - 2 * inset;
      Gdiplus::GraphicsPath pill;
      pill.AddArc(inset, inset, diameter, diameter, 90, 180);
      pill.AddArc(width - inset - diameter, inset, diameter, diameter, 270, 180);
      pill.CloseFigure();
      Gdiplus::SolidBrush paint{Gdiplus::Color(ActionColor(primary, state))};
      draw.FillPath(&paint, &pill);
      draw.Flush(Gdiplus::FlushIntentionSync);
      auto image = CefImage::CreateImage();
      if (image->AddBitmap(scale, pw, ph, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED,
                           bytes.data(), bytes.size()))
        action_images_[id - 1][state] = image;
      button->SetTextColor(state, primary ? shell_style::selection_text : shell_style::ink);
    }
    OnButtonStateChanged(button);
    return button;
  }
  static unsigned ActionColor(bool primary, cef_button_state_t state) {
    if (!primary)
      return state == CEF_BUTTON_STATE_NORMAL ? shell_style::popup_hover : shell_style::popup_pressed;
    const Gdiplus::Color selected(shell_style::selection), ink(shell_style::selection_text);
    const int tint = state == CEF_BUTTON_STATE_HOVERED ? 8 :
                     state == CEF_BUTTON_STATE_PRESSED ? 16 : 0;
    const auto mix = [tint](BYTE base, BYTE contrast) {
      return static_cast<BYTE>((base * (100 - tint) + contrast * tint) / 100);
    };
    return Gdiplus::Color(mix(selected.GetRed(), ink.GetRed()),
                         mix(selected.GetGreen(), ink.GetGreen()),
                         mix(selected.GetBlue(), ink.GetBlue())).GetValue();
  }
  void OnButtonStateChanged(CefRefPtr<CefButton> button) override {
    const int id = button->GetID();
    if (id < 1 || id > 2 || !action_art_[id - 1] ||
        button->GetState() == CEF_BUTTON_STATE_DISABLED)
      return;
    const auto state = button->GetState();
    action_surface_[id - 1]->SetBackgroundColor(ActionColor(id == 1, state));
    action_art_[id - 1]->SetImage(CEF_BUTTON_STATE_NORMAL, action_images_[id - 1][state]);
  }
  CefRefPtr<CefPanel> action_surface_[2];
  CefRefPtr<CefLabelButton> action_art_[2];
  CefRefPtr<CefImage> action_images_[2][3];
  CefRefPtr<CefWindow> parent_, window_;
  CefString title_;
  std::vector<CefString> detail_;
  CefString accept_, cancel_;
  std::function<void(bool)> complete_;
  std::function<void(std::string)> name_complete_;
  CefString name_;
  CefRefPtr<CefTextfield> input_;
  bool accepted_ = false;
  IMPLEMENT_REFCOUNTING(ShellDialog);
};
class Menu final : public CefWindowDelegate, public CefButtonDelegate {
 public:
  Menu(CefRefPtr<CefWindow> parent,
       CefRefPtr<CefMenuModel> model,
       std::shared_ptr<Family> family,
       CefPoint anchor,
       bool right,
       CefRefPtr<CefWindow> previous = nullptr)
      : parent_(parent), model_(model), family_(std::move(family)), previous_(previous) {
    // Shared desktop density for all shell and page command menus.
    Gdiplus::Bitmap metrics(1, 1);
    Gdiplus::Graphics graphics(&metrics);
    Gdiplus::Font font(L"Malgun Gothic", 13, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    int label_width = 0;
    bool has_zoom = false;
    const auto measure = [&](const std::wstring& text) {
      if (text.empty())
        return 0;
      Gdiplus::RectF bounds;
      graphics.MeasureString(text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &bounds);
      return static_cast<int>(std::ceil(bounds.Width));
    };
    height_ = 16;
    int ordinary_rows = 0;
    for (int i = 0; i < static_cast<int>(model_->GetCount()); ++i) {
      const bool separator = model_->GetTypeAt(i) == MENUITEMTYPE_SEPARATOR;
      const bool zoom = model_->GetCommandIdAt(i) == kShellZoomRow;
      has_zoom |= zoom;
      height_ += separator                                     ? 12
                 : zoom                                        ? kZoomRowHeight
                                                                : kMenuRowHeight;
      if (!separator) {
        ordinary_rows += !zoom;
        label_width = std::max(label_width, measure(label(model_, i)));
        shortcut_width_ = std::max(shortcut_width_, measure(shortcut(model_, i)));
      }
    }
    auto work = CefDisplay::GetDisplayNearestPoint(anchor, false)->GetWorkArea();
    if (height_ > work.height - 16) {
      row_height_ = 28;
      height_ -= ordinary_rows * (kMenuRowHeight - row_height_);
    }
    scrollable_ = height_ > work.height - 16;
    height_ = std::min(height_, work.height - 16);
    width_ = std::min(work.width,
                      std::clamp(kLabelInset + label_width + kEndInset + 8 +
                                     (shortcut_width_ ? shortcut_width_ + kAcceleratorGap : 0),
                                 has_zoom ? 280 : 256, 460));
    shortcut_width_ = std::min(shortcut_width_, width_ / 2);
    int x = anchor.x - (right ? width_ : 0);
    if (previous_ && x + width_ > work.x + work.width)
      x = previous_->GetBoundsInScreen().x - width_;
    const int y = !previous_ && !right && anchor.y + height_ > work.y + work.height
                      ? anchor.y - height_
                      : anchor.y;
    bounds_ = CefRect(std::clamp(x, work.x, std::max(work.x, work.x + work.width - width_)),
                      std::clamp(y, work.y, std::max(work.y, work.y + work.height - height_)),
                      width_, height_);
    if (family_->animate) {
      const int direction = bounds_.y < anchor.y ? 1 : -1;
      const int start_y = std::clamp(bounds_.y + direction * 8, work.y,
                                    std::max(work.y, work.y + work.height - height_));
      opening_.finish(start_y - bounds_.y);
    }
  }
  bool IsFrameless(CefRefPtr<CefWindow>) override { return true; }
  bool CanResize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMaximize(CefRefPtr<CefWindow>) override { return false; }
  bool CanMinimize(CefRefPtr<CefWindow>) override { return false; }
  CefRefPtr<CefWindow> GetParentWindow(CefRefPtr<CefWindow>, bool* menu, bool* activate) override {
    *menu = true;
    *activate = true;
    return parent_;
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override {
    auto start = bounds_;
    start.y += static_cast<int>(opening_.from);
    return start;
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    if (view->GetID() == kShellZoomRow)
      return CefSize(width_ - 8, kZoomRowHeight);
    if (view->GetID() == kZoomTitle)
      return CefSize(65, 30);
    if (ZoomButton(view->GetID()))
      return CefSize(view->GetID() == kShellZoomResetButton ? 60 : 32, 30);
    const auto id = view->GetID();
    if (id >= kMenuShortcut)
      return CefSize(shortcut_width_ + kEndInset, row_height_);
    const auto row = rows_.find(id - 1);
    const int accelerator = row != rows_.end() && row->second.accelerator
                                ? shortcut_width_ + kEndInset : 0;
    return CefSize(width_ - 8 - accelerator, id == kDividerLine ? 1 : row_height_);
  }
  void OnThemeChanged(CefRefPtr<CefView> view) override {
    if (window_ && view->IsSame(window_)) {
      view->SetBackgroundColor(shell_style::popup);
    } else if (const auto button = view->AsButton()) {
      view->SetInsets(CefInsets());
      if (ZoomButton(view->GetID()) || view->GetID() == kZoomTitle) {
        auto label = button->AsLabelButton();
        label->SetTextColor(CEF_BUTTON_STATE_NORMAL, shell_style::ink);
        label->SetTextColor(CEF_BUTTON_STATE_HOVERED, shell_style::ink);
        label->SetTextColor(CEF_BUTTON_STATE_PRESSED, shell_style::ink);
        label->SetTextColor(CEF_BUTTON_STATE_DISABLED,
                            view->GetID() == kZoomTitle ? shell_style::ink : shell_style::disabled);
        PaintZoom(button);
      } else {
        view->SetBackgroundColor(0);
        Paint(button);
      }
    } else {
      view->SetBackgroundColor(view->GetID() == kDividerLine ? shell_style::separator : 0);
    }
  }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window;
    family_->windows.push_back(window);
    menus.push_back(this);
    window->SetTitle("메뉴");
    window->SetBackgroundColor(shell_style::popup);
    window->SetToFillLayout();
    auto content = CefPanel::CreatePanel(nullptr);
    CefBoxLayoutSettings column;
    column.horizontal = false;
    column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    column.inside_border_insets = CefInsets(8, 4, 8, 4);
    content->SetToBoxLayout(column);
    std::vector<CefRefPtr<CefPanel>> separators;
    for (int i = 0; i < static_cast<int>(model_->GetCount()); ++i) {
      if (model_->GetTypeAt(i) == MENUITEMTYPE_SEPARATOR) {
        auto separator = CefPanel::CreatePanel(nullptr);
        auto line = CefPanel::CreatePanel(this);
        line->SetID(kDividerLine);
        line->SetEnabled(false);
        line->SetBackgroundColor(shell_style::separator);
        column.inside_border_insets = CefInsets(5, 8, 6, 8);
        separator->SetToBoxLayout(column);
        separator->AddChildView(line);
        content->AddChildView(separator);
        separators.push_back(separator);
        continue;
      }
      if (model_->GetCommandIdAt(i) == kShellZoomRow) {
        zoom_row_index_ = i;
        auto row = CefPanel::CreatePanel(this);
        row->SetID(kShellZoomRow);
        CefBoxLayoutSettings horizontal;
        horizontal.horizontal = true;
        horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
        horizontal.inside_border_insets = CefInsets(0, kLabelInset, 0, kEndInset);
        horizontal.between_child_spacing = 4;
        auto layout = row->SetToBoxLayout(horizontal);
        auto title = CefLabelButton::CreateLabelButton(this, "확대/축소");
        title->SetID(kZoomTitle);
        title->SetInsets(CefInsets());
        title->SetEnabled(false);
        title->SetFocusable(false);
        title->SetFontList("Malgun Gothic, 13px");
        title->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
        row->AddChildView(title);
        layout->SetFlexForView(title, 1);
        for (const auto& [id, text, name] :
             {std::tuple{307, CefString("−"), "축소 (Ctrl+−)"},
              std::tuple{kShellZoomResetButton, model_->GetLabelAt(i), "기본 배율 (Ctrl+0)"},
              std::tuple{310, CefString("+"), "확대 (Ctrl++)"},
              std::tuple{10005, CefString("⛶"), "전체 화면 (F11)"}}) {
          auto button = CefLabelButton::CreateLabelButton(this, text);
          button->SetID(id);
          button->SetInsets(CefInsets());
          button->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
          button->SetInkDropEnabled(false);
          button->SetFontList("Malgun Gothic, 13px");
          button->SetFocusable(true);
          button->SetAccessibleName(name);
          button->SetTooltipText(name);
          const auto zoom = model_->GetLabelAt(i).ToString();
          button->SetEnabled(id == 10005 ||
                             (model_->IsEnabledAt(i) && (id != 307 || zoom != "25%") &&
                              (id != 310 || zoom != "500%")));
          row->AddChildView(button);
        }
        content->AddChildView(row);
        continue;
      }
      auto row = CefPanel::CreatePanel(this);
      row->SetToFillLayout();

      auto art = CefLabelButton::CreateLabelButton(this, "");
      art->SetBackgroundColor(0);
      art->SetFocusable(false);
      art->SetInkDropEnabled(false);
      row->AddChildView(art);
      art->SetInsets(CefInsets());

      auto body = CefPanel::CreatePanel(this);
      CefBoxLayoutSettings horizontal;
      horizontal.horizontal = true;
      horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
      body->SetToBoxLayout(horizontal);
      row->AddChildView(body);
      auto make = [&](int id, const std::wstring& text) {
        auto part = CefLabelButton::CreateLabelButton(this, text);
        part->SetID(id);
        part->SetFontList("Malgun Gothic, 13px");
        part->SetBackgroundColor(0);
        part->SetInkDropEnabled(false);
        part->SetFocusable(false);
        part->SetEnabled(model_->IsEnabledAt(i));
        body->AddChildView(part);
        return part;
      };
      const auto text = label(model_, i);
      const auto keys = shortcut(model_, i);
      auto button = make(i + 1, text);
      button->SetFocusable(model_->IsEnabledAt(i));
      button->SetAccessibleName((model_->IsCheckedAt(i) ? L"선택됨, " : L"") + text +
                                (keys.empty() ? L"" : L", " + keys));
      CefRefPtr<CefLabelButton> accelerator;
      if (!keys.empty()) {
        accelerator = make(kMenuShortcut + i, keys);
        accelerator->SetMinimumSize(CefSize(shortcut_width_ + kEndInset, 1));
        accelerator->SetMaximumSize(CefSize(shortcut_width_ + kEndInset, row_height_));
      }
      buttons_.push_back(button);
      rows_.emplace(i, Row{row, art, button, accelerator});
      content->AddChildView(row);
      Paint(button);
    }
    if (scrollable_) {
      auto scroll = CefScrollView::CreateScrollView(nullptr);
      scroll->SetBackgroundColor(0);
      scroll->SetContentView(content);
      window->AddChildView(scroll);
    } else
      window->AddChildView(content);
    window->Layout();
    const DWORD corner = 2;
    DwmSetWindowAttribute(window->GetWindowHandle(), static_cast<DWMWINDOWATTRIBUTE>(33), &corner,
                          sizeof(corner));
    window->Show();
    window->SetBackgroundColor(shell_style::popup);
    content->SetBackgroundColor(shell_style::popup);
    for (const auto& separator : separators)
      separator->SetBackgroundColor(0);
    for (const auto& button : buttons_)
      Paint(button);
    // Pointer menus start without a focused command; arrows move focus into a row.
    window->SetFocusable(true);
    window->RequestFocus();
    opening_.retarget(0, 130, shell_motion::Curve::Out, shell_motion::now_ms());
    if (opening_.moving(shell_motion::now_ms()))
      StepOpen();
  }
  void StepOpen() {
    if (!window_ || window_->IsClosed() || family_->closing)
      return;
    const auto now = shell_motion::now_ms();
    auto bounds = bounds_;
    bounds.y += static_cast<int>(std::lround(opening_.at(now)));
    if (window_->GetBounds() != bounds)
      window_->SetBounds(bounds);
    if (opening_.moving(now))
      CefPostDelayedTask(TID_UI, base::BindOnce(&Menu::StepOpen, CefRefPtr<Menu>(this)), 16);
  }
  void PaintZoom(CefRefPtr<CefButton> button) {
    const auto state = button->GetState();
    button->SetBackgroundColor(state == CEF_BUTTON_STATE_PRESSED ? shell_style::popup_pressed
                               : state == CEF_BUTTON_STATE_HOVERED || button->HasFocus()
                                   ? shell_style::popup_hover
                                   : 0);
  }
  static int RowIndex(int id) {
    return id >= kMenuShortcut ? id - kMenuShortcut : id - 1;
  }
  static bool Hovering(CefRefPtr<CefLabelButton> part) {
    return part && (part->GetState() == CEF_BUTTON_STATE_HOVERED ||
                    part->GetState() == CEF_BUTTON_STATE_PRESSED);
  }
  void Paint(CefRefPtr<CefButton> button) {
    if (!button || !window_ || window_->IsClosed())
      return;
    if (ZoomButton(button->GetID())) {
      PaintZoom(button);
      return;
    }
    const int i = RowIndex(button->GetID());
    const auto found = rows_.find(i);
    if (found == rows_.end())
      return;
    auto& row = found->second;
    const auto command = model_->GetCommandIdAt(i);
    const auto icon = family_->icons.find(command);
    const bool enabled = model_->IsEnabledAt(i);
    const bool submenu = model_->GetTypeAt(i) == MENUITEMTYPE_SUBMENU;
    const bool opens_page = command == family_->open_page_command;
    cef_color_t color = 0;
    model_->GetColorAt(i, CEF_MENU_COLOR_TEXT, color);
    row.label->SetInsets(CefInsets(0, kLabelInset, 0,
        row.accelerator ? kAcceleratorGap : kEndInset + (submenu || opens_page ? 12 : 0)));
    row.label->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    row.art->SetInsets(CefInsets());
    if (row.accelerator) {
      row.accelerator->SetInsets(CefInsets(0, 0, 0, kEndInset));
      row.accelerator->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_RIGHT);
    }
    for (const auto state : {CEF_BUTTON_STATE_NORMAL, CEF_BUTTON_STATE_HOVERED,
                             CEF_BUTTON_STATE_PRESSED, CEF_BUTTON_STATE_DISABLED}) {
      row.label->SetTextColor(state, !enabled ? shell_style::disabled
                                           : color ? color : shell_style::ink);
      if (row.accelerator)
        row.accelerator->SetTextColor(state, enabled ? shell_style::muted : shell_style::disabled);
    }
    const bool selected = Hovering(row.label) || Hovering(row.accelerator) || row.label->HasFocus();
    row.panel->SetBackgroundColor(enabled && selected ? shell_style::popup_hover : 0);
    const auto key = std::pair{selected, window_->GetDisplay()->GetDeviceScaleFactor()};
    if (row.paint != key) {
      row.paint = key;
      row.art->SetImage(CEF_BUTTON_STATE_NORMAL,
          RowImage(width_ - 8, row_height_, key.second, enabled, selected,
                   model_->IsCheckedAt(i), submenu, opens_page,
                   icon == family_->icons.end() ? nullptr : icon->second));
    }
  }
  void OnFocus(CefRefPtr<CefView> view) override {
    if (!window_ || family_->closing)
      return;
    if (auto button = view->AsButton()) {
      const int previous = selected_;
      selected_ = ZoomButton(view->GetID()) ? zoom_row_index_ : RowIndex(view->GetID());
      if (previous >= 0 && previous != selected_) {
        auto old = window_->GetViewForID(previous + 1);
        if (old)
          Paint(old->AsButton());
      }
      Paint(button);
    }
  }
  void OnBlur(CefRefPtr<CefView> view) override {
    if (view->AsButton())
      Paint(view->AsButton());
  }
  void OnButtonStateChanged(CefRefPtr<CefButton> button) override {
    if (!window_ || family_->closing || button->GetID() == kZoomTitle)
      return;
    if (ZoomButton(button->GetID())) {
      PaintZoom(button);
      return;
    }
    const int row_index = RowIndex(button->GetID());
    const auto row = rows_.find(row_index);
    if (row == rows_.end())
      return;
    Paint(button);
    if (button->GetState() == CEF_BUTTON_STATE_HOVERED) {
      selected_ = row_index;
      const auto focused = window_->GetFocusedView();
      if (focused && focused->AsButton() && !row->second.label->HasFocus())
        row->second.label->RequestFocus();
      const auto request = ++submenu_request_;
      if (child_ || model_->GetTypeAt(selected_) == MENUITEMTYPE_SUBMENU) {
        CefRefPtr<Menu> self = this;
        const int index = selected_;
        UINT delay = 400;
        SystemParametersInfoW(SPI_GETMENUSHOWDELAY, 0, &delay, 0);
        CefPostDelayedTask(
            TID_UI,
            base::BindOnce(
                [](CefRefPtr<Menu> self, int index, unsigned request) {
                  if (!self->window_ || self->family_->closing || self->selected_ != index ||
                      self->submenu_request_ != request)
                    return;
                  const auto row = self->rows_.find(index);
                  if (row == self->rows_.end() ||
                      !(Hovering(row->second.label) || Hovering(row->second.accelerator)))
                    return;
                  if (self->model_->GetTypeAt(index) == MENUITEMTYPE_SUBMENU)
                    self->OpenSubmenu(index);
                  else
                    self->CloseSubmenu();
                },
                self, index, request),
            delay);
      }
    }
  }
  void Select(int direction) {
    if (buttons_.empty())
      return;
    int index = selected_ < 0 && direction < 0 ? 0 : selected_;
    for (std::size_t n = 0; n < model_->GetCount(); ++n) {
      index = (index + direction + static_cast<int>(model_->GetCount())) %
              static_cast<int>(model_->GetCount());
      if (index == zoom_row_index_) {
        for (int id : {307, kShellZoomResetButton, 310, 10005}) {
          const auto button = window_->GetViewForID(id);
          if (button->IsEnabled()) {
            button->RequestFocus();
            break;
          }
        }
        return;
      }
      if (model_->GetTypeAt(index) != MENUITEMTYPE_SEPARATOR && model_->IsEnabledAt(index)) {
        for (const auto& button : buttons_)
          if (button->GetID() == index + 1) {
            button->RequestFocus();
            Paint(button);
          }
        return;
      }
    }
  }
  void CloseSubmenu() {
    if (!child_ || child_->IsClosed())
      return;
    // Closing the foreground popup first lets Windows activate an unrelated app.
    if (child_->IsActive())
      window_->Activate();
    child_->Close();
  }
  void OpenSubmenu(int index) {
    if (!model_->IsEnabledAt(index) ||
        (child_ && !child_->IsClosed() && child_index_ == index))
      return;
    CloseSubmenu();
    child_index_ = index;
    const auto row = rows_.at(index).panel->GetBoundsInScreen();
    child_ = CefWindow::CreateTopLevelWindow(new Menu(window_, model_->GetSubMenuAt(index),
                                                      family_, CefPoint(row.x + row.width, row.y),
                                                      false, window_));
  }
  void Activate() {
    if (!window_ || family_->closing || selected_ < 0 || !model_->IsEnabledAt(selected_))
      return;
    if (model_->GetTypeAt(selected_) == MENUITEMTYPE_SUBMENU) {
      OpenSubmenu(selected_);
      return;
    }
    if (selected_ == zoom_row_index_)
      return;
    const int command = model_->GetCommandIdAt(selected_);
    RunAndClose(command);
  }
  void RunAndClose(int command) {
    const auto delegate = family_->delegate;
    const auto root_model = family_->model;
    family_->restore_focus = true;
    family_->after_close = [delegate, root_model, command] {
      delegate->ExecuteCommand(root_model, command, EVENTFLAG_NONE);
    };
    family_->Close();
  }
  void OnButtonPressed(CefRefPtr<CefButton> button) override {
    if (family_->closing)
      return;
    const int id = button->GetID();
    if (ZoomButton(id)) {
      if (id == 10005)
        RunAndClose(id);
      else
        family_->delegate->ExecuteCommand(family_->model, id == kShellZoomResetButton ? 309 : id,
                                          EVENTFLAG_NONE);
      return;
    }
    const auto index = RowIndex(button->GetID());
    if (rows_.count(index)) {
      selected_ = index;
      Activate();
    }
  }
  bool Context(POINT point) {
    if (!family_->context || !window_ || family_->closing)
      return false;
    const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(point.x, point.y));
    for (const auto& button : buttons_) {
      const auto row = rows_.at(RowIndex(button->GetID())).panel->GetBoundsInScreen();
      if (p.x >= row.x && p.x < row.x + row.width && p.y >= row.y && p.y < row.y + row.height) {
        const int command = model_->GetCommandIdAt(button->GetID() - 1);
        const auto context = family_->context;
        family_->restore_focus = true;
        family_->after_close = [context, command, point] { context(command, point); };
        family_->Close();
        return true;
      }
    }
    return false;
  }
  bool OnKeyEvent(CefRefPtr<CefWindow>, const CefKeyEvent& event) override {
    if (event.type != KEYEVENT_RAWKEYDOWN)
      return false;
    if (zoom_row_index_ >= 0 && (event.modifiers & EVENTFLAG_CONTROL_DOWN)) {
      const int key = event.windows_key_code;
      const int id = key == VK_OEM_MINUS || key == VK_SUBTRACT ? 307
                     : key == VK_OEM_PLUS || key == VK_ADD     ? 310
                     : key == '0' || key == VK_NUMPAD0         ? kShellZoomResetButton
                                                               : 0;
      if (id) {
        const auto button = window_->GetViewForID(id)->AsButton();
        if (button->IsEnabled())
          OnButtonPressed(button);
        return true;
      }
    }
    if (event.windows_key_code == VK_DOWN || event.windows_key_code == VK_UP)
      Select(event.windows_key_code == VK_DOWN ? 1 : -1);
    else if (selected_ == zoom_row_index_ && zoom_row_index_ >= 0 &&
             (event.windows_key_code == VK_LEFT || event.windows_key_code == VK_RIGHT)) {
      const int ids[] = {307, kShellZoomResetButton, 310, 10005};
      const auto focused = window_->GetFocusedView();
      const auto here = std::find(std::begin(ids), std::end(ids), focused ? focused->GetID() : 0);
      if (here != std::end(ids)) {
        const auto next = here - ids + (event.windows_key_code == VK_LEFT ? -1 : 1);
        if (next >= 0 && next < 4 && window_->GetViewForID(ids[next])->IsEnabled())
          window_->GetViewForID(ids[next])->RequestFocus();
      }
    } else if (event.windows_key_code == VK_RETURN && zoom_row_index_ >= 0 &&
               selected_ == zoom_row_index_) {
      if (const auto focused = window_->GetFocusedView();
          focused && ZoomButton(focused->GetID()) && focused->IsEnabled())
        OnButtonPressed(focused->AsButton());
    } else if (event.windows_key_code == VK_RETURN ||
               (event.windows_key_code == VK_RIGHT && selected_ >= 0 &&
                model_->GetTypeAt(selected_) == MENUITEMTYPE_SUBMENU))
      Activate();
    else if (event.windows_key_code == VK_ESCAPE || event.windows_key_code == VK_LEFT) {
      if (previous_) {
        previous_->Activate();
        window_->Close();
      } else {
        family_->restore_focus = true;
        family_->Close();
      }
    } else if (event.windows_key_code == VK_F4 && (event.modifiers & EVENTFLAG_ALT_DOWN)) {
      CloseParent();
    } else if (event.windows_key_code == VK_APPS ||
               (event.windows_key_code == VK_F10 && (event.modifiers & EVENTFLAG_SHIFT_DOWN))) {
      ContextSelected();
    } else
      return false;
    return true;
  }
  bool ContextSelected() {
    if (!window_ || family_->closing || !family_->context)
      return false;
    if (selected_ < 0) {
      for (const auto& button : buttons_)
        if (model_->IsCheckedAt(button->GetID() - 1))
          selected_ = button->GetID() - 1;
      if (selected_ < 0)
        return false;
    }
    const auto row = window_->GetViewForID(selected_ + 1)->GetBoundsInScreen();
    const auto point = CefDisplay::ConvertScreenPointToPixels(CefPoint(row.x + 20, row.y + 14));
    return Context(POINT{point.x, point.y});
  }
  bool Key(HWND window, int key, bool shift, bool alt) {
    if (!window_ || family_->closing ||
        (window_->GetWindowHandle() != GetAncestor(window, GA_ROOT) &&
         window_->GetWindowHandle() != GetForegroundWindow()))
      return false;
    if (key == VK_APPS || (key == VK_F10 && shift))
      return ContextSelected();
    if (key == VK_F4 && alt) {
      CloseParent();
      return true;
    }
    return false;
  }
  void CloseParent() {
    const auto parent = family_->parent;
    family_->after_close = [parent] { PostMessageW(parent, WM_SYSCOMMAND, SC_CLOSE, 0); };
    family_->restore_focus = true;
    family_->Close();
  }
  void OnWindowActivationChanged(CefRefPtr<CefWindow>, bool active) override {
    if (active)
      return;
    auto family = family_;
    CefPostTask(TID_UI, base::BindOnce(
                            [](std::shared_ptr<Family> family) {
                              if (std::none_of(family->windows.begin(), family->windows.end(),
                                               [](const auto& window) {
                                                 return !window->IsClosed() && window->IsActive();
                                               }))
                                family->Close();
                            },
                            family));
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override {
    menus.erase(std::remove(menus.begin(), menus.end(), this), menus.end());
    auto& windows = family_->windows;
    // CEF callbacks may supply another wrapper for the same native Window.
    windows.erase(std::remove(windows.begin(), windows.end(), window_), windows.end());
    window_ = nullptr;
    child_ = nullptr;
    if (!previous_)
      family_->Close();
    if (windows.empty() && !family_->notified) {
      family_->notified = true;
      auto family = family_;
      if (family->restore_focus && !family->parent_window->IsClosed())
        family->parent_window->Activate();
      if (auto command = std::move(family->after_close))
        CefPostTask(TID_UI, base::BindOnce(
                                [](std::shared_ptr<Family> family, std::function<void()> command) {
                                  command();
                                  family->delegate->MenuClosed(family->model);
                                },
                                family, std::move(command)));
      else
        family->delegate->MenuClosed(family->model);
    }
  }

 private:
  bool ZoomButton(int id) const {
    return zoom_row_index_ >= 0 &&
           (id == 307 || id == kShellZoomResetButton || id == 310 || id == 10005);
  }
  CefRefPtr<CefWindow> parent_, window_, previous_, child_;
  CefRefPtr<CefMenuModel> model_;
  std::shared_ptr<Family> family_;
  std::vector<CefRefPtr<CefLabelButton>> buttons_;
  CefRect bounds_;
  shell_motion::Value opening_;
  int width_ = 256, height_ = 0, selected_ = -1, shortcut_width_ = 0;
  int row_height_ = kMenuRowHeight;
  int zoom_row_index_ = -1, child_index_ = -1;
  struct Row {
    CefRefPtr<CefPanel> panel;
    CefRefPtr<CefLabelButton> art, label, accelerator;
    std::pair<bool, float> paint{};
  };
  std::map<int, Row> rows_;
  unsigned submenu_request_ = 0;
  bool scrollable_ = false;
  IMPLEMENT_REFCOUNTING(Menu);
};
}  // namespace

bool ShowShellDialog(CefRefPtr<CefWindow> parent,
                     const CefString& title,
                     std::vector<CefString> detail,
                     const CefString& accept,
                     const CefString& cancel,
                     std::function<void(bool)> complete) {
  return !!CefWindow::CreateTopLevelWindow(
      new ShellDialog(parent, title, std::move(detail), accept, cancel, std::move(complete)));
}

bool ShowShellNameDialog(CefRefPtr<CefWindow> parent,
                         const CefString& title,
                         const CefString& name,
                         std::function<void(std::string)> complete) {
  return !!CefWindow::CreateTopLevelWindow(
      new ShellDialog(parent, title, {}, "저장", "취소", {}, std::move(complete), name));
}

CefRefPtr<CefWindow> ShowShellMenu(CefRefPtr<CefWindow> parent,
                                   bool animate,
                                   CefRefPtr<CefMenuModel> model,
                                   CefRefPtr<CefMenuModelDelegate> delegate,
                                   CefPoint anchor,
                                   cef_menu_anchor_position_t alignment,
                                   std::function<void(int, POINT)> context,
                                   std::map<int, CefRefPtr<CefImage>> icons,
                                   int open_page_command) {
  auto family = std::make_shared<Family>();
  families.erase(std::remove_if(families.begin(), families.end(),
                                [](const auto& weak) { return weak.expired(); }),
                 families.end());
  family->parent = parent->GetWindowHandle();
  family->parent_window = parent;
  for (const auto& weak : families)
    if (const auto previous = weak.lock(); previous && previous->parent == family->parent) {
      previous->Close();
    }
  families.push_back(family);
  family->model = model;
  family->delegate = delegate;
  family->context = std::move(context);
  family->icons = std::move(icons);
  family->open_page_command = open_page_command;
  BOOL system_animation = TRUE;
  family->animate =
      animate && (!SystemParametersInfo(SPI_GETMENUANIMATION, 0, &system_animation, 0) ||
                  system_animation);
  const auto capture = GetCapture();
  if (capture && GetAncestor(capture, GA_ROOTOWNER) == family->parent) {
    // A consumed context release must not leave the source Views mouse handler captured.
    SendMessageW(capture, WM_CANCELMODE, 0, 0);
    if (GetCapture() == capture)
      ReleaseCapture();
  }
  return CefWindow::CreateTopLevelWindow(
      new Menu(parent, model, family, anchor, alignment == CEF_MENU_ANCHOR_TOPRIGHT));
}
bool ShellMenuContext(POINT point) {
  const auto active = menus;
  for (CefRefPtr<Menu> menu : active)
    if (menu->Context(point))
      return true;
  return false;
}
bool ShellMenuKey(HWND window, int key, bool shift, bool alt) {
  const auto active = menus;
  for (auto it = active.rbegin(); it != active.rend(); ++it) {
    CefRefPtr<Menu> menu = *it;
    if (menu->Key(window, key, shift, alt))
      return true;
  }
  return false;
}

namespace {
void CopyItems(CefRefPtr<CefMenuModel> source, CefRefPtr<CefMenuModel> target) {
  for (std::size_t i = 0; i < source->GetCount(); ++i) {
    if (!source->IsVisibleAt(i))
      continue;
    const int command = source->GetCommandIdAt(i);
    const auto title = source->GetLabelAt(i);
    const auto type = source->GetTypeAt(i);
    if (type == MENUITEMTYPE_SEPARATOR) {
      target->AddSeparator();
      continue;
    }
    if (type == MENUITEMTYPE_SUBMENU)
      CopyItems(source->GetSubMenuAt(i), target->AddSubMenu(command, title));
    else if (type == MENUITEMTYPE_CHECK)
      target->AddCheckItem(command, title);
    else if (type == MENUITEMTYPE_RADIO)
      target->AddRadioItem(command, title, source->GetGroupIdAt(i));
    else
      target->AddItem(command, title);
    const auto index = target->GetCount() - 1;
    target->SetEnabledAt(index, source->IsEnabledAt(i));
    if (type == MENUITEMTYPE_CHECK || type == MENUITEMTYPE_RADIO)
      target->SetCheckedAt(index, source->IsCheckedAt(i));
    int key = 0;
    bool shift = false, control = false, alt = false;
    if (source->GetAcceleratorAt(i, key, shift, control, alt))
      target->SetAcceleratorAt(index, key, shift, control, alt);
  }
}
}  // namespace
CefRefPtr<CefMenuModel> CopyShellMenuModel(CefRefPtr<CefMenuModel> source,
                                           CefRefPtr<CefMenuModelDelegate> delegate) {
  auto target = CefMenuModel::CreateMenuModel(delegate);
  CopyItems(source, target);
  return target;
}
