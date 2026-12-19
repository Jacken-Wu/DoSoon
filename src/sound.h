#pragma once
#include "store.h"

enum class ToneLimit { FileSize, Duration };
Text toneLimits();
TonePtr importTone(const Text &path);
unsigned toneDuration(const TonePtr &tone);
Text toneDetails(const TonePtr &tone);
bool playReminder(const TonePtr &tone);
void playCompletion();
void stopReminder();
