#include <sqlite3.h>
#include "../../prototypes/p1_runtime/new_tab_page.h"
#include "services/browsing_data.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace browser;
#define CHECK(x)                    \
  do {                              \
    if (!(x))                       \
      throw std::runtime_error(#x); \
  } while (false)
template <class Fn>
void throws(Fn fn) {
  bool caught = false;
  try {
    fn();
  } catch (const std::exception&) {
    caught = true;
  }
  CHECK(caught);
}
void sql(const std::filesystem::path& path, const char* text) {
  sqlite3* db = nullptr;
  CHECK(sqlite3_open(path.string().c_str(), &db) == SQLITE_OK);
  const auto result = sqlite3_exec(db, text, nullptr, nullptr, nullptr);
  sqlite3_close(db);
  CHECK(result == SQLITE_OK);
}
Snapshot seed() {
  Domain d;
  CHECK(d.dispatch(CreateProfile{"synthetic-a"}).status == ResultStatus::Applied);
  CHECK(d.dispatch(CreateProfile{"synthetic-b"}).status == ResultStatus::Applied);
  CHECK(d.dispatch(CreateWorkspace{ProfileId{1}, "https://migration.test/one"}).status ==
        ResultStatus::Applied);
  const auto workspace = d.snapshot().workspaces.begin()->first;
  CHECK(d.dispatch(WorkspaceReady{workspace, 1}).status == ResultStatus::Applied);
  const auto first = d.snapshot().workspaces.at(workspace).active_tab;
  CHECK(d.dispatch(NewTab{workspace, "https://migration.test/two", true}).status ==
        ResultStatus::Applied);
  const auto second = d.snapshot().workspaces.at(workspace).active_tab;
  CHECK(d.dispatch(CreateSplit{first, second, Orientation::Vertical, 0.4}).status ==
        ResultStatus::Applied);
  return d.snapshot();
}
void favicon_tests(const std::filesystem::path& root) {
  const auto path = root / "favicons.db";
  std::ifstream file(
      std::filesystem::path(u8"" __FILE__).parent_path().parent_path().parent_path() /
          "prototypes/p1_runtime/ntp_fixture_icon.png",
      std::ios::binary);
  const std::string png((std::istreambuf_iterator<char>(file)), {});
  CHECK(file && favicon_png(png));
  CHECK(favicon_key("HTTPS://Example.Test#one") == "https://example.test/");
  CHECK(favicon_key("https://EXAMPLE.test/Case?q=A#two") == "https://example.test/Case?q=A");
  CHECK(favicon_key("https://a:b@example.test/").empty());
  CHECK(favicon_key("browser://newtab/").empty());
  auto broken = png;
  broken[40] ^= 1;
  CHECK(!favicon_png(broken) && !favicon_png(png.substr(0, png.size() - 1)));
  CHECK(!favicon_png(std::string(favicon_max_bytes + 1, 'x')));
  const ProfileId a{1}, b{2};
  const Favicon icon{"https://example.test/icon.png", png, {}};
  {
    Store s(path);
    s.save(seed());
    s.save_shortcuts(a, {{1, "https://example.test/", "Retained"}});
  }
  sql(path, "DROP TABLE favicon_pages; DROP TABLE favicon_images; PRAGMA user_version=4");
  {
    Store s(path);
    CHECK(s.shortcuts(a)[0].title == "Retained" && s.load().tabs.size() == 2);
    s.put_favicon(a, "https://example.test/#one", icon, 100);
    s.put_favicon(a, "https://example.test/other", icon, 101);
    CHECK(s.favicons(a, 101).size() == 1 && s.favicons(a, 101)[0].pages.size() == 2);
    CHECK(s.favicons(b, 101).empty());
    s.put_favicon(b, "https://private.test/", icon, 101);
    throws([&] { s.put_favicon(a, "javascript:alert(1)", icon, 102); });
    throws([&] { s.put_favicon(a, "https://example.test/", {icon.url, broken, {}}, 102); });
    sql(path,
        "CREATE TRIGGER icon_fault BEFORE INSERT ON favicon_images BEGIN SELECT "
        "RAISE(ABORT,'synthetic'); END");
    throws([&] { s.put_favicon(a, "https://example.test/new", icon, 102); });
    CHECK(s.favicons(a, 102)[0].pages.size() == 2);
    sql(path, "DROP TRIGGER icon_fault");
  }
  {
    AsyncStorage storage(path);
    const auto icons = storage.browsing([=](Store& s) { return s.favicons(a, 102); }).get();
    CHECK(icons.size() == 1 && icons[0].png == png);
    storage.browsing([=](Store& s) { s.put_favicon(a, "https://example.test/new", icon, 103); })
        .get();
  }
  {
    Store s(path);
    for (int i = 0; i < 257; ++i)
      s.put_favicon(a, "https://example.test/" + std::to_string(i),
                    {icon.url + std::to_string(i), png, {}}, 200 + i);
    CHECK(s.favicons(a, 1000).size() == favicon_cache_items);
    CHECK(s.favicons(b, 1000).size() == 1);
    sql(path, "UPDATE favicon_images SET png=X'00000000' WHERE profile=1");
    CHECK(s.favicons(a, 1000).empty());
    s.put_favicon(a, "https://example.test/", icon, 1000);
    CHECK(s.favicons(a, 1000 + 91LL * 86400000).empty());
    s.erase_favicon(b, icon.url);
    CHECK(s.favicons(b, 1000).empty());
    // Valid ancillary padding exercises byte eviction without inflating decoded dimensions.
    const auto large = png.substr(0, png.size() - 12) + std::string("\0\x01\0\0npAD", 8) +
                       std::string(65536, '\0') + std::string("\x6c\xee\x83\xde", 4) +
                       png.substr(png.size() - 12);
    CHECK(favicon_png(large));
    for (int i = 0; i < 65; ++i)
      s.put_favicon(a, "https://example.test/large" + std::to_string(i),
                    {icon.url + std::to_string(i), large, {}}, 2000 + i);
    const auto bounded = s.favicons(a, 3000);
    std::size_t total = 0;
    for (const auto& entry : bounded)
      total += entry.png.size();
    CHECK(bounded.size() < 65 && total <= favicon_cache_bytes && total > 3 * 1024 * 1024);
    s.put_favicon(b, "https://private.test/", icon, 3000);
    sql(path, "PRAGMA foreign_keys=ON; DELETE FROM profiles WHERE id=2");
    CHECK(s.favicons(b, 3000).empty());
  }
  sql(path,
      "DROP TABLE favicon_pages; DROP TABLE favicon_images; "
      "CREATE TABLE favicon_pages(conflict INTEGER); PRAGMA user_version=4");
  throws([&] { Store s(path); });
  sql(path, "DROP TABLE favicon_pages");
  {
    Store s(path);
    CHECK(s.shortcuts(a)[0].title == "Retained" && s.load().tabs.size() == 2);
  }
}
int main(int argc, char** argv) {
  try {
    if (argc == 3) {
      const std::filesystem::path path = argv[2];
      if (std::string(argv[1]) == "--seed") {
        Store s(path);
        s.save(seed());
        return 0;
      }
      if (std::string(argv[1]) == "--crash") {
        Store s(path);
        s.visit(ProfileId{1}, "https://crash.test/", "crash", 88);
        std::_Exit(76);
      }
      if (std::string(argv[1]) == "--verify") {
        Store s(path);
        CHECK(s.history_url(ProfileId{1}, "https://crash.test/")->visits == 1);
        return 0;
      }
    }
    const auto root = std::filesystem::temp_directory_path() / "limited-browsing-data-test";
    std::filesystem::create_directories(root);
    const auto path = root / "state.db";
    for (const auto suffix : {"", "-wal", "-shm"})
      std::filesystem::remove(path.string() + suffix);
    auto initial = seed();
    favicon_tests(root);
    {
      Store s(path);
      s.save(initial);
    }
    // Reconstruct the actual v2 shape, preserving its rows and counters.
    sql(path,
        "DROP TABLE favicon_pages; DROP TABLE favicon_images; DROP TABLE shortcuts; DROP TABLE "
        "history; DROP TABLE bookmarks; PRAGMA user_version=2");
    {
      Store s(path);
      CHECK(s.load().profiles.size() == 2);
      const auto restored = s.load();
      CHECK(restored.next_id == initial.next_id && restored.revision == initial.revision + 1);
      CHECK(restored.workspaces.size() == 1 && restored.tabs.size() == 2 &&
            restored.splits.size() == 1);
      CHECK(restored.workspaces.begin()->second.tabs == initial.workspaces.begin()->second.tabs);
      CHECK(restored.tabs.begin()->second.url == initial.tabs.begin()->second.url);
      CHECK(restored.splits.begin()->second.ratio == 0.4);
    }
    sql(path,
        "DROP TABLE favicon_pages; DROP TABLE favicon_images; DROP TABLE shortcuts; DROP TABLE "
        "history; DROP TABLE bookmarks; CREATE TABLE "
        "bookmarks(conflict INTEGER); "
        "PRAGMA user_version=2");
    throws([&] { Store s(path); });
    {
      sqlite3* db = nullptr;
      CHECK(sqlite3_open(path.string().c_str(), &db) == SQLITE_OK);
      sqlite3_stmt* q = nullptr;
      CHECK(sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &q, nullptr) == SQLITE_OK);
      CHECK(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == 2);
      sqlite3_finalize(q);
      CHECK(sqlite3_prepare_v2(db, "SELECT count(*) FROM sqlite_master WHERE name='history'", -1,
                               &q, nullptr) == SQLITE_OK);
      CHECK(sqlite3_step(q) == SQLITE_ROW && sqlite3_column_int(q, 0) == 0);
      sqlite3_finalize(q);
      sqlite3_close(db);
    }
    sql(path, "DROP TABLE bookmarks");
    const ProfileId a{1}, b{2};
    {
      Store s(path);
      CHECK(s.shortcuts(a).empty());
      s.save_shortcuts(a, {{1, "https://example.test/", "한글 <script>"}});
      s.save_shortcuts(b, {{1, "https://private.test/", "Other profile"}});
      CHECK(s.shortcuts(a)[0].url != s.shortcuts(b)[0].url);
      throws([&] { s.save_shortcuts(a, {{2, "javascript:alert(1)", "bad"}}); });
      throws([&] { s.save_shortcuts(a, {{2, "https://user:pass@example.test/", "bad"}}); });
      throws([&] { s.save_shortcuts(a, {{0, "https://example.test/", "bad"}}); });
      throws([&] { s.save_shortcuts(a, {{2, "https://example.test/", "bad\nname"}}); });
      throws([&] {
        s.save_shortcuts(a, std::vector<Shortcut>(11, {1, "https://example.test/", "bad"}));
      });
      CHECK(s.shortcuts(a)[0].title == "한글 <script>");
    }
    {
      Store s(path);
      CHECK(s.shortcuts(a).size() == 1 && s.shortcuts(b).size() == 1);
      s.save_shortcuts(
          a, {{1, "https://example.test/edited", "Edited"}, {2, "https://two.test/", "Two"}});
      CHECK(s.shortcuts(a)[0].title == "Edited");
      sql(path,
          "CREATE TRIGGER fail_shortcuts BEFORE INSERT ON shortcuts BEGIN SELECT "
          "RAISE(ABORT,'controlled'); END");
      throws([&] { s.save_shortcuts(a, {{3, "https://new.test/", "New"}}); });
      CHECK(s.shortcuts(a).size() == 2 && s.shortcuts(a)[0].id == 1);
      sql(path, "DROP TRIGGER fail_shortcuts");
      s.save_shortcuts(a, {});
      CHECK(s.shortcuts(a).empty() && s.shortcuts(b).size() == 1);
    }
    sql(path,
        "DROP TABLE favicon_pages; DROP TABLE favicon_images; DROP TABLE shortcuts; PRAGMA "
        "user_version=3");
    {
      Store s(path);
      CHECK(s.shortcuts(a).empty() && s.load().profiles.size() == 2);
    }
    CHECK(classify_input("browser://newtab").text == newtab_url);
    CHECK(classify_input(newtab_url).kind == InputKind::Url);
    CHECK(classify_input("browser://history").text == history_url);
    CHECK(classify_input("browser://histroy/").text == history_url);
    CHECK(new_tab_page::allowed("GET", newtab_url, "", true, true, "about:blank"));
    CHECK(new_tab_page::allowed("GET", "browser://newtab/style.css", "", true, true,
                                "https://previous.test/"));
    CHECK(new_tab_page::allowed("POST", "browser://newtab/save", "browser://newtab", true, true,
                                newtab_url));
    CHECK(new_tab_page::allowed("POST", "browser://newtab/reorder", "browser://newtab", true, true,
                                newtab_url));
    CHECK(!new_tab_page::allowed("POST", "browser://newtab/reorder", "https://evil.test", true,
                                 true, newtab_url));
    CHECK(!new_tab_page::allowed("POST", "browser://newtab/save", "https://evil.test", true, true,
                                 newtab_url));
    CHECK(!new_tab_page::allowed("POST", "browser://newtab/save", "browser://newtab", false, true,
                                 newtab_url));
    CHECK(!new_tab_page::allowed("POST", "browser://newtab/save", "browser://newtab", true, false,
                                 newtab_url));
    CHECK(!new_tab_page::allowed("GET", "browser://newtab/state.json", "", true, true,
                                 "https://evil.test/"));
    CHECK(!new_tab_page::allowed("POST", "browser://newtab/%73ave", "browser://newtab", true, true,
                                 newtab_url));
    CHECK(!new_tab_page::allowed("GET", "browser://newtab/unknown", "", true, true, newtab_url));
    BookmarkId bookmark;
    {
      AsyncStorage storage(path);
      BrowsingHistoryService h(storage);
      BookmarkService bm(storage);
      auto r = h.add(a, "https://example.test/", "브라우저 만들기", 10).get();
      CHECK(h.add(a, r.url, "한국어 제목", 20).get().visits == 2);
      CHECK(h.search(a, "한국어").get().size() == 1);
      CHECK(h.search(b).get().empty());
      h.add(b, r.url, "other", 30).get();
      auto mark = bm.put(a, {}, r.url, "한국어 북마크", 21).get();
      bookmark = mark.id;
      CHECK(bm.put(a, {}, r.url, "edited", 22).get().id == bookmark);
      CHECK(bm.put(a, bookmark, r.url, "older clock", 10).get().modified == 22);
      throws([&] { bm.put(b, bookmark, r.url, "wrong profile", 22).get(); });
      CHECK(bm.put(a, bookmark, "https://edited.test/", "수정", 23).get().created == 21);
      bm.put(a, {}, r.url, "duplicate", 24).get();
      throws([&] { bm.put(a, bookmark, r.url, "collision", 25).get(); });
      CHECK(bm.by_url(a, "https://edited.test/").get()->id == bookmark);
      CHECK(bm.search(a, "수정").get().size() == 1);
      auto ranked = query_suggestions(storage, a, "example",
                                      {{a, TabId{9}, r.url, "한국어"},
                                       {b, TabId{10}, "https://private.test/", "example"}})
                        .get();
      CHECK(ranked.size() == 2 && ranked[0].search && ranked[1].history &&
            ranked[1].bookmark && ranked[1].open_tab);
      CHECK(ranked[1].tab == TabId{9});
      bm.put(a, {}, r.url, "different bookmark title", 25).get();
      const auto first = bm.search(a, {}, 1).get();
      const auto next = bm.search(a, {}, 1, 1).get();
      CHECK(first.size() == 1 && next.size() == 1 && first.front().id != next.front().id);
      auto title_match =
          query_suggestions(storage, a, "한국어", {{a, TabId{9}, r.url, "different tab title"}})
              .get();
      CHECK(title_match[1].history && title_match[1].bookmark && title_match[1].open_tab);
      CHECK(query_suggestions(storage, b, "수정", {}).get().size() == 1);
      // Workspace snapshots neither wipe browsing tables nor reassign Profile identity.
      initial.revision++;
      storage.save(initial).get();
      CHECK(h.by_url(a, r.url).get()->visits == 2 && bm.by_url(a, r.url).get());
      sql(path,
          "CREATE TRIGGER history_fault BEFORE INSERT ON history BEGIN SELECT "
          "RAISE(ABORT,'synthetic'); END");
      throws([&] { h.add(a, r.url, "must rollback", 40).get(); });
      CHECK(h.by_url(a, r.url).get()->visits == 2);
      sql(path, "DROP TRIGGER history_fault");
      CHECK(h.add(a, r.url, "retry", 40).get().visits == 3);
      bm.erase(b, bookmark).get();
      CHECK(bm.by_url(a, "https://edited.test/").get());
      bm.erase(a, bookmark).get();
      CHECK(!bm.by_url(a, "https://edited.test/").get());
      h.erase(b, r.id).get();
      CHECK(h.by_url(a, r.url).get());
      const auto extra = h.add(a, "https://selected.test/", "selected", 41).get();
      const auto retained = h.add(a, "https://retained.test/", "retained", 42).get();
      const auto other = h.by_url(b, r.url).get();
      CHECK(other);
      storage.browsing([=](Store& s) {
        s.erase_history(a, std::vector{r.id, extra.id, other->id});
      }).get();
      CHECK(!h.by_url(a, r.url).get());
      CHECK(!h.by_url(a, extra.url).get() && h.by_url(a, retained.url).get());
      const SearchProvider provider{"Fixture", "https://search.test/?q={searchTerms}", {}};
      const std::string search = "https://search.test/?q=first+query";
      const std::string variant = "https://search.test/?q=First%20Query&client=web";
      const std::string other_query = "https://search.test/?q=first+query+other";
      h.add(a, search, "First query", 45).get();
      h.add(a, variant, "First query", 46).get();
      h.add(a, other_query, "First query other", 47).get();
      h.add(b, search, "First query", 48).get();
      storage.browsing([=](Store& s) { s.erase_search(a, provider, "first query"); }).get();
      CHECK(!h.by_url(a, search).get() && !h.by_url(a, variant).get());
      CHECK(h.by_url(a, other_query).get() && h.by_url(b, search).get());
      h.erase(b, h.by_url(b, search).get()->id).get();
      h.clear(a).get();
      CHECK(h.search(a).get().empty() && h.search(b).get().size() == 1);
      storage
          .browsing([=](Store& s) {
            for (int i = 0; i < 2000; ++i)
              s.visit(a, "https://large.test/" + std::to_string(i), "large", i);
          })
          .get();
      CHECK(h.search(a, "large", 64).get().size() == 64);
      CHECK(query_suggestions(storage, a, "large", {}).get().size() == 6);
      throws([&] { h.search(a, "", 10000).get(); });
    }
    {
      Store s(path);
      CHECK(s.history(a, "large").size() == 64 && s.bookmark_url(a, "https://example.test/"));
      const auto first = s.history(a, "large", 2);
      const auto next = s.history(a, "large", 2, 2);
      CHECK(first.size() == 2 && next.size() == 2 && first.back().id != next.front().id);
    }
    auto ranked = rank_suggestions(
        a, "example.test/", {{HistoryId{1}, a, "https://example.test/", "title", 5, 2}},
        {{BookmarkId{1}, a, "https://example.test/", "title", 1, 1}}, {});
    CHECK(ranked[0].match == "exact" && ranked[0].score == 1042);
    CHECK(rank_suggestions(a, "   ", {}, {}, {}).empty());
    CHECK(rank_suggestions(a, "브라우저", {}, {}, {}).back().search);
    CHECK(rank_suggestions(a, "x", {}, {}, {}).size() == 1);
    const std::vector<HistoryRecord> matches{
        {HistoryId{1}, a, "https://alpha.test/path", "other", 1, 1},
        {HistoryId{2}, a, "https://www.alpha.test/", "other", 1, 1},
        {HistoryId{3}, a, "https://title.test/", "alpha", 1, 1},
        {HistoryId{4}, a, "https://path.test/alpha", "other", 1, 1}};
    const auto ordered = rank_suggestions(a, "alpha", matches, {}, {});
    CHECK(ordered.size() == 5);
    CHECK(ordered.front().search);
    CHECK(ordered[1].text == matches[0].url && ordered[2].text == matches[1].url);
    CHECK(ordered[3].text == matches[2].url && ordered[4].text == matches[3].url);
    std::vector<HistoryRecord> ties{{HistoryId{1}, a, "https://a.test/", "order", 1, 1},
                                    {HistoryId{2}, a, "https://b.test/", "order", 12, 1},
                                    {HistoryId{3}, a, "https://c.test/", "order", 12, 1}};
    CHECK(rank_suggestions(a, "order", ties, {}, {})[1].text == ties[1].url);
    CHECK(rank_suggestions(a, "order", ties, {}, {})[2].text == ties[2].url);
    ties[0].visits = 20;
    CHECK(rank_suggestions(a, "order", ties, {}, {})[1].text == ties[0].url);
    CHECK(rank_suggestions(a, "order", ties, {}, {}, 1).size() == 1);
    const SearchProvider engine{"Search", "https://search.test/?q={searchTerms}", {}};
    const std::vector<HistoryRecord> variants{
        {HistoryId{1}, a, "https://site.test/create?mode=a", "프로젝트 만들기", 1, 1},
        {HistoryId{2}, a, "https://site.test/create?mode=b", "프로젝트 만들기", 2, 1},
        {HistoryId{3}, a, "https://site.test/?noise=a", "다른 페이지", 2, 1},
        {HistoryId{4}, a, "https://search.test/?q=browser+shortcuts&tracking=a", "Search", 3, 1}};
    const auto same_page = rank_suggestions(a, "프로젝트", variants, {}, {});
    CHECK(same_page.size() == 2 && same_page[1].text == variants[1].url);
    CHECK(rank_suggestions(a, "mode", variants, {}, {}).size() == 1);
    CHECK(rank_suggestions(a, "로", variants, {}, {}).size() == 1);
    CHECK(rank_suggestions(a, "site.test/create?mode=a", variants, {}, {})[0].text ==
          variants[0].url);
    const auto search = rank_suggestions(a, "browser", variants, {}, {}, 6, engine);
    CHECK(search.size() == 2 && search[1].search && search[1].text == "browser shortcuts");
    {
      Store private_store(":memory:");
      private_store.save(seed());
      CHECK(private_store.load().tabs.size() == 2);
      CHECK(Store(":memory:").load().tabs.empty());
    }
    SuggestionQueries queries;
    queries.remember_input("same query");
    CHECK(!queries.edited("same query", false));  // Focus/selection alone is not an edit.
    CHECK(queries.edited("same query", true));    // Replace selected text after dismissal.
    queries.invalidate();
    CHECK(queries.edited("same query", true));  // Re-entry is independent of result generation.
    CHECK(!queries.edited("same query", false));
    queries.remember_selection(true);
    CHECK(!queries.edited("same query", false, true));  // Selecting alone does not query.
    CHECK(queries.edited("same query", false));  // Native identical replacement, no key callback.
    CHECK(!queries.edited("same query", false));
    queries.remember_selection(true);
    queries.remember_selection(false);  // Caret movement, not replacement.
    CHECK(!queries.edited("same query", false));
    CHECK(queries.edited("검색검증", false));
    queries.remember_input("programmatic completion");
    CHECK(!queries.edited("programmatic completion", false));
    const auto old = queries.invalidate();
    const auto current = queries.invalidate();
    CHECK(!queries.accepts(old) && queries.accepts(current));
    queries.invalidate();
    CHECK(!queries.accepts(current));  // Tab/profile/mutation/close invalidation.
    EngineEvent e{EngineEventKind::Navigation, TabId{3}, 1, "https://example.test/", {}, {}};
    e.committed = e.visit_completed = true;
    e.http_status = 200;
    CHECK(successful_visit(e));
    e.navigation_uncertain = true;
    CHECK(!successful_visit(e));
    Tab tab;
    tab.url = "https://example.test/";
    tab.runtime.state = RuntimeState::LiveVisible;
    tab.runtime.navigation_sequence = 1;
    CHECK(!browsing_document(tab));  // Loading callback alone is not a commit.
    tab.runtime.document_confirmed = true;
    CHECK(browsing_document(tab));
    tab.runtime.state = RuntimeState::Discarded;
    CHECK(!browsing_document(tab));
    e.navigation_uncertain = false;
    e.http_status = 404;
    CHECK(!successful_visit(e));
    e.http_status = 200;
    e.navigation_error = -3;
    CHECK(!successful_visit(e));
    std::cout << "PASS browsing "
                 "CRUD/profile/migration/rollback/retry/ranking/dedup/Unicode/bounded/stale/visit "
                 "policy\n";
    std::filesystem::remove_all(root);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
