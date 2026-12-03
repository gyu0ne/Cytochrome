#pragma once

#include <windows.h>

#include "core/browsing_data.h"
#include "core/domain.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_menu_model_delegate.h"
#include "include/cef_values.h"
#include "include/views/cef_button_delegate.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_menu_button.h"
#include "include/views/cef_overlay_controller.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_scroll_view.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_window.h"
#include "motion.h"
#include "services/downloads.h"
#include "ui/split_layout.h"

#include <array>
#include <functional>
#include <map>
#include <tuple>

// Native projection only: no Browser, navigation, persistence or DevTools ownership.
class NativeChrome final : public CefMenuButtonDelegate,
                           public CefPanelDelegate,
                           public CefMenuModelDelegate {
 public:
  static constexpr int kReopenTabAccelerator = 33;
  static constexpr int kFirstNumberedTabAccelerator = 34;
  static constexpr int kNewPrivateWindow = 337;
  static constexpr int kNewBrowserWindow = 341;
  static constexpr int kPrivateCookieBlocking = 345;
  static constexpr int kTaskManager = 346;
  static constexpr int kOpenPdf = 347;
  static constexpr int kAgentTakeover = 348, kAgentStop = 349, kAgentControl = 350;
  static constexpr int kSiteControls = 314;
  static constexpr int kSiteConnection = 2, kOpenSiteSettings = 4;
  using Action = std::function<void(int)>;
  enum class TabIntent {
    Select,
    Close,
    Reload,
    Duplicate,
    MoveLeft,
    MoveRight,
    ToggleMuted,
    MoveWindow,
    DetachWindow,
    RemoveSplit,
    SwapSplit
  };
  using TabAction = std::function<void(browser::TabId, TabIntent)>;
  using Diagnostic = std::function<void(const char*)>;
  using ReorderAction = std::function<void(browser::TabId, std::size_t)>;
  using ReorderPreview = std::function<std::vector<browser::TabId>(browser::TabId, std::size_t)>;
  using PasteAction = std::function<void(std::string)>;
  NativeChrome(CefRefPtr<CefWindow> window,
               CefRefPtr<CefTextfieldDelegate> field_delegate,
               Action action,
               TabAction tab_action,
               ReorderAction reorder,
               ReorderPreview reorder_preview,
               PasteAction paste,
               Diagnostic diagnostic,
               bool private_mode = false, bool private_available = false);
  ~NativeChrome() override;
  CefRefPtr<CefPanel> root() const { return root_; }
  CefRefPtr<CefPanel> contents() const { return contents_; }
  CefRefPtr<CefView> devtools_view() const { return devtools_view_; }
  void SetDevToolsView(CefRefPtr<CefView> view, std::string side = "right");
  CefRefPtr<CefTextfield> omnibox() const { return omnibox_; }
  CefRefPtr<CefTextfield> find_field() const { return find_field_; }
  void PageTools(browser::TabId tab, const browser::PageToolsState& state, bool enabled);
  void Project(const browser::Snapshot& state, browser::WorkspaceId workspace, bool pending);
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override;
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override;
  void OnLayoutChanged(CefRefPtr<CefView> view, const CefRect& bounds) override;
  void Layout();
  std::uint64_t layout_count() const { return layout_count_; }
  CefRefPtr<CefDictionaryValue> Geometry() const;
  CefRefPtr<CefDictionaryValue> CaptionDropProbe();
  void Detach();
  using SplitAction = std::function<void(browser::TabId, browser::TabId, browser::TabId)>;
  using SplitResize = std::function<void(browser::SplitGroupId, double, bool)>;
  void EnableSplit(SplitAction create,
                   SplitResize resize,
                   std::function<std::optional<browser::SplitGroup>()> current,
                   std::function<bool(browser::TabId, browser::TabId)> valid);
  CefRefPtr<CefView> divider() const { return divider_host_; }
  void RemoveCaptionHook();
  bool CancelTabDrag(bool restore = true);
  bool drag_active() const { return drag_tab_ || split_drag_; }
  using TransferEligibility = std::function<std::string(browser::TabId, browser::WorkspaceId)>;
  using TransferDrop =
      std::function<void(browser::TabId, browser::WorkspaceId, std::size_t, POINT)>;
  void EnableTransfer(TransferEligibility eligibility, TransferDrop drop);
  enum class FloatingAction {
    Begin,
    Move,
    Preview,
    Drop,
    Cancel,
    WindowBegin,
    WindowSettled,
    WindowCancelled
  };
  using FloatingDrag =
      std::function<bool(FloatingAction, browser::TabId, browser::WorkspaceId, std::size_t, POINT)>;
  void EnableFloating(FloatingDrag drag) { floating_drag_ = std::move(drag); }
  void FloatingReady(CefRefPtr<CefWindow> window);
  void PositionFloating(CefRefPtr<CefWindow> window);
  void BeginAttachment() { floating_pending_ = true; }
  void AttachmentReady(CefRefPtr<NativeChrome> target);
  void ClearAttachedPreview();
  void ShowAddressMenu();
  void SetSiteControlsAvailable(bool available);
  void ShowSiteMenu(bool secure, std::function<void(CefRefPtr<CefMenuModel>)> populate,
                    std::function<void(int)> execute);
  void ShowPageMenu(CefRefPtr<CefMenuModel> model,
                    CefRefPtr<CefRunContextMenuCallback> callback,
                    CefPoint point);
  bool menu_open() const { return menu_open_ || split_menu_open_; }
  void MenuClosed(CefRefPtr<CefMenuModel> model) override {
    if (model == active_menu_model_) {
      menu_open_ = false;
      menu_window_ = nullptr;
      active_menu_model_ = nullptr;
      menu_lock_ = nullptr;
    }
  }
  void RefreshOmnibox();
  void Theme();
  void SuppressPageExitFocus();
  void UpdatePageExitFocus();
  bool ShowLoginPanel(const CefRect& anchor,
                       const std::string& title,
                       const std::string& site,
                       const std::string& account,
                       const std::vector<std::string>& choices,
                       std::function<void(std::size_t)> action);
  void HideLoginPanel();
  bool LoginPanelKey(int key);
  bool login_panel_open() const { return !!login_overlay_; }
  void ApplySettings(std::optional<bool> dark, bool reduce_motion, bool pin_rail, bool pin_split);
  bool rail_pinned() const { return vertical_pinned_; }
  bool split_pinned() const { return split_button_pinned_; }
  void Notice(const std::string& message);
  void EnableHistory(std::function<std::vector<browser::HistoryRecord>()> recent,
                     std::function<void(std::string)> open_link,
                     std::function<CefRefPtr<CefImage>(const std::string&)> icon) {
    recent_history_ = std::move(recent);
    open_link_ = std::move(open_link);
    history_icon_ = std::move(icon);
  }
  void SetDebugCapture(bool active) { debug_capture_ = active; }
  void SetPrivateCookieBlocking(std::optional<bool> blocked) { private_cookie_blocking_ = blocked; }
  void AgentActivity(const CefString& status, const CefString& detail, bool taking_over,
                     bool stopped, bool working);
  void NavigationNotice(bool uncertain, int error);
  void EnableWorkspaces(std::function<std::vector<std::pair<browser::WorkspaceId, std::string>>()> list,
                        std::function<void(browser::WorkspaceId)> open,
                        std::function<void(bool)> name) {
    list_workspaces_ = std::move(list);
    open_workspace_ = std::move(open);
    name_workspace_ = std::move(name);
  }
  using SuggestionAction = std::function<void(std::size_t, bool)>;
  void Suggestions(const std::vector<browser::Suggestion>& rows,
                   int selected,
                   SuggestionAction action,
                   bool retain_tail = false);
  void HideSuggestions();
  void SelectSuggestion(int selected);
  using TabPreviewResult = std::function<void(CefRefPtr<CefImage>, std::int64_t)>;
  void EnableTabPreview(std::function<void(browser::TabId, TabPreviewResult)> read) {
    read_tab_preview_ = std::move(read);
  }
  void BookmarkState(bool enabled, bool marked);
  static constexpr int kBookmarksManager = 338, kToggleBookmarkBar = 339;
  enum class BookmarkCommand { Open, NewTab, NewWindow, Add, Edit, Remove };
  void EnableBookmarks(std::function<void(BookmarkCommand, browser::Bookmark)> action) {
    bookmark_action_ = std::move(action);
  }
  void ShowBookmarkEditor(const browser::Bookmark& row, bool added, bool edit_url,
                          CefRefPtr<CefImage> icon,
                          std::function<bool(std::string, std::string, bool)> complete);
  void HideBookmarkEditor();
  void SetBookmarkBar(bool visible);
  bool bookmark_bar_visible() const { return bookmark_bar_visible_; }
  void SetBookmarks(std::vector<browser::Bookmark> rows,
                    const std::function<CefRefPtr<CefImage>(const std::string&)>& icon);
  void Favicon(browser::TabId tab, const std::string& url, CefRefPtr<CefImage> image);
  void DownloadIndicator(const std::vector<browser::DownloadItem>& items, bool enabled);
  void Downloads(const std::vector<browser::DownloadItem>& items,
                 std::function<void(browser::DownloadId)> cancel);
  void HideDownloads();
  void OnButtonPressed(CefRefPtr<CefButton> button) override;
  void OnButtonStateChanged(CefRefPtr<CefButton> button) override;
  void OnThemeChanged(CefRefPtr<CefView> view) override;
  void OnFocus(CefRefPtr<CefView> view) override;
  void OnBlur(CefRefPtr<CefView> view) override;
  void OnMenuButtonPressed(CefRefPtr<CefMenuButton> button,
                           const CefPoint& point,
                           CefRefPtr<CefMenuButtonPressedLock>) override;
  void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override;

 private:
  struct TabView {
    browser::TabId id, closing_predecessor;
    CefRefPtr<CefPanel> panel;
    CefRefPtr<CefLabelButton> art, select, close;
    std::wstring title;
    std::string favicon_url;
    CefRefPtr<CefImage> favicon;
    bool active = false, hover = false, close_hover = false, loading = false, dragged = false;
    int row_y = 0;
    CefRect from_bounds, target_bounds, ideal_bounds;
    shell_motion::Value placement;
    bool fresh = true;
    bool left_active = false, right_active = false;
    bool split = false, live = false, unloaded = false;
    bool foreground = false;
    bool media_playing = false;
    int split_side = 0;
    browser::TabId split_peer;
    std::int64_t generation = 0;
    std::wstring split_badge;
    std::string url;
    std::string resource_key;
  };
  CefRefPtr<CefLabelButton> Button(int id, const std::string& name, CefRefPtr<CefPanel> parent);
  void Paint(TabView& tab);
  void PaintControl(int id);
  bool OmniboxHit(POINT point) const;
  browser::TabId TabAtPreviewPointer() const;
  void UpdateTabPreview();
  void HideTabPreview();
  void ShowTabPreview(browser::TabId id, std::uint64_t serial, CefRefPtr<CefImage> image,
                      std::int64_t memory_bytes);
  void WatchTabPreview(std::uint64_t serial);
  void UpdateSplitToolbar(bool pending);
  void CancelSplitMenu();
  std::string SplitMenuKey() const;
  void PaintSuggestion(std::size_t index);
  void LayoutSuggestions();
  void LayoutFind();
  void LayoutDownloads();
  void PaintDownloadRow(std::size_t index);
  bool InstallCaptionHook();
  void TabMenu(browser::TabId tab, POINT point);
  bool SurfaceContextMenu(POINT point, bool show);
  void AddressMenu(POINT point);
  void FindMenu(POINT point);
  void UpdateTabDrag(POINT point);
  void UpdateAttachedTab(POINT point);
  CefPoint TabGrab(CefSize size) const;
  std::optional<CefRect> FloatingTabBounds(CefRefPtr<CefWindow> window) const;
  std::optional<std::size_t> ExternalDropIndex(POINT point,
                                               CefRect& indicator,
                                               bool attached = false);
  bool UpdateExternalDrag(POINT point);
  void ClearExternalDrag();
  void BeginSourceWindowDrag(POINT point);
  void SettleDragWindow();
  void ShowDropIndicator(const CefRect& screen_bounds);
  bool DragMember(browser::TabId tab) const;
  bool SplitDropValid() const;
  void UpdateSplitPreview(POINT point, bool schedule = true);
  void HideSplitPreview(bool immediate = true);
  void LayoutSplitPreview();
  bool TabPointer(UINT message, POINT point);
  bool SplitPointer(UINT message, POINT point);
  bool CancelSplitDrag(bool restore);
  void LayoutSplitFocus();
  void PaintDivider();
  struct PaneDecoration {
    std::array<CefRefPtr<CefOverlayController>, 4> outline;
    std::array<CefRefPtr<CefLabelButton>, 4> edges;
    CefRefPtr<CefPanel> toolbar, row;
    CefRefPtr<CefLabelButton> surface, domain, close;
    CefRefPtr<CefOverlayController> overlay;
    browser::TabId tab;
    std::string key;
  };
  void LayoutPaneDecoration(int index,
                            const browser::SplitGroup& group,
                            const CefRect& pane,
                            bool highlighted);
  std::map<browser::TabId, CefRect> TabBounds(const std::vector<browser::TabId>& order) const;
  int VerticalContentHeight() const;
  int VerticalScrollLimit() const;
  bool TabHit(CefRefPtr<CefView> view, POINT point) const;
  bool BubbleHit(POINT point) const;
  void SetVertical(bool vertical);
  void CreateVertical();
  void LayoutVertical();
  void LayoutVerticalRows();
  void HoverVertical(POINT point);
  void ScrollVertical(int pixels, bool cancel_drag = true);
  void StepVerticalMotion();
  void RefreshTabHover();
  void FinishTabReorder();
  bool MotionEnabled() const;
  void RefreshMotionPreference();
  void StartPanelMotion(bool pinned);
  void PlaceTab(TabView& tab, CefRect target, bool direct = false);
  void LayoutHorizontalTabs();
  void RaiseDraggedTabs();
  void UpdateCaption();
  void ClearRetiredTabs();
  void RestorePointerFocus();
  void ClearKeyboardFocus();
  void ClearTabContextFocus();
  void RestorePageExitFocus();
  void SuppressPointerFocus(POINT point);
  struct BubbleFrame {
    CefRefPtr<CefPanel> host, inset;
    CefRefPtr<CefLabelButton> surface;
    CefSize painted_size;
    float scale = 0;
  };
  BubbleFrame CreateBubble(CefRefPtr<CefPanel> content);
  void LayoutBubble(BubbleFrame& frame, CefRefPtr<CefPanel> content, CefRect bounds);
  void LayoutBookmarkEditor();
  void FinishBookmarkEditor(bool remove);
  void LayoutBookmarkBar();
  void PositionFind(ULONGLONG now);
  static void PositionPopup(CefRefPtr<CefOverlayController> overlay, CefRect bounds,
                            const shell_motion::Value& motion, ULONGLONG now);
  void PositionNotice();
  void StepNotice(std::uint64_t serial);
  static LRESULT CALLBACK CaptionProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
  static LRESULT CALLBACK InputProc(int, WPARAM, LPARAM);
  static thread_local std::vector<NativeChrome*> input_owners_;
  static thread_local HHOOK shared_input_hook_;
  browser::WorkspaceId projected_workspace_;
  TransferEligibility transfer_eligibility_;
  TransferDrop transfer_drop_;
  FloatingDrag floating_drag_;
  CefRefPtr<CefWindow> floating_window_;
  CefRefPtr<NativeChrome> attached_target_;
  NativeChrome* preview_controller_ = nullptr;
  bool floating_pending_ = false;
  bool source_window_drag_ = false;
  bool native_window_moving_ = false;
  bool native_window_cancelled_ = false;
  WINDOWPLACEMENT source_placement_{sizeof(WINDOWPLACEMENT)};
  RECT drag_window_bounds_{};
  POINT drag_window_grab_{}, drag_pointer_{};
  CefPoint drag_tab_grab_;
  CefSize drag_tab_size_;
  std::uint64_t drag_sequence_ = 0, drag_window_moves_ = 0, drag_window_work_max_ = 0;
  CefRefPtr<NativeChrome> external_target_;
  std::size_t external_index_ = 0;
  bool external_drag_ = false, external_valid_ = false, external_detach_ = false;
  CefRefPtr<CefOverlayController> transfer_indicator_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> root_, main_, tabstrip_, toolbar_, location_, location_row_, contents_,
      caption_space_;
  CefRefPtr<CefLabelButton> location_background_;
  CefSize location_painted_size_;
  float location_painted_scale_ = 0;
  CefRefPtr<CefLabelButton> divider_;
  CefRefPtr<CefPanel> divider_host_;
  bool split_button_pinned_ = false, split_menu_open_ = false, split_toolbar_pending_ = false;
  std::uint64_t split_menu_serial_ = 0;
  std::string split_menu_key_, split_button_key_;
  CefRefPtr<CefMenuModel> split_menu_model_;
  CefRefPtr<CefMenuButtonPressedLock> split_menu_lock_;
  std::array<PaneDecoration, 2> pane_decorations_;
  CefRefPtr<CefOverlayController> split_preview_;
  CefRefPtr<CefLabelButton> split_preview_view_;
  CefRefPtr<CefPanel> split_preview_panel_, split_preview_group_;
  CefRefPtr<CefLabelButton> split_preview_icon_, split_preview_label_;
  CefSize split_preview_size_;
  int split_preview_side_ = 0;
  bool split_preview_closing_ = false;
  browser::SplitPreviewDwell split_preview_dwell_;
  POINT split_preview_pointer_{};
  shell_motion::Value split_preview_reveal_;
  bool divider_hover_ = false, laying_split_ = false;
  SplitAction split_create_;
  SplitResize split_resize_;
  std::function<std::optional<browser::SplitGroup>()> split_current_;
  std::function<bool(browser::TabId, browser::TabId)> split_valid_;
  browser::SplitGroupId split_drag_;
  double split_drag_ratio_ = 0.5;
  CefRefPtr<CefPanel> body_, rail_space_, vertical_panel_, vertical_host_;
  CefRefPtr<CefPanel> bookmark_bar_;
  CefRefPtr<CefLabelButton> bookmark_overflow_;
  struct BookmarkButton {
    CefRefPtr<CefPanel> slot;
    CefRefPtr<CefLabelButton> button, art;
    CefRefPtr<CefImage> icon;
    int width;
  };
  std::vector<browser::Bookmark> bookmark_rows_;
  std::vector<BookmarkButton> bookmark_buttons_;
  std::map<int, CefRefPtr<CefLabelButton>> bookmark_action_art_;
  std::pair<float, bool> bookmark_paint_;
  std::function<void(BookmarkCommand, browser::Bookmark)> bookmark_action_;
  bool bookmark_bar_visible_ = false;
  std::size_t bookmark_visible_count_ = 0;
  CefRefPtr<CefPanel> devtools_slot_, devtools_separator_;
  CefRefPtr<CefView> devtools_view_;
  std::string devtools_side_ = "right";
  int devtools_width_ = 555, devtools_height_ = 300;
  bool resizing_devtools_ = false;
  bool DevToolsPointer(UINT message, POINT screen);
  CefRefPtr<CefPanel> vertical_header_, vertical_list_;
  CefRefPtr<CefScrollView> vertical_scroll_;
  CefRefPtr<CefOverlayController> vertical_overlay_;
  bool vertical_ = false, vertical_pinned_ = false, vertical_preview_ = false;
  std::optional<bool> theme_override_, painted_dark_;
  bool prefer_reduced_motion_ = false;
  bool vertical_hover_suppressed_ = false;
  bool reveal_active_ = true, menu_open_ = false, debug_capture_ = false;
  int vertical_offset_ = 0, vertical_viewport_height_ = 0, wheel_remainder_ = 0;
  int vertical_target_ = 0;
  int vertical_from_ = 0;
  ULONGLONG scroll_started_ = 0;
  bool vertical_pending_ = false, rows_moving_ = false;
  bool reorder_wait_ = false;
  shell_motion::Value panel_width_, reserved_width_;
  std::uint64_t motion_sample_time_ = shell_motion::now_ms();
  bool panel_initialized_ = false, tabs_initialized_ = false, panel_frame_ = false;
  bool snap_tabs_ = false;
  bool compact_toolbar_ = false;
  void ShowAgentMenu();
  void PaintAgentControl();
  CefRefPtr<CefPanel> agent_chip_;
  CefRefPtr<CefLabelButton> agent_chip_art_, private_indicator_;
  CefString agent_status_, agent_detail_;
  bool agent_taking_over_ = false, agent_stopped_ = false, agent_working_ = false;
  std::tuple<float, cef_color_t, cef_color_t, cef_button_state_t, bool> agent_chip_key_{};
  CefSize layout_size_;
  CefSize vertical_content_size_{48, 1};
  CefRect content_bounds_, vertical_body_bounds_;
  std::uint64_t retired_fill_repairs_ = 0;
  bool reduced_motion_ = false;
  bool keyboard_focus_ = false, match_case_ = false;
  CefRefPtr<CefButton> pointer_button_;
  std::vector<TabView> retired_tabs_;
  std::uint64_t motion_frames_ = 0, motion_last_tick_ = 0, motion_max_gap_ = 0,
                motion_work_max_ = 0;
  std::uint64_t layout_work_max_ = 0, content_resize_count_ = 0;
  CefRefPtr<CefTextfield> omnibox_;
  bool omnibox_hover_ = false, omnibox_focus_ = false;
  bool omnibox_pointer_press_ = false;
  unsigned omnibox_surface_ = 0;
  CefRefPtr<CefPanel> find_row_, find_separator_;
  CefRefPtr<CefOverlayController> find_overlay_;
  BubbleFrame find_frame_, download_frame_, suggestion_frame_;
  BubbleFrame bookmark_frame_;
  CefRefPtr<CefOverlayController> bookmark_editor_;
  CefRefPtr<CefPanel> bookmark_editor_panel_;
  CefRefPtr<CefTextfield> bookmark_name_, bookmark_address_;
  std::function<bool(std::string, std::string, bool)> bookmark_complete_;
  CefRect bookmark_anchor_;
  shell_motion::Value bookmark_motion_;
  BubbleFrame login_frame_;
  CefRefPtr<CefPanel> login_panel_;
  CefRefPtr<CefOverlayController> login_overlay_;
  CefRefPtr<CefLabelButton> login_primary_art_, download_badge_;
  CefRefPtr<CefImage> login_primary_image_;
  std::vector<CefRefPtr<CefLabelButton>> login_rows_;
  std::function<void(std::size_t)> login_action_;
  bool login_offer_ = false;
  int login_selection_ = -1;
  int login_pressed_ = -1;
  void PaintLoginAction(std::size_t index);
  shell_motion::Value find_reveal_;
  CefRect find_anchor_;
  CefRefPtr<CefTextfield> find_field_;
  CefRefPtr<CefLabelButton> find_result_;
  int find_text_width_ = 210;
  browser::TabId find_tab_;
  CefRefPtr<CefLabelButton> notice_, notice_art_;
  CefRefPtr<CefOverlayController> notice_overlay_;
  shell_motion::Value notice_motion_;
  std::tuple<int, float, unsigned, unsigned> notice_paint_;
  int notice_width_ = 0;
  std::string notice_text_;
  std::uint64_t notice_serial_ = 0;
  std::string navigation_notice_;
  std::function<std::vector<browser::HistoryRecord>()> recent_history_;
  std::function<void(std::string)> open_link_;
  std::function<CefRefPtr<CefImage>(const std::string&)> history_icon_;
  std::vector<browser::HistoryRecord> menu_history_;
  std::function<std::vector<std::pair<browser::WorkspaceId, std::string>>()> list_workspaces_;
  std::function<void(browser::WorkspaceId)> open_workspace_;
  std::function<void(bool)> name_workspace_;
  std::vector<std::pair<browser::WorkspaceId, std::string>> menu_workspaces_;
  std::function<void(browser::TabId, TabPreviewResult)> read_tab_preview_;
  CefRefPtr<CefOverlayController> tab_preview_;
  browser::TabId preview_tab_;
  std::uint64_t tab_preview_serial_ = 0;
  CefRefPtr<CefOverlayController> suggestions_;
  CefRefPtr<CefPanel> suggestion_panel_;
  struct SuggestionRow {
    CefRefPtr<CefPanel> panel, content;
    CefRefPtr<CefLabelButton> art, icon, title, separator, description, remove;
    std::tuple<int, float, unsigned, bool> paint;
    int icon_id = 5300;
    int title_width = 0, description_width = 0;
    bool hovered = false, has_description = false, removable = false;
  };
  std::vector<SuggestionRow> suggestion_rows_;
  std::size_t suggestion_row_count_ = 0;
  int selected_suggestion_ = -1;
  SuggestionAction suggestion_action_;
  CefRefPtr<CefOverlayController> downloads_;
  CefRect download_anchor_;
  shell_motion::Value download_motion_;
  CefRefPtr<CefPanel> download_panel_;
  CefRefPtr<CefPanel> download_list_;
  CefRefPtr<CefScrollView> download_scroll_;
  bool laying_downloads_ = false;
  std::vector<browser::DownloadItem> download_items_;
  std::function<void(browser::DownloadId)> download_cancel_;
  struct DownloadRow {
    CefRefPtr<CefLabelButton> icon, name, status, cancel;
    CefRefPtr<CefPanel> panel, top, text, track, progress;
    bool hovered = false;
  };
  std::vector<DownloadRow> download_rows_;
  CefRefPtr<CefLabelButton> download_empty_, download_title_, download_all_, download_close_;
  std::map<int, CefRefPtr<CefLabelButton>> controls_;
  std::map<browser::TabId, TabView> tabs_;
  std::map<int, std::pair<browser::TabId, bool>> actions_;
  std::vector<browser::TabId> order_;
  std::vector<browser::TabId> menu_tabs_;
  CefRefPtr<CefWindow> menu_window_;
  CefRefPtr<CefMenuModel> active_menu_model_;
  CefRefPtr<CefMenuButtonPressedLock> menu_lock_;
  std::size_t first_visible_ = 0;
  browser::TabId active_tab_;
  Action action_;
  TabAction tab_action_;
  ReorderAction reorder_;
  ReorderPreview reorder_preview_;
  PasteAction paste_;
  browser::TabId drag_tab_;
  browser::TabId drag_target_tab_;
  std::int64_t drag_source_generation_ = 0, drag_target_generation_ = 0;
  POINT drag_start_{};
  int drag_top_ = 0, drag_origin_ = 0;
  bool dragging_ = false;
  std::size_t drop_position_ = 0;
  std::vector<browser::TabId> drag_order_;
  std::vector<browser::TabId> drag_preview_order_;
  Diagnostic diagnostic_;
  const bool private_mode_, private_available_;
  std::optional<bool> private_cookie_blocking_;
  HWND caption_hwnd_ = nullptr;
  HWND page_exit_popup_ = nullptr;
  ULONGLONG page_exit_focus_deadline_ = 0;
  std::optional<std::pair<cef_color_t, cef_color_t>> page_exit_focus_colors_;
  HHOOK input_hook_ = nullptr;
  CefRefPtr<NativeChrome> caption_lifetime_;
  ULONG_PTR drawing_token_ = 0;
  float scale_ = 1;
  int tab_width_ = 240, next_button_ = 1000;
  bool ready_ = false, laying_out_ = false, loading_ = false, bookmarked_ = false,
       find_visible_ = false;
  int download_count_ = 0;
  int download_percent_ = -1;
  std::uint64_t layout_count_ = 0;
  std::uint64_t tab_image_builds_ = 0;
  std::string control_key_, zoom_label_ = "100%";
  IMPLEMENT_REFCOUNTING(NativeChrome);
};
