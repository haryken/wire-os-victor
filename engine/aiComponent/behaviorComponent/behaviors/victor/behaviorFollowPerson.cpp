/**
 * File: behaviorFollowPerson.cpp
 *
 * Description: Desk follow. See behaviorFollowPerson.h for the behavior rules.
 *
 * Update order each tick:
 * 1. Reread follow_person from xiaozhi.json.
 * 2. Keep face and person vision subscribed while the switch is on, including while
 *    follow is only waiting, so the web view can still draw boxes.
 * 3. If follow is active, run safety first, then face, then body.
 * 4. Publish the follow view file used by wired.
 *
 * Distances and speeds below are the desk values chosen for this behavior. They are
 * slower than the robot's top wheel speed so a cliff stop still has room to reverse.
 *
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/victor/behaviorFollowPerson.h"

#include "anki/cozmo/shared/cozmoConfig.h"
#include "coretech/common/engine/math/pose.h"
#include "coretech/common/engine/utils/timer.h"
#include "coretech/vision/engine/trackedFace.h"
#include "engine/actions/basicActions.h"
#include "engine/actions/trackFaceAction.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/aiComponent/behaviorComponent/behaviorTimers.h"
#include "engine/aiComponent/behaviorComponent/sleepTracker.h"
#include "engine/aiComponent/behaviorComponent/userIntentComponent.h"
#include "engine/aiComponent/faceSelectionComponent.h"
#include "engine/aiComponent/salientPointsComponent.h"
#include "engine/components/sensors/cliffSensorComponent.h"
#include "engine/components/sensors/proxSensorComponent.h"
#include "engine/components/visionScheduleMediator/visionScheduleMediator.h"
#include "engine/faceWorld.h"
#include "json/json.h"
#include "util/fileUtils/fileUtils.h"

#include "clad/types/behaviorComponent/behaviorTimerTypes.h"

#include <cmath>
#include <list>

#define LOG_CHANNEL "Behaviors"

namespace Anki {
namespace Vector {

namespace {

// Shared with wired and vic-cloud. vic-engine only reads follow_person from this file.
const char* const kFollowConfigPath =
    "/data/data/com.anki.victor/persistent/xiaozhi/xiaozhi.json";
// wired serves this file on /api/mods/Xiaozhi/follow_view. A file older than 2 s is stale.
const char* const kFollowViewPath = "/tmp/wireos-follow-view.json";
const char* const kFistBumpBehaviorName = "FollowFistBump";

const RobotTimeStamp_t kFaceFresh_ms = 500;     // Face older than this is treated as lost.
const RobotTimeStamp_t kPersonFresh_ms = 900;   // Body detector is slower, so the window is longer.
const float kConfigRefresh_s = 0.5f;            // Switch changes apply on the next read, no restart.
const float kViewPublish_s = 0.12f;             // Web page polls about every 150 ms.
const float kLostTargetTimeout_s = 2.5f;        // No face and no body: leave follow and resume normal behavior.
const float kHoldForwardAfterReverse_s = 1.2f;  // Do not drive toward the person right after a safety reverse.
const float kApproachIfFartherThan_mm = 380.f;  // Start driving closer only beyond this face distance.
const float kStopApproachAt_mm = 300.f;         // Stop the approach step so the robot does not press into the person.
const float kApproachStep_mm = 80.f;            // One short forward step, then recheck face, cliff, and chest.
const float kApproachSpeedNear_mmps = 40.f;     // Just past the stop distance.
const float kApproachSpeedFar_mmps = 100.f;     // At or beyond kApproachFarDistance_mm. Desk speed, not top speed.
const float kApproachFarDistance_mm = 800.f;
const float kCenteredPan_rad = DEG_TO_RAD(12.f); // Drive closer only after the face is near the image center.
const float kFistBumpClose_mm = 450.f;
const float kFistBumpDwell_s = 4.f;             // Face must stay close and centered this long before asking.
const float kFistBumpCooldown_s = 1200.f;       // Same cooldown as the stock fist-bump behavior.
const u16 kChestReverse_mm = 120;              // Still object in front of the chest. Stock sudden-obstacle reaction needs motion and about 100 mm.
const u16 kChestClear_mm = 180;                // After a chest reverse, keep backing until the front is this clear.
const float kChestReverseDist_mm = 40.f;
const float kCliffReverseDist_mm = 60.f;       // Same reverse distance as the stock desk-edge reaction.
const float kReverseSpeed_mmps = 80.f;

bool FileExists(const char* path)
{
  return Util::FileUtils::FileExists(path);
}

} // namespace

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorFollowPerson::BehaviorFollowPerson(const Json::Value& config)
 : ICozmoBehavior(config)
{
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::InitBehavior()
{
  _fistBumpBehavior = FindAnonymousBehaviorByName(kFistBumpBehaviorName);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::GetAllDelegates(std::set<IBehavior*>& delegates) const
{
  if (_fistBumpBehavior != nullptr) {
    delegates.insert(_fistBumpBehavior.get());
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const
{
  // Follow is a desk behavior. It must not start while carrying, lifted, or charging.
  modifiers.wantsToBeActivatedWhenCarryingObject = false;
  modifiers.wantsToBeActivatedWhenOffTreads = false;
  modifiers.wantsToBeActivatedWhenOnCharger = false;
  modifiers.behaviorAlwaysDelegates = false;

  // Low face checks are enough to decide whether follow may start.
  // While active, faces run fast and the body detector runs at medium rate.
  modifiers.visionModesForActivatableScope->insert({ VisionMode::Faces, EVisionUpdateFrequency::Low });
  modifiers.visionModesForActiveScope->insert({ VisionMode::Faces, EVisionUpdateFrequency::High });
  modifiers.visionModesForActiveScope->insert({ VisionMode::People, EVisionUpdateFrequency::Med });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
float BehaviorFollowPerson::Now_s() const
{
  return BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::RefreshFollowEnabled() const
{
  // Missing file, bad JSON, or missing follow_person all mean off.
  const float now = Now_s();
  if ((_lastConfigRead_s >= 0.f) && ((now - _lastConfigRead_s) < kConfigRefresh_s)) {
    return;
  }
  _lastConfigRead_s = now;

  const std::string contents = Util::FileUtils::ReadFile(kFollowConfigPath);
  if (contents.empty()) {
    _followEnabled = false;
    return;
  }

  Json::Value root;
  Json::Reader reader;
  if (!reader.parse(contents, root, false)) {
    _followEnabled = false;
    return;
  }
  _followEnabled = root.get("follow_person", false).asBool();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::FollowEnabled() const
{
  return _followEnabled;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::ShouldYield() const
{
  // These flag files mean Xiaozhi is listening, talking, playing, or running a show.
  // Follow must not turn the head or drive during those turns. A pending or active
  // user intent is the same: the spoken command wins.
  static const char* const kBusyPaths[] = {
    "/run/vic-cloud/xiaozhi-busy",
    "/run/xiaozhi-busy",
    "/run/vic-cloud/xiaozhi-stream",
    "/run/xiaozhi-stream",
    "/run/vic-cloud/xiaozhi-play",
    "/run/vic-cloud/xiaozhi-relisten",
    "/run/vic-cloud/christmas-round",
    "/run/vic-cloud/hands-up-round",
    "/run/vic-cloud/ai-self-control-pending",
    "/run/vic-cloud/blackjack",
    "/run/xiaozhi-blackjack",
  };
  for (const char* path : kBusyPaths) {
    if (FileExists(path)) {
      return true;
    }
  }

  const auto& intents = GetBehaviorComp<UserIntentComponent>();
  return intents.IsAnyUserIntentPending() || intents.IsAnyUserIntentActive();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::RobotCanFollow() const
{
  const auto& robot = GetBEI().GetRobotInfo();
  return (GetBEI().GetOffTreadsState() == OffTreadsState::OnTreads) &&
         !robot.IsPickedUp() &&
         !robot.IsOnChargerContacts() &&
         !GetBEI().GetSleepTracker().IsAsleep();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
SmartFaceID BehaviorFollowPerson::GetRecentFace() const
{
  const SmartFaceID face = GetAIComp<FaceSelectionComponent>().GetBestFaceToUse(
      FaceSelectionComponent::kDefaultSelectionCriteria);
  if (!face.IsValid()) {
    return SmartFaceID();
  }

  const Vision::TrackedFace* tracked = GetBEI().GetFaceWorld().GetFace(face);
  if (tracked == nullptr) {
    return SmartFaceID();
  }

  const RobotTimeStamp_t now = GetBEI().GetRobotInfo().GetLastImageTimeStamp();
  if ((now > kFaceFresh_ms) && (tracked->GetTimeStamp() + kFaceFresh_ms < now)) {
    return SmartFaceID();
  }
  return face;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::HasRecentFace() const
{
  return GetRecentFace().IsValid();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::GetRecentPerson(Vision::SalientPoint& person) const
{
  const RobotTimeStamp_t now = GetBEI().GetRobotInfo().GetLastImageTimeStamp();
  const RobotTimeStamp_t since = (now > kPersonFresh_ms) ? (now - kPersonFresh_ms) : 0;

  std::list<Vision::SalientPoint> people;
  GetAIComp<SalientPointsComponent>().GetSalientPointSinceTime(
      people, Vision::SalientPointType::Person, since);
  if (people.empty()) {
    return false;
  }

  auto best = people.begin();
  for (auto it = people.begin(); it != people.end(); ++it) {
    if ((it->timestamp > best->timestamp) ||
        ((it->timestamp == best->timestamp) && (it->area_fraction > best->area_fraction))) {
      best = it;
    }
  }
  person = *best;
  return true;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::HasRecentPerson() const
{
  Vision::SalientPoint person;
  return GetRecentPerson(person);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::FaceDistanceAndPan(const SmartFaceID& face, float& distance_mm, float& pan_rad) const
{
  // Distance and left/right error come from the face pose. The body detector does not provide this.
  const Vision::TrackedFace* tracked = GetBEI().GetFaceWorld().GetFace(face);
  if (tracked == nullptr) {
    return false;
  }

  Pose3d headWrtRobot;
  if (!tracked->GetHeadPose().GetWithRespectTo(GetBEI().GetRobotInfo().GetPose(), headWrtRobot)) {
    return false;
  }

  const float x = headWrtRobot.GetTranslation().x();
  const float y = headWrtRobot.GetTranslation().y();
  distance_mm = std::sqrt(x * x + y * y);
  pan_rad = std::atan2(y, x);
  return distance_mm > 1.f;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::ChestBlocked(u16 maxDistance_mm) const
{
  // Ignore the lift if it is in the sensor view. A still cup or hand still counts.
  const auto& prox = GetBEI().GetRobotInfo().GetProxSensorComponent().GetLatestProxData();
  return prox.foundObject && !prox.isLiftInFOV && (prox.distance_mm > 0) && (prox.distance_mm <= maxDistance_mm);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::FrontClearToApproach() const
{
  if (GetBEI().GetCliffSensorComponent().IsCliffDetected()) {
    return false;
  }
  return !ChestBlocked(kChestClear_mm);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::SyncPersonVision()
{
  // While active, the behavior's active vision scope already requests Faces and People.
  // Do not replace that with the lower activatable frequency.
  if (IsActivated()) {
    return;
  }

  const bool wantVision = FollowEnabled();
  if ((wantVision == _personVisionOn) && (wantVision == _faceVisionOn)) {
    return;
  }

  auto& vision = GetBEI().GetVisionScheduleMediator();
  if (wantVision) {
    // Med keeps the live camera boxes updating while follow is on and waiting.
    vision.AddAndUpdateVisionModeSubscriptions(this, {
      { VisionMode::People, EVisionUpdateFrequency::Med },
      { VisionMode::Faces, EVisionUpdateFrequency::Med },
    });
  } else {
    if (_personVisionOn) {
      vision.RemoveVisionModeSubscriptions(this, { VisionMode::People });
    }
    if (_faceVisionOn) {
      // Activatable scope already asks for Faces at Low. Put that back instead of
      // dropping the face subscription the behavior modifiers own.
      vision.AddAndUpdateVisionModeSubscriptions(this, {{ VisionMode::Faces, EVisionUpdateFrequency::Low }});
    }
  }
  _personVisionOn = wantVision;
  _faceVisionOn = wantVision;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::WantsToBeActivatedBehavior() const
{
  RefreshFollowEnabled();
  if (!FollowEnabled() || ShouldYield() || !RobotCanFollow()) {
    return false;
  }
  return HasRecentFace() || HasRecentPerson();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::OnBehaviorActivated()
{
  _dVars = DynamicVariables();
  _dVars.lastTargetSeen_s = Now_s();
  LOG_INFO("BehaviorFollowPerson.Start", "Following face or person");
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::OnBehaviorDeactivated()
{
  _dVars = DynamicVariables();
  // Deactivation resets vision subscriptions to the activatable set, which does not
  // include People. Re-subscribe on the next update if follow is still enabled.
  _personVisionOn = false;
  _faceVisionOn = false;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
float BehaviorFollowPerson::ApproachSpeed_mmps(float distance_mm) const
{
  if (distance_mm >= kApproachFarDistance_mm) {
    return kApproachSpeedFar_mmps;
  }
  if (distance_mm <= kApproachIfFartherThan_mm) {
    return kApproachSpeedNear_mmps;
  }
  const float span = kApproachFarDistance_mm - kApproachIfFartherThan_mm;
  const float t = (distance_mm - kApproachIfFartherThan_mm) / span;
  return kApproachSpeedNear_mmps + t * (kApproachSpeedFar_mmps - kApproachSpeedNear_mmps);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::StartSafetyReverse()
{
  // Front cliff: back up. Rear cliff: drive forward onto the desk.
  // Both at once: stop and wait, because either direction can leave the desk.
  // No cliff: this is a chest block, so back up a shorter distance.
  const auto& cliff = GetBEI().GetCliffSensorComponent();
  float direction = -1.f;
  float distance = kChestReverseDist_mm;
  float speed = kReverseSpeed_mmps;

  const bool frontCliff = cliff.IsCliffDetected(CliffSensor::CLIFF_FL) ||
                          cliff.IsCliffDetected(CliffSensor::CLIFF_FR);
  const bool backCliff = cliff.IsCliffDetected(CliffSensor::CLIFF_BL) ||
                         cliff.IsCliffDetected(CliffSensor::CLIFF_BR);
  if (frontCliff && backCliff) {
    CancelDelegates(false);
    _dVars.action = ActionKind::None;
    _dVars.reverse = ReverseKind::None;
    return;
  }

  ReverseKind reverse = ReverseKind::Chest;
  if (frontCliff) {
    direction = -1.f;
    distance = kCliffReverseDist_mm;
    speed = 100.f;
    reverse = ReverseKind::FrontCliff;
  } else if (backCliff) {
    direction = 1.f;
    distance = kCliffReverseDist_mm;
    speed = 100.f;
    reverse = ReverseKind::BackCliff;
  }

  CancelDelegates(false);
  _dVars.action = ActionKind::Reverse;
  _dVars.reverse = reverse;
  _dVars.holdForwardUntil_s = Now_s() + kHoldForwardAfterReverse_s;
  _dVars.closeFaceSince_s = 0.f;
  _dVars.clearingChest = !frontCliff && !backCliff;

  auto* drive = new DriveStraightAction(direction * distance, speed, false);
  DelegateIfInControl(drive, [this]() {
    _dVars.action = ActionKind::None;
    _dVars.reverse = ReverseKind::None;
  });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::StartFaceTrack(const SmartFaceID& face)
{
  CancelDelegates(false);
  _dVars.action = ActionKind::TrackFace;
  _dVars.face = face;

  auto* track = new TrackFaceAction(face);
  track->SetMode(ITrackAction::Mode::HeadAndBody);
  DelegateIfInControl(track, [this]() {
    if (_dVars.action == ActionKind::TrackFace) {
      _dVars.action = ActionKind::None;
    }
  });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::StartBodyTurn(const Vision::SalientPoint& person)
{
  CancelDelegates(false);
  _dVars.action = ActionKind::TurnToBody;
  _dVars.lastBodyTimestamp = person.timestamp;
  _dVars.face = SmartFaceID();
  _dVars.closeFaceSince_s = 0.f;

  DelegateIfInControl(new TurnTowardsImagePointAction(person), [this]() {
    if (_dVars.action == ActionKind::TurnToBody) {
      _dVars.action = ActionKind::None;
    }
  });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::StartApproach(float distance_mm)
{
  // One short step toward the stop distance. The next tick checks the face and the desk again.
  const float step = std::min(kApproachStep_mm, std::max(0.f, distance_mm - kStopApproachAt_mm));
  if (step < 15.f) {
    return;
  }

  CancelDelegates(false);
  _dVars.action = ActionKind::Drive;
  _dVars.closeFaceSince_s = 0.f;
  auto* drive = new DriveStraightAction(step, ApproachSpeed_mmps(distance_mm), false);
  DelegateIfInControl(drive, [this]() {
    if (_dVars.action == ActionKind::Drive) {
      _dVars.action = ActionKind::None;
    }
  });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorFollowPerson::MaybeStartFistBump(const SmartFaceID& face, float distance_mm, float pan_rad)
{
  // Fist bump needs a face. A body blob is not enough, and the face must already be centered and close.
  // The 4 s dwell and the 1200 s cooldown keep the robot from asking every time it arrives.
  if ((_fistBumpBehavior == nullptr) || !face.IsValid()) {
    _dVars.closeFaceSince_s = 0.f;
    return false;
  }

  const bool closeEnough = (distance_mm <= kFistBumpClose_mm) &&
                           (std::fabs(pan_rad) <= kCenteredPan_rad) &&
                           FrontClearToApproach();
  if (!closeEnough) {
    _dVars.closeFaceSince_s = 0.f;
    return false;
  }

  if (_dVars.closeFaceSince_s <= 0.f) {
    _dVars.closeFaceSince_s = Now_s();
    return false;
  }
  if ((Now_s() - _dVars.closeFaceSince_s) < kFistBumpDwell_s) {
    return false;
  }

  const auto& timer = GetBEI().GetBehaviorTimerManager().GetTimer(BehaviorTimerTypes::FistBump);
  if (!timer.HasCooldownExpired(kFistBumpCooldown_s)) {
    return false;
  }
  if ((_lastFistBumpAttempt_s >= 0.f) && ((Now_s() - _lastFistBumpAttempt_s) < kFistBumpCooldown_s)) {
    return false;
  }

  CancelDelegates(false);
  _dVars.action = ActionKind::FistBump;
  _dVars.face = face;
  _dVars.closeFaceSince_s = 0.f;
  _lastFistBumpAttempt_s = Now_s();
  LOG_INFO("BehaviorFollowPerson.FistBump", "Close face seen, requesting fist bump");

  const bool started = DelegateIfInControl(_fistBumpBehavior.get(), [this]() {
    if (_dVars.action == ActionKind::FistBump) {
      _dVars.action = ActionKind::None;
    }
  });
  if (!started) {
    _dVars.action = ActionKind::None;
    return false;
  }
  return true;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::BehaviorUpdate()
{
  RefreshFollowEnabled();
  SyncPersonVision();
  UpdateFollow();
  PublishFollowView();
  if (!_loggedFollowTick) {
    _loggedFollowTick = true;
    PRINT_NAMED_WARNING("BehaviorFollowPerson.Tick",
                        "Follow behavior is updating, enabled=%d",
                        FollowEnabled() ? 1 : 0);
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
const char* BehaviorFollowPerson::CurrentViewAction() const
{
  if (!FollowEnabled()) {
    return "off";
  }
  if (ShouldYield()) {
    return "yield";
  }
  if (!RobotCanFollow()) {
    return "paused";
  }
  if (!IsActivated()) {
    return (HasRecentFace() || HasRecentPerson()) ? "looking" : "wait";
  }
  switch (_dVars.action) {
    case ActionKind::TrackFace:
      return "track_face";
    case ActionKind::TurnToBody:
      return "turn_body";
    case ActionKind::Drive:
      return "drive";
    case ActionKind::FistBump:
      return "fist_bump";
    case ActionKind::Reverse:
      if (_dVars.reverse == ReverseKind::FrontCliff) {
        return "reverse_cliff";
      }
      if (_dVars.reverse == ReverseKind::BackCliff) {
        return "reverse_back";
      }
      return "reverse_chest";
    case ActionKind::None:
    default:
      break;
  }
  if (HasRecentFace() || HasRecentPerson()) {
    return "looking";
  }
  return "lost";
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::PublishFollowView()
{
  // Boxes are in camera pixels so the page can scale them onto the live image.
  // Face boxes come from the tracked face rectangle. Body boxes come from the person shape,
  // or from the blob center and area when the detector did not return a shape.
  // When follow is off, write one empty view and then stop writing.
  const float now = Now_s();
  const bool enabled = FollowEnabled();
  if (enabled) {
    _followViewOffWritten = false;
    if ((_lastViewWrite_s >= 0.f) && ((now - _lastViewWrite_s) < kViewPublish_s)) {
      return;
    }
  } else if (_followViewOffWritten) {
    return;
  }

  const float imgW = static_cast<float>(DEFAULT_CAMERA_RESOLUTION_WIDTH);
  const float imgH = static_cast<float>(DEFAULT_CAMERA_RESOLUTION_HEIGHT);

  Json::Value root(Json::objectValue);
  root["enabled"] = enabled;
  root["active"] = IsActivated();
  root["imgW"] = DEFAULT_CAMERA_RESOLUTION_WIDTH;
  root["imgH"] = DEFAULT_CAMERA_RESOLUTION_HEIGHT;
  root["updated"] = now;

  Json::Value faces(Json::arrayValue);
  Json::Value people(Json::arrayValue);
  bool seesFace = false;
  bool seesBody = false;

  if (enabled) {
    const RobotTimeStamp_t imageNow = GetBEI().GetRobotInfo().GetLastImageTimeStamp();
    const RobotTimeStamp_t faceSince = (imageNow > kFaceFresh_ms) ? (imageNow - kFaceFresh_ms) : 0;
    const auto faceIDs = GetBEI().GetFaceWorld().GetFaceIDs(faceSince);
    for (const auto faceID : faceIDs) {
      const Vision::TrackedFace* tracked = GetBEI().GetFaceWorld().GetFace(faceID);
      if (tracked == nullptr) {
        continue;
      }
      const auto& rect = tracked->GetRect();
      Json::Value face(Json::objectValue);
      face["x"] = rect.GetX();
      face["y"] = rect.GetY();
      face["w"] = rect.GetWidth();
      face["h"] = rect.GetHeight();
      if (tracked->HasName()) {
        face["name"] = tracked->GetName();
      }
      faces.append(face);
      seesFace = true;
    }

    const RobotTimeStamp_t personSince = (imageNow > kPersonFresh_ms) ? (imageNow - kPersonFresh_ms) : 0;
    std::list<Vision::SalientPoint> found;
    GetAIComp<SalientPointsComponent>().GetSalientPointSinceTime(
        found, Vision::SalientPointType::Person, personSince);
    for (const auto& person : found) {
      float xmin = 1.f;
      float ymin = 1.f;
      float xmax = 0.f;
      float ymax = 0.f;
      if (!person.shape.empty()) {
        for (const auto& pt : person.shape) {
          xmin = std::min(xmin, pt.x);
          ymin = std::min(ymin, pt.y);
          xmax = std::max(xmax, pt.x);
          ymax = std::max(ymax, pt.y);
        }
      } else {
        const float side = std::sqrt(std::max(0.f, person.area_fraction));
        xmin = person.x_img - side * 0.5f;
        xmax = person.x_img + side * 0.5f;
        ymin = person.y_img - side * 0.5f;
        ymax = person.y_img + side * 0.5f;
      }
      xmin = std::max(0.f, std::min(1.f, xmin));
      ymin = std::max(0.f, std::min(1.f, ymin));
      xmax = std::max(0.f, std::min(1.f, xmax));
      ymax = std::max(0.f, std::min(1.f, ymax));
      if ((xmax <= xmin) || (ymax <= ymin)) {
        continue;
      }
      Json::Value box(Json::objectValue);
      box["x"] = xmin * imgW;
      box["y"] = ymin * imgH;
      box["w"] = (xmax - xmin) * imgW;
      box["h"] = (ymax - ymin) * imgH;
      people.append(box);
      seesBody = true;
    }
  }

  root["faces"] = faces;
  root["people"] = people;
  root["seesFace"] = seesFace;
  root["seesBody"] = seesBody;
  if (seesFace && seesBody) {
    root["sees"] = "face_and_body";
  } else if (seesFace) {
    root["sees"] = "face";
  } else if (seesBody) {
    root["sees"] = "body";
  } else {
    root["sees"] = "none";
  }
  root["action"] = CurrentViewAction();

  Json::FastWriter writer;
  if (Util::FileUtils::WriteFileAtomic(kFollowViewPath, writer.write(root))) {
    _lastViewWrite_s = now;
    _followViewOffWritten = !enabled;
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorFollowPerson::UpdateFollow()
{
  // Priority while follow is active:
  // 1. Leave follow if the switch turned off, a voice turn started, or the robot cannot move.
  // 2. Cliff or chest block: reverse before any tracking or driving.
  // 3. Face: fist bump if the close dwell is done, else drive closer if the face is far and centered,
  //    else keep tracking the face with head and body.
  // 4. No face, but a body: turn toward the body and wait for the face. Do not drive closer.
  // 5. Nothing seen for 2.5 s: stop follow.
  if (!IsActivated()) {
    return;
  }

  if (!FollowEnabled() || ShouldYield() || !RobotCanFollow()) {
    CancelSelf();
    return;
  }

  if (_dVars.action == ActionKind::FistBump && IsControlDelegated()) {
    const bool cliff = GetBEI().GetCliffSensorComponent().IsCliffDetected();
    if (cliff) {
      StartSafetyReverse();
    }
    return;
  }

  const bool cliff = GetBEI().GetCliffSensorComponent().IsCliffDetected();
  const u16 chestLimit_mm = _dVars.clearingChest ? kChestClear_mm : kChestReverse_mm;
  const bool chest = ChestBlocked(chestLimit_mm);
  if (!chest) {
    _dVars.clearingChest = false;
  }
  if (cliff || chest) {
    if (_dVars.action != ActionKind::Reverse || !IsControlDelegated()) {
      StartSafetyReverse();
    }
    return;
  }

  if (_dVars.action == ActionKind::Reverse && IsControlDelegated()) {
    return;
  }

  const SmartFaceID face = GetRecentFace();
  Vision::SalientPoint person;
  const bool sawPerson = GetRecentPerson(person);
  if (face.IsValid() || sawPerson) {
    _dVars.lastTargetSeen_s = Now_s();
  } else if ((Now_s() - _dVars.lastTargetSeen_s) > kLostTargetTimeout_s) {
    CancelSelf();
    return;
  } else {
    return;
  }

  if (face.IsValid()) {
    float distance_mm = 0.f;
    float pan_rad = 0.f;
    const bool havePose = FaceDistanceAndPan(face, distance_mm, pan_rad);

    if (havePose && MaybeStartFistBump(face, distance_mm, pan_rad)) {
      return;
    }
    if (_dVars.action == ActionKind::FistBump && IsControlDelegated()) {
      return;
    }

    const bool canApproach = havePose &&
                             (distance_mm > kApproachIfFartherThan_mm) &&
                             (std::fabs(pan_rad) <= kCenteredPan_rad) &&
                             (Now_s() >= _dVars.holdForwardUntil_s) &&
                             FrontClearToApproach() &&
                             (_dVars.action != ActionKind::Drive);

    if (canApproach) {
      StartApproach(distance_mm);
      return;
    }

    if (_dVars.action == ActionKind::Drive && IsControlDelegated()) {
      return;
    }

    if ((_dVars.action != ActionKind::TrackFace) || (_dVars.face != face) || !IsControlDelegated()) {
      StartFaceTrack(face);
    }
    return;
  }

  // Face is gone. Turn toward the body so the camera can find the face again.
  // Do not drive closer from a body blob: it has no reliable distance.
  _dVars.closeFaceSince_s = 0.f;
  if (sawPerson) {
    if ((_dVars.action != ActionKind::TurnToBody) || !IsControlDelegated()) {
      StartBodyTurn(person);
    }
  }
}

} // namespace Vector
} // namespace Anki
