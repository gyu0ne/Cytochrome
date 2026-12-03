#pragma once

#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/cef_values.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

class AgentSnapshot final : public CefDevToolsMessageObserver, public CefTask {
 public:
  using Complete = std::function<void(CefRefPtr<CefListValue>, bool)>;

  static void Read(CefRefPtr<CefBrowser> browser, std::string scope, int limit, Complete complete) {
    CefRefPtr<AgentSnapshot> probe = new AgentSnapshot(std::move(scope), limit, std::move(complete));
    auto host = browser->GetHost();
    probe->registration_ = host->AddDevToolsMessageObserver(probe);
    auto params = CefDictionaryValue::Create();
    params->SetInt("depth", 14);
    if (probe->registration_)
      probe->message_ = host->ExecuteDevToolsMethod(0, "Accessibility.getFullAXTree", params);
    if (!probe->message_ || !CefPostDelayedTask(TID_UI, probe, 3000))
      probe->Finish(nullptr, false);
  }

  void Execute() override { Finish(nullptr, false); }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message, bool success,
                              const void* result, std::size_t size) override {
    if (!complete_ || message != message_)
      return;
    if (!success || !result || size > 2 * 1024 * 1024) {
      Finish(nullptr, false);
      return;
    }
    const auto reply = CefParseJSON(std::string(static_cast<const char*>(result), size),
                                   JSON_PARSER_RFC);
    auto dictionary = reply && reply->GetType() == VTYPE_DICTIONARY
                          ? reply->GetDictionary() : nullptr;
    const auto nodes = dictionary ? dictionary->GetList("nodes") : nullptr;
    if (!nodes) {
      Finish(nullptr, false);
      return;
    }
    std::map<std::string, std::string> parents;
    std::set<std::string> editors;
    std::set<std::string> sections;
    for (std::size_t i = 0; i < nodes->GetSize(); ++i) {
      const auto node = nodes->GetDictionary(i);
      if (!node)
        continue;
      const auto id = node->GetString("nodeId").ToString();
      parents.emplace(id, node->GetString("parentId").ToString());
      const auto role = node->GetDictionary("role");
      const auto type = role ? role->GetString("value").ToString() : "";
      if (type == scope_)
        sections.insert(id);
      if (type == "textbox" || type == "searchbox" || type == "combobox" || type == "spinbutton")
        editors.insert(id);
      if (auto properties = node->GetList("properties"))
        for (std::size_t j = 0; j < properties->GetSize(); ++j)
          if (auto property = properties->GetDictionary(j);
              property && property->GetString("name") == "editable") {
            editors.insert(id);
            break;
          }
    }

    auto snapshot = CefListValue::Create();
    bool truncated = false;
    for (std::size_t i = 0; i < nodes->GetSize(); ++i) {
      const auto node = nodes->GetDictionary(i);
      if (!node || node->GetBool("ignored"))
        continue;
      // Chromium can expose editable values as StaticText descendants, as well as AX values.
      bool editable_content = false;
      bool in_scope = scope_.empty() || sections.count(node->GetString("nodeId").ToString());
      auto parent = node->GetString("parentId").ToString();
      for (int depth = 0; !parent.empty() && depth < 16; ++depth) {
        if (editors.count(parent)) {
          editable_content = true;
          break;
        }
        in_scope = in_scope || sections.count(parent);
        const auto ancestor = parents.find(parent);
        parent = ancestor == parents.end() ? "" : ancestor->second;
      }
      if (editable_content || !in_scope)
        continue;
      const auto role_value = node->GetDictionary("role");
      const auto name_value = node->GetDictionary("name");
      const auto role = role_value ? role_value->GetString("value").ToString() : "";
      auto name = name_value ? name_value->GetString("value").ToWString() : L"";
      if (role.empty() || role == "InlineTextBox" || (role == "generic" && name.empty()))
        continue;
      if (snapshot->GetSize() == static_cast<std::size_t>(limit_)) {
        truncated = true;
        break;
      }
      if (name.size() > 240)
        name = name.substr(0, 239) + L"…";
      auto row = CefDictionaryValue::Create();
      row->SetString("role", role);
      row->SetString("name", name);
      snapshot->SetDictionary(snapshot->GetSize(), row);
    }
    Finish(snapshot, truncated);
  }

 private:
  AgentSnapshot(std::string scope, int limit, Complete complete)
      : scope_(std::move(scope)), limit_(limit), complete_(std::move(complete)) {}

  void Finish(CefRefPtr<CefListValue> nodes, bool truncated) {
    auto complete = std::exchange(complete_, {});
    registration_ = nullptr;
    if (complete)
      complete(nodes, truncated);
  }

  std::string scope_;
  int limit_;
  Complete complete_;
  CefRefPtr<CefRegistration> registration_;
  int message_ = 0;
  IMPLEMENT_REFCOUNTING(AgentSnapshot);
};
