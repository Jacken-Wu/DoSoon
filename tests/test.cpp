#include "store.h"
#include "cloud.h"
#include "sound.h"
#include <cassert>
#include <iostream>
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <winrt/base.h>
#include <filesystem>
#include <fstream>

Task task(Store &db, Id id) {
    for (auto t : db.list(now()))
        if (t.id == id)
            return t;
    throw std::logic_error("missing task");
}
void checkToneLimits(const TonePtr &source, std::filesystem::path file) {
    file.replace_extension(L".wav");
    assert(!std::filesystem::exists(file));
    // The bundled chime is 48 kHz mono PCM16. Extend it with silence and optional RIFF padding.
    auto write = [&](DWORD frames, size_t totalBytes) {
        auto wav = source->wav;
        auto put = [&](size_t offset, DWORD value) { memcpy(wav.data() + offset, &value, sizeof(value)); };
        wav.resize(44 + 2 * frames);
        put(40, 2 * frames);
        if (totalBytes) {
            auto end = wav.size();
            wav.resize(totalBytes);
            memcpy(wav.data() + end, "JUNK", 4);
            put(end + 4, DWORD(totalBytes - end - 8));
        }
        put(4, DWORD(wav.size() - 8));
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char *>(wav.data()), wav.size());
        assert(out.good());
    };
    auto rejected = [&](ToneLimit expected) {
        try {
            importTone(file.wstring());
        } catch (ToneLimit limit) {
            return limit == expected;
        }
        return false;
    };
    write(144000, 524288);
    auto exact = importTone(file.wstring());
    assert(exact->sourceBytes == 524288 && toneDuration(exact) == 3000);
    write(144001, 0);
    assert(rejected(ToneLimit::Duration));
    write(48000, 524289);
    assert(rejected(ToneLimit::FileSize));
    std::filesystem::remove(file);

    auto legacy = std::make_shared<Tone>(*source);
    legacy->sourceBytes = 524289;
    assert(!toneDuration(legacy));
    legacy->sourceBytes = source->sourceBytes;
    // A previously saved, valid 12 kHz WAV with the same frame count lasts 3.7 seconds.
    DWORD rate = 12000, bytesPerSecond = 24000;
    memcpy(legacy->wav.data() + 24, &rate, sizeof(rate));
    memcpy(legacy->wav.data() + 28, &bytesPerSecond, sizeof(bytesPerSecond));
    assert(!toneDuration(legacy));
}
void checkTree(const std::filesystem::path &path) {
    sqlite3 *legacy = nullptr;
    assert(sqlite3_open16(path.c_str(), &legacy) == SQLITE_OK);
    assert(sqlite3_exec(legacy, R"(
        CREATE TABLE task(id INTEGER PRIMARY KEY AUTOINCREMENT,title TEXT,created INTEGER,
            done INTEGER DEFAULT 0,seen INTEGER DEFAULT 0,due INTEGER,later INTEGER DEFAULT 0,
            rev INTEGER DEFAULT 0,unclear INTEGER DEFAULT 0);
        CREATE TABLE step(id INTEGER PRIMARY KEY,task INTEGER REFERENCES task ON DELETE CASCADE,
            title TEXT,pos INTEGER,done INTEGER DEFAULT 0,batch INTEGER DEFAULT 0);
        INSERT INTO task(title,created,due) VALUES('旧任务',10,310);
        INSERT INTO step VALUES(1,1,'后',2,0,0),(2,1,'前',1,50,0);
    )", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(legacy);
    Id root, phase, leaf;
    {
        Store db(path.wstring());
        auto migrated = task(db, 1);
        assert(migrated.steps.size() == 2 && migrated.steps[0].title == L"后" &&
               migrated.steps.back().title == L"前" && migrated.progress() == 1);
        root = db.save({0, 60, L"聊天", L"项目", L"a.png"}, false);
        phase = db.addStep(root, L"阶段");
        auto middle = db.addStep(root, L"子任务", phase);
        leaf = db.addStep(root, L"执行", middle);
        auto last = db.addStep(root, L"检查", middle);
        assert(task(db, root).steps.back().depth == 3 && task(db, root).leaves() == 2);
        db.check(root, leaf, true);
        db.check(root, phase, true);
        assert(task(db, root).done);
        db.check(root, phase, false);
        assert(task(db, root).progress() == 1 && task(db, root).next() == L"检查");
        db.check(root, leaf, false);
        db.complete(root, true);
        db.check(root, last, false);
        db.complete(root, true);
        db.complete(root, false);
        assert(task(db, root).progress() == 1 && task(db, root).next() == L"检查");
        assert(!db.move(root, leaf, Drop::Inside) && !db.move(phase, last, Drop::Before));
        assert(db.move(last, leaf, Drop::Before) && task(db, root).steps[2].id == last);
        assert(db.move(phase, 1, Drop::Inside) && task(db, root).steps.empty());
        assert(db.sources(1).size() == 1 && task(db, 1).steps.size() == 6);
        assert(db.move(root, phase, Drop::Inside) && db.list(now()).size() == 1);
        db.check(1, root, true);
        assert(db.expired(now()).empty() && task(db, 1).image);
        db.check(1, root, false);
        assert(db.move(root, 1, Drop::Before) && db.list(now()).front().id == root);
        assert(db.move(phase, root, Drop::Inside));
    }
    {
        Store db(path.wstring());
        auto list = db.list(now() + 999);
        assert(list.size() == 2 && list[0].id == root && list[1].steps.size() == 2);
        assert(list.front().steps.back().id == leaf && db.sources(root).size() == 1);
        db.eraseMany({phase}, 4);
        assert(task(db, root).steps.empty() && task(db, 1).steps.size() == 2);
    }
    std::filesystem::remove(path);
}
void checkGroupMove() {
    Store db(L":memory:");
    auto a = db.save({0, 10, L"速记", L"A", L""}, false);
    auto b = db.save({0, 11, L"速记", L"B", L""}, false);
    auto c = db.save({0, 12, L"速记", L"C", L""}, false);
    auto d = db.save({0, 13, L"速记", L"D", L""}, false);
    auto child = db.addStep(c, L"子项");
    auto leaf = db.addStep(c, L"子步骤", child);
    auto other = db.addStep(a, L"另一步骤");
    auto pending = db.save({0, 14, L"截图", L"", L"pending.png"}, true);
    assert(!db.moveMany({a, c}, leaf, Drop::Inside));
    assert(!db.moveMany({a, pending}, b, Drop::Inside));
    assert(task(db, a).steps.size() == 1 && task(db, b).steps.empty());
    assert(db.moveMany({a, c}, d, Drop::After));
    auto list = db.list(now());
    assert(list[0].id == b && list[1].id == d && list[2].id == a && list[3].id == c);
    assert(db.moveMany({other, child, leaf}, b, Drop::Inside));
    auto group = task(db, b);
    assert(group.steps.size() == 3 && group.steps[0].id == other && group.steps[1].id == child &&
           group.steps[2].parent == child && group.steps[2].depth == 2);
    assert(task(db, a).steps.empty() && task(db, c).steps.empty());
    db.check(b, other, true);
    assert(db.moveMany({child, other}, d, Drop::Inside));
    group = task(db, d);
    assert(group.steps.size() == 3 && group.steps[0].id == child && group.steps.back().done);
    assert(db.moveMany({child, other}, a, Drop::Before));
    list = db.list(now());
    assert(list[2].id == child && list[3].id == a && list.back().id == other);
}
void checkGroupDeletion() {
    Store db(L":memory:");
    auto a = db.save({0, 10, L"聊天", L"A", L"a.png"}, false);
    auto b = db.save({0, 11, L"速记", L"B", L""}, false);
    auto c = db.save({0, 12, L"聊天", L"C", L"c.png"}, true);
    auto keep = db.addStep(a, L"保留");
    auto branch = db.addStep(a, L"分支");
    db.addStep(a, L"子项", branch);
    auto other = db.addStep(b, L"其他步骤");
    auto job = db.job();
    assert(job.task == c);
    try {
        db.eraseMany({other, c, branch}, 3); // Unexpected additional child, roll back all changes.
        assert(false);
    } catch (const std::runtime_error &) {
        assert(db.job().task == c && task(db, a).steps.size() == 3 && task(db, b).steps.size() == 1);
    }
    db.eraseMany({other, c, branch}, 4);
    db.resolve(job, {{L"过期结果", {}, {}}});
    assert(db.list(now()).size() == 2 && !db.job().task && task(db, b).steps.empty());
    assert(task(db, a).steps.size() == 1 && task(db, a).steps.front().id == keep);
    assert(db.sources(a).size() == 1 && db.sources(a).front().file == L"a.png");
    auto expired = db.expired(now());
    assert(expired.size() == 1 && expired[0].file == L"c.png");
}
void checkCompletionOrder() {
    Store db(L":memory:");
    auto a = db.save({0, 10, L"速记", L"A", L""}, false);
    auto b = db.save({0, 11, L"速记", L"B", L""}, false);
    auto phase = db.addStep(a, L"阶段");
    auto sibling = db.addStep(a, L"收尾");
    auto x = db.addStep(a, L"X", phase);
    auto y = db.addStep(a, L"Y", phase);
    auto z = db.addStep(a, L"Z", phase);
    auto order = [&] {
        Ids ids;
        auto tree = task(db, a);
        for (auto &s : tree.steps)
            ids.push_back(s.id);
        return ids;
    };
    db.check(a, y, true);
    db.check(a, x, true);
    assert(order() == Ids({phase, z, y, x, sibling}));
    db.moveStep(a, x, -1);
    assert(order() == Ids({phase, z, x, y, sibling}));
    db.check(a, z, true);
    assert(order() == Ids({sibling, phase, x, y, z}));
    db.check(a, z, false);
    assert(order() == Ids({phase, z, x, y, sibling}));
    db.check(a, x, false);
    db.check(a, y, false);
    assert(order() == Ids({phase, x, y, z, sibling}));
    db.complete(b, true);
    db.complete(a, true);
    assert(db.list(now()).front().id == a);
    db.complete(a, false);
    assert(db.list(now()).front().id == a && order() == Ids({phase, x, y, z, sibling}));
}
void checkArchiveOrder(const std::filesystem::path &path) {
    auto roots = [](Store &db) {
        Ids ids;
        for (const auto &t : db.list(now()))
            ids.push_back(t.id);
        return ids;
    };
    Id a, b, c, d, e, last;
    {
        Store db(path.wstring());
        auto add = [&](Text title) { return db.save({0, 10, L"速记", title, L""}, false); };
        a = add(L"A");
        b = add(L"B");
        c = add(L"C");
        d = add(L"D");
        e = add(L"E");
        assert(db.move(d, a, Drop::Before));
        last = db.addStep(a, L"最后一步");
        db.complete(b, true);
        db.complete(c, true);
        db.check(a, last, true);
        assert(roots(db) == Ids({d, e, a, c, b}));
    }
    auto setHistory = [&](const char *sql) {
        sqlite3 *raw = nullptr;
        assert(sqlite3_open16(path.c_str(), &raw) == SQLITE_OK);
        assert(sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(raw);
    };
    // Force a timestamp tie even if the test crossed a second boundary.
    setHistory("UPDATE task SET done=100 WHERE done<>0");
    {
        Store db(path.wstring());
        assert(roots(db) == Ids({d, e, a, c, b}));
        db.complete(a, false);
        assert(roots(db) == Ids({d, a, e, c, b}) && !task(db, a).steps.front().done);
        db.check(a, last, true);
        db.moveStep(c, 0, -1);
        assert(roots(db) == Ids({d, e, c, a, b}));
        db.moveStep(c, 0, 1);
        assert(roots(db) == Ids({d, e, a, c, b}));
        assert(db.moveMany({a, c}, b, Drop::After));
        assert(roots(db) == Ids({d, e, b, a, c}));
        db.complete(d, true);
        assert(roots(db) == Ids({e, d, b, a, c}));
    }
    {
        Store db(path.wstring());
        assert(roots(db) == Ids({e, d, b, a, c}));
        db.complete(d, false);
        assert(roots(db) == Ids({d, e, b, a, c}));
    }
    // Legacy rows have only a completion timestamp, independent of creation order.
    setHistory("UPDATE task SET donePos=0,done=CASE title WHEN 'B' THEN 25 WHEN 'C' THEN 15 "
               "ELSE 20 END WHERE done<>0");
    {
        Store db(path.wstring());
        assert(roots(db) == Ids({d, e, b, a, c}));
        db.complete(e, true);
        assert(roots(db) == Ids({d, e, b, a, c}) && task(db, e).done);
    }
    std::filesystem::remove(path);
}
void checkRelated() {
    Store db(L":memory:");
    auto capture = [&](Id at, Text app, Text json) {
        auto id = db.save({0, at, app, L"", num(at) + L".png"}, true);
        db.resolve(db.job(), parsePlans(json));
        return id;
    };
    Text first = LR"({"tasks":[{"title":"提交报价","event":"A订单-123","steps":[{"title":"报价","steps":["核对单价","计算总价"]}]}]})";
    Text follow = LR"({"tasks":[{"title":"更新报价","event":"A订单-123","steps":[{"title":"报价","steps":["核对单价","发出报价"]}]}]})";
    auto id = capture(100, L"聊天", first);
    db.check(id, task(db, id).steps[1].id, true);
    capture(200, L"聊天", follow);
    auto t = task(db, id);
    assert(db.list(200).size() == 1 && db.sources(id).size() == 2 && t.steps.size() == 4);
    assert(t.progress() == 1 && t.steps[2].title == L"发出报价" && t.steps[2].depth == 2 &&
           t.steps.back().title == L"核对单价" && t.steps.back().done);
    capture(210, L"邮件", first);
    capture(220, L"聊天", LR"({"tasks":[{"title":"提交报价","event":"B订单-456","steps":[]}]})");
    capture(90000, L"聊天", first);
    assert(db.list(90000).size() == 4);
    db.complete(id, true);
    capture(230, L"聊天", first);
    assert(db.list(230).size() == 5);
    Text plain = LR"({"tasks":[{"title":"小组周报核对归档","steps":["发给组员"]}]})";
    auto old = capture(300, L"编辑器", plain);
    capture(310, L"编辑器", plain);
    assert(db.sources(old).size() == 2 && task(db, old).steps.size() == 1);
    Text unrelated = LR"({"tasks":[{"title":"查收","steps":[]}]})";
    auto one = capture(320, L"编辑器", unrelated);
    auto two = capture(330, L"编辑器", unrelated);
    assert(task(db, one).id != task(db, two).id);
}
void checkReviewBatches() {
    Store db(L":memory:");
    auto capture = [&](Id at, Text note, const std::vector<Plan> &plans) {
        auto id = db.save({0, at, L"ChatGPT", note, num(at) + L".png"}, true);
        db.resolve(db.job(), plans);
        return id;
    };
    auto first = parsePlans(LR"({"tasks":[{"title":"测试新版 DoSoon.exe 的六项改动","event":"","steps":["长文本显示","AI 跨截图归纳"]}]})");
    auto next = parsePlans(LR"({"tasks":[{"title":"检查新版 DoSoon.exe 的三项改动功能","event":"新版 DoSoon.exe 三项改动","steps":[{"title":"检查完成提示音功能","steps":["确认单次提示音"]}]}]})");
    auto id = capture(100, L"测试这几项功能", first);
    auto original = task(db, id).steps.front().id;
    db.check(id, original, true);
    capture(100 + 7008, L"检查功能", next);
    auto merged = task(db, id);
    assert(db.list(now()).size() == 1 && merged.progress() == 1 && merged.leaves() == 3);
    assert(merged.steps.back().id == original && merged.steps.back().done);
    assert(db.sources(id).size() == 2 && db.sources(original).size() == 1);
    auto added = db.sources(merged.steps[2].id);
    assert(added.size() == 1 && added[0].note == L"检查功能");

    capture(7200, L"复测", {{L"验证 DoSoon 的 2 项功能", {{L"查看任务栏"}}, L"DoSoon 功能测试"}});
    assert(db.list(now()).size() == 1 && task(db, id).leaves() == 4);
    capture(7300, L"", {{L"检查新版 DoSoon.exe 的三项改动功能", {}, L"工单-12345"}});
    capture(7400, L"", {{L"检查新版 DoSoon.exe 的内存占用", {}, L""}});
    capture(7500, L"", {{L"发布新版 DoSoon.exe 的六项改动", {}, L""}});
    capture(7600, L"", {{L"检查新版 Other.exe 的三项改动功能", {}, L""}});
    capture(7700, L"", {{L"测试 Atlas v1.2 的六项改动", {}, L""}});
    capture(7800, L"", {{L"验证 Atlas v1.3 的三项改动", {}, L""}});
    assert(db.list(now()).size() == 7);
    capture(7810, L"", {{L"测试 Orbit v1 3项改动"}});
    capture(7820, L"", {{L"检查 Orbit v2 6项功能"}});
    assert(db.list(now()).size() == 9);

    // Two plausible targets are ambiguous, even if one was created first.
    capture(7900, L"", {{L"测试 ToolKit 的三项改动"}, {L"检查 ToolKit 的六项功能"}});
    capture(8000, L"", {{L"验收 ToolKit 的两项改动"}});
    assert(db.list(now()).size() == 12);
}
void checkThinking() {
    auto deep = preset(0);
    assert(thinkingFields(deep) == R"("thinking":{"type":"disabled"},)");
    deep.effort = L"low";
    assert(thinkingFields(deep) == R"("thinking":{"type":"enabled"},"reasoning_effort":"low",)");
    deep.effort = L"default";
    assert(thinkingFields(deep).empty());
    auto glm = preset(2);
    glm.effort = L"on";
    assert(thinkingFields(glm) == R"("thinking":{"type":"enabled"},)");
    auto kimi = preset(3);
    kimi.effort = L"none";
    assert(thinkingFields(kimi).empty());
    kimi.effort = L"max";
    assert(thinkingFields(kimi) == R"("reasoning_effort":"max",)");
    assert(ollamaLevels(LR"({"thinking":{"values":[false]}})").size() == 1);
    auto named = ollamaLevels(LR"({"thinking":{"values":["low","medium","high"]}})");
    assert(named.size() == 4 && named[2] == L"medium");
    auto toggles = ollamaLevels(LR"({"thinking":{"values":[false,true]}})");
    assert(toggles.size() == 3 && toggles.back() == L"on");
}
int main(int argc, char **argv) {
    winrt::init_apartment();
    checkThinking();
    if (argc == 2) {
        // A synthetic image and a disposable loopback endpoint supplied by mock_api.py.
        Provider local = preset(4);
        local.url = L"http://127.0.0.1:" + num(std::stoi(argv[1])) + L"/v1/chat/completions";
        local.model = L"demo";
        local.effort = L"medium";
        local.prompt = L"标题用\"动词\"开头。\r\n保留路径 C:\\demo";
        assert(probe(local, L"demo-key").find(L"成功") != Text::npos);
        assert(probe(local, L"wrong").find(L"认证失败") != Text::npos);
        Job job;
        job.note = L"复核 \"报价\" 与路径 C:\\demo";
        job.app = L"never-send-this-app";
        job.file = L"sample.png";
        std::atomic<unsigned> gen{1};
        auto result = request(job, local, gen, 1);
        assert(result.success && result.plans.size() == 1 && result.plans[0].title == L"复核报价");
        local.prompt.clear();
        local.effort = L"default";
        assert(request(job, local, gen, 1).success);
        std::cout << "PASS: loopback image test, bad key, custom/default prompts, annotation and response"
                  << std::endl;
        return 0;
    }
    auto path =
        std::filesystem::temp_directory_path() / (L"DoSoon-test-" + num(GetCurrentProcessId()) + L".db");
    assert(!std::filesystem::exists(path));
    checkTree(path);
    checkCompletionOrder();
    checkArchiveOrder(path);
    checkGroupMove();
    checkGroupDeletion();
    checkRelated();
    checkReviewBatches();
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    auto wav = std::filesystem::path(exe).parent_path().parent_path() / L"assets" / L"reminder.wav";
    auto custom = importTone(wav.wstring());
    assert(custom->name == L"reminder.wav" && custom->sourceBytes == Id(std::filesystem::file_size(wav)));
    assert(toneDuration(custom) == 925 && toneDetails(custom).find(L"86.76 KiB") != Text::npos);
    checkToneLimits(custom, path);
    auto broken = std::make_shared<Tone>(*custom);
    broken->wav.pop_back();
    assert(!toneDuration(broken));
    {
        Store db(path.wstring());
        assert(!db.loadTone());
        db.saveTone(custom);
    }
    {
        Store db(path.wstring());
        auto saved = db.loadTone();
        assert(saved && saved->name == custom->name && saved->wav == custom->wav &&
               saved->sourceBytes == custom->sourceBytes);
        db.saveTone(nullptr);
        assert(!db.loadTone());
    }
    auto plans = parsePlans(
        LR"({"tasks":[{"title":"交付修改后的模型","steps":["确认仿真参数","发送修改后的模型"]},{"title":"预约会议室","steps":[]}]})");
    assert(plans.size() == 2 && plans[0].steps.size() == 2);
    bool invalid = false;
    try {
        parsePlans(LR"({"tasks":[{"title":1}]})");
    } catch (...) {
        invalid = true;
    }
    assert(invalid && excluded(L"WeChat", L"mail; wechat.exe,office") && !excluded(L"chat", L"wechat"));
    Id due = now() + 300, id, other;
    Source shot{0, now(), L"聊天", L"", L"crop.png"};
    {
        Store db(path.wstring());
        id = db.save(shot, true);
        auto j = db.job();
        db.defer({id}, due);
        db.resolve(j, plans);
        db.resolve(j, plans);
        auto list = db.list(now());
        assert(list.size() == 2);
        other = list[1].id;
        assert(list[0].due == due && list[1].due == due && list[1].later && list[1].steps.empty());
        assert(db.sources(id)[0].id == db.sources(other)[0].id);
        db.check(id, list[0].steps[1].id, true);
        db.complete(id, true);
        assert(task(db, id).progress() == 2 && db.expired(now()).empty());
    }
    {
        Store db(path.wstring());
        assert(task(db, other).due == due);
        db.complete(id, false);
        auto t = task(db, id);
        assert(t.progress() == 1 && !t.done && t.next() == L"确认仿真参数");
        db.check(id, t.steps[0].id, true);
        assert(task(db, id).done);
        db.check(id, t.steps[1].id, false);
        assert(!task(db, id).done);
        db.moveStep(id, t.steps[1].id, -1);
        assert(task(db, id).steps[0].id == t.steps[1].id);
        db.split(id, t.steps[1].id);
        assert(!task(db, id).done && db.list(now()).size() == 3);
        auto note = db.save({0, now(), L"速记", L"取快递", L""}, true);
        assert(!db.job().task);
        db.merge({id, note, other});
        assert(db.sources(id).size() == 2 && task(db, id).progress() == 1);
        for (auto &a : db.list(now()))
            db.complete(a.id, true);
        assert(db.expired(now() - 604800).empty() && db.expired(now()).size() == 1);
        auto a = db.save(shot, true);
        auto job = db.job();
        db.rename(a, L"人工修改");
        db.resolve(job, plans);
        assert(task(db, a).title == L"人工修改");
        a = db.save(shot, true);
        job = db.job();
        db.eraseMany({a}, 1);
        db.resolve(job, plans);
        assert(db.list(now()).size() == 3);
        a = db.save(shot, true);
        job = db.job();
        db.fail(job, true);
        assert(db.job().after > now());
        db.fail(db.job(), false);
        assert(!db.job().task && task(db, a).failed);
        db.retry(a);
        db.resolve(db.job(), parsePlans(LR"({"tasks":[]})"));
        assert(task(db, a).unclear);
        a = db.save(shot, true);
        job = db.job();
        db.cancelJobs();
        db.resolve(job, plans);
        assert(!task(db, a).pending);
        try {
            db.transaction([&] {
                db.set(L"test", L"bad");
                throw 1;
            });
        } catch (int) {
        }
        assert(db.get(L"test").empty());
    }
    std::filesystem::remove(path);
    {
        Store db(L":memory:");
        Ids ids;
        for (int i = 0; i < 4; i++)
            ids.push_back(db.save({0, 100, L"速记", num(i), L""}, false));
        auto list = db.list(400);
        assert(schedule(list, 400, 0, 0).ids.empty() && schedule(list, 520, 0, 0).ids.size() == 3);
        auto card = schedule(list, 400, 3, 0);
        assert(card.ids.size() == 3);
        db.shown(card.ids);
        db.defer(card.ids, 700);
        assert(schedule(db.list(401), 401, 5, 430).ids.empty());
        assert(schedule(db.list(430), 430, 5, 430).ids == Ids{ids.back()});
        db.transaction([&] {
            for (auto i : ids)
                db.seen(i);
        });
        assert(schedule(db.list(700), 700, 0, 0).ids == card.ids);
        db.shown(card.ids);
        assert(schedule(db.list(800), 800, 5, 0).ids.empty());
    }
    {
        Store db(L":memory:");
        auto photo = db.save({0, 100, L"浏览器", L"核对屏幕上的数据", L"shot.png"}, true);
        auto j = db.job();
        assert(j.note == L"核对屏幕上的数据" && task(db, photo).title == j.note &&
               task(db, photo).app == L"浏览器");
        db.resolve(j, {});
        assert(task(db, photo).title == j.note && db.sources(photo)[0].note == j.note);
        auto a = db.save({0, 100, L"浏览器", L"稍后处理", L""}, false);
        db.defer({a}, 840);
        db.restartAfterHover(250);
        db.syncReminders(true, 310);
        assert(task(db, photo).due == 550 && task(db, a).due == 840);
        assert(schedule(db.list(549), 549, 0, 0, true).ids.empty());
        assert(schedule(db.list(550), 550, 0, 0, true).ids == Ids{photo});
        db.shown({photo}, 850);
        assert(schedule(db.list(839), 839, 0, 0, true).ids.empty());
        assert(schedule(db.list(840), 840, 0, 0, true).ids == Ids{a});
        db.complete(a, true);
        assert(schedule(db.list(850), 850, 0, 0, true).ids == Ids{photo});
        db.syncReminders(false, 850);
        assert(schedule(db.list(851), 851, 5, 0).ids.empty());
        db.syncReminders(true, 860);
        assert(task(db, photo).due == 1160 && !task(db, a).due);
        db.complete(photo, true);
        assert(schedule(db.list(1200), 1200, 0, 0, true).ids.empty());
        for (int i = 0; i < 4; i++)
            assert(validate(preset(i)).empty());
        auto p = preset(4);
        p.model = L"vision";
        p.url = L"http://example.org/v1/chat/completions";
        assert(!validate(p).empty());
        p.url = L"http://localhost:11434/v1/chat/completions";
        assert(validate(p).empty() && p.target() != preset(1).target());
        p.url = L"https://user@example.org/v1/chat/completions";
        assert(!validate(p).empty());
    }
    std::cout << "PASS: migration, archive order, nested moves, screenshot grouping, undo, restart, "
                 "reminders, audio and cloud\n";
}
