/**
 * File: behaviorWallyChaseLaser.h
 *
 * Description: WallyOS. Chase the laser dot. Off the charger, while exploring or observing, Anki's laser point
 *              detector runs at a low rate on the floor in front of him. A possible dot makes him stop and darken
 *              the camera for a moment to confirm it (a real laser dot stays bright when everything else goes
 *              dark). A confirmed dot gets an excited "ooh!", then he chases it like a puppy, pounces when he
 *              catches up, giggles, looks around when it vanishes and gives up after a few seconds without it.
 *              Voice/app intent wally_laser starts it on purpose (he looks down and searches for the dot).
 *              Cliffs end it (cliff reaction takes over), the front distance sensor stops him before obstacles,
 *              and a dot that never moves (a lamp reflection, a red sticker) ends the game.
 **/

#ifndef __Engine_Behaviors_BehaviorWallyChaseLaser_H__
#define __Engine_Behaviors_BehaviorWallyChaseLaser_H__

#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"
#include "coretech/common/engine/robotTimeStamp.h"

#include <deque>
#include <string>
#include <vector>

namespace Anki {
namespace Vector {

class BehaviorWallyChaseLaser : public ICozmoBehavior
{
protected:
  friend class BehaviorFactory;
  explicit BehaviorWallyChaseLaser(const Json::Value& config);

public:
  virtual ~BehaviorWallyChaseLaser() override {}
  virtual bool WantsToBeActivatedBehavior() const override;

protected:
  virtual void GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const override {
    modifiers.wantsToBeActivatedWhenOnCharger = false;
    modifiers.wantsToBeActivatedWhenCarryingObject = false;
    modifiers.wantsToBeActivatedWhenOffTreads = false;
    modifiers.behaviorAlwaysDelegates = false;
  }
  virtual void GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const override;
  virtual void InitBehavior() override;
  virtual void OnBehaviorActivated() override;
  virtual void OnBehaviorDeactivated() override;
  virtual void OnBehaviorLeftActivatableScope() override;
  virtual void BehaviorUpdate() override;
  virtual void AlwaysHandleInScope(const EngineToGameEvent& event) override;

private:
  enum class State : uint8_t {
    Idle,
    LookDown,    // voice start: look at the floor
    Searching,   // voice start: wait for a dot, turn a little, wait again
    Confirming,  // camera darkened, waiting for the dot to show up again
    Spotted,     // excited getin
    Tracking,    // chasing (TrackGroundPointAction)
    Pouncing,
    Celebrating,
    Lost,        // look around, still watching
    Refound,
    BackOff,     // something in front: back up a little
    GetOut,
  };

  struct InstanceConfig {
    bool  startedByVoice = false;
    // auto start: this many sightings within the window
    int   triggerSightings = 2;
    float triggerWindow_s = 1.0f;
    // dark camera check
    float confirmTimeout_s = 1.2f;
    u32   exposureSettle_ms = 250;
    // chase
    float maxChase_s = 60.0f;
    float trackingTimeout_s = 1.5f;
    float lostTimeout_s = 5.0f;
    float pounceDist_mm = 60.0f;
    float pounceHold_s = 0.4f;
    float proxStop_mm = 70.0f;
    float staticDot_mm = 25.0f;
    float dotMovedMin_mm = 80.0f;
    float staticGiveUp_s = 15.0f;
    int   maxPouncesSameSpot = 3;
    int   maxBackOffs = 3;
    float celebrateChance = 0.5f;
    // voice start search
    int   searchLooks = 4;
    float searchLookTime_s = 3.0f;
    // cooldowns (auto start)
    float cooldownAfterGame_s = 20.0f;
    float cooldownFalseAlarm_s = 60.0f;
    float cooldownFalseAlarmMax_s = 600.0f;
    float cooldownStaticDot_s = 600.0f;
    // animations
    std::vector<std::string> animLookDown;
    std::vector<std::string> animSpotted;
    std::vector<std::string> animPounce;
    std::vector<std::string> animCelebrate;
    std::vector<std::string> animLostLook;
    std::vector<std::string> animRefound;
    std::vector<std::string> animBackOff;
    std::vector<std::string> animGiveUp;    // lost it / never found it
    std::vector<std::string> animSatisfied; // good game
  };

  struct DynamicVariables {
    State state = State::Idle;
    float activatedAt_s = 0.0f;
    float stateStart_s = 0.0f;
    bool  cameraDark = false;
    RobotTimeStamp_t darkSince = 0;
    // last confirmed (dark camera) observation
    RobotTimeStamp_t lastObsTime = 0;
    float lastObsEngine_s = -1.0f;
    float lastObsX_mm = 0.0f;
    float lastObsY_mm = 0.0f;
    int   pounces = 0;
    int   pouncesSameSpot = 0;
    bool  wasLost = false;            // got out while looking around for the dot
    float lastPounceWorldX = 0.0f;
    float lastPounceWorldY = 0.0f;
    int   backOffs = 0;
    int   searchLook = 0;
    bool  everConfirmed = false;
    bool  staticDot = false;
    // does the dot move around the room? (a laser does, a lamp reflection or an LED does not)
    bool  dotMoved = false;
    float firstConfirm_s = 0.0f;
    float firstWorldX = 0.0f;
    float firstWorldY = 0.0f;
  };

  InstanceConfig   _iConfig;
  DynamicVariables _dVars;

  // kept between activations
  std::deque<float> _sightings_s;      // engine times of possible dots seen while not running
  float _cooldownUntil_s = 0.0f;
  float _falseAlarmCooldown_s = 0.0f;
  int   _subscribedPeriod = 0;         // 0 = no Lasers subscription, else Low/High marker

  void SetState(State s, const char* name);
  void UpdateSubscription();
  bool CanChaseHere() const;
  void DarkenCamera();
  void RestoreCamera();

  void TransitionToLookDown();
  void TransitionToSearching();
  void TransitionToConfirming();
  void TransitionToSpotted();
  void TransitionToTracking();
  void TransitionToPounce();
  void TransitionToCelebrate();
  void TransitionToLost();
  void TransitionToRefound();
  void TransitionToBackOff();
  void TransitionToGetOut(bool goodGame);

  void PlayRandom(const std::vector<std::string>& anims, void(BehaviorWallyChaseLaser::*next)());
  bool SawDotSince(float engineTime_s) const;
  void ToWorld(float x_mm, float y_mm, float& wx, float& wy) const;

  // safety net: never stay active with nothing running for long, or past a hard limit (an active reaction with
  // nothing to do would block voice commands and everything below it)
  float _guardIdleSince_s = -1.f;
  float _guardStart_s = 0.f;
};

} // namespace Vector
} // namespace Anki

#endif
