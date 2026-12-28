/**
 * File: behaviorWallyReaction.h
 *
 * Description: WallyOS 1.3.5. Small reactions to something that happens to him, one class, picked by "trigger":
 *                "tickle"    quick taps on his back (3 short touches within 2 s): giggles and wriggles, then
 *                            "Hehe, that tickles!"
 *                "peekaboo"  a face he was looking at disappears (1.2-8 s, he kept still) and comes back: surprised
 *                            "Peekaboo!", then happy
 *                "hot"       a thermal zone with a *-step trip point (/sys/class/thermal, read at runtime) is within
 *                            5 C of that trip point: droopy eyes, sweat, "Phew, I'm getting hot!", fans himself with
 *                            his lift and rests until he is 3 C cooler (max restMax_s). Re-arms 3 C below the warning
 *                            point. Separate from the stock high temperature warning (much hotter).
 *              Keys: "trigger", "animNames" (each "anim_a|anim_b" = one random pick, played in order),
 *                    "speakAnimName" (plays while he says one of "texts"), "restAnimName", "endAnimName",
 *                    "cooldown_s" (kept across restarts, wallyRecall), "grumpyChance" (when grumpy >= 0.4 only
 *                    this share of the triggers count). Night / dark: wantsToBeActivatedCondition in the JSON.
 *                    On the charger his wheels never move.
 **/

#ifndef __Engine_Behaviors_BehaviorWallyReaction_H__
#define __Engine_Behaviors_BehaviorWallyReaction_H__

#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"

#include <deque>
#include <string>
#include <vector>

namespace Anki {
namespace Vector {

class BehaviorWallyReaction : public ICozmoBehavior
{
protected:
  friend class BehaviorFactory;
  explicit BehaviorWallyReaction(const Json::Value& config);

public:
  virtual ~BehaviorWallyReaction() override {}
  virtual bool WantsToBeActivatedBehavior() const override;

protected:
  virtual void GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const override {
    modifiers.wantsToBeActivatedWhenOnCharger = true;
    modifiers.wantsToBeActivatedWhenOffTreads = false;
    modifiers.behaviorAlwaysDelegates = false;
  }
  virtual void GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const override;
  virtual void OnBehaviorActivated() override;
  virtual void BehaviorUpdate() override;
  virtual void AlwaysHandleInScope(const RobotToEngineEvent& event) override;

private:
  enum class Trigger { Tickle, Peekaboo, Hot };

  struct Zone { std::string path; std::string type; int trip_mC; };

  void Fired(float now, const char* what);
  void PlayNext();
  void Speak();
  void Rest();
  void Finish();
  u8   BodyLock() const;
  void UpdateTickle(float now);
  void UpdatePeekaboo(float now);
  void UpdateHot(float now);
  void FindZones();
  // highest (temp - trip) over the zones in m°C, or a very low value when unknown
  int  HottestMargin_mC(std::string* which = nullptr) const;

  struct InstanceConfig {
    Trigger trigger = Trigger::Tickle;
    std::vector<std::string> animNames;
    std::string speakAnimName;
    std::vector<std::string> texts;
    std::string restAnimName;
    std::string endAnimName;
    float cooldown_s   = 600.f;
    float grumpyChance = 0.3f;
    float restMax_s    = 60.f;
  };
  InstanceConfig _iConfig;

  // in scope
  float _firedAt_s = -1.f;
  float _firedLogAt_s = -1.f;   // last "Fired" log line (the hot one is rate-limited)
  float _cooldownUntil_s = -1.f;
  mutable bool _recalled = false;
  mutable float _recalledUntil_s = -1.f;
  // tickle
  bool  _pressed = false;
  float _pressStart_s = 0.f;
  std::deque<float> _taps;
  // peekaboo
  float _faceSince_s = -1.f;     // seen (gaps under 0.8 s allowed) since
  float _faceLast_s  = -1.f;
  float _hiddenSince_s = -1.f;   // he was watching a face and it went away
  float _lastMoved_s = -1000.f;
  float _lastPoll_s  = -1000.f;
  // hot
  std::vector<Zone> _zones;
  bool  _zonesRead = false;
  bool  _armed = true;

  // active
  size_t _step = 0;
  float  _activatedAt_s = 0.f;
  float  _restUntil_s = 0.f;
  bool   _resting = false;
  bool   _onCharger = false;
};

} // namespace Vector
} // namespace Anki

#endif
