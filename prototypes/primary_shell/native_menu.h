#pragma once

#include "include/cef_menu_model.h"
#include "include/cef_menu_model_delegate.h"
#include "include/views/cef_window.h"

#include <functional>
#include <map>
#include <vector>

inline constexpr int kShellZoomRow = 28100;
inline constexpr int kShellZoomResetButton = 28101;

// Public Views presentation for product menus; command models remain authoritative.
CefRefPtr<CefWindow> ShowShellMenu(CefRefPtr<CefWindow> parent,
                                   bool animate,
                                   CefRefPtr<CefMenuModel> model,
                                   CefRefPtr<CefMenuModelDelegate> delegate,
                                   CefPoint anchor,
                                   cef_menu_anchor_position_t alignment = CEF_MENU_ANCHOR_TOPLEFT,
                                   std::function<void(int, POINT)> context = {},
                                   std::map<int, CefRefPtr<CefImage>> icons = {},
                                   int open_page_command = -1);
bool ShellMenuContext(POINT point);
bool ShellMenuKey(HWND window, int key, bool shift, bool alt);
CefRefPtr<CefMenuModel> CopyShellMenuModel(CefRefPtr<CefMenuModel> source,
                                           CefRefPtr<CefMenuModelDelegate> delegate);

bool ShowShellDialog(CefRefPtr<CefWindow> parent,
                     const CefString& title,
                     std::vector<CefString> detail,
                     const CefString& accept,
                     const CefString& cancel,
                     std::function<void(bool)> complete);

bool ShowShellNameDialog(CefRefPtr<CefWindow> parent,
                         const CefString& title,
                         const CefString& name,
                         std::function<void(std::string)> complete);
