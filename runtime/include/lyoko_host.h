#pragma once

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

// The few things of this port that every system does its own way.
namespace LyokoHost {

enum class Tongue { English, Spanish, French, Italian };

// The language the system is shown in, English if the disc does not have it.
Tongue SystemTongue();

std::filesystem::path ProgramPath();

// Starts this program again with the same arguments. The new one calls WaitForPrevious() before it touches the saves.
bool Relaunch();
void WaitForPrevious();

// Runs a program without a window, at low priority, until it ends or cancel is set. Returns what went wrong, or nothing.
std::string RunHidden(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::atomic<bool>& cancel);

} // namespace LyokoHost
