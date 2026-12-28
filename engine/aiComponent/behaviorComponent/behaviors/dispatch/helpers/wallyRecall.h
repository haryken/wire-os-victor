/**
 * File: wallyRecall.h
 *
 * Description: WallyOS. Keeps the anti-repeat state (dispatcher cooldowns, AnimSequence ownCooldown_s, the
 *              avoidRecent history) across engine restarts and reboots: wall-clock expiry times in
 *              persistent/wally/cooldowns.json, written at most once a minute (only when something changed)
 *              and on a clean shutdown, read at engine start. Until the clock is set (network time) nothing is
 *              applied or stored and the in-memory defaults are used. Entries in the past or more than 24 h
 *              ahead are ignored (bad clock); a broken file is ignored and starts fresh.
 **/

#ifndef __Engine_Behaviors_WallyRecall_H__
#define __Engine_Behaviors_WallyRecall_H__

#include <string>
#include <vector>

namespace Anki {
namespace Vector {
namespace WallyRecall {

// seconds left on a stored cooldown (0 if none or no longer valid), or -1 while the clock isn't set yet
float Remaining_s(const std::string& key);

// remember a cooldown that ends in remaining_s (short ones are not stored; 0 forgets it)
void SetRemaining(const std::string& key, float remaining_s);

// the recent picks of a dispatcher (behavior names, oldest first); false while the clock isn't set yet
bool GetRecent(const std::string& key, std::vector<std::string>& names);
void SetRecent(const std::string& key, const std::vector<std::string>& names);

// write if something changed and the last write is at least a minute ago (called about once a second)
void Tick();

// write now if something changed (clean shutdown)
void Flush();

}
}
}

#endif
