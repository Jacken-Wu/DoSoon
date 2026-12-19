#pragma once
#include <string>
#include <memory>
#include <vector>
#include <ctime>
#include <functional>
#include <stdexcept>
#include <algorithm>

using Text = std::wstring;
using Id = long long;
using Ids = std::vector<Id>;
inline Id now() {
    return std::time(nullptr);
}
inline Text num(Id n) {
    return std::to_wstring(n);
}
struct Step {
    Id id, done;
    Text title;
    Id parent = 0;
    int depth = 1;
    bool branch = false;
};
struct Source {
    Id id, created;
    Text app, note, file;
};
struct Task {
    Id id, created, done, due, seen;
    bool later, pending, failed, unclear;
    Text title, app;
    std::vector<Step> steps;
    bool image;
    int progress() const;
    int leaves() const;
    Text next() const;
};
struct Plan {
    Text title;
    std::vector<Plan> steps;
    Text event;
};
enum class Drop { Before, After, Inside };
struct Job {
    Id task = 0, rev = 0, tries = 0, after = 0;
    Text file, app, note;
};
struct Batch {
    Ids ids;
    Id wake = 0;
};
Batch schedule(const std::vector<Task> &tasks, Id at, Id idle, Id earliest, bool repeat = false);
struct Tone {
    Text name;
    Id sourceBytes = 0;
    std::vector<unsigned char> wav;
};
using TonePtr = std::shared_ptr<const Tone>;
inline constexpr Id maxToneFileBytes = 512 * 1024;
inline constexpr unsigned maxToneSeconds = 3;
inline constexpr unsigned maxToneRate = 384000;
// A compressed source may expand to 16-bit stereo PCM plus the WAV header.
inline constexpr size_t maxWaveBytes = 44 + maxToneSeconds * maxToneRate * 4;
struct sqlite3;
class Store {
    sqlite3 *db = nullptr;
    void invalidate(Id task);
    void syncBranch(Id parent, Id batch = 0);
    Id append(Id parent, const Text &title, Id origin = 0);
    void addPlans(Id parent, const std::vector<Plan> &plans, Id origin);
    Id related(const Job &job, const Plan &plan);
    Id copyTask(Id from, const Text &title, Id done);

  public:
    explicit Store(const Text &path);
    Store(const Store &) = delete;
    ~Store();
    void transaction(const std::function<void()> &fn);
    Text get(const Text &key, Text fallback = L"");
    void set(const Text &key, const Text &value);
    TonePtr loadTone();
    void saveTone(const TonePtr &tone);
    Id save(const Source &source, bool upload);
    std::vector<Task> list(Id at);
    std::vector<Source> sources(Id task);
    void seen(Id task);
    void shown(const Ids &ids, Id next = 0);
    void restartAfterHover(Id at);
    void syncReminders(bool repeat, Id at);
    void defer(const Ids &ids, Id due);
    void complete(Id task, bool done);
    void check(Id task, Id step, bool done);
    void rename(Id task, const Text &title, Id step = 0);
    Id addStep(Id task, const Text &title, Id parent = 0);
    bool move(Id from, Id target, Drop where);
    bool moveMany(const Ids &ordered, Id target, Drop where);
    void eraseMany(const Ids &roots, size_t expected);
    void moveStep(Id task, Id step, int delta);
    void split(Id task, Id step);
    void merge(const Ids &tasks);
    std::vector<Source> expired(Id cutoff);
    void forget(Id source);
    Job job();
    void cancelJobs();
    void retry(Id task);
    void resolve(const Job &job, const std::vector<Plan> &plans);
    void fail(const Job &job, bool temporary);
};
