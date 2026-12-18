#pragma once
#include "store.h"
#include <atomic>

struct Provider {
    int index = 0;
    Text name = L"DeepSeek", url = L"https://api.deepseek.com/chat/completions",
         model = L"deepseek-flash";
    bool needsKey() const { return index != 1 && index != 4; }
    Text target() const;
};
Provider preset(int index);
Text validate(const Provider &p);
bool hasKey(const Provider &p);
bool saveKey(const Provider &p, Text &key);
Text probe(const Provider &p, Text key);
bool excluded(Text app, Text exclusions);
std::vector<Plan> parsePlans(const Text &json);
struct Result {
    Job job;
    bool success = false, temporary = false;
    std::vector<Plan> plans;
};
Result request(const Job &job, const Provider &p, const std::atomic<unsigned> &generation,
               unsigned ticket);
