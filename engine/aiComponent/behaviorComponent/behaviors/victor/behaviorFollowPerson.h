/**
 * File: behaviorFollowPerson.h
 *
 * Description: Desk follow for WireOS.
 *
 * The web switch writes follow_person into xiaozhi.json. This behavior rereads that
 * file about every 0.5 s, so turning the switch on or off does not need a restart.
 * Default is off. When off, exploration and the normal "go explore" path stay as they were.
 *
 * While on and the robot can move:
 * - A fresh face is tracked with head and body so the face stays near the center.
 * - If the face is lost but a body is still seen, the robot turns toward that body.
 *   It does not drive closer from a body blob, because the person detector has no
 *   reliable distance.
 * - If the face is farther than about 380 mm and already near the center, the robot
 *   drives closer in short steps and stops near 300 mm.
 * - A cliff stops the approach and backs the robot onto the desk. A rear cliff drives
 *   forward instead. An object in front of the chest, including a still object, makes
 *   the robot back up until the front is clear.
 * - After the face has stayed close and centered for about 4 s, the robot can ask for
 *   a fist bump, then waits 1200 s before asking again. Body-only sightings do not
 *   request a fist bump.
 *
 * Follow yields while a voice turn, music, a show, or another user intent is running,
 * and while the robot is asleep, picked up, off its treads, or on the charger.
 *
 * vic-engine also writes /tmp/wireos-follow-view.json so the :8080 follow page can
 * draw face and body boxes and show what the robot is doing.
 *
 **/

#ifndef __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorFollowPerson__
#define __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorFollowPerson__

#include "clad/types/salientPointTypes.h"
#include "coretech/vision/engine/faceIdTypes.h"
#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"
#include "engine/smartFaceId.h"

namespace Anki {
namespace Vector {

class BehaviorFollowPerson : public ICozmoBehavior
{
public:
  virtual ~BehaviorFollowPerson() = default;

protected:
  friend class BehaviorFactory;
  explicit BehaviorFollowPerson(const Json::Value& config);

  virtual void InitBehavior() override;
  virtual void GetAllDelegates(std::set<IBehavior*>& delegates) const override;
  virtual void GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const override;
  virtual void GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const override {}

  virtual bool WantsToBeActivatedBehavior() const override;
  virtual void OnBehaviorActivated() override;
  virtual void OnBehaviorDeactivated() override;
  virtual void BehaviorUpdate() override;

private:
  enum class ActionKind {
    None,
    TrackFace,
    TurnToBody,
    Drive,
    Reverse,
    FistBump,
  };

  enum class ReverseKind {
    None,
    FrontCliff,
    BackCliff,
    Chest,
  };

  void RefreshFollowEnabled() const;
  bool FollowEnabled() const;
  bool ShouldYield() const;
  bool RobotCanFollow() const;
  bool HasRecentFace() const;
  bool HasRecentPerson() const;
  bool GetRecentPerson(Vision::SalientPoint& person) const;
  SmartFaceID GetRecentFace() const;
  bool FaceDistanceAndPan(const SmartFaceID& face, float& distance_mm, float& pan_rad) const;
  bool ChestBlocked(u16 maxDistance_mm) const;
  bool FrontClearToApproach() const;
  void SyncPersonVision();
  void UpdateFollow();
  void PublishFollowView();
  const char* CurrentViewAction() const;
  void StartSafetyReverse();
  void StartFaceTrack(const SmartFaceID& face);
  void StartBodyTurn(const Vision::SalientPoint& person);
  void StartApproach(float distance_mm);
  bool MaybeStartFistBump(const SmartFaceID& face, float distance_mm, float pan_rad);
  float ApproachSpeed_mmps(float distance_mm) const;
  float Now_s() const;

  ICozmoBehaviorPtr _fistBumpBehavior;

  mutable bool _followEnabled = false;
  mutable bool _personVisionOn = false;
  mutable bool _faceVisionOn = false;
  mutable float _lastConfigRead_s = -1.f;
  mutable float _lastViewWrite_s = -1.f;
  mutable bool _followViewOffWritten = false;
  bool _loggedFollowTick = false;
  float _lastFistBumpAttempt_s = -1.f;

  struct DynamicVariables {
    ActionKind action = ActionKind::None;
    ReverseKind reverse = ReverseKind::None;
    SmartFaceID face;
    float lastTargetSeen_s = 0.f;
    float holdForwardUntil_s = 0.f;
    float closeFaceSince_s = 0.f;
    bool clearingChest = false;
    u32 lastBodyTimestamp = 0;
  };
  DynamicVariables _dVars;
};

} // namespace Vector
} // namespace Anki

#endif
