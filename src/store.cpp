#include "store.h"
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <unordered_map>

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
int Task::progress() const {
    return int(std::count_if(steps.begin(), steps.end(), [](auto &s) { return s.done != 0; }));
}
Text Task::next() const {
    for (auto &s : steps)
        if (!s.done)
            return s.title;
    return {};
}
std::vector<Task> Store::list(Id at) {
    std::vector<Task> out;
    std::unordered_map<Id, size_t> index;
    Query q(db,
            R"(SELECT t.id,t.created,t.done,t.due,t.seen,t.later,j.after>=0,j.after<0,t.unclear,t.title,
 (SELECT CASE WHEN file='' AND note<>'' THEN '速记' ELSE app END FROM source s JOIN link l ON s.id=l.source WHERE l.task=t.id LIMIT 1),
 EXISTS(SELECT 1 FROM source s JOIN link l ON s.id=l.source WHERE l.task=t.id AND file<>'')
 FROM task t LEFT JOIN job j ON t.id=j.task
 ORDER BY CASE WHEN t.done THEN 3 WHEN t.later AND t.due>? THEN 2 WHEN t.due>0 AND t.due<=? THEN 0 ELSE 1 END,
 CASE WHEN t.done THEN -t.done WHEN t.due>0 AND t.due<=? THEN t.due ELSE t.created END,t.id)",
            at, at, at);
    while (q.row()) {
        index[q.n(0)] = out.size();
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
    Query steps(db, "SELECT task,id,done,title FROM step ORDER BY task,pos,id");
    while (steps.row())
        out.at(index.at(steps.n(0))).steps.push_back({steps.n(1), steps.n(2), steps.str(3)});
    return out;
}
std::vector<Source> Store::sources(Id task) {
    Query q(db,
            "SELECT s.* FROM source s JOIN link l ON l.source=s.id WHERE l.task=? ORDER BY s.created",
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
    run(db, "UPDATE task SET due=? WHERE done=0 AND later=0", at + 300);
}
void Store::syncReminders(bool repeat, Id at) {
    // Re-arm older records and tasks reopened by undo, without changing existing deadlines.
    if (repeat)
        run(db, "UPDATE task SET due=? WHERE done=0 AND later=0 AND due=0", at + 300);
    else
        run(db, "UPDATE task SET due=0 WHERE done=0 AND later=0 AND due<>0 AND seen<>0");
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
void Store::complete(Id task, bool done) {
    transaction([&] {
        invalidate(task);
        Id t = done ? now() : 0;
        // Only undo steps changed by the most recent whole-task completion.
        if (done) {
            run(db, "UPDATE step SET batch=0 WHERE task=?", task);
            run(db, "UPDATE step SET done=?,batch=1 WHERE task=? AND done=0", t, task);
        } else
            run(db, "UPDATE step SET done=0,batch=0 WHERE task=? AND batch=1", task);
        run(db, "UPDATE task SET done=?,later=0,due=0 WHERE id=?", t, task);
    });
}
void Store::check(Id task, Id step, bool done) {
    transaction([&] {
        invalidate(task);
        run(db, "UPDATE step SET batch=0 WHERE task=?", task);
        run(db, "UPDATE step SET done=?,batch=? WHERE task=? AND id=?", done ? now() : 0, done, task,
            step);
        require(sqlite3_changes(db) == 1);
        run(db, R"(UPDATE task SET done=CASE WHEN EXISTS(SELECT 1 FROM step WHERE task=? AND done=0)
 THEN 0 ELSE ? END WHERE id=?)",
            task, now(), task);
        run(db, "UPDATE task SET due=0,later=0 WHERE id=? AND done<>0", task);
    });
}
void Store::rename(Id task, const Text &title, Id step) {
    transaction([&] {
        invalidate(task);
        if (step)
            run(db, "UPDATE step SET title=? WHERE id=? AND task=?", title, step, task);
        else
            run(db, "UPDATE task SET title=? WHERE id=?", title, task);
    });
}
void Store::addStep(Id task, const Text &title) {
    transaction([&] {
        invalidate(task);
        run(db,
            "INSERT INTO step(task,title,pos) SELECT ?,?,coalesce(max(pos),0)+1 FROM step WHERE task=?",
            task, title, task);
        run(db, "UPDATE task SET done=0 WHERE id=?", task);
        run(db, "UPDATE step SET batch=0 WHERE task=?", task);
    });
}
void Store::removeStep(Id task, Id step) {
    transaction([&] {
        invalidate(task);
        run(db, "DELETE FROM step WHERE id=? AND task=?", step, task);
    });
}
void Store::moveStep(Id task, Id step, int delta) {
    transaction([&] {
        Query q(db, "SELECT id FROM step WHERE task=? ORDER BY pos", task);
        Ids ids;
        while (q.row())
            ids.push_back(q.n(0));
        auto i = std::find(ids.begin(), ids.end(), step) - ids.begin();
        if (i + delta < 0 || i + delta >= Id(ids.size()) || i >= Id(ids.size()))
            return;
        invalidate(task);
        std::swap(ids[i], ids[i + delta]);
        for (size_t j = 0; j < ids.size(); ++j)
            run(db, "UPDATE step SET pos=? WHERE id=?", j, ids[j]);
    });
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
    transaction([&] {
        invalidate(task);
        Query q(db, "SELECT title,done FROM step WHERE task=? AND id=?", task, step);
        require(q.row());
        Id id = copyTask(task, q.str(0), q.n(1));
        run(db, "UPDATE task SET later=0,due=0 WHERE id=? AND done<>0", id);
        run(db, "DELETE FROM step WHERE id=?", step);
    });
}
void Store::merge(const Ids &ids) {
    if (ids.size() < 2)
        return;
    transaction([&] {
        Id dest = ids.front(), pos = 0, due = 0, later = 0;
        for (Id id : ids) {
            invalidate(id);
            Query t(db, "SELECT title,done,due,later FROM task WHERE id=?", id);
            require(t.row());
            if (t.n(2) && (!due || t.n(3) > later || (t.n(3) == later && t.n(2) < due))) {
                due = t.n(2);
                later = !!t.n(3);
            }
            Query s(db, "SELECT id FROM step WHERE task=? ORDER BY pos", id);
            Ids children;
            while (s.row())
                children.push_back(s.n(0));
            if (children.empty())
                run(db, "INSERT INTO step(task,title,pos,done) VALUES(?,?,?,?)", dest, t.str(0), ++pos,
                    t.n(1));
            for (Id child : children)
                run(db, "UPDATE step SET task=?,pos=?,batch=0 WHERE id=?", dest, ++pos, child);
            if (id != dest) {
                run(db, "INSERT OR IGNORE INTO link SELECT ?,source FROM link WHERE task=?", dest, id);
                run(db, "DELETE FROM task WHERE id=?", id);
            }
        }
        run(db, "UPDATE task SET done=0,due=?,later=? WHERE id=?", due, later, dest);
    });
}
void Store::erase(Id task) {
    transaction([&] {
        run(db, "DELETE FROM task WHERE id=?", task);
        run(db, "DELETE FROM source WHERE file='' AND NOT EXISTS(SELECT 1 FROM link WHERE "
                "source=source.id)");
    });
}
std::vector<Source> Store::expired(Id cutoff) {
    Query q(db, R"(SELECT s.* FROM source s WHERE file<>'' AND NOT EXISTS
 (SELECT 1 FROM link l JOIN task t ON l.task=t.id WHERE l.source=s.id AND (t.done=0 OR t.done>?)))",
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
        bool first = true;
        for (auto &plan : plans) {
            Id id = first ? j.task : copyTask(j.task, plan.title, 0);
            if (first)
                run(db, "UPDATE task SET title=? WHERE id=?", plan.title, id);
            first = false;
            if (plan.steps.size() > 1) {
                Id pos = 0;
                for (auto &title : plan.steps)
                    run(db, "INSERT INTO step(task,title,pos) VALUES(?,?,?)", id, title, ++pos);
            }
        }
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
