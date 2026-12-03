#pragma once

#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/cef_values.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

class TabPreviewProbe final : public CefDevToolsMessageObserver, public CefTask {
 public:
  using Sample = std::function<std::int64_t()>;
  using Complete = std::function<void(CefRefPtr<CefImage>, std::int64_t)>;

  static void Read(CefRefPtr<CefBrowser> browser, Sample sample, Complete complete) {
    const auto probe = CefRefPtr<TabPreviewProbe>(
        new TabPreviewProbe(browser->GetHost(), std::move(sample), std::move(complete)));
    const auto host = probe->host_;
    probe->registration_ = host->AddDevToolsMessageObserver(probe);
    if (!probe->registration_) {
      probe->Finish(0);
      return;
    }
    const auto options = CefDictionaryValue::Create();
    options->SetString("format", "jpeg");
    options->SetInt("quality", 70);
    options->SetInt("maxWidth", 400);
    options->SetInt("maxHeight", 225);
    options->SetInt("maxFramesInFlight", 1);
    // Use one compositor frame without emulating a viewport or activating a background tab.
    probe->stream_requested_ = host->ExecuteDevToolsMethod(0, "Page.startScreencast", options) != 0;
    probe->Execute();
  }

  void OnDevToolsEvent(CefRefPtr<CefBrowser>, const CefString& method, const void* result,
                       std::size_t size) override {
    if (!complete_ || !stream_requested_ || image_ || method != "Page.screencastFrame")
      return;
    const auto reply = ReadDictionary(result, size);
    const auto binary = reply ? CefBase64Decode(reply->GetString("data")) : nullptr;
    if (!binary || !binary->GetSize() || binary->GetSize() > 384 * 1024)
      return;
    std::vector<unsigned char> bytes(binary->GetSize());
    const auto image = CefImage::CreateImage();
    if (binary->GetData(bytes.data(), bytes.size(), 0) != bytes.size() ||
        !image->AddJPEG(1, bytes.data(), bytes.size()) ||
        image->GetWidth() > 800 || image->GetHeight() > 450)
      return;
    image_ = image;
  }

  void Execute() override {
    if (!complete_)
      return;
    const auto bytes = image_ ? sample_() : 0;
    if (bytes > 0 || !stream_requested_ || std::chrono::steady_clock::now() >= deadline_ ||
        !CefPostDelayedTask(TID_UI, CefRefPtr<TabPreviewProbe>(this), 120))
      Finish(bytes);
  }

 private:
  void Finish(std::int64_t bytes) {
    auto complete = std::exchange(complete_, {});
    if (stream_requested_)
      host_->ExecuteDevToolsMethod(0, "Page.stopScreencast", nullptr);
    registration_ = nullptr;
    host_ = nullptr;
    complete(std::exchange(image_, nullptr), bytes);
  }

  TabPreviewProbe(CefRefPtr<CefBrowserHost> host, Sample sample, Complete complete)
      : host_(std::move(host)), sample_(std::move(sample)), complete_(std::move(complete)),
        deadline_(std::chrono::steady_clock::now() + std::chrono::milliseconds(2300)) {}

  static CefRefPtr<CefDictionaryValue> ReadDictionary(const void* result, std::size_t size) {
    if (!result || size > 512 * 1024)
      return nullptr;
    const auto json = CefParseJSON(std::string(static_cast<const char*>(result), size),
                                   JSON_PARSER_RFC);
    return json && json->GetType() == VTYPE_DICTIONARY ? json->GetDictionary() : nullptr;
  }

  CefRefPtr<CefBrowserHost> host_;
  Sample sample_;
  Complete complete_;
  std::chrono::steady_clock::time_point deadline_;
  CefRefPtr<CefRegistration> registration_;
  CefRefPtr<CefImage> image_;
  bool stream_requested_ = false;
  IMPLEMENT_REFCOUNTING(TabPreviewProbe);
};
