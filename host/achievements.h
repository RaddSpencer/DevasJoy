// Achievements through RecompLauncher (achievements.cpp)
#pragma once
#include <cstdint>
#include <string>
#include <vector>
// The game's table, as the console listed it: strings in UTF-8, in the game's language
struct AchievementEntry { uint32_t id, image, gamerscore, flags; std::string title, unlocked, locked; };
const std::vector<AchievementEntry>& ach_list();
uint64_t ach_unlocked_at(uint32_t id);   // FILETIME, 0 while it is locked (any thread)
void ach_init();                 // main thread, once the executable is in guest memory
void ach_frame();                // renderer's swap, once per frame
void ach_written(uint32_t id);   // the game unlocked an achievement (any thread)
void ach_save_loaded();          // the game opened its save to read it (any thread)
void ach_shutdown();             // same thread as ach_frame
