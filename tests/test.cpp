#include "store.h"
#include "cloud.h"
#include "sound.h"
#include <cassert>
#include <iostream>
#include <windows.h>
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
int main(int argc, char **argv) {
    winrt::init_apartment();
    if (argc == 2) {
        // A synthetic image and a disposable loopback endpoint supplied by mock_api.py.
        Provider local = preset(4);
        local.url = L"http://127.0.0.1:" + num(std::stoi(argv[1])) + L"/v1/chat/completions";
        local.model = L"demo";
        assert(probe(local, L"demo-key").find(L"成功") != Text::npos);
        assert(probe(local, L"wrong").find(L"认证失败") != Text::npos);
        Job job;
        job.note = L"复核 \"报价\" 与路径 C:\\demo";
        job.app = L"never-send-this-app";
        job.file = L"sample.png";
        std::atomic<unsigned> gen{1};
        auto result = request(job, local, gen, 1);
        assert(result.success && result.plans.size() == 1 && result.plans[0].title == L"复核报价");
        std::cout << "PASS: loopback image test, bad key, screenshot annotation and response"
                  << std::endl;
        return 0;
    }
    auto path =
        std::filesystem::temp_directory_path() / (L"DoSoon-test-" + num(GetCurrentProcessId()) + L".db");
    assert(!std::filesystem::exists(path));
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
        db.erase(a);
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
    std::cout << "PASS: storage, grouping, undo, restart, reminders, custom audio, cloud parsing and stale results\n";
}
