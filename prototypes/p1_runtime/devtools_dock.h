#pragma once

#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_fill_layout.h"
#include "include/views/cef_window.h"

#include <functional>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace devtools_dock {
inline constexpr char url[] = "devtools://devtools/bundled/devtools_app.html?can_dock=true";
inline constexpr char marker[] = "feather.devtools.dock";
inline constexpr char response[] = "feather.devtools.response";

class ProtocolTask final : public CefTask {
 public:
  explicit ProtocolTask(std::function<void()> action) : action_(std::move(action)) {}
  void Execute() override { action_(); }

 private:
  std::function<void()> action_;
  IMPLEMENT_REFCOUNTING(ProtocolTask);
};

class Detached final : public CefWindowDelegate {
 public:
  Detached(CefRefPtr<CefBrowserView> view, std::function<void()> closed)
      : view_(view), closed_(std::move(closed)) {}
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override { return {120, 100, 1020, 700}; }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window_ = window;
    window_->SetToFillLayout();
    window_->AddChildView(view_);
    window_->SetTitle("개발자 도구");
    window_->Show();
    window_->Activate();
    view_->RequestFocus();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override { window_ = nullptr; }
  bool CanClose(CefRefPtr<CefWindow>) override {
    if (view_) {
      closed_();
      return false;
    }
    return true;
  }
  void ReleaseView() {
    if (window_ && view_)
      window_->RemoveChildView(view_);
    view_ = nullptr;
    if (window_)
      window_->Close();
  }
 private:
  CefRefPtr<CefBrowserView> view_;
  CefRefPtr<CefWindow> window_;
  std::function<void()> closed_;
  IMPLEMENT_REFCOUNTING(Detached);
};

class Dock final : public CefClient,
                   public CefBrowserViewDelegate,
                   public CefLifeSpanHandler,
                   public CefRequestHandler,
                   public CefResourceRequestHandler,
                   public CefDevToolsMessageObserver {
 public:
  using Changed = std::function<void()>;
  using Close = std::function<void()>;
  Dock(CefRefPtr<CefBrowser> target, Changed changed, Close close)
      : target_(target), changed_(std::move(changed)), close_(std::move(close)),
        info_id_(--next_request_), attach_id_(--next_request_), inspect_id_(--next_request_) {}
  bool Start() {
    auto extra = CefDictionaryValue::Create();
    extra->SetBool(marker, true);
    view_ = CefBrowserView::CreateBrowserView(this, url, {}, extra,
                                             target_->GetHost()->GetRequestContext(), this);
    return !!view_;
  }
  CefRefPtr<CefBrowserView> view() const { return view_; }
  bool detached() const { return !!detached_; }
  const std::string& side() const { return side_; }
  void Focus() {
    if (view_) {
      if (const auto window = view_->GetWindow(); window && !window->IsActive())
        window->Activate();
      view_->RequestFocus();
    }
  }
  void Inspect(CefPoint point) {
    inspect_ = point;
    InspectPending();
  }
  void Stop() {
    closing_ = true;
    if (detached_) {
      detached_->ReleaseView();
      detached_ = nullptr;
    }
    if (view_) {
      const auto parent = view_->GetParentView();
      if (parent && parent->AsPanel())
        parent->AsPanel()->RemoveChildView(view_);
      view_ = nullptr;
    }
    // An in-flight attach reply must still be retired even if the UI closed.
    if (!attaching_ || !session_.empty())
      ReleaseSession();
  }

  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request, bool, bool) override {
    return !frame->IsMain() || request->GetURL() != url;
  }
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&,
                        CefRequestHandler::WindowOpenDisposition, bool) override { return true; }
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&,
                     const CefString&, CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&,
                     CefWindowInfo&, CefRefPtr<CefClient>&, CefBrowserSettings&,
                     CefRefPtr<CefDictionaryValue>&, bool*) override { return true; }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>,
      bool, bool, const CefString&, bool&) override {
    return this;
  }
  cef_return_value_t OnBeforeResourceLoad(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                                        CefRefPtr<CefRequest> request,
                                        CefRefPtr<CefCallback>) override {
    CefURLParts parts;
    if (CefParseURL(request->GetURL(), parts) && CefString(&parts.scheme) == "devtools" &&
        CefString(&parts.host) == "devtools" && CefString(&parts.path).ToString().starts_with("/bundled/"))
      return RV_CONTINUE;
    return RV_CANCEL;
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int,
                                 const CefString&) override { close_(); }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                CefProcessId source, CefRefPtr<CefProcessMessage> message) override {
    if (closing_ || source != PID_RENDERER || message->GetName() != marker || !view_ ||
        !view_->GetBrowser() || !view_->GetBrowser()->IsSame(browser) ||
        !frame->IsMain() || frame->GetURL() != url)
      return false;
    const auto args = message->GetArgumentList();
    const auto action = args->GetString(0);
    if (action == "protocol") {
      const auto json = args->GetString(1);
      const auto parsed = CefParseJSON(json, JSON_PARSER_RFC);
      if (parsed && parsed->GetType() == VTYPE_DICTIONARY) {
        const auto request = parsed->GetDictionary();
        if (session_.empty() || attaching_) {
          if (pending_.size() < 512)
            pending_.push_back(request->Copy(false));
          Connect();
        } else {
          Forward(request);
        }
      }
    } else if (action == "dock") {
      const auto position = args->GetString(1);
      if (position == "undocked") {
        SetDetached(true);
      } else {
        side_ = position == "bottom" || position == "left" ? position.ToString() : "right";
        if (detached_)
          SetDetached(false);
        else
          changed_();
      }
    } else if (action == "close") {
      close_();
    } else if (action == "focus") {
      Focus();
    }
    return true;
  }
  bool OnDevToolsMessage(CefRefPtr<CefBrowser>, const void* bytes, size_t size) override {
    const auto value = CefParseJSON(CefString(std::string(static_cast<const char*>(bytes), size)),
                                   JSON_PARSER_RFC);
    if (!value || value->GetType() != VTYPE_DICTIONARY)
      return false;
    const auto message = value->GetDictionary();
    const int id = message->GetInt("id");
    const auto session_id = message->GetString("sessionId").ToString();
    if (session_id.empty() && id == info_id_) {
      const auto result = message->GetDictionary("result");
      const auto info = result ? result->GetDictionary("targetInfo") : nullptr;
      if (!info || closing_) {
        ReleaseSession();
        if (!closing_)
          close_();
        return false;
      }
      auto params = CefDictionaryValue::Create();
      params->SetString("targetId", info->GetString("targetId"));
      params->SetBool("flatten", true);
      CefPostTask(TID_UI, new ProtocolTask([self = CefRefPtr<Dock>(this), params] {
        if (self->closing_ || !self->Send(self->attach_id_, "Target.attachToTarget", params)) {
          self->ReleaseSession();
          if (!self->closing_)
            self->close_();
        }
      }));
    } else if (session_id.empty() && id == attach_id_) {
      const auto result = message->GetDictionary("result");
      session_ = result ? result->GetString("sessionId").ToString() : std::string{};
      CefPostTask(TID_UI, new ProtocolTask([self = CefRefPtr<Dock>(this)] {
        if (self->closing_ || self->session_.empty()) {
          self->ReleaseSession();
          if (!self->closing_)
            self->close_();
          return;
        }
        self->attaching_ = false;
        auto requests = std::move(self->pending_);
        for (auto request : requests)
          self->Forward(request);
        self->InspectPending();
      }));
    } else if (!closing_ && !session_id.empty() &&
               (session_id == session_ || children_.contains(session_id))) {
      if (id == inspect_id_ && session_id == session_) {
        if (const auto result = message->GetDictionary("result")) {
          auto event = CefDictionaryValue::Create();
          event->SetString("method", "Overlay.inspectNodeRequested");
          event->SetDictionary("params", result->Copy(false));
          Deliver(event);
        }
      } else {
        const auto method = message->GetString("method");
        if (method == "Target.attachedToTarget" || method == "Target.detachedFromTarget") {
          if (const auto params = message->GetDictionary("params")) {
            const auto child = params->GetString("sessionId").ToString();
            if (method == "Target.attachedToTarget" && !child.empty())
              children_.insert(child);
            else
              children_.erase(child);
          }
        }
        if (session_id == session_) {
          const auto reply = message->Copy(false);
          reply->Remove("sessionId");
          Deliver(reply);
        } else {
          Deliver(message);
        }
      }
    }
    return false;  // Keep existing CEF observers independent of this session.
  }
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override {
    if (!closing_)
      close_();
  }

 private:
  void SetDetached(bool detached) {
    if (detached == !!detached_ || !view_)
      return;
    if (detached) {
      detached_ = new Detached(view_, close_);
      changed_();
      CefWindow::CreateTopLevelWindow(detached_);
    } else {
      detached_->ReleaseView();
      detached_ = nullptr;
      changed_();
      Focus();
    }
  }
  void Connect() {
    if (registration_)
      return;
    attaching_ = true;
    registration_ = target_->GetHost()->AddDevToolsMessageObserver(this);
    if (!Send(info_id_, "Target.getTargetInfo", nullptr)) {
      ReleaseSession();
      close_();
    }
  }
  void ReleaseSession() {
    const auto session = std::exchange(session_, {});
    registration_ = nullptr;
    attaching_ = false;
    if (!session.empty() && target_->IsValid()) {
      auto params = CefDictionaryValue::Create();
      params->SetString("sessionId", session);
      Send(--next_request_, "Target.detachFromTarget", params);
    }
  }
  bool Send(int id, const char* method, CefRefPtr<CefDictionaryValue> params, bool inspect = false) {
    auto command = CefDictionaryValue::Create();
    command->SetInt("id", id);
    command->SetString("method", method);
    if (params)
      command->SetDictionary("params", params);
    if (inspect)
      command->SetString("sessionId", session_);
    return Send(command);
  }
  bool Send(CefRefPtr<CefDictionaryValue> command) {
    auto value = CefValue::Create();
    value->SetDictionary(command);
    const auto bytes = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
    return target_->IsValid() && target_->GetHost()->SendDevToolsMessage(bytes.data(), bytes.size());
  }
  void Forward(CefRefPtr<CefDictionaryValue> request) {
    const auto method = request->GetString("method").ToString();
    if (request->GetType("id") != VTYPE_INT || request->GetInt("id") <= 0 || method.empty())
      return;
    const auto child = request->GetString("sessionId").ToString();
    if (!child.empty() && !children_.contains(child))
      return;
    // The page inspector discovers its own child targets through auto-attach.
    if (method.starts_with("Target.") && method != "Target.setAutoAttach") {
      auto reply = CefDictionaryValue::Create(), error = CefDictionaryValue::Create();
      reply->SetInt("id", request->GetInt("id"));
      if (!child.empty())
        reply->SetString("sessionId", child);
      error->SetInt("code", -32601);
      error->SetString("message", "Only auto-attached targets are available.");
      reply->SetDictionary("error", error);
      Deliver(reply);
      return;
    }
    auto command = request->Copy(false);
    command->SetString("sessionId", child.empty() ? session_ : child);
    Send(command);
  }
  void InspectPending() {
    if (!inspect_ || session_.empty())
      return;
    auto params = CefDictionaryValue::Create();
    params->SetInt("x", inspect_->x);
    params->SetInt("y", inspect_->y);
    inspect_.reset();
    Send(inspect_id_, "DOM.getNodeForLocation", params, true);
  }
  void Deliver(CefRefPtr<CefDictionaryValue> dictionary) {
    const auto browser = view_ ? view_->GetBrowser() : nullptr;
    const auto frame = browser ? browser->GetMainFrame() : nullptr;
    if (!frame || !frame->IsValid() || frame->GetURL() != url)
      return;
    auto value = CefValue::Create();
    value->SetDictionary(dictionary->Copy(false));
    auto message = CefProcessMessage::Create(response);
    message->GetArgumentList()->SetString(0, CefWriteJSON(value, JSON_WRITER_DEFAULT));
    frame->SendProcessMessage(PID_RENDERER, message);
  }

  CefRefPtr<CefBrowser> target_;
  Changed changed_;
  Close close_;
  const int info_id_, attach_id_, inspect_id_;
  static inline int next_request_ = 0;
  CefRefPtr<CefBrowserView> view_;
  CefRefPtr<Detached> detached_;
  CefRefPtr<CefRegistration> registration_;
  std::string session_;
  std::set<std::string> children_;
  std::vector<CefRefPtr<CefDictionaryValue>> pending_;
  std::optional<CefPoint> inspect_;
  std::string side_ = "right";
  bool attaching_ = false, closing_ = false;
  IMPLEMENT_REFCOUNTING(Dock);
};
}  // namespace devtools_dock
