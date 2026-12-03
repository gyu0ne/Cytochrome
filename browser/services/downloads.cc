#include "services/downloads.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace browser {
bool download_terminal(DownloadState s) {
  return s == DownloadState::Completed || s == DownloadState::Cancelled ||
         s == DownloadState::Interrupted;
}
bool DownloadController::source_active(TabId source) const {
  owner();
  return std::any_of(items_.begin(), items_.end(), [source](const auto& pair) {
    const auto& item = pair.second;
    return (!source || item.originating_tab == source) && item.observable &&
           !download_terminal(item.state);
  });
}
std::string safe_download_name(std::string name) {
  const auto slash = name.find_last_of("/\\");
  if (slash != std::string::npos)
    name.erase(0, slash + 1);
  for (auto& c : name)
    if (static_cast<unsigned char>(c) < 32 ||
        std::string("<>:\"/\\|?*").find(c) != std::string::npos)
      c = '_';
  while (!name.empty() && (name.back() == '.' || name.back() == ' '))
    name.pop_back();
  if (name.empty() || name.size() > 180)
    return "download.bin";
  auto stem = name.substr(0, name.find('.'));
  std::transform(stem.begin(), stem.end(), stem.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
      (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
       stem.back() >= '1' && stem.back() <= '9'))
    name.insert(name.begin(), '_');
  return name;
}
bool valid_download_destination(const std::string& path) {
  // Bounded Windows local Save As paths: reject device/UNC/ADS/traversal ambiguity.
  if (path.size() < 4 || path.size() > 32700 ||
      !std::isalpha(static_cast<unsigned char>(path[0])) || path[1] != ':' ||
      (path[2] != '\\' && path[2] != '/'))
    return false;
  std::string component;
  for (std::size_t i = 3; i <= path.size(); ++i) {
    if (i == path.size() || path[i] == '\\' || path[i] == '/') {
      if (component.empty() || component == "." || component == ".." ||
          safe_download_name(component) != component)
        return false;
      component.clear();
    } else
      component += path[i];
  }
  return true;
}
std::string download_status(const DownloadItem& item) {
  const char* names[] = {"저장 위치 선택", "다운로드 중", "완료", "취소됨", "중단됨"};
  const bool unknown = !item.observable && !download_terminal(item.state);
  auto text = std::string(unknown ? "상태 확인 불가 (원본 탭 닫힘)"
                                  : names[static_cast<int>(item.state)]) +
              " · " + std::to_string(item.received) + "바이트";
  if (item.total >= 0)
    text += " / " + std::to_string(item.total);
  else
    text += " / 전체 크기 알 수 없음";
  if (unknown)
    text += " · 진행 상태를 확인할 수 없으며 다운로드 슬롯은 유지됩니다";
  if (item.cancel_requested && !download_terminal(item.state))
    text += " · 취소 요청됨";
  if (unknown && item.cancel_requested)
    text += " · 취소 확인 불가";
  if (item.interruption)
    text += " · 오류 코드 " + std::to_string(item.interruption);
  return text;
}
std::string download_text(const DownloadItem& item) {
  auto text = item.suggested_name + " · " + download_status(item);
  if (!item.destination.empty())
    text += "\n" + item.destination;
  return text;
}
DownloadController::DownloadController(std::uint64_t session,
                                       ProfileId profile,
                                       DownloadEngine& engine)
    : session_(session), profile_(profile), engine_(engine) {
  if (!session || !profile)
    throw std::invalid_argument("Invalid download scope");
}
void DownloadController::owner() const {
  if (std::this_thread::get_id() != owner_)
    throw std::logic_error("Download owner sequence violation");
}
bool DownloadController::event(const DownloadEvent& event) {
  owner();
  const auto& incoming = event.item;
  const auto id = incoming.id;
  if (!running_ || id.session != session_ || id.profile != profile_.value ||
      incoming.profile != profile_ || incoming.originating_tab.value != id.tab || id.tab <= 0 ||
      id.runtime <= 0 || id.browser <= 0 || !incoming.sequence || incoming.received < 0 ||
      incoming.total < -1 || incoming.url.size() > 16384 || incoming.destination.size() > 32700)
    return false;
  if (incoming.state < DownloadState::AwaitingDestination ||
      incoming.state > DownloadState::Interrupted || event.kind < DownloadEventKind::Update ||
      event.kind > DownloadEventKind::SourceClosed)
    return false;
  auto it = items_.find(id);
  if (it != items_.end()) {
    if (incoming.sequence <= it->second.sequence || download_terminal(it->second.state))
      return false;
    if (event.kind == DownloadEventKind::SourceClosed) {
      it->second.observable = false;
      it->second.sequence = incoming.sequence;
      return true;
    }
    if (!it->second.observable)
      return false;
  } else {
    if (event.kind != DownloadEventKind::Update)
      return false;
    if (items_.size() >= 128) {
      auto old = std::find_if(items_.begin(), items_.end(),
                              [](const auto& x) { return download_terminal(x.second.state); });
      if (old == items_.end())
        return false;
      items_.erase(old);
    }
  }
  auto value = incoming;
  value.suggested_name = safe_download_name(value.suggested_name);
  if (it != items_.end()) {
    value.cancel_requested = it->second.cancel_requested;
    value.started_ms = it->second.started_ms;
    if (value.destination.empty())
      value.destination = it->second.destination;
    if (it->second.state == DownloadState::InProgress &&
        value.state == DownloadState::AwaitingDestination)
      value.state = DownloadState::InProgress;
  }
  items_[id] = std::move(value);
  return true;
}
bool DownloadController::command(const DownloadCommand& command) {
  owner();
  auto it = items_.find(command.id);
  if (!running_ || it == items_.end() || download_terminal(it->second.state) ||
      (command.kind != DownloadCommandKind::ChooseDestination &&
       command.kind != DownloadCommandKind::Cancel))
    return false;
  if (command.kind == DownloadCommandKind::ChooseDestination &&
      it->second.state != DownloadState::AwaitingDestination)
    return false;
  if (command.kind == DownloadCommandKind::Cancel) {
    if (it->second.cancel_requested)
      return false;
    it->second.cancel_requested = true;
  }
  engine_.download_command(command);
  return true;
}
std::vector<DownloadItem> DownloadController::items(ProfileId profile) const {
  owner();
  std::vector<DownloadItem> result;
  if (profile == profile_)
    for (auto it = items_.rbegin(); it != items_.rend(); ++it)
      result.push_back(it->second);
  return result;
}
std::size_t DownloadController::active() const {
  owner();
  return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const auto& x) {
    return !download_terminal(x.second.state);
  }));
}
void DownloadController::shutdown() {
  owner();
  running_ = false;
}
}  // namespace browser
