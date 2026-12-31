#include "store.h"
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <unordered_map>
#include <unordered_set>
#include <string_view>

namespace {
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("SQLite operation failed");
}
struct Query {
    sqlite3_stmt *st = nullptr;
    int col = 0;
    void bind(Id n) { require(sqlite3_bind_int64(st, ++col, n) == SQLITE_OK); }
    void bind(const std::vector<unsigned char> &data) {
        require(sqlite3_bind_blob(st, ++col, data.data(), int(data.size()), SQLITE_TRANSIENT) == SQLITE_OK);
    }
    void bind(const Text &s) {
        require(sqlite3_bind_text16(st, ++col, s.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK);
    }
    template <class... A> Query(sqlite3 *db, const char *sql, const A &...args) {
        require(sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK);
        try {
            (bind(args), ...);
        } catch (...) {
            sqlite3_finalize(st);
            throw;
        }
    }
    ~Query() { sqlite3_finalize(st); }
    bool row() {
        int rc = sqlite3_step(st);
        require(rc == SQLITE_ROW || rc == SQLITE_DONE);
        return rc == SQLITE_ROW;
    }
    Id n(int i) { return sqlite3_column_int64(st, i); }
    Text str(int i) {
        auto s = static_cast<const wchar_t *>(sqlite3_column_text16(st, i));
        return s ? s : L"";
    }
    Source source() { return {n(0), n(1), str(2), str(3), str(4)}; }
};
template <class... A> void run(sqlite3 *db, const char *sql, const A &...args) {
    Query(db, sql, args...).row();
}
// Reading, dragging and moving by one row must agree on sibling order. Larger
// completion positions come first only in the top-level archive. Older databases
// have no completion positions, so use their completion timestamps to break ties.
std::string inDisplayOrder(const char *select) {
    return std::string(select) + R"( ORDER BY t.done<>0,
 CASE WHEN t.parent=0 THEN -t.donePos ELSE t.donePos END,
 CASE WHEN t.parent=0 THEN t.done END DESC,coalesce(t.pos,t.id),t.id)";
}
} // namespace
Store::Store(const Text &path) {
    try {
        require(sqlite3_open16(path.c_str(), &db) == SQLITE_OK);
        sqlite3_busy_timeout(db, 1500);
        require(sqlite3_exec(db, R"(
PRAGMA foreign_keys=ON;
PRAGMA synchronous=FULL;
CREATE TABLE IF NOT EXISTS settings(k TEXT PRIMARY KEY,v TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS reminder_sound(
 id INTEGER PRIMARY KEY CHECK(id=1),name TEXT NOT NULL,source_bytes INTEGER NOT NULL,wav BLOB NOT NULL);
CREATE TABLE IF NOT EXISTS source(id INTEGER PRIMARY KEY,created INTEGER,app TEXT,note TEXT,file TEXT);
CREATE TABLE IF NOT EXISTS task(
 id INTEGER PRIMARY KEY AUTOINCREMENT,title TEXT,created INTEGER,done INTEGER DEFAULT 0,
 seen INTEGER DEFAULT 0,due INTEGER,later INTEGER DEFAULT 0,rev INTEGER DEFAULT 0,unclear INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS link(task INTEGER REFERENCES task ON DELETE CASCADE,source INTEGER REFERENCES source,
 PRIMARY KEY(task,source));
CREATE INDEX IF NOT EXISTS by_source ON link(source);
CREATE TABLE IF NOT EXISTS step(id INTEGER PRIMARY KEY,task INTEGER REFERENCES task ON DELETE CASCADE,
 title TEXT,pos INTEGER,done INTEGER DEFAULT 0,batch INTEGER DEFAULT 0);
CREATE INDEX IF NOT EXISTS ordered ON step(task,pos);
CREATE TABLE IF NOT EXISTS job(task INTEGER PRIMARY KEY REFERENCES task ON DELETE CASCADE,rev INTEGER,
 tries INTEGER DEFAULT 0,after INTEGER DEFAULT 0);
)",
                             nullptr, nullptr, nullptr) == SQLITE_OK);
        transaction([&] {
            auto column = [&](const char *table, const char *name, const char *sql) {
                if (sqlite3_table_column_metadata(db, nullptr, table, name, nullptr, nullptr,
                                                  nullptr, nullptr, nullptr) != SQLITE_OK)
                    run(db, sql);
            };
            column("task", "parent", "ALTER TABLE task ADD COLUMN parent INTEGER NOT NULL DEFAULT 0");
            column("task", "batch", "ALTER TABLE task ADD COLUMN batch INTEGER NOT NULL DEFAULT 0");
            column("task", "donePos", "ALTER TABLE task ADD COLUMN donePos INTEGER NOT NULL DEFAULT 0");
            column("task", "pos", "ALTER TABLE task ADD COLUMN pos INTEGER");
            column("task", "event", "ALTER TABLE task ADD COLUMN event TEXT DEFAULT ''");
            run(db, "CREATE INDEX IF NOT EXISTS siblings ON task(parent,pos)");
            // Copy once. The legacy step table remains intact. All new nodes share one ID space.
            if (get(L"treeVersion").empty()) {
                Query old(db, "SELECT id,task,title,done,batch FROM step ORDER BY task,pos,id");
                while (old.row()) {
                    Id id = append(old.n(1), old.str(2));
                    run(db, "UPDATE task SET done=?,batch=? WHERE id=?", old.n(3),
                        old.n(4) ? old.n(1) : 0, id);
                    if (old.n(4))
                        run(db, "UPDATE task SET batch=id WHERE id=? AND done<>0", old.n(1));
                }
                set(L"treeVersion", L"1");
            }
        });
    } catch (...) {
        sqlite3_close(db);
        throw;
    }
}
Store::~Store() {
    sqlite3_close(db);
}
void Store::transaction(const std::function<void()> &fn) {
    run(db, "BEGIN IMMEDIATE");
    try {
        fn();
        run(db, "COMMIT");
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}
Text Store::get(const Text &key, Text fallback) {
    Query q(db, "SELECT v FROM settings WHERE k=?", key);
    return q.row() ? q.str(0) : fallback;
}
void Store::set(const Text &key, const Text &value) {
    run(db, "INSERT OR REPLACE INTO settings VALUES(?,?)", key, value);
}
TonePtr Store::loadTone() {
    Query q(db, "SELECT name,source_bytes,wav FROM reminder_sound WHERE id=1 "
                "AND source_bytes BETWEEN 1 AND ? AND length(wav) BETWEEN 45 AND ?",
            maxToneFileBytes, Id(maxWaveBytes));
    if (!q.row())
        return {};
    auto data = static_cast<const unsigned char *>(sqlite3_column_blob(q.st, 2));
    if (!data)
        return {};
    auto tone = std::make_shared<Tone>();
    tone->name = q.str(0);
    tone->sourceBytes = q.n(1);
    tone->wav.assign(data, data + sqlite3_column_bytes(q.st, 2));
    return tone;
}
void Store::saveTone(const TonePtr &tone) {
    if (!tone) {
        run(db, "DELETE FROM reminder_sound WHERE id=1");
        return;
    }
    require(tone->sourceBytes > 0 && tone->sourceBytes <= maxToneFileBytes &&
            tone->wav.size() <= maxWaveBytes);
    run(db, "INSERT OR REPLACE INTO reminder_sound VALUES(1,?,?,?)",
        tone->name, tone->sourceBytes, tone->wav);
}
Id Store::save(const Source &s, bool upload) {
    Id id = 0;
    transaction([&] {
        run(db, "INSERT INTO source(created,app,note,file) VALUES(?,?,?,?)", s.created, s.app, s.note,
            s.file);
        Id src = sqlite3_last_insert_rowid(db);
        Text title = !s.note.empty() ? s.note : L"查看" + s.app + L"截图";
        run(db, "INSERT INTO task(title,created,due) VALUES(?,?,?)", title, s.created, s.created + 300);
        id = sqlite3_last_insert_rowid(db);
        run(db, "INSERT INTO link VALUES(?,?)", id, src);
        if (upload && !s.file.empty())
            run(db, "INSERT INTO job(task,rev) VALUES(?,0)", id);
    });
    return id;
}
int Task::leaves() const {
    return int(std::count_if(steps.begin(), steps.end(), [](auto &s) { return !s.branch; }));
}
int Task::progress() const {
    return int(std::count_if(steps.begin(), steps.end(), [](auto &s) { return !s.branch && s.done; }));
}
Text Task::next() const {
    for (auto &s : steps)
        if (!s.branch && !s.done)
            return s.title;
    return {};
}
std::vector<Task> Store::list(Id) {
    std::vector<Task> out;
    auto sql = inDisplayOrder(
        R"(SELECT t.id,t.created,t.done,t.due,t.seen,t.later,j.after>=0,j.after<0,t.unclear,t.title,
 (SELECT CASE WHEN file='' AND note<>'' THEN '速记' ELSE app END FROM source s JOIN link l ON s.id=l.source WHERE l.task=t.id LIMIT 1),
 EXISTS(SELECT 1 FROM source s JOIN link l ON s.id=l.source WHERE l.task=t.id AND file<>'')
 FROM task t LEFT JOIN job j ON t.id=j.task WHERE t.parent=0)");
    Query q(db, sql.c_str());
    while (q.row()) {
        out.push_back({q.n(0),
                       q.n(1),
                       q.n(2),
                       q.n(3),
                       q.n(4),
                       !!q.n(5),
                       !!q.n(6),
                       !!q.n(7),
                       !!q.n(8),
                       q.str(9),
                       q.str(10),
                       {},
                       !!q.n(11)});
    }
    // Materialize preorder without recursive UI calls, even for very deep trees.
    std::unordered_map<Id, std::vector<Step>> children;
    Query steps(db, "SELECT id,done,title,parent,EXISTS(SELECT 1 FROM source s JOIN link l ON s.id=l.source "
                    "WHERE l.task=t.id AND s.file<>'') FROM task t WHERE parent<>0 "
                    "ORDER BY parent,(done<>0) DESC,donePos DESC,pos DESC,id DESC");
    std::unordered_set<Id> images;
    while (steps.row()) {
        Id parent = steps.n(3);
        if (steps.n(4))
            images.insert(steps.n(0));
        children[parent].push_back({steps.n(0), steps.n(1), steps.str(2), parent});
    }
    for (auto &t : out) {
        auto roots = children.find(t.id);
        if (roots == children.end())
            continue;
        auto stack = std::move(roots->second);
        while (!stack.empty()) {
            t.steps.push_back(std::move(stack.back()));
            stack.pop_back();
            auto &s = t.steps.back();
            t.image = t.image || images.count(s.id);
            auto it = children.find(s.id);
            if (it == children.end())
                continue;
            s.branch = true;
            for (auto &child : it->second) {
                child.depth = s.depth + 1;
                stack.push_back(std::move(child));
            }
        }
    }
    return out;
}
namespace {
constexpr auto branch = "WITH RECURSIVE tree(id) AS (SELECT id FROM task WHERE id=? UNION ALL "
                        "SELECT t.id FROM task t JOIN tree ON t.parent=tree.id) ";
std::string inTree(const char *sql) {
    return std::string(branch) + sql;
}
}
std::vector<Source> Store::sources(Id task) {
    Query q(db,
            inTree("SELECT DISTINCT s.* FROM source s JOIN link l ON l.source=s.id "
                   "WHERE l.task IN tree ORDER BY s.created,s.id").c_str(),
            task);
    std::vector<Source> out;
    while (q.row())
        out.push_back(q.source());
    return out;
}
void Store::seen(Id task) {
    run(db, "UPDATE task SET seen=?,due=CASE WHEN later THEN due ELSE 0 END WHERE id=? AND seen=0",
        now(), task);
}
void Store::restartAfterHover(Id at) {
    run(db, "UPDATE task SET due=? WHERE parent=0 AND done=0 AND later=0", at + 300);
}
void Store::syncReminders(bool repeat, Id at) {
    // Re-arm older records and tasks reopened by undo, without changing existing deadlines.
    if (repeat)
        run(db, "UPDATE task SET due=? WHERE parent=0 AND done=0 AND later=0 AND due=0", at + 300);
    else
        run(db, "UPDATE task SET due=0 WHERE parent=0 AND done=0 AND later=0 AND due<>0 AND seen<>0");
}
void Store::shown(const Ids &ids, Id next) {
    transaction([&] {
        for (Id id : ids)
            run(db, "UPDATE task SET later=0,due=?,seen=? WHERE id=? AND done=0", next, now(), id);
    });
}
void Store::defer(const Ids &ids, Id due) {
    transaction([&] {
        for (Id id : ids)
            run(db, "UPDATE task SET later=?,due=? WHERE id=? AND done=0", due > 0, due, id);
    });
}
void Store::invalidate(Id task) {
    run(db, "UPDATE task SET rev=rev+1,unclear=0 WHERE id=?", task);
    run(db, "DELETE FROM job WHERE task=?", task);
}
// All nodes retain their ID and source links, including when they cross task boundaries.
Id Store::append(Id parent, const Text &title, Id origin) {
    run(db, "INSERT INTO task(parent,title,created,seen,due,pos) SELECT id,?,created,seen,due,"
            "(SELECT coalesce(max(pos),0)+1 FROM task WHERE parent=?) FROM task WHERE id=?",
        title, parent, parent);
    require(sqlite3_changes(db) == 1);
    Id id = sqlite3_last_insert_rowid(db);
    run(db, "INSERT INTO link SELECT ?,source FROM link WHERE task=?", id, origin ? origin : parent);
    return id;
}
void Store::syncBranch(Id parent, Id batch) {
    while (parent) {
        Query q(db, "SELECT parent,done FROM task WHERE id=?", parent);
        require(q.row());
        Query children(db, "SELECT count(*),min(done),max(done) FROM task WHERE parent=?", parent);
        require(children.row());
        if (children.n(0) && !children.n(1))
            run(db, "UPDATE task SET done=0,batch=0,donePos=0 WHERE id=?", parent);
        else if (batch && children.n(0) && !q.n(1))
            run(db, "UPDATE task SET done=?,batch=?,due=0,later=0 WHERE id=?", children.n(2), batch, parent);
        parent = q.n(0);
    }
}
void Store::complete(Id task, bool done) {
    check(task, task, done);
}
void Store::check(Id task, Id step, bool done) {
    transaction([&] {
        Query q(db, "SELECT parent,batch FROM task WHERE id=?", step);
        require(q.row());
        invalidate(task);
        Id batch = 0;
        if (done) {
            // Every click needs its own undo group, including repeated clicks on the same parent.
            // Positive values are reserved for groups imported from the legacy step table.
            Query token(db, "SELECT min(0,coalesce(min(batch),0))-1 FROM task");
            require(token.row());
            batch = token.n(0);
            run(db, inTree("UPDATE task SET done=?,batch=?,due=0,later=0 WHERE id IN tree AND done=0").c_str(),
                step, now(), batch);
        } else if (q.n(1)) {
            run(db, inTree("UPDATE task SET done=0,batch=0,donePos=0 WHERE id IN tree AND batch=?").c_str(),
                step, q.n(1));
        } else {
            // Completed one leaf at a time. Reopen the most recently completed leaf.
            Query leaf(db, inTree("SELECT id FROM task t WHERE id IN tree AND NOT EXISTS "
                                  "(SELECT 1 FROM task WHERE parent=t.id) ORDER BY done DESC,id DESC LIMIT 1").c_str(),
                       step);
            require(leaf.row());
            run(db, "UPDATE task SET done=0,batch=0,donePos=0 WHERE id=?", leaf.n(0));
            Query path(db, "SELECT parent FROM task WHERE id=?", leaf.n(0));
            require(path.row());
            syncBranch(path.n(0));
        }
        syncBranch(q.n(0), batch);
        // One position per click, including ancestors completed by their last child.
        // Keep the original manual order in pos for undo and ties within a batch.
        if (done)
            run(db, "UPDATE task SET donePos=(SELECT max(donePos)+1 FROM task) WHERE batch=?", batch);
    });
}
void Store::rename(Id task, const Text &title, Id step) {
    transaction([&] {
        invalidate(task);
        run(db, "UPDATE task SET title=?,event='' WHERE id=?", title, step ? step : task);
    });
}
Id Store::addStep(Id task, const Text &title, Id parent) {
    Id id = 0;
    transaction([&] {
        invalidate(task);
        if (!parent)
            parent = task;
        id = append(parent, title);
        syncBranch(parent);
    });
    return id;
}
bool Store::move(Id from, Id target, Drop where) {
    return moveMany({from}, target, where);
}
bool Store::moveMany(const Ids &ordered, Id target, Drop where) {
    if (ordered.empty())
        return false;
    bool moved = false;
    transaction([&] {
        Query dst(db, "SELECT parent,done FROM task WHERE id=?", target);
        if (!dst.row())
            return;
        Id parent = where == Drop::Inside ? target : dst.n(0);
        Ids roots;
        std::unordered_set<Id> carried, oldParents;
        bool reorderOpen = false, reorderDone = false;
        // Preflight the entire preorder selection before writing anything. Descendants
        // of a selected branch retain their parents and never become siblings of it.
        for (Id from : ordered) {
            if (carried.count(from))
                continue;
            Query src(db, "SELECT parent,done FROM task WHERE id=?", from);
            if (!src.row())
                return;
            Id old = src.n(0);
            bool done = src.n(1) != 0;
            if (!parent && !old && done != bool(dst.n(1)))
                return;
            if (old != parent) {
                Query pending(db, "SELECT 1 FROM job WHERE task IN (?,?)", from, parent);
                if (pending.row())
                    return;
                oldParents.insert(old);
            }
            Query subtree(db, inTree("SELECT id FROM tree").c_str(), from);
            while (subtree.row()) {
                if (subtree.n(0) == target)
                    return;
                carried.insert(subtree.n(0));
            }
            roots.push_back(from);
            reorderOpen |= !done;
            reorderDone |= done;
        }
        Ids siblings;
        Query order(db, inDisplayOrder("SELECT t.id FROM task t WHERE t.parent=?").c_str(), parent);
        while (order.row())
            if (!carried.count(order.n(0)))
                siblings.push_back(order.n(0));
        auto at = siblings.end();
        if (where != Drop::Inside) {
            at = std::find(siblings.begin(), siblings.end(), target);
            require(at != siblings.end());
            if (where == Drop::After)
                ++at;
        }
        siblings.insert(at, roots.begin(), roots.end());
        for (Id from : roots)
            run(db, "UPDATE task SET parent=? WHERE id=?", parent, from);
        for (size_t i = 0; i < siblings.size(); ++i) {
            if (reorderOpen)
                run(db, "UPDATE task SET pos=? WHERE id=? AND done=0", i + 1, siblings[i]);
            if (reorderDone) {
                auto rank = parent ? i + 1 : siblings.size() - i;
                run(db, "UPDATE task SET donePos=? WHERE id=? AND done<>0", rank, siblings[i]);
            }
        }
        for (Id old : oldParents)
            syncBranch(old);
        if (!oldParents.empty())
            syncBranch(parent);
        moved = true;
    });
    return moved;
}
void Store::moveStep(Id task, Id step, int delta) {
    Id id = step ? step : task;
    Ids ids;
    auto sql =
        inDisplayOrder("SELECT t.id FROM task t WHERE t.parent=(SELECT parent FROM task WHERE id=?) "
                       "AND (t.done<>0)=(SELECT done<>0 FROM task WHERE id=?)");
    Query q(db, sql.c_str(), id, id);
    while (q.row())
        ids.push_back(q.n(0));
    auto i = std::find(ids.begin(), ids.end(), id) - ids.begin();
    if (i + delta < 0 || i + delta >= Id(ids.size()) || i >= Id(ids.size()))
        return;
    move(id, ids[i + delta], delta < 0 ? Drop::Before : Drop::After);
}
Id Store::copyTask(Id from, const Text &title, Id done) {
    run(db,
        "INSERT INTO task(title,created,done,seen,due,later) SELECT ?,created,?,seen,due,later FROM "
        "task WHERE id=?",
        title, done, from);
    require(sqlite3_changes(db) == 1);
    Id id = sqlite3_last_insert_rowid(db);
    run(db, "INSERT INTO link SELECT ?,source FROM link WHERE task=?", id, from);
    return id;
}
void Store::split(Id task, Id step) {
    move(step, task, Drop::After);
}
void Store::merge(const Ids &ids) {
    if (ids.size() < 2)
        return;
    transaction([&] {
        Id dest = ids.front();
        invalidate(dest);
        for (auto id : ids) {
            if (id == dest)
                continue;
            invalidate(id);
            run(db, "UPDATE task SET parent=?,pos=(SELECT coalesce(max(pos),0)+1 FROM task WHERE parent=?) "
                    "WHERE id=? AND parent=0", dest, dest, id);
            require(sqlite3_changes(db) == 1);
        }
        syncBranch(dest);
    });
}
void Store::eraseMany(const Ids &roots, size_t expected) {
    transaction([&] {
        require(!roots.empty());
        std::unordered_set<Id> parents, owners;
        size_t deleted = 0;
        for (Id id : roots) {
            Query path(db, R"(WITH RECURSIVE path(id,parent) AS (
                SELECT id,parent FROM task WHERE id=? UNION ALL
                SELECT t.id,t.parent FROM task t JOIN path p ON t.id=p.parent)
                SELECT parent,(SELECT id FROM path WHERE parent=0) FROM path WHERE id=?)", id, id);
            require(path.row());
            if (path.n(0)) {
                parents.insert(path.n(0));
                owners.insert(path.n(1));
            }
            run(db, inTree("DELETE FROM task WHERE id IN tree").c_str(), id);
            deleted += sqlite3_changes(db);
        }
        // A changed subtree must not silently remove more than the user confirmed.
        require(deleted == expected);
        for (Id owner : owners)
            invalidate(owner);
        for (Id parent : parents)
            syncBranch(parent);
        run(db, "DELETE FROM source WHERE file='' AND NOT EXISTS(SELECT 1 FROM link WHERE "
                "source=source.id)");
    });
}
std::vector<Source> Store::expired(Id cutoff) {
    // A completed descendant may still supply the only screenshot for an open group.
    Query q(db, R"(WITH RECURSIVE retained(id) AS (
 SELECT id FROM task WHERE done=0 OR done>? UNION SELECT t.id FROM task t JOIN retained r ON t.parent=r.id)
 SELECT s.* FROM source s WHERE file<>'' AND NOT EXISTS
 (SELECT 1 FROM link l WHERE l.source=s.id AND l.task IN retained))",
            cutoff);
    std::vector<Source> out;
    while (q.row())
        out.push_back(q.source());
    return out;
}
void Store::forget(Id source) {
    transaction([&] {
        run(db, "DELETE FROM job WHERE task IN (SELECT task FROM link WHERE source=?)", source);
        run(db, "UPDATE source SET file='' WHERE id=?", source);
        run(db, "DELETE FROM source WHERE id=? AND NOT EXISTS(SELECT 1 FROM link WHERE source=?)",
            source, source);
    });
}

Job Store::job() {
    Query q(
        db,
        R"(SELECT j.task,j.rev,j.tries,j.after,s.file,s.app,s.note FROM job j JOIN link l ON j.task=l.task
 JOIN source s ON l.source=s.id WHERE j.after>=0 ORDER BY j.after,j.task LIMIT 1)");
    if (!q.row())
        return {};
    return {q.n(0), q.n(1), q.n(2), q.n(3), q.str(4), q.str(5), q.str(6)};
}
void Store::cancelJobs() {
    run(db, "DELETE FROM job");
}
void Store::retry(Id task) {
    run(db, "UPDATE job SET after=0,tries=0 WHERE task=? AND after<0", task);
}
namespace {
Text normalized(Text text) {
    CharLowerBuffW(text.data(), DWORD(text.size()));
    text.erase(std::remove_if(text.begin(), text.end(), [](wchar_t c) {
        return iswspace(c) || c == L'　';
    }), text.end());
    return text;
}

// Accept review batches only when the complete subject agrees. Strip a quantity
// attached to a change list, never arbitrary digits (versions, dates, ticket IDs).
Text reviewTarget(std::wstring_view text, bool requireAction) {
    // Keep spaces until the count is removed: "v2 3项" must not become "v23项".
    auto trim = [&] {
        while (!text.empty() && (iswspace(text.front()) || text.front() == L'　'))
            text.remove_prefix(1);
        while (!text.empty() && (iswspace(text.back()) || text.back() == L'　'))
            text.remove_suffix(1);
    };
    trim();
    auto remove = [&](std::wstring_view word, bool prefix = false) {
        if (text.size() < word.size() ||
            text.substr(prefix ? 0 : text.size() - word.size(), word.size()) != word)
            return false;
        if (prefix)
            text.remove_prefix(word.size());
        else
            text.remove_suffix(word.size());
        trim();
        return true;
    };
    bool review = false;
    for (auto action : {L"回归测试", L"测试", L"检查", L"验证", L"验收", L"复测"}) {
        if (remove(action, true) || remove(action)) {
            review = true;
            break;
        }
    }
    if (requireAction && !review)
        return {};
    for (auto scope : {L"改动功能", L"功能改动", L"功能变更", L"新增功能", L"新功能",
                       L"改动", L"变更", L"更新", L"功能"}) {
        if (!remove(scope))
            continue;
        if (remove(L"项") || remove(L"处") || remove(L"个")) {
            auto end = text.find_last_not_of(L"0123456789０１２３４５６７８９一二三四五六七八九十百零两几");
            if (end == text.npos || end + 1 == text.size() ||
                text[end] == L'.' || text[end] == L'-' || text[end] == L'#' ||
                text[end] == L'v' || text[end] == L'V')
                return {};
            text = text.substr(0, end + 1);
            trim();
        }
        remove(L"的");
        break;
    }
    if (!remove(L"最新版本", true))
        remove(L"新版", true);
    auto target = normalized(Text(text));
    if (target.size() >= 4 && target.compare(target.size() - 4, 4, L".exe") == 0)
        target.resize(target.size() - 4);
    // A generic instruction like “检查这几项功能” is not an identity.
    if (target.size() < 3 || target.find_first_of(L"abcdefghijklmnopqrstuvwxyz") == Text::npos)
        return {};
    return target;
}
}
Id Store::related(const Job &j, const Plan &plan) {
    // Only compare local, active screenshots from the same app in the preceding day.
    // Exclude siblings created by the same response and ambiguous matches.
    Query q(db, R"(SELECT DISTINCT t.id,t.title,t.event FROM task t
 JOIN link l ON l.task=t.id JOIN source s ON s.id=l.source
 JOIN task current ON current.id=?
 WHERE t.parent=0 AND t.done=0 AND t.unclear=0 AND t.id<>current.id
 AND s.app=? AND s.file<>'' AND s.created BETWEEN current.created-86400 AND current.created
 AND NOT EXISTS(SELECT 1 FROM job WHERE task=t.id)
 AND NOT EXISTS(SELECT 1 FROM link a JOIN link b ON a.source=b.source
                WHERE a.task=t.id AND b.task=current.id))", j.task, j.app);
    Id match = 0;
    auto event = normalized(plan.event), title = normalized(plan.title);
    auto target = reviewTarget(plan.title, true);
    while (q.row()) {
        auto oldTitle = normalized(q.str(1));
        auto previous = normalized(q.str(2));
        bool conflict = !event.empty() && !previous.empty() && previous != event;
        bool same = !conflict && ((event.size() >= 5 && previous == event) ||
                                  (title.size() >= 6 && oldTitle == title));
        if (!same && !target.empty() && reviewTarget(q.str(1), true) == target) {
            // Nonempty identifiers must independently describe this same test subject.
            same = (event.empty() || reviewTarget(plan.event, false) == target) &&
                   (previous.empty() || reviewTarget(q.str(2), false) == target);
        }
        if (!same)
            continue;
        if (match && match != q.n(0))
            return 0;
        match = q.n(0);
    }
    return match;
}
void Store::addPlans(Id parent, const std::vector<Plan> &plans, Id origin) {
    std::unordered_map<Text, Id> existing;
    Query q(db, "SELECT title,id FROM task WHERE parent=? ORDER BY pos", parent);
    while (q.row())
        existing.emplace(normalized(q.str(0)), q.n(1));
    for (auto &plan : plans) {
        auto &id = existing[normalized(plan.title)];
        if (!id)
            id = append(parent, plan.title, origin);
        else
            run(db, "INSERT OR IGNORE INTO link SELECT ?,source FROM link WHERE task=?", id, origin);
        if (!plan.steps.empty()) {
            addPlans(id, plan.steps, origin);
            syncBranch(id);
        }
    }
}
void Store::resolve(const Job &j, const std::vector<Plan> &plans) {
    transaction([&] {
        run(db, "DELETE FROM job WHERE task=? AND rev=? AND rev=(SELECT rev FROM task WHERE id=?)",
            j.task, j.rev, j.task);
        if (!sqlite3_changes(db))
            return;
        if (plans.empty()) {
            run(db, "UPDATE task SET title=?,unclear=1 WHERE id=?",
                j.note.empty() ? Text(L"查看这条消息") : j.note, j.task);
            return;
        }
        bool used = false;
        for (auto &plan : plans) {
            Id id = related(j, plan);
            if (id) {
                run(db, "INSERT OR IGNORE INTO link SELECT ?,source FROM link WHERE task=?", id, j.task);
                Query prev(db, "SELECT title FROM task WHERE id=?", id);
                require(prev.row());
                // Preserve a distinct follow-up action even if it has no separate steps.
                if (plan.steps.empty() && normalized(prev.str(0)) != normalized(plan.title))
                    addPlans(id, {plan}, j.task);
                run(db, "UPDATE task SET seen=0,due=CASE WHEN later THEN due ELSE ? END,"
                        "event=CASE WHEN event='' THEN ? ELSE event END WHERE id=?",
                    now() + 300, plan.event, id);
            } else {
                id = used ? copyTask(j.task, plan.title, 0) : j.task;
                used = true;
                run(db, "UPDATE task SET title=?,event=? WHERE id=?", plan.title, plan.event, id);
            }
            addPlans(id, plan.steps, j.task);
        }
        // The untouched temporary job row is redundant once every source is linked to its match.
        if (!used)
            run(db, "DELETE FROM task WHERE id=? AND rev=? AND NOT EXISTS "
                    "(SELECT 1 FROM task WHERE parent=?)", j.task, j.rev, j.task);
    });
}
void Store::fail(const Job &j, bool temporary) {
    Id after = temporary && j.tries < 2 ? now() + (j.tries ? 60 : 10) : -1;
    run(db, "UPDATE job SET tries=tries+1,after=? WHERE task=? AND rev=?", after, j.task, j.rev);
}
Batch schedule(const std::vector<Task> &tasks, Id at, Id idle, Id earliest, bool repeat) {
    Batch b;
    std::vector<std::pair<Id, Id>> ready;
    for (auto &t : tasks) {
        if (t.done || !t.due || (!repeat && !t.later && t.seen))
            continue;
        Id wake = std::max(t.due, earliest);
        if (wake <= at && !repeat && !t.later && idle < 3 && at < t.due + 120)
            wake = at + 1;
        if (wake <= at)
            ready.emplace_back(t.due, t.id);
        else if (!b.wake || wake < b.wake)
            b.wake = wake;
    }
    std::sort(ready.begin(), ready.end());
    for (auto &pair : ready) {
        if (b.ids.size() == 3)
            break;
        b.ids.push_back(pair.second);
    }
    return b;
}
