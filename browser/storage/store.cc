#include "storage/store.h"

#include <sqlite3.h>

#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>

namespace browser {
namespace {
void checked(sqlite3* db, int result) {
  if (result != SQLITE_OK && result != SQLITE_DONE && result != SQLITE_ROW)
    throw std::runtime_error(sqlite3_errmsg(db));
}
void sql(sqlite3* db, const char* text) {
  checked(db, sqlite3_exec(db, text, nullptr, nullptr, nullptr));
}
class Statement {
 public:
  Statement(sqlite3* db, const char* text) : db_(db) {
    checked(db, sqlite3_prepare_v2(db, text, -1, &statement_, nullptr));
  }
  ~Statement() { sqlite3_finalize(statement_); }
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;
  void bind(int index, std::int64_t value) {
    checked(db_, sqlite3_bind_int64(statement_, index, value));
  }
  void bind(int index, double value) {
    checked(db_, sqlite3_bind_double(statement_, index, value));
  }
  void bind(int index, const std::string& value) {
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
      throw std::invalid_argument("Text exceeds SQLite API size");
    checked(db_, sqlite3_bind_text(statement_, index, value.data(), static_cast<int>(value.size()),
                                   SQLITE_TRANSIENT));
  }
  void blob(int index, const std::string& value) {
    checked(db_, sqlite3_bind_blob(statement_, index, value.data(), static_cast<int>(value.size()),
                                   SQLITE_TRANSIENT));
  }
  bool row() {
    const int result = sqlite3_step(statement_);
    checked(db_, result);
    return result == SQLITE_ROW;
  }
  void run() {
    if (row())
      throw std::runtime_error("Unexpected SQL result");
  }
  void reset() {
    checked(db_, sqlite3_reset(statement_));
    checked(db_, sqlite3_clear_bindings(statement_));
  }
  std::int64_t integer(int column) const { return sqlite3_column_int64(statement_, column); }
  double real(int column) const { return sqlite3_column_double(statement_, column); }
  std::string text(int column) const {
    const auto* p = reinterpret_cast<const char*>(sqlite3_column_text(statement_, column));
    return p ? std::string(p, static_cast<std::size_t>(sqlite3_column_bytes(statement_, column)))
             : std::string{};
  }
  std::string blob(int column) const {
    const auto* p = static_cast<const char*>(sqlite3_column_blob(statement_, column));
    return p ? std::string(p, static_cast<std::size_t>(sqlite3_column_bytes(statement_, column)))
             : std::string{};
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* statement_ = nullptr;
};
std::int64_t scalar(sqlite3* db, const char* query) {
  Statement q(db, query);
  if (!q.row())
    throw std::runtime_error("Missing SQL scalar");
  return q.integer(0);
}
int bounded_int(const Statement& query, int column) {
  const auto value = query.integer(column);
  if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
    throw std::runtime_error("Persisted window coordinate exceeds model range");
  return static_cast<int>(value);
}
class Transaction {
 public:
  explicit Transaction(sqlite3* db, bool write = true) : db_(db) {
    sql(db_, write ? "BEGIN IMMEDIATE" : "BEGIN");
  }
  ~Transaction() {
    if (!committed_)
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
  }
  void commit() {
    sql(db_, "COMMIT");
    committed_ = true;
  }

 private:
  sqlite3* db_;
  bool committed_ = false;
};
constexpr int kApplicationId = 0x43424631;
constexpr const char* kSchemaV1 = R"sql(
CREATE TABLE metadata(singleton INTEGER PRIMARY KEY CHECK(singleton=1),
 revision INTEGER NOT NULL CHECK(revision>=-1),next_id INTEGER NOT NULL CHECK(next_id>0)) STRICT;
INSERT INTO metadata VALUES(1,-1,1);
CREATE TABLE profiles(id INTEGER PRIMARY KEY CHECK(id>0),key TEXT NOT NULL UNIQUE,
 persist_session_cookies INTEGER NOT NULL CHECK(persist_session_cookies=1)) STRICT;
CREATE TABLE workspaces(id INTEGER PRIMARY KEY CHECK(id>0),profile INTEGER NOT NULL REFERENCES profiles(id),
 state INTEGER NOT NULL CHECK(state BETWEEN 0 AND 2),active_tab INTEGER NOT NULL,
 x INTEGER NOT NULL,y INTEGER NOT NULL,width INTEGER NOT NULL CHECK(width>0),height INTEGER NOT NULL CHECK(height>0),
 maximized INTEGER NOT NULL CHECK(maximized IN(0,1)),tab_mode INTEGER NOT NULL CHECK(tab_mode IN(0,1)),
 FOREIGN KEY(active_tab,id) REFERENCES tabs(id,workspace) DEFERRABLE INITIALLY DEFERRED) STRICT;
CREATE TABLE tabs(id INTEGER PRIMARY KEY CHECK(id>0),workspace INTEGER NOT NULL REFERENCES workspaces(id)
 DEFERRABLE INITIALLY DEFERRED,position INTEGER NOT NULL CHECK(position>=0),
 url TEXT NOT NULL CHECK(length(url)>0),title TEXT NOT NULL,favicon TEXT NOT NULL,
 pinned INTEGER NOT NULL CHECK(pinned IN(0,1)),last_active_time INTEGER NOT NULL CHECK(last_active_time>=0),
 generation INTEGER NOT NULL CHECK(generation>=0),UNIQUE(workspace,position),UNIQUE(id,workspace)) STRICT;
CREATE TABLE splits(id INTEGER PRIMARY KEY CHECK(id>0),workspace INTEGER NOT NULL REFERENCES workspaces(id)
 DEFERRABLE INITIALLY DEFERRED,first_tab INTEGER NOT NULL,second_tab INTEGER NOT NULL,
 orientation INTEGER NOT NULL CHECK(orientation IN(0,1)),ratio REAL NOT NULL CHECK(ratio>0 AND ratio<1),
 active_tab INTEGER NOT NULL CHECK(active_tab=first_tab OR active_tab=second_tab),CHECK(first_tab<>second_tab),
 FOREIGN KEY(first_tab,workspace) REFERENCES tabs(id,workspace) DEFERRABLE INITIALLY DEFERRED,
 FOREIGN KEY(second_tab,workspace) REFERENCES tabs(id,workspace) DEFERRABLE INITIALLY DEFERRED) STRICT;
)sql";
void migrate(sqlite3* db) {
  Transaction tx(db);
  auto app = scalar(db, "PRAGMA application_id");
  auto version = scalar(db, "PRAGMA user_version");
  if ((app != 0 && app != kApplicationId) || version < 0 || version > 6)
    throw std::runtime_error("Foreign or unsupported future database");
  if (version == 0) {
    if (scalar(db, "SELECT count(*) FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'") != 0)
      throw std::runtime_error("Refusing unrecognized existing database");
    sql(db, kSchemaV1);
    sql(db, "PRAGMA application_id=1128416817; PRAGMA user_version=1");
    version = 1;
  } else if (app != kApplicationId)
    throw std::runtime_error("Missing product database identity");
  if (version == 1) {
    sql(db,
        "ALTER TABLE tabs ADD COLUMN muted INTEGER NOT NULL DEFAULT 0 CHECK(muted IN(0,1));"
        "PRAGMA user_version=2");
    version = 2;
  }
  if (version == 2) {
    sql(db, R"sql(
CREATE TABLE history(id INTEGER PRIMARY KEY AUTOINCREMENT,profile INTEGER NOT NULL REFERENCES profiles(id),
 url TEXT NOT NULL,title TEXT NOT NULL,visited INTEGER NOT NULL CHECK(visited>=0),
 visits INTEGER NOT NULL CHECK(visits>0),UNIQUE(profile,url)) STRICT;
CREATE INDEX history_recent ON history(profile,visited DESC,id);
CREATE TABLE bookmarks(id INTEGER PRIMARY KEY AUTOINCREMENT,profile INTEGER NOT NULL REFERENCES profiles(id),
 url TEXT NOT NULL,title TEXT NOT NULL,created INTEGER NOT NULL CHECK(created>=0),
 modified INTEGER NOT NULL CHECK(modified>=created),UNIQUE(profile,url)) STRICT;
CREATE INDEX bookmarks_profile ON bookmarks(profile,id);
PRAGMA user_version=3;
)sql");
    version = 3;
  }
  if (version == 3) {
    sql(db, R"sql(
CREATE TABLE shortcuts(profile INTEGER NOT NULL REFERENCES profiles(id),
 id INTEGER NOT NULL CHECK(id>0),position INTEGER NOT NULL CHECK(position>=0 AND position<10),
 url TEXT NOT NULL,title TEXT NOT NULL,PRIMARY KEY(profile,id),UNIQUE(profile,position)) STRICT;
PRAGMA user_version=4;
)sql");
    version = 4;
  }
  if (version == 4) {
    sql(db, R"sql(
CREATE TABLE favicon_images(profile INTEGER NOT NULL REFERENCES profiles(id) ON DELETE CASCADE,
 url TEXT NOT NULL,png BLOB NOT NULL CHECK(length(png)>0 AND length(png)<=131072),
 updated INTEGER NOT NULL CHECK(updated>=0),PRIMARY KEY(profile,url)) STRICT;
CREATE TABLE favicon_pages(profile INTEGER NOT NULL,page TEXT NOT NULL,icon TEXT NOT NULL,
 PRIMARY KEY(profile,page),FOREIGN KEY(profile,icon) REFERENCES favicon_images(profile,url)
 ON DELETE CASCADE) STRICT;
PRAGMA user_version=5;
)sql");
    version = 5;
  }
  if (version == 5) {
    sql(db, R"sql(
CREATE TABLE IF NOT EXISTS workspace_names(workspace INTEGER PRIMARY KEY REFERENCES workspaces(id)
 ON DELETE CASCADE,name TEXT NOT NULL CHECK(length(name)>0)) STRICT;
PRAGMA user_version=6;
)sql");
  }
  tx.commit();
}
}  // namespace

Store::Store(const std::filesystem::path& path) {
  auto utf8 = path.u8string();
  std::string filename(reinterpret_cast<const char*>(utf8.data()), utf8.size());
  const int result =
      sqlite3_open_v2(filename.c_str(), &db_,
                      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr);
  try {
    checked(db_, result);
    checked(db_, sqlite3_busy_timeout(db_, 1000));
    // Inspect identity/version before changing even the journal of unknown files.
    const auto version = scalar(db_, "PRAGMA user_version");
    const auto app = scalar(db_, "PRAGMA application_id");
    if (version > 6 || (app != 0 && app != kApplicationId))
      throw std::runtime_error("Foreign or unsupported future database");
    migrate(db_);
    const bool memory = filename == ":memory:";
    Statement journal(db_, memory ? "PRAGMA journal_mode=MEMORY" : "PRAGMA journal_mode=WAL");
    if (!journal.row() || journal.text(0) != (memory ? "memory" : "wal"))
      throw std::runtime_error("Requested SQLite journal mode unavailable");
    if (memory)
      sql(db_, "PRAGMA temp_store=MEMORY");
    sql(db_, "PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON");
    if (scalar(db_, "PRAGMA foreign_keys") != 1)
      throw std::runtime_error("Foreign keys required");
  } catch (...) {
    sqlite3_close(db_);
    db_ = nullptr;
    throw;
  }
}
Store::~Store() {
  sqlite3_close(db_);
}
void Store::check_sequence() const {
  if (owner_ != std::this_thread::get_id())
    throw std::logic_error("Storage sequence violation");
}
namespace {
void shortcut_values(ProfileId profile, const std::vector<Shortcut>& items) {
  if (!profile || items.size() > 10)
    throw std::invalid_argument("Invalid shortcut list");
  std::set<std::int64_t> ids;
  for (const auto& item : items)
    if (item.id <= 0 || item.id > 9007199254740991LL || !ids.insert(item.id).second ||
        !web_url(item.url) || item.url.size() > 16384 || item.title.empty() ||
        item.title.size() > 512 ||
        std::any_of(item.title.begin(), item.title.end(),
                    [](unsigned char c) { return c < 32 || c == 127; }))
      throw std::invalid_argument("Invalid shortcut");
}
}  // namespace
std::vector<Shortcut> Store::shortcuts(ProfileId profile) {
  check_sequence();
  Statement q(db_, "SELECT id,url,title FROM shortcuts WHERE profile=? ORDER BY position");
  q.bind(1, profile.value);
  std::vector<Shortcut> result;
  while (q.row())
    result.push_back({q.integer(0), q.text(1), q.text(2)});
  shortcut_values(profile, result);
  return result;
}
void Store::save_shortcuts(ProfileId profile, const std::vector<Shortcut>& items) {
  check_sequence();
  shortcut_values(profile, items);
  Transaction tx(db_);
  Statement erase(db_, "DELETE FROM shortcuts WHERE profile=?");
  erase.bind(1, profile.value);
  erase.run();
  Statement add(db_, "INSERT INTO shortcuts VALUES(?,?,?,?,?)");
  for (std::size_t i = 0; i < items.size(); ++i) {
    add.bind(1, profile.value);
    add.bind(2, items[i].id);
    add.bind(3, static_cast<std::int64_t>(i));
    add.bind(4, items[i].url);
    add.bind(5, items[i].title);
    add.run();
    add.reset();
  }
  tx.commit();
}
namespace {
void prune_favicons(sqlite3* db, ProfileId profile, std::int64_t now) {
  Statement q(db,
              "SELECT url,length(png),updated FROM favicon_images WHERE profile=? "
              "ORDER BY updated DESC,url");
  q.bind(1, profile.value);
  std::vector<std::string> removed;
  std::size_t count = 0, bytes = 0;
  while (q.row()) {
    const auto size = q.integer(1);
    if (size <= 0 || size > static_cast<std::int64_t>(favicon_max_bytes) ||
        now - q.integer(2) > 90LL * 86400000 || ++count > favicon_cache_items ||
        bytes + size > favicon_cache_bytes)
      removed.push_back(q.text(0));
    else
      bytes += static_cast<std::size_t>(size);
  }
  Statement erase(db, "DELETE FROM favicon_images WHERE profile=? AND url=?");
  for (const auto& url : removed) {
    erase.bind(1, profile.value);
    erase.bind(2, url);
    erase.run();
    erase.reset();
  }
  Statement pages(
      db,
      "DELETE FROM favicon_pages WHERE profile=? AND rowid NOT IN "
      "(SELECT rowid FROM favicon_pages WHERE profile=? ORDER BY rowid DESC LIMIT 512)");
  pages.bind(1, profile.value);
  pages.bind(2, profile.value);
  pages.run();
}
}  // namespace
std::vector<Favicon> Store::favicons(ProfileId profile, std::int64_t now) {
  check_sequence();
  if (!profile || now < 0)
    throw std::invalid_argument("Invalid favicon profile/time");
  Transaction tx(db_);
  prune_favicons(db_, profile, now);
  Statement q(db_, "SELECT url,png FROM favicon_images WHERE profile=? ORDER BY url");
  q.bind(1, profile.value);
  std::vector<Favicon> icons;
  std::vector<std::string> invalid;
  while (q.row()) {
    Favicon icon{q.text(0), q.blob(1), {}};
    if (favicon_key(icon.url) != icon.url || !favicon_png(icon.png)) {
      invalid.push_back(icon.url);
      continue;
    }
    Statement pages(db_, "SELECT page FROM favicon_pages WHERE profile=? AND icon=?");
    pages.bind(1, profile.value);
    pages.bind(2, icon.url);
    while (pages.row()) {
      const auto page = pages.text(0);
      if (favicon_key(page) == page)
        icon.pages.push_back(page);
    }
    icons.push_back(std::move(icon));
  }
  for (const auto& url : invalid)
    erase_favicon(profile, url);
  tx.commit();
  return icons;
}
void Store::erase_favicon(ProfileId profile, const std::string& url) {
  check_sequence();
  Statement erase(db_, "DELETE FROM favicon_images WHERE profile=? AND url=?");
  erase.bind(1, profile.value);
  erase.bind(2, url);
  erase.run();
}
void Store::put_favicon(ProfileId profile,
                        const std::string& page,
                        const Favicon& icon,
                        std::int64_t now) {
  check_sequence();
  const auto key = favicon_key(page), url = favicon_key(icon.url);
  if (!profile || key.empty() || url.empty() || now < 0 || !favicon_png(icon.png))
    throw std::invalid_argument("Invalid favicon");
  Transaction tx(db_);
  Statement add(db_,
                "INSERT INTO favicon_images VALUES(?,?,?,?) ON CONFLICT(profile,url) "
                "DO UPDATE SET png=excluded.png,updated=excluded.updated");
  add.bind(1, profile.value);
  add.bind(2, url);
  add.blob(3, icon.png);
  add.bind(4, now);
  add.run();
  Statement map(db_,
                "INSERT INTO favicon_pages VALUES(?,?,?) ON CONFLICT(profile,page) "
                "DO UPDATE SET icon=excluded.icon");
  map.bind(1, profile.value);
  map.bind(2, key);
  map.bind(3, url);
  map.run();
  prune_favicons(db_, profile, now);
  tx.commit();
}
void Store::save(const Snapshot& s) {
  check_sequence();
  validate(s);
  // shortcut: full snapshots suit this subset; measure batching before large-session Shell use.
  Transaction tx(db_);
  if (s.revision <= scalar(db_, "SELECT revision FROM metadata WHERE singleton=1"))
    throw std::runtime_error("Stale snapshot revision");
  sql(db_, "DELETE FROM splits; DELETE FROM tabs; DELETE FROM workspaces");
  Statement profile(db_,
                    "INSERT INTO profiles VALUES(?,?,?) ON CONFLICT(id) DO UPDATE SET "
                    "persist_session_cookies=excluded.persist_session_cookies "
                    "WHERE profiles.key=excluded.key");
  for (const auto& [pid, p] : s.profiles) {
    Statement existing(db_, "SELECT key FROM profiles WHERE id=?");
    existing.bind(1, pid.value);
    if (existing.row() && existing.text(0) != p.key)
      throw std::runtime_error("Profile identity cannot be reassigned");
    profile.bind(1, pid.value);
    profile.bind(2, p.key);
    profile.bind(3, std::int64_t{p.persist_session_cookies});
    profile.run();
    profile.reset();
  }
  Statement workspace(db_, "INSERT INTO workspaces VALUES(?,?,?,?,?,?,?,?,?,?)");
  Statement name(db_, "INSERT INTO workspace_names VALUES(?,?)");
  for (const auto& [wid, w] : s.workspaces) {
    workspace.bind(1, wid.value);
    workspace.bind(2, w.profile.value);
    workspace.bind(3, static_cast<std::int64_t>(w.state));
    workspace.bind(4, w.active_tab.value);
    workspace.bind(5, std::int64_t{w.bounds.x});
    workspace.bind(6, std::int64_t{w.bounds.y});
    workspace.bind(7, std::int64_t{w.bounds.width});
    workspace.bind(8, std::int64_t{w.bounds.height});
    workspace.bind(9, std::int64_t{w.maximized});
    workspace.bind(10, static_cast<std::int64_t>(w.tab_mode));
    workspace.run();
    workspace.reset();
    if (!w.name.empty()) {
      name.bind(1, wid.value);
      name.bind(2, w.name);
      name.run();
      name.reset();
    }
  }
  Statement tab(db_,
                "INSERT INTO "
                "tabs(id,workspace,position,url,title,favicon,pinned,last_active_time,generation,"
                "muted) VALUES(?,?,?,?,?,?,?,?,?,?)");
  for (const auto& [wid, w] : s.workspaces) {
    std::int64_t position = 0;
    for (auto tid : w.tabs) {
      const auto& t = s.tabs.at(tid);
      tab.bind(1, tid.value);
      tab.bind(2, wid.value);
      tab.bind(3, position++);
      tab.bind(4, t.url);
      tab.bind(5, t.title);
      tab.bind(6, t.favicon);
      tab.bind(7, std::int64_t{t.pinned});
      tab.bind(8, t.last_active_time);
      tab.bind(9, t.runtime.generation);
      tab.bind(10, std::int64_t{t.muted});
      tab.run();
      tab.reset();
    }
  }
  Statement split(db_, "INSERT INTO splits VALUES(?,?,?,?,?,?,?)");
  for (const auto& [sid, g] : s.splits) {
    split.bind(1, sid.value);
    split.bind(2, g.workspace.value);
    split.bind(3, g.first_tab.value);
    split.bind(4, g.second_tab.value);
    split.bind(5, static_cast<std::int64_t>(g.orientation));
    split.bind(6, g.ratio);
    split.bind(7, g.active_tab.value);
    split.run();
    split.reset();
  }
  Statement meta(db_, "UPDATE metadata SET revision=?,next_id=? WHERE singleton=1");
  meta.bind(1, s.revision);
  meta.bind(2, s.next_id);
  meta.run();
  tx.commit();
}
Snapshot Store::load() {
  check_sequence();
  Transaction tx(db_, false);
  Snapshot s;
  Statement meta(db_, "SELECT revision,next_id FROM metadata WHERE singleton=1");
  if (!meta.row())
    throw std::runtime_error("Missing metadata");
  const auto persisted_revision = meta.integer(0);
  if (persisted_revision >= std::numeric_limits<std::int64_t>::max() - 1)
    throw std::runtime_error("Revision space exhausted");
  s.revision = persisted_revision + 1;
  s.next_id = meta.integer(1);
  Statement profile(db_, "SELECT id,key,persist_session_cookies FROM profiles");
  while (profile.row()) {
    Profile p{ProfileId{profile.integer(0)}, profile.text(1), profile.integer(2) == 1};
    s.profiles.emplace(p.id, p);
  }
  Statement workspace(
      db_,
      "SELECT id,profile,state,active_tab,x,y,width,height,maximized,tab_mode,coalesce(name,'') "
      "FROM workspaces LEFT JOIN workspace_names ON workspace=id");
  while (workspace.row()) {
    Workspace w;
    w.id = WorkspaceId{workspace.integer(0)};
    w.profile = ProfileId{workspace.integer(1)};
    // A saved ACTIVE host is gone after restart; opening a new one is explicit.
    w.state = WorkspaceState::Suspended;
    w.active_tab = TabId{workspace.integer(3)};
    w.restore_generation = s.revision + 1;
    w.bounds = {bounded_int(workspace, 4), bounded_int(workspace, 5), bounded_int(workspace, 6),
                bounded_int(workspace, 7)};
    w.maximized = workspace.integer(8) != 0;
    w.tab_mode = static_cast<TabMode>(workspace.integer(9));
    w.name = workspace.text(10);
    s.workspaces.emplace(w.id, w);
  }
  Statement tab(
      db_,
      "SELECT id,workspace,position,url,title,favicon,pinned,last_active_time,generation,muted "
      "FROM tabs ORDER BY workspace,position");
  while (tab.row()) {
    Tab t;
    t.id = TabId{tab.integer(0)};
    t.workspace = WorkspaceId{tab.integer(1)};
    auto& w = s.workspaces.at(t.workspace);
    if (tab.integer(2) != static_cast<std::int64_t>(w.tabs.size()))
      throw std::runtime_error("Invalid persisted tab positions");
    w.tabs.push_back(t.id);
    t.url = tab.text(3);
    t.title = tab.text(4);
    t.favicon = tab.text(5);
    t.pinned = tab.integer(6) != 0;
    t.last_active_time = tab.integer(7);
    t.runtime.generation = tab.integer(8);
    if (t.runtime.generation >= std::numeric_limits<std::int64_t>::max() - 1)
      throw std::runtime_error("Generation space exhausted");
    ++t.runtime.generation;
    t.muted = tab.integer(9) != 0;
    s.tabs.emplace(t.id, t);
  }
  Statement split(
      db_, "SELECT id,workspace,first_tab,second_tab,orientation,ratio,active_tab FROM splits");
  std::vector<SplitGroup> groups;
  std::map<TabId, int> memberships;
  while (split.row()) {
    SplitGroup g{SplitGroupId{split.integer(0)},
                 WorkspaceId{split.integer(1)},
                 TabId{split.integer(2)},
                 TabId{split.integer(3)},
                 static_cast<Orientation>(split.integer(4)),
                 split.real(5),
                 TabId{split.integer(6)}};
    groups.push_back(g);
    ++memberships[g.first_tab];
    ++memberships[g.second_tab];
  }
  std::vector<SplitGroupId> rejected;
  for (const auto& g : groups) {
    bool valid =
        g.id.value > 0 && g.id.value < s.next_id && !s.profiles.count(ProfileId{g.id.value}) &&
        !s.workspaces.count(WorkspaceId{g.id.value}) && !s.tabs.count(TabId{g.id.value}) &&
        s.workspaces.count(g.workspace) && g.first_tab != g.second_tab &&
        s.tabs.count(g.first_tab) && s.tabs.count(g.second_tab) && memberships[g.first_tab] == 1 &&
        memberships[g.second_tab] == 1 &&
        (g.orientation == Orientation::Horizontal || g.orientation == Orientation::Vertical) &&
        std::isfinite(g.ratio) && g.ratio > 0 && g.ratio < 1 &&
        (g.active_tab == g.first_tab || g.active_tab == g.second_tab);
    if (valid) {
      const auto active = s.workspaces.at(g.workspace).active_tab;
      valid = s.tabs.at(g.first_tab).workspace == g.workspace &&
              s.tabs.at(g.second_tab).workspace == g.workspace &&
              ((active != g.first_tab && active != g.second_tab) || active == g.active_tab);
    }
    if (!valid) {
      rejected.push_back(g.id);
      continue;
    }
    for (const auto tid : {g.first_tab, g.second_tab})
      s.tabs.at(tid).split_group = g.id;
    s.splits.emplace(g.id, g);
  }
  std::vector<WorkspaceId> reordered;
  for (auto& [wid, saved_workspace] : s.workspaces) {
    std::vector<TabId> compact;
    std::set<SplitGroupId> placed;
    for (auto tid : saved_workspace.tabs) {
      const auto group = s.tabs.at(tid).split_group;
      if (!group)
        compact.push_back(tid);
      else if (placed.insert(*group).second) {
        const auto& pair = s.splits.at(*group);
        compact.push_back(pair.first_tab);
        compact.push_back(pair.second_tab);
      }
    }
    if (compact != saved_workspace.tabs) {
      saved_workspace.tabs = std::move(compact);
      reordered.push_back(wid);
    }
  }
  validate(s);
  // Preserve valid V1 relations while repairing order; unrelated corruption rolls back all repairs.
  Statement erase(db_, "DELETE FROM splits WHERE id=?");
  for (const auto id : rejected) {
    erase.bind(1, id.value);
    erase.run();
    erase.reset();
  }
  Statement reserve(db_, "UPDATE tabs SET position=position+? WHERE workspace=?");
  Statement place(db_, "UPDATE tabs SET position=? WHERE id=? AND workspace=?");
  for (auto wid : reordered) {
    const auto& order = s.workspaces.at(wid).tabs;
    // Positive disjoint staging range preserves CHECK and UNIQUE during a permutation.
    reserve.bind(1, static_cast<std::int64_t>(order.size()));
    reserve.bind(2, wid.value);
    reserve.run();
    reserve.reset();
    for (std::size_t i = 0; i < order.size(); ++i) {
      place.bind(1, static_cast<std::int64_t>(i));
      place.bind(2, order[i].value);
      place.bind(3, wid.value);
      place.run();
      place.reset();
    }
  }
  Statement integrity(db_, "PRAGMA quick_check");
  if (!integrity.row() || integrity.text(0) != "ok")
    throw std::runtime_error("Database integrity failure");
  Statement foreign(db_, "PRAGMA foreign_key_check");
  if (foreign.row())
    throw std::runtime_error("Database relationship failure");
  tx.commit();
  return s;
}

namespace {
void browsing_values(ProfileId profile,
                     const std::string& url,
                     const std::string& title,
                     std::int64_t time) {
  if (!profile || !web_url(url) || url.size() > 16384 || title.size() > 16384 || time < 0)
    throw std::invalid_argument("Invalid browsing record");
}
std::string pattern(const std::string& query) {
  if (query.size() > 16384 || query.find('\0') != std::string::npos)
    throw std::invalid_argument("Invalid browsing query");
  std::string result = "%";
  for (char c : query) {
    if (c == '%' || c == '_' || c == '\\')
      result += '\\';
    result += c;
  }
  return result + "%";
}
HistoryRecord history_row(const Statement& q) {
  return {HistoryId{q.integer(0)},
          ProfileId{q.integer(1)},
          q.text(2),
          q.text(3),
          q.integer(4),
          q.integer(5)};
}
Bookmark bookmark_row(const Statement& q) {
  return {BookmarkId{q.integer(0)},
          ProfileId{q.integer(1)},
          q.text(2),
          q.text(3),
          q.integer(4),
          q.integer(5)};
}
}  // namespace
HistoryRecord Store::visit(ProfileId p,
                           const std::string& url,
                           const std::string& title,
                           std::int64_t time) {
  check_sequence();
  browsing_values(p, url, title, time);
  Transaction tx(db_);
  Statement q(db_,
              "INSERT INTO history(profile,url,title,visited,visits) VALUES(?,?,?,?,1) "
              "ON CONFLICT(profile,url) DO UPDATE SET title=excluded.title,"
              "visited=max(visited,excluded.visited),visits=visits+1");
  q.bind(1, p.value);
  q.bind(2, url);
  q.bind(3, title);
  q.bind(4, time);
  q.run();
  const auto row = history_url(p, url);
  tx.commit();
  return *row;
}
std::vector<HistoryRecord> Store::history(ProfileId p,
                                          const std::string& query,
                                          std::size_t limit, std::size_t offset) {
  check_sequence();
  if (!p || !limit || limit > 256)
    throw std::invalid_argument("Invalid history limit/profile");
  Statement q(db_,
              "SELECT id,profile,url,title,visited,visits FROM history WHERE profile=? "
              "AND (url LIKE ? ESCAPE '\\' OR title LIKE ? ESCAPE '\\') "
              "ORDER BY (url=?) DESC,visited DESC,id LIMIT ? OFFSET ?");
  q.bind(1, p.value);
  q.bind(2, pattern(query));
  q.bind(3, pattern(query));
  q.bind(4, query);
  q.bind(5, static_cast<std::int64_t>(limit));
  q.bind(6, static_cast<std::int64_t>(offset));
  std::vector<HistoryRecord> rows;
  while (q.row())
    rows.push_back(history_row(q));
  return rows;
}
std::optional<HistoryRecord> Store::history_url(ProfileId p, const std::string& url) {
  check_sequence();
  Statement q(db_,
              "SELECT id,profile,url,title,visited,visits FROM history WHERE profile=? AND url=?");
  q.bind(1, p.value);
  q.bind(2, url);
  return q.row() ? std::optional{history_row(q)} : std::nullopt;
}
void Store::erase_history(ProfileId p, HistoryId id) {
  check_sequence();
  Statement q(db_, "DELETE FROM history WHERE profile=? AND id=?");
  q.bind(1, p.value);
  q.bind(2, id.value);
  q.run();
}
void Store::erase_history(ProfileId p, const std::vector<HistoryId>& ids) {
  check_sequence();
  Transaction tx(db_);
  Statement q(db_, "DELETE FROM history WHERE profile=? AND id=?");
  for (const auto id : ids) {
    q.bind(1, p.value);
    q.bind(2, id.value);
    q.run();
    q.reset();
  }
  tx.commit();
}
void Store::erase_search(ProfileId p, const SearchProvider& provider, const std::string& term) {
  check_sequence();
  const auto end = provider.search_url.find("{searchTerms}");
  if (!p || term.empty() || end == std::string::npos)
    return;
  Statement searches(db_, "SELECT id,url FROM history WHERE profile=? AND instr(url,?)=1");
  searches.bind(1, p.value);
  searches.bind(2, provider.search_url.substr(0, end));
  const auto target = fold_ascii(term);
  std::vector<HistoryId> ids;
  while (searches.row())
    if (fold_ascii(search_term(provider, searches.text(1))) == target)
      ids.push_back(HistoryId{searches.integer(0)});
  erase_history(p, ids);
}
void Store::clear_history(ProfileId p) {
  check_sequence();
  Statement q(db_, "DELETE FROM history WHERE profile=?");
  q.bind(1, p.value);
  q.run();
}
Bookmark Store::put_bookmark(ProfileId p,
                             BookmarkId id,
                             const std::string& url,
                             const std::string& title,
                             std::int64_t time) {
  check_sequence();
  browsing_values(p, url, title, time);
  Transaction tx(db_);
  if (id) {
    Statement q(
        db_,
        "UPDATE bookmarks SET url=?,title=?,modified=max(modified,?) WHERE profile=? AND id=?");
    q.bind(1, url);
    q.bind(2, title);
    q.bind(3, time);
    q.bind(4, p.value);
    q.bind(5, id.value);
    q.run();
    if (sqlite3_changes(db_) != 1)
      throw std::invalid_argument("Unknown bookmark identity");
  } else {
    Statement q(db_,
                "INSERT INTO bookmarks(profile,url,title,created,modified) VALUES(?,?,?,?,?) "
                "ON CONFLICT(profile,url) DO UPDATE SET "
                "title=excluded.title,modified=max(modified,excluded.modified)");
    q.bind(1, p.value);
    q.bind(2, url);
    q.bind(3, title);
    q.bind(4, time);
    q.bind(5, time);
    q.run();
  }
  auto row = bookmark_url(p, url);
  tx.commit();
  return *row;
}
std::vector<Bookmark> Store::bookmarks(ProfileId p, const std::string& query,
                                      std::size_t limit, std::size_t offset) {
  check_sequence();
  if (!p || !limit || limit > 256)
    throw std::invalid_argument("Invalid bookmark limit/profile");
  Statement q(
      db_,
      "SELECT id,profile,url,title,created,modified FROM bookmarks WHERE profile=? "
      "AND (url LIKE ? ESCAPE '\\' OR title LIKE ? ESCAPE '\\') ORDER BY (url=?) DESC,id LIMIT ? OFFSET ?");
  q.bind(1, p.value);
  q.bind(2, pattern(query));
  q.bind(3, pattern(query));
  q.bind(4, query);
  q.bind(5, static_cast<std::int64_t>(limit));
  q.bind(6, static_cast<std::int64_t>(offset));
  std::vector<Bookmark> rows;
  while (q.row())
    rows.push_back(bookmark_row(q));
  return rows;
}
std::optional<Bookmark> Store::bookmark_url(ProfileId p, const std::string& url) {
  check_sequence();
  Statement q(
      db_, "SELECT id,profile,url,title,created,modified FROM bookmarks WHERE profile=? AND url=?");
  q.bind(1, p.value);
  q.bind(2, url);
  return q.row() ? std::optional{bookmark_row(q)} : std::nullopt;
}
void Store::erase_bookmark(ProfileId p, BookmarkId id) {
  check_sequence();
  Statement q(db_, "DELETE FROM bookmarks WHERE profile=? AND id=?");
  q.bind(1, p.value);
  q.bind(2, id.value);
  q.run();
}

AsyncStorage::AsyncStorage(std::filesystem::path path) {
  worker_ = std::thread([this, path = std::move(path)] {
    std::unique_ptr<Store> store;
    std::exception_ptr initialization_error;
    try {
      store = std::make_unique<Store>(path);
    } catch (...) {
      initialization_error = std::current_exception();
    }
    for (;;) {
      std::function<void(Store*, std::exception_ptr)> task;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [&] { return stopping_ || !tasks_.empty(); });
        if (tasks_.empty() && stopping_)
          break;
        task = std::move(tasks_.front());
        tasks_.pop();
      }
      task(store.get(), initialization_error);
    }
  });
}
AsyncStorage::~AsyncStorage() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  ready_.notify_one();
  worker_.join();
}
void AsyncStorage::enqueue(std::function<void(Store*, std::exception_ptr)> task) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    tasks_.push(std::move(task));
  }
  ready_.notify_one();
}
std::future<std::int64_t> AsyncStorage::save(Snapshot snapshot) {
  auto promise = std::make_shared<std::promise<std::int64_t>>();
  auto future = promise->get_future();
  enqueue([promise, snapshot = std::move(snapshot)](Store* store, std::exception_ptr error) {
    try {
      if (error)
        std::rethrow_exception(error);
      store->save(snapshot);
      promise->set_value(snapshot.revision);
    } catch (...) {
      promise->set_exception(std::current_exception());
    }
  });
  return future;
}
std::future<Snapshot> AsyncStorage::load() {
  auto promise = std::make_shared<std::promise<Snapshot>>();
  auto future = promise->get_future();
  enqueue([promise](Store* store, std::exception_ptr error) {
    try {
      if (error)
        std::rethrow_exception(error);
      promise->set_value(store->load());
    } catch (...) {
      promise->set_exception(std::current_exception());
    }
  });
  return future;
}
}  // namespace browser
