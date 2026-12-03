#pragma once

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <array>
#include <functional>
#include <string>
#include <utility>

class WorkspaceMemo {
 public:
  struct State {
    std::wstring text;
    int x = 0, y = 0, width = 350, height = 270;
    bool placed = false, visible = false;
  };
  using Save = std::function<void(State)>;

  bool open() const { return window_ != nullptr; }
  void Focus() {
    if (open()) {
      SetActiveWindow(window_);
      SetFocus(edit_);
    }
  }
  void Show(HWND owner, const State& state, std::size_t index, bool dark, bool activate, Save save,
            std::function<void()> restore_focus, std::function<void()> add,
            std::function<void(HWND)> list) {
    if (open())
      return;
    WNDCLASSW spec{};
    spec.lpfnWndProc = Proc;
    spec.hInstance = GetModuleHandleW(nullptr);
    spec.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    spec.lpszClassName = L"Feather.WorkspaceMemo";
    if (!RegisterClassW(&spec) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      return;
    owner_ = owner;
    save_ = std::move(save);
    restore_focus_ = std::move(restore_focus);
    add_ = std::move(add);
    list_ = std::move(list);
    color_ = index % 3;
    SetTheme(dark);
    RECT bounds{}, area{};
    GetWindowRect(owner, &bounds);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor))
      area = monitor.rcWork;
    else
      area = bounds;
    const auto width = std::clamp(state.width, 240, std::max(240, static_cast<int>(area.right - area.left)));
    const auto height = std::clamp(state.height, 175, std::max(175, static_cast<int>(area.bottom - area.top)));
    const int step = MulDiv(26, GetDpiForWindow(owner), 96) * static_cast<int>(index % 7);
    const auto x = state.placed ? bounds.left + state.x : bounds.right - width - 28 - step;
    const auto y = state.placed ? bounds.top + state.y : bounds.top + 105 + step;
    window_ = CreateWindowExW(
        WS_EX_TOOLWINDOW, spec.lpszClassName, L"워크스페이스 메모",
        WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_CLIPCHILDREN,
        std::clamp(x, area.left, std::max(area.left, area.right - width)),
        std::clamp(y, area.top, std::max(area.top, area.bottom - height)), width, height, owner,
        nullptr, spec.hInstance, this);
    if (!window_) {
      ReleaseDrawing();
      return;
    }
    const DWORD rounded = 2, no_border = 0xfffffffe;
    DwmSetWindowAttribute(window_, static_cast<DWMWINDOWATTRIBUTE>(33), &rounded, sizeof(rounded));
    DwmSetWindowAttribute(window_, static_cast<DWMWINDOWATTRIBUTE>(34), &no_border, sizeof(no_border));
    initializing_ = true;
    SetWindowTextW(edit_, state.text.c_str());
    initializing_ = false;
    ShowWindow(window_, activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    if (activate)
      Focus();
    Persist(true);
  }
  void SetTheme(bool dark) {
    constexpr COLORREF light_paper[] = {RGB(255, 247, 215), RGB(227, 247, 232), RGB(242, 233, 254)};
    constexpr COLORREF dark_paper[] = {RGB(108, 87, 48), RGB(60, 98, 78), RGB(88, 68, 121)};
    constexpr COLORREF note_header[] = {RGB(250, 210, 110), RGB(153, 219, 174), RGB(202, 177, 247)};
    HIGHCONTRASTW contrast{sizeof(contrast)};
    const bool forced = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                        (contrast.dwFlags & HCF_HIGHCONTRASTON);
    const auto paper = forced ? GetSysColor(COLOR_WINDOW) : dark ? dark_paper[color_] : light_paper[color_];
    const auto header = forced ? GetSysColor(COLOR_BTNFACE) : note_header[color_];
    header_ink_ = forced ? GetSysColor(COLOR_BTNTEXT) : RGB(37, 30, 43);
    ink_ = forced ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(255, 251, 245) : RGB(39, 35, 29);
    if (surface_ && paper_ == paper && header_ == header)
      return;
    if (surface_)
      DeleteObject(surface_);
    paper_ = paper;
    header_ = header;
    surface_ = CreateSolidBrush(paper_);
    if (open())
      RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  }
  void Close(bool keep_visible, bool restore_if_active = false) {
    if (!open())
      return;
    const bool restore = !keep_visible || (restore_if_active && GetForegroundWindow() == window_);
    Persist(keep_visible);
    DestroyWindow(window_);
    if (restore && restore_focus_)
      restore_focus_();
    restore_focus_ = {};
    save_ = {};
    add_ = {};
    list_ = {};
  }

 private:
  enum { NewNote = 1, NotesList, CloseNote };
  int Scale(HWND hwnd, int size) const { return MulDiv(size, GetDpiForWindow(hwnd), 96); }
  void Layout(HWND hwnd) {
    RECT area{};
    GetClientRect(hwnd, &area);
    const int button = Scale(hwnd, 32), inset = Scale(hwnd, 13), top = Scale(hwnd, 36);
    MoveWindow(buttons_[0], Scale(hwnd, 4), 0, button, top, TRUE);
    MoveWindow(buttons_[1], area.right - 2 * button - 4, 0, button, top, TRUE);
    MoveWindow(buttons_[2], area.right - button - 4, 0, button, top, TRUE);
    MoveWindow(edit_, inset, top + inset, std::max(0L, area.right - 2 * inset),
               std::max(0L, area.bottom - top - 2 * inset), TRUE);
  }
  void SetFont(HWND hwnd) {
    const auto previous = font_;
    font_ = CreateFontW(-Scale(hwnd, 16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                        L"Segoe UI");
    SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    if (previous)
      DeleteObject(previous);
  }
  void DrawButton(const DRAWITEMSTRUCT& item) const {
    auto rect = item.rcItem;
    SetDCBrushColor(item.hDC, header_);
    FillRect(item.hDC, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    const auto pen = static_cast<HPEN>(GetStockObject(DC_PEN));
    const auto old_pen = SelectObject(item.hDC, pen);
    const auto old_brush = SelectObject(item.hDC, GetStockObject(DC_BRUSH));
    if (hovered_ == item.hwndItem || (item.itemState & (ODS_SELECTED | ODS_FOCUS))) {
      const bool stronger = item.itemState & ODS_SELECTED;
      const auto shade = [&](int channel, int ink) { return (channel * (stronger ? 4 : 8) + ink) / (stronger ? 5 : 9); };
      const auto tint = RGB(shade(GetRValue(header_), GetRValue(header_ink_)),
                            shade(GetGValue(header_), GetGValue(header_ink_)),
                            shade(GetBValue(header_), GetBValue(header_ink_)));
      SetDCBrushColor(item.hDC, tint);
      SetDCPenColor(item.hDC, tint);
      InflateRect(&rect, -4, -4);
      const int corner = Scale(item.hwndItem, 8);
      RoundRect(item.hDC, rect.left, rect.top, rect.right, rect.bottom, corner, corner);
      if (item.itemState & ODS_FOCUS) {
        InflateRect(&rect, -1, -1);
        DrawFocusRect(item.hDC, &rect);
      }
    }
    SetDCPenColor(item.hDC, header_ink_);
    const int x = (rect.left + rect.right) / 2, y = (rect.top + rect.bottom) / 2;
    const int half = Scale(item.hwndItem, 5);
    const auto line = [&](int a, int b, int c, int d) {
      MoveToEx(item.hDC, x + a, y + b, nullptr);
      LineTo(item.hDC, x + c, y + d);
    };
    if (item.CtlID == NewNote) {
      line(-half, 0, half + 1, 0);
      line(0, -half, 0, half + 1);
    } else if (item.CtlID == CloseNote) {
      line(-half, -half, half + 1, half + 1);
      line(-half, half, half + 1, -half - 1);
    } else {
      SetDCBrushColor(item.hDC, header_ink_);
      for (const int offset : {-half, 0, half})
        Ellipse(item.hDC, x + offset - 1, y - 1, x + offset + 2, y + 2);
    }
    SelectObject(item.hDC, old_brush);
    SelectObject(item.hDC, old_pen);
  }
  static LRESULT CALLBACK Control(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* self = reinterpret_cast<WorkspaceMemo*>(ref);
    if (message == WM_KEYDOWN) {
      const bool ctrl = GetKeyState(VK_CONTROL) < 0;
      if (wp == VK_ESCAPE || (ctrl && wp == 'W')) {
        PostMessageW(self->window_, WM_CLOSE, 0, 0);
        return 0;
      }
      if (ctrl && wp == 'N') {
        PostMessageW(self->window_, WM_COMMAND, NewNote, 0);
        return 0;
      }
      if (wp == VK_TAB) {
        const std::array order = {self->edit_, self->buttons_[0], self->buttons_[1], self->buttons_[2]};
        const auto index = std::find(order.begin(), order.end(), hwnd) - order.begin();
        SetFocus(order[(index + (GetKeyState(VK_SHIFT) < 0 ? 3 : 1)) % order.size()]);
        return 0;
      }
    }
    if (message == WM_CHAR && (wp == VK_ESCAPE || wp == VK_TAB || wp == 14 || wp == 23))
      return 0;
    if (hwnd == self->edit_ && message == WM_MOUSEWHEEL) {
      self->wheel_ += static_cast<short>(HIWORD(wp));
      const int steps = self->wheel_ / WHEEL_DELTA;
      self->wheel_ %= WHEEL_DELTA;
      UINT lines = 3;
      SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
      if (lines == WHEEL_PAGESCROLL) {
        RECT body{};
        GetClientRect(hwnd, &body);
        lines = std::max(1L, body.bottom / self->Scale(hwnd, 20));
      }
      if (steps && lines)
        SendMessageW(hwnd, EM_LINESCROLL, 0, -steps * static_cast<int>(lines));
      return 0;
    }
    if (hwnd != self->edit_ && message == WM_MOUSEMOVE && self->hovered_ != hwnd) {
      self->hovered_ = hwnd;
      TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tracking);
      InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (message == WM_MOUSELEAVE) {
      if (self->hovered_ == hwnd)
        self->hovered_ = nullptr;
      InvalidateRect(hwnd, nullptr, FALSE);
    }
    return DefSubclassProc(hwnd, message, wp, lp);
  }
  void Persist(bool visible) {
    if (!save_ || !edit_)
      return;
    KillTimer(window_, 1);
    std::wstring content(static_cast<std::size_t>(GetWindowTextLengthW(edit_)) + 1, L'\0');
    content.resize(GetWindowTextW(edit_, content.data(), static_cast<int>(content.size())));
    RECT memo{}, owner{};
    GetWindowRect(window_, &memo);
    GetWindowRect(owner_, &owner);
    save_({std::move(content), static_cast<int>(memo.left - owner.left),
           static_cast<int>(memo.top - owner.top), static_cast<int>(memo.right - memo.left),
           static_cast<int>(memo.bottom - memo.top), true, visible});
  }
  void ReleaseDrawing() {
    if (font_)
      DeleteObject(std::exchange(font_, nullptr));
    if (surface_)
      DeleteObject(std::exchange(surface_, nullptr));
  }
  static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
      const auto* creation = reinterpret_cast<CREATESTRUCTW*>(lp);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
    }
    auto* self = reinterpret_cast<WorkspaceMemo*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self)
      return DefWindowProcW(hwnd, message, wp, lp);
    switch (message) {
      case WM_NCCALCSIZE:
      case WM_NCPAINT:
        return 0;
      case WM_NCACTIVATE:
        return DefWindowProcW(hwnd, message, wp, -1);
      case WM_NCHITTEST: {
        POINT point{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ScreenToClient(hwnd, &point);
        RECT area{};
        GetClientRect(hwnd, &area);
        const int edge = self->Scale(hwnd, 5);
        const bool left = point.x < edge, right = point.x >= area.right - edge;
        if (point.y < edge)
          return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (point.y >= area.bottom - edge)
          return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left || right)
          return left ? HTLEFT : HTRIGHT;
        for (const auto button : self->buttons_) {
          RECT bounds{};
          GetWindowRect(button, &bounds);
          MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&bounds), 2);
          if (PtInRect(&bounds, point))
            return HTCLIENT;
        }
        return point.y < self->Scale(hwnd, 36) ? HTCAPTION : HTCLIENT;
      }
      case WM_CREATE: {
        const auto instance = GetModuleHandleW(nullptr);
        self->edit_ = CreateWindowExW(0, L"EDIT", nullptr,
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            0, 0, 1, 1, hwnd, nullptr, instance, nullptr);
        if (!self->edit_)
          return -1;
        constexpr const wchar_t* labels[] = {L"새 메모", L"메모 목록", L"메모 닫기"};
        for (int id : {NewNote, NotesList, CloseNote}) {
          auto& button = self->buttons_[id - NewNote];
          button = CreateWindowExW(0, L"BUTTON", labels[id - NewNote], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
              0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
          if (!button)
            return -1;
          SetWindowSubclass(button, Control, 1, reinterpret_cast<DWORD_PTR>(self));
        }
        SetWindowSubclass(self->edit_, Control, 1, reinterpret_cast<DWORD_PTR>(self));
        self->SetFont(hwnd);
        SendMessageW(self->edit_, EM_SETLIMITTEXT, 16384, 0);
        break;
      }
      case WM_SIZE:
        if (self->edit_)
          self->Layout(hwnd);
        return 0;
      case WM_DPICHANGED: {
        const auto& suggested = *reinterpret_cast<RECT*>(lp);
        self->SetFont(hwnd);
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        self->Layout(hwnd);
        return 0;
      }
      case WM_SETFOCUS:
        if (self->edit_)
          SetFocus(self->edit_);
        return 0;
      case WM_GETMINMAXINFO: {
        auto* bounds = reinterpret_cast<MINMAXINFO*>(lp);
        bounds->ptMinTrackSize = {self->Scale(hwnd, 210), self->Scale(hwnd, 146)};
        return 0;
      }
      case WM_CTLCOLOREDIT: {
        const auto dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, self->ink_);
        SetBkColor(dc, self->paper_);
        return reinterpret_cast<LRESULT>(self->surface_);
      }
      case WM_ERASEBKGND: {
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        const auto dc = reinterpret_cast<HDC>(wp);
        FillRect(dc, &bounds, self->surface_);
        bounds.bottom = self->Scale(hwnd, 36);
        SetDCBrushColor(dc, self->header_);
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        return 1;
      }
      case WM_DRAWITEM:
        self->DrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
        return TRUE;
      case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE && !self->initializing_) {
          SetTimer(hwnd, 1, 350, nullptr);
        } else if (HIWORD(wp) == BN_CLICKED) {
          if (LOWORD(wp) == NewNote && self->add_)
            self->add_();
          else if (LOWORD(wp) == NotesList && self->list_)
            self->list_(self->buttons_[1]);
          else if (LOWORD(wp) == CloseNote)
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        break;
      case WM_TIMER:
      case WM_EXITSIZEMOVE:
        self->Persist(true);
        return 0;
      case WM_CLOSE:
        self->Close(false);
        return 0;
      case WM_NCDESTROY:
        self->window_ = self->edit_ = nullptr;
        self->buttons_.fill(nullptr);
        self->hovered_ = nullptr;
        self->wheel_ = 0;
        self->ReleaseDrawing();
        break;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
  }
  HWND window_ = nullptr, edit_ = nullptr, owner_ = nullptr;
  HFONT font_ = nullptr;
  HBRUSH surface_ = nullptr;
  std::array<HWND, 3> buttons_{};
  HWND hovered_ = nullptr;
  COLORREF ink_ = 0, paper_ = 0, header_ = 0, header_ink_ = 0;
  std::size_t color_ = 0;
  int wheel_ = 0;
  bool initializing_ = false;
  Save save_;
  std::function<void()> restore_focus_, add_;
  std::function<void(HWND)> list_;
};
