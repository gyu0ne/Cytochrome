#pragma once

#include <windows.h>

#include "include/cef_app.h"
#include "include/cef_color_ids.h"
#include "include/cef_task.h"
#include "include/cef_task_manager.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_scroll_view.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_window.h"
#include "../primary_shell/style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class TaskManagerWindow final : public CefWindowDelegate,
                                public CefButtonDelegate,
                                public CefTextfieldDelegate,
                                public CefTask {
 public:
  explicit TaskManagerWindow(CefRefPtr<CefTaskManager> tasks) : tasks_(std::move(tasks)) {}

  bool open() const { return window_ && !window_->IsClosed(); }
  void Activate() {
    if (open()) {
      if (window_->IsMinimized())
        window_->Restore();
      window_->Activate();
    }
  }
  void Close() {
    if (open())
      window_->Close();
  }
  bool CloseForShutdown() {
    if (!open())
      return false;
    quit_on_close_ = true;
    Close();
    return true;
  }

  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window;
    window->SetTitle("작업 관리자 · Cytochrome");
    window->SetBackgroundColor(shell_style::popup);
    window->CenterWindow({760, 500});
    content_ = CefPanel::CreatePanel(nullptr);
    CefBoxLayoutSettings outer;
    outer.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    outer.inside_border_insets = {14, 16, 14, 16};
    outer.between_child_spacing = 12;
    const auto content_layout = content_->SetToBoxLayout(outer);
    window->AddChildView(content_);
    const auto header = CefPanel::CreatePanel(nullptr);
    const auto header_layout = Horizontal(header, 4);
    content_->AddChildView(header);
    const auto table = CefPanel::CreatePanel(nullptr);
    CefBoxLayoutSettings vertical;
    vertical.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    const auto table_layout = table->SetToBoxLayout(vertical);
    content_->AddChildView(table);
    content_layout->SetFlexForView(table, 1);
    const auto headings = CefPanel::CreatePanel(nullptr);
    const auto columns = Horizontal(headings);
    table->AddChildView(headings);
    scroll_ = CefScrollView::CreateScrollView(nullptr);
    list_ = CefPanel::CreatePanel(nullptr);
    list_->SetToBoxLayout(vertical);
    scroll_->SetContentView(list_);
    table->AddChildView(scroll_);
    table_layout->SetFlexForView(scroll_, 1);
    const int category_widths[kCategoryCount] = {146, 82, 90};
    for (int i = 0; i < kCategoryCount; ++i) {
      categories_[i] = AddButton(header, kCategory + i, category_names_[i]);
      SizeButton(categories_[i], category_widths[i]);
    }
    for (int i = 0; i < kColumnCount; ++i) {
      headers_[i] = AddButton(headings, kHeader + i, column_names_[i], i == 0);
      SizeColumn(columns, headers_[i], i);
    }
    const auto spare = CefPanel::CreatePanel(nullptr);
    header->AddChildView(spare);
    header_layout->SetFlexForView(spare, 1);
    search_ = CefTextfield::CreateTextfield(this);
    search_->SetID(kSearch);
    search_->SetFontList("Segoe UI, 14px");
    search_->SetPlaceholderText("작업 검색");
    search_->SetAccessibleName("작업 검색");
    header->AddChildView(search_);
    empty_ = AddButton(list_, kEmpty, "작업이 없습니다");
    empty_->SetFocusable(false);
    empty_->SetEnabled(false);
    SizeButton(empty_, 0);
    const auto footer = CefPanel::CreatePanel(nullptr);
    const auto footer_layout = Horizontal(footer, 8);
    content_->AddChildView(footer);
    feedback_ = AddButton(footer, kEmpty, "", true);
    feedback_->SetFocusable(false);
    feedback_->SetEnabled(false);
    SizeButton(feedback_, 0);
    footer_layout->SetFlexForView(feedback_, 1);
    end_ = AddButton(footer, kEnd, "작업 종료");
    SizeButton(end_, 106);
    window->SetAccelerator(kClose, VK_ESCAPE, false, false, false, true);
    window->SetAccelerator(kSearch, 'F', false, true, false, true);
    Refresh();
    window->Show();
    Tick();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override {
    rows_.clear();
    shown_.clear();
    categories_.fill(nullptr);
    headers_.fill(nullptr);
    end_ = feedback_ = empty_ = nullptr;
    list_ = nullptr;
    content_ = nullptr;
    scroll_ = nullptr;
    search_ = nullptr;
    window_ = nullptr;
    tasks_ = nullptr;
    if (quit_on_close_)
      CefQuitMessageLoop();
  }
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override {
    return window_ && view->IsSame(window_) ? CefSize(560, 330) : CefSize{};
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    return view->GetID() == kSearch ? CefSize(164, kRowHeight) : CefSize{};
  }
  void OnWindowBoundsChanged(CefRefPtr<CefWindow>, const CefRect&) override { Layout(); }
  bool OnAccelerator(CefRefPtr<CefWindow>, int id) override {
    if (id == kClose)
      Close();
    else if (id == kSearch)
      search_->RequestFocus();
    return true;
  }
  void OnAfterUserAction(CefRefPtr<CefTextfield>) override { Refresh(); }
  void Execute() override {
    if (open()) {
      Refresh();
      Tick();
    }
  }
  void OnButtonPressed(CefRefPtr<CefButton> button) override {
    const int id = button->GetID();
    if (id == kEnd) {
      CefTaskInfo current;
      if (CanEnd(selected_, current) && !tasks_->KillTask(selected_))
        feedback_->SetText("작업을 종료하지 못했습니다.");
      Refresh();
    } else if (id >= kCategory && id < kCategory + kCategoryCount) {
      category_ = id - kCategory;
      Refresh();
    } else if (id >= kHeader && id < kHeader + kColumnCount) {
      const int next = id - kHeader;
      descending_ = sort_ == next ? !descending_ : next != 0;
      sort_ = next;
      Refresh();
    } else if (id == kCell) {
      for (const auto& [key, row] : rows_)
        if (std::ranges::any_of(row.cells, [&button](const auto& cell) {
              return cell->IsSame(button);
            })) {
          selected_ = key;
          feedback_->SetText(CefString{});
          Refresh();
          return;
        }
    }
  }

 private:
  enum { kCategory = 10, kHeader = 20, kCell = 30, kEnd, kEmpty, kClose, kSearch };
  static constexpr int kCategoryCount = 3, kColumnCount = 4, kRowHeight = 34;
  static constexpr const char* category_names_[kCategoryCount] =
      {"탭 및 확장 프로그램", "브라우저", "모든 작업"};
  static constexpr const char* column_names_[kColumnCount] =
      {"작업", "메모리 사용량", "CPU", "GPU 메모리"};
  struct Row {
    CefRefPtr<CefPanel> panel;
    std::array<CefRefPtr<CefLabelButton>, kColumnCount> cells;
    std::array<std::wstring, kColumnCount> text;
  };

  static std::wstring Fold(std::wstring value) {
    if (!value.empty())
      CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
  }
  static std::wstring Memory(std::int64_t bytes) {
    if (bytes <= 0)
      return L"—";
    auto value = std::to_wstring(bytes / 1024);
    for (int i = static_cast<int>(value.size()) - 3; i > 0; i -= 3)
      value.insert(i, 1, L',');
    return value + L" KB";
  }
  static std::wstring Cpu(double usage) {
    const auto tenths = std::llround(usage * 10);
    return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10) + L"%";
  }
  static bool TabTask(cef_task_type_t type) {
    return type == CEF_TASK_TYPE_RENDERER || type == CEF_TASK_TYPE_EXTENSION ||
           type == CEF_TASK_TYPE_GUEST;
  }
  bool CanEnd(std::int64_t id, CefTaskInfo& info) const {
    return id >= 0 && tasks_->GetTaskInfo(id, info) && info.is_killable &&
           info.type != CEF_TASK_TYPE_BROWSER;
  }
  static CefRefPtr<CefBoxLayout> Horizontal(CefRefPtr<CefPanel> panel, int spacing = 0) {
    CefBoxLayoutSettings layout;
    layout.horizontal = true;
    layout.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    layout.between_child_spacing = spacing;
    return panel->SetToBoxLayout(layout);
  }
  static void SizeButton(CefRefPtr<CefLabelButton> button, int width) {
    button->SetMinimumSize({width, kRowHeight});
    button->SetMaximumSize({width, kRowHeight});
  }
  static void SizeColumn(CefRefPtr<CefBoxLayout> layout, CefRefPtr<CefLabelButton> button,
                         int column) {
    constexpr int widths[kColumnCount] = {0, 135, 80, 122};
    SizeButton(button, widths[column]);
    if (!column)
      layout->SetFlexForView(button, 1);
  }
  CefRefPtr<CefLabelButton> AddButton(CefRefPtr<CefPanel> panel, int id,
                                     const CefString& text, bool left = false) {
    auto button = CefLabelButton::CreateLabelButton(this, text);
    button->SetID(id);
    button->SetInkDropEnabled(false);
    button->SetFontList("Segoe UI, 14px");
    button->SetInsets({0, 10, 0, 10});
    button->SetHorizontalAlignment(left ? CEF_HORIZONTAL_ALIGNMENT_LEFT
                                        : CEF_HORIZONTAL_ALIGNMENT_CENTER);
    button->SetEnabledTextColors(shell_style::ink);
    button->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::muted);
    button->SetBackgroundColor(0);
    panel->AddChildView(button);
    return button;
  }
  void UpdateTheme() {
    if (dark_ == shell_style::dark_mode)
      return;
    dark_ = shell_style::dark_mode;
    window_->SetThemeColor(CEF_ColorWindowBackground, shell_style::popup);
    window_->SetThemeColor(CEF_ColorTextfieldBackground, shell_style::field);
    window_->SetThemeColor(CEF_ColorTextfieldForeground, shell_style::ink);
    window_->SetThemeColor(CEF_ColorTextfieldForegroundPlaceholder, shell_style::muted);
    window_->SetThemeColor(CEF_ColorFocusableBorderFocused, shell_style::focus);
    window_->ThemeChanged();
    window_->SetBackgroundColor(shell_style::popup);
    list_->SetBackgroundColor(shell_style::field);
    search_->SetBackgroundColor(shell_style::field);
    const auto recolor = [](const auto& button) {
      button->SetEnabledTextColors(shell_style::ink);
      button->SetTextColor(CEF_BUTTON_STATE_DISABLED, shell_style::muted);
    };
    for (const auto& button : categories_)
      recolor(button);
    for (const auto& button : headers_)
      recolor(button);
    for (const auto& [id, row] : rows_)
      for (const auto& cell : row.cells)
        recolor(cell);
    recolor(end_);
    recolor(empty_);
    recolor(feedback_);
  }
  void Refresh() {
    if (!end_ || !tasks_)
      return;
    UpdateTheme();
    CefTaskManager::TaskIdList ids;
    tasks_->GetTaskIdsList(ids);
    std::vector<CefTaskInfo> samples;
    const auto query = Fold(search_->GetText().ToWString());
    for (const auto id : ids) {
      CefTaskInfo sample;
      if (!tasks_->GetTaskInfo(id, sample) ||
          (category_ != 2 && TabTask(sample.type) != (category_ == 0)) ||
          (!query.empty() && Fold(CefString(&sample.title).ToWString()).find(query) ==
                                 std::wstring::npos))
        continue;
      samples.push_back(std::move(sample));
    }
    std::stable_sort(samples.begin(), samples.end(), [&](const auto& a, const auto& b) {
      if (descending_)
        return Less(b, a);
      return Less(a, b);
    });
    shown_.clear();
    std::set<std::int64_t> keep;
    for (const auto& sample : samples) {
      shown_.push_back(sample.id);
      keep.insert(sample.id);
      const auto [entry, inserted] = rows_.try_emplace(sample.id);
      auto& row = entry->second;
      if (inserted) {
        row.panel = CefPanel::CreatePanel(nullptr);
        list_->AddChildView(row.panel);
        const auto columns = Horizontal(row.panel);
        for (int i = 0; i < kColumnCount; ++i) {
          row.cells[i] = AddButton(row.panel, kCell, "", i == 0);
          row.cells[i]->SetFocusable(i == 0);
          SizeColumn(columns, row.cells[i], i);
        }
      }
      const std::array<std::wstring, kColumnCount> text = {
          CefString(&sample.title).ToWString(), Memory(sample.memory), Cpu(sample.cpu_usage),
          Memory(sample.gpu_memory)};
      for (int i = 0; i < kColumnCount; ++i)
        if (row.text[i] != text[i])
          row.cells[i]->SetText(text[i]);
      row.text = text;
      row.panel->SetBackgroundColor(sample.id == selected_ ? shell_style::popup_hover
                                                           : shell_style::field);
    }
    for (auto it = rows_.begin(); it != rows_.end();) {
      if (keep.contains(it->first)) {
        ++it;
      } else {
        list_->RemoveChildView(it->second.panel);
        it = rows_.erase(it);
      }
    }
    if (!keep.contains(selected_))
      selected_ = -1;
    for (std::size_t i = 0; i < shown_.size(); ++i) {
      const int child = static_cast<int>(i) + 1;
      const auto panel = rows_.at(shown_[i]).panel;
      if (!list_->GetChildViewAt(child)->IsSame(panel))
        list_->ReorderChildView(panel, child);
    }
    CefTaskInfo current;
    end_->SetEnabled(CanEnd(selected_, current));
    end_->SetEnabledTextColors(shell_style::dark_mode ? shell_style::popup : shell_style::content);
    end_->SetBackgroundColor(end_->IsEnabled() ? shell_style::focus : shell_style::field);
    empty_->SetVisible(shown_.empty());
    empty_->SetText(query.empty() ? "작업이 없습니다" : "검색결과가 없습니다");
    for (int i = 0; i < kCategoryCount; ++i)
      categories_[i]->SetBackgroundColor(i == category_ ? shell_style::field : 0);
    for (int i = 0; i < kColumnCount; ++i) {
      auto text = std::string(column_names_[i]);
      if (i == sort_)
        text += descending_ ? " ▾" : " ▴";
      headers_[i]->SetText(text);
      headers_[i]->SetBackgroundColor(shell_style::field);
    }
    Layout();
  }
  bool Less(const CefTaskInfo& a, const CefTaskInfo& b) const {
    switch (sort_) {
      case 0: return Fold(CefString(&a.title).ToWString()) < Fold(CefString(&b.title).ToWString());
      case 1: return a.memory < b.memory;
      case 2: return a.cpu_usage < b.cpu_usage;
      default: return a.gpu_memory < b.gpu_memory;
    }
  }
  void Layout() {
    if (!end_ || !open())
      return;
    window_->Layout();
    const auto area = scroll_->GetSize();
    list_->SetSize({area.width, std::max(area.height, static_cast<int>(shown_.size()) * kRowHeight)});
    list_->Layout();
  }
  void Tick() {
    CefPostDelayedTask(TID_UI, CefRefPtr<TaskManagerWindow>(this), 1000);
  }

  CefRefPtr<CefTaskManager> tasks_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefScrollView> scroll_;
  CefRefPtr<CefPanel> content_, list_;
  CefRefPtr<CefTextfield> search_;
  CefRefPtr<CefLabelButton> end_, empty_, feedback_;
  std::array<CefRefPtr<CefLabelButton>, kCategoryCount> categories_;
  std::array<CefRefPtr<CefLabelButton>, kColumnCount> headers_;
  std::map<std::int64_t, Row> rows_;
  std::vector<std::int64_t> shown_;
  std::int64_t selected_ = -1;
  int category_ = 0, sort_ = 1;
  bool descending_ = true;
  bool quit_on_close_ = false;
  std::optional<bool> dark_;
  IMPLEMENT_REFCOUNTING(TaskManagerWindow);
};
