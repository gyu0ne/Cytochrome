#include "services/downloads.h"

#include <iostream>
#include <stdexcept>

using namespace browser;
#define CHECK(x)                    \
  do {                              \
    if (!(x))                       \
      throw std::runtime_error(#x); \
  } while (false)
struct Engine : DownloadEngine {
  std::vector<DownloadCommand> commands;
  void download_command(const DownloadCommand& c) override { commands.push_back(c); }
};
DownloadEvent update(std::uint32_t cef, std::uint64_t sequence, DownloadState state) {
  DownloadItem item;
  item.id = {1, 1, 10, 2, 30, cef};
  item.profile = ProfileId{1};
  item.originating_tab = TabId{10};
  item.sequence = sequence;
  item.url = "https://example.org/file";
  item.suggested_name = "../fixture.txt";
  item.state = state;
  return {item};
}
int main() {
  try {
    Engine engine;
    DownloadController controller(1, ProfileId{1}, engine);
    auto event = update(1, 1, DownloadState::AwaitingDestination);
    event.item.started_ms = 1'795'000'000'000;
    auto invalid = event;
    invalid.item.state = static_cast<DownloadState>(99);
    CHECK(!controller.event(invalid));
    invalid = event;
    invalid.kind = static_cast<DownloadEventKind>(99);
    CHECK(!controller.event(invalid));
    CHECK(controller.event(event));
    CHECK(!controller.command({static_cast<DownloadCommandKind>(99), event.item.id}));
    CHECK(controller.items(ProfileId{2}).empty());
    CHECK(controller.items(ProfileId{1})[0].suggested_name == "fixture.txt");
    CHECK(controller.command({DownloadCommandKind::ChooseDestination, event.item.id}));
    CHECK(engine.commands.size() == 1);
    CHECK(!controller.event(event));
    event.item.sequence = 2;
    event.item.state = DownloadState::InProgress;
    event.item.started_ms = 1'795'086'400'000;
    event.item.total = 100;
    event.item.received = 100;
    CHECK(controller.event(event));
    CHECK(controller.items(ProfileId{1})[0].started_ms == 1'795'000'000'000);
    CHECK(controller.active() == 1);  // Equal bytes is not completion.
    CHECK(controller.source_active(TabId{10}));
    CHECK(controller.source_active());
    CHECK(!controller.source_active(TabId{11}));
    CHECK(controller.command({DownloadCommandKind::Cancel, event.item.id}));
    CHECK(!controller.command({DownloadCommandKind::Cancel, event.item.id}));
    CHECK(controller.items(ProfileId{1})[0].cancel_requested);
    event.item.sequence = 3;
    event.item.state = DownloadState::Cancelled;
    CHECK(controller.event(event));
    CHECK(controller.active() == 0);
    event.item.sequence = 4;
    event.item.state = DownloadState::Completed;
    CHECK(!controller.event(event));
    CHECK(!controller.command({DownloadCommandKind::Cancel, event.item.id}));
    event = update(2, 1, DownloadState::InProgress);
    CHECK(controller.event(event));
    CHECK(download_text(event.item).find("전체 크기 알 수 없음") != std::string::npos);
    event.item.sequence = 2;
    event.kind = DownloadEventKind::SourceClosed;
    CHECK(controller.event(event));
    CHECK(!controller.items(ProfileId{1})[0].observable);
    CHECK(controller.active() == 1);     // Losing observations is not a cancellation.
    CHECK(!controller.source_active());  // Unknown still reserves capacity, but is not observable.
    const auto unknown = controller.items(ProfileId{1})[0];
    CHECK(download_text(unknown).find("상태 확인 불가 (원본 탭 닫힘)") != std::string::npos);
    CHECK(download_text(unknown).find("다운로드 중") == std::string::npos);
    CHECK(download_text(unknown).find("다운로드 슬롯은 유지됩니다") != std::string::npos);
    event.item.sequence = 3;
    event.kind = DownloadEventKind::Update;
    event.item.state = DownloadState::Completed;
    CHECK(!controller.event(event));
    CHECK(controller.command({DownloadCommandKind::Cancel, event.item.id}));
    CHECK(download_text(controller.items(ProfileId{1})[0]).find("취소 확인 불가") !=
          std::string::npos);
    CHECK(controller.items(ProfileId{1})[0].state == DownloadState::InProgress);
    CHECK(controller.active() == 1);  // No acknowledgement: keep the conservative reservation.
    event = update(2, 1, DownloadState::InProgress);
    event.item.id.runtime = 3;  // Same CEF ID, different runtime is a different transfer.
    CHECK(controller.event(event));
    event.item.id.browser = 31;
    CHECK(controller.event(event));
    event.item.id.session = 2;
    CHECK(!controller.event(event));
    event.item.id.session = 1;
    event.item.profile = ProfileId{2};
    CHECK(!controller.event(event));
    event = update(3, 1, DownloadState::Interrupted);
    event.item.interruption = 38;
    CHECK(controller.event(event));
    CHECK(download_text(event.item).find("오류 코드 38") != std::string::npos);
    event.item.sequence = 2;
    event.item.state = DownloadState::InProgress;
    CHECK(!controller.event(event));  // Retry is a fresh download, no silent terminal regression.
    for (std::uint32_t i = 4; i < 200; ++i)
      CHECK(controller.event(update(i, 1, DownloadState::Completed)));
    CHECK(controller.items(ProfileId{1}).size() == 128);
    controller.shutdown();
    CHECK(!controller.event(update(300, 1, DownloadState::Completed)));
    CHECK(!controller.command({DownloadCommandKind::Cancel, event.item.id}));
    for (const auto& name : {"../x.txt", "C:\\a\\x.txt", "..", "CON", "NUL.txt", "a:b?c.txt", ""}) {
      const auto safe = safe_download_name(name);
      CHECK(!safe.empty() && safe.find_first_of("/\\:") == std::string::npos);
      CHECK(safe != "." && safe != "..");
    }
    CHECK(safe_download_name("한글.txt") == "한글.txt");
    CHECK(valid_download_destination("C:\\synthetic\\file.txt"));
    CHECK(valid_download_destination("C:/synthetic/한글.txt"));
    for (const auto& path : {"relative.txt", "C:\\a\\..\\b", "\\\\server\\a", "C:\\x:ads",
                             "C:\\NUL.txt", "C:\\a\\", "C:\\a.\\x", "C:\\a\\.\\x"})
      CHECK(!valid_download_destination(path));
    bool rejected = false;
    std::thread other([&] {
      try {
        controller.active();
      } catch (const std::logic_error&) {
        rejected = true;
      }
    });
    other.join();
    CHECK(rejected);
    std::cout << "Download transitions/identity/profiles/lifetime/bounds/destination safety PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
