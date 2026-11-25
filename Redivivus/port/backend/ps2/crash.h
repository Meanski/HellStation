// PS2 backend: the crash report (crash.cpp) and the log calls it needs (main.cpp).
#pragma once

void hs_crash_install();  // from main(), once the log has a file
// Logs and shows `why`, writes the log out, and stops the game. Never returns.
[[noreturn]] void hs_crash_halt(const char* why);

void hs_log_flush();    // the ring's unwritten tail to the log file
bool hs_log_on_card();  // the log file is mc0:/HELLSTAT/hs.log
