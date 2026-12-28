/**
 * File: behaviorWallyComeToHand.h
 *
 * Description: WallyOS. "Hey Wally, come to my hand." He turns to where the voice came from (or a face he saw a
 *              moment ago) with an excited "coming!", finds the person's face, drives towards them and slows down
 *              when his front distance sensor feels something close. He stops gently 3-6 cm from the hand (he
 *              can't see hands, he feels them, like Anki's ReactToHand) and then, picked at random:
 *              - nuzzle:     rubs his face against the hand, turning a little left and right, happy squint
 *              - hand hold:  lowers his lift onto the fingers and wiggles happily
 *              - pick me up: looks up, bounces his arms "pick me up!", waits ~10 s with big hopeful eyes;
 *                            picked up -> a happy snuggle (WallyPickedUp), else a small disappointed shrug
 *              - shy:        bashful, backs off a tiny bit, peeks, comes back and nuzzles
 *              He never pushes against the hand, never climbs and never does a wheelie.
 *              No face and no hand within ~20 s: a confused look and he gives up. Cliffs and being picked up end
 *              it at once (the normal reactions take over).
 *              pickMeOnly: the same "pick me up!" on his own now and then, when he sees someone he knows close
 *              by while off the charger (30-60 min apart, never in the first 10 min after boot).
 **/

#ifndef __Engine_Behaviors_BehaviorWallyComeToHand_H__
#define __Engine_Behaviors_BehaviorWallyComeToHand_H__

#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"
#include "engine/smartFaceId.h"

#include <string>
#include <vector>

namespace Anki {
namespace Vector {

class BehaviorWallyComeToHand : public ICozmoBehavior
{
protected:
  friend class BehaviorFactory;
  explicit BehaviorWallyComeToHand(const Json::Value& config);

public:
  virtual ~BehaviorWallyComeToHand() override {}
  virtual bool WantsToBeActivatedBehavior() const override;

  // he was asking to be picked up just now: the pick-up reaction should be a happy one.
  // Take...() also clears it (one happy reaction per ask).
  static bool AskedToBePickedUp();
  static bool TakeAskedToBePickedUp();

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
  virtual void BehaviorUpdate() override;

private:
  enum class State : uint8_t {
    Idle,
    GetIn,      // turn to the voice, "coming!"
    FindFace,   // look up, small search turns
    FaceTurn,   // turn to the face
    Approach,   // drive towards the person
    Creep,      // something close in front: slow, stop at the hand
    WaitHand,   // got there, no hand yet: hopeful look, waits for a hand
    Ending,     // nuzzle / hand hold / shy
    PickMeAsk,  // "pick me up!"
    PickMeWait,
    Shrug,      // nobody picked him up
    GiveUp,     // no face / no hand
  };
  enum Ending : int { Nuzzle = 0, HandHold, PickMe, Shy, NumEndings };

  struct InstanceConfig {
    bool  pickMeOnly = false;
    float cooldownMin_s = 1800.0f;
    float cooldownMax_s = 3600.0f;
    float firstAfterBoot_s = 600.0f;
    float maxFaceDist_mm = 700.0f;
  };

  struct DynamicVariables {
    State state = State::Idle;
    float activatedAt_s = 0.0f;
    float stateStart_s = 0.0f;
    bool  haveFace = false;
    SmartFaceID face;
    float faceDist_mm = -1.0f;
    int   searchStep = 0;
    int   creeps = 0;
    float proxLostSince_s = -1.0f;
    float lastWaitAnim_s = 0.0f;
    bool  blind = false;          // no face: going by the voice direction only
    bool  pleaded = false;        // the second, more pleading ask done
  };

  InstanceConfig   _iConfig;
  DynamicVariables _dVars;

  void SetState(State s, const char* name);
  bool ProxClose(float within_mm, float& dist_mm) const;
  void KeepOthersAway();

  void TransitionToGetIn();
  void TransitionToFindFace();
  void TransitionToFaceTurn();
  void TransitionToApproach();
  void TransitionToCreep(float dist_mm);
  void TransitionToWaitHand();
  void TransitionToArrived();
  void TransitionToPickMeAsk();
  void TransitionToPickMeWait();
  void TransitionToShrug();
  void TransitionToGiveUp(const char* why);
  void PlayThenEnd(const std::vector<std::string>& anims);
  // an animation with a short spoken line at the same time (his normal voice, so it follows the speech volume)
  IActionRunner* WithLine(const std::string& anim, const std::vector<std::string>& lines);
  void PlayThenEnd(const std::string& anim, const std::vector<std::string>& lines);
  void TransitionToPlead();

  // safety net: never stay active with nothing running for long, or past a hard limit (an active reaction with
  // nothing to do would block voice commands and everything below it)
  float _guardIdleSince_s = -1.f;
  float _guardStart_s = 0.f;
};

} // namespace Vector
} // namespace Anki

#endif
