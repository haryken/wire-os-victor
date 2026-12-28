/**
 * File: behaviorWallyChaseLaser.cpp
 *
 * Description: WallyOS. Chase the laser dot (see the header).
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/wally/behaviorWallyChaseLaser.h"

#include "clad/externalInterface/messageEngineToGame.h"
#include "coretech/common/engine/utils/timer.h"
#include "engine/actions/animActions.h"
#include "engine/actions/compoundActions.h"
#include "engine/actions/basicActions.h"
#include "engine/actions/trackGroundPointAction.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/behaviorExternalInterface.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/components/sensors/cliffSensorComponent.h"
#include "engine/components/sensors/proxSensorComponent.h"
#include "engine/components/visionComponent.h"
#include "engine/components/visionScheduleMediator/visionScheduleMediator.h"
#include "engine/moodSystem/moodManager.h"
#include "util/logging/logging.h"
#include "util/math/math.h"
#include "anki/cozmo/shared/cozmoConfig.h"

#include <cmath>

#define LOG_CHANNEL "Behaviors"

namespace Anki {
namespace Vector {

namespace {
  const char* kStartedByVoiceKey      = "startedByVoice";
  const char* kAnimLookDownKey        = "animLookDown";
  const char* kAnimSpottedKey         = "animSpotted";
  const char* kAnimPounceKey          = "animPounce";
  const char* kAnimCelebrateKey       = "animCelebrate";
  const char* kAnimLostLookKey        = "animLostLook";
  const char* kAnimRefoundKey         = "animRefound";
  const char* kAnimBackOffKey         = "animBackOff";
  const char* kAnimGiveUpKey          = "animGiveUp";
  const char* kAnimSatisfiedKey       = "animSatisfied";
  const char* kMaxChaseKey            = "maxChase_s";
  const char* kLostTimeoutKey         = "lostTimeout_s";
  const char* kCooldownAfterGameKey   = "cooldownAfterGame_s";

  float Now() { return BaseStationTimer::getInstance()->GetCurrentTimeInSeconds(); }

  void ReadNames(const Json::Value& config, const char* key, std::vector<std::string>& out)
  {
    if( config.isMember(key) && config[key].isArray() ) {
      out.clear();
      for( const auto& v : config[key] ) {
        if( v.isString() ) {
          out.push_back(v.asString());
        }
      }
    }
  }
}

BehaviorWallyChaseLaser::BehaviorWallyChaseLaser(const Json::Value& config)
: ICozmoBehavior(config)
{
  _iConfig.startedByVoice = config.get(kStartedByVoiceKey, false).asBool();
  _iConfig.maxChase_s = config.get(kMaxChaseKey, _iConfig.maxChase_s).asFloat();
  _iConfig.lostTimeout_s = config.get(kLostTimeoutKey, _iConfig.lostTimeout_s).asFloat();
  _iConfig.cooldownAfterGame_s = config.get(kCooldownAfterGameKey, _iConfig.cooldownAfterGame_s).asFloat();

  // Viccyware / Anki playful set; every name is checked against the built assets
  _iConfig.animLookDown  = {"anim_vc_laser_lookdown_01"};
  _iConfig.animSpotted   = {"anim_keepaway_getin_focus_01"};
  // keepaway pounces: same (Vector-size) eyes as the keepaway focus clip before them, so no eye-size jump
  _iConfig.animPounce    = {"anim_keepaway_pounce_mousetrap_04", "anim_keepaway_pounce_quick_01",
                            "anim_keepaway_pounce_03", "anim_keepaway_pounce_04", "anim_keepaway_pounce_slow_05"};
  _iConfig.animCelebrate = {"anim_pounce_success_01", "anim_pounce_success_02", "anim_referencing_giggle_01",
                            "anim_eyecontact_giggle_01", "anim_wally_happy_wiggle_01"};
  _iConfig.animLostLook  = {"anim_pounce_lookloop_01", "anim_pounce_lookloop_02", "anim_pounce_lookloop_03"};
  _iConfig.animRefound   = {"anim_keepaway_getin_focus_01"};
  _iConfig.animBackOff   = {"anim_pounce_lookgetout_01"};
  _iConfig.animGiveUp    = {"anim_pounce_fail_01", "anim_pounce_fail_02"};
  _iConfig.animSatisfied = {"anim_keepaway_getout_satisfied_01", "anim_pounce_success_02"};

  ReadNames(config, kAnimLookDownKey, _iConfig.animLookDown);
  ReadNames(config, kAnimSpottedKey, _iConfig.animSpotted);
  ReadNames(config, kAnimPounceKey, _iConfig.animPounce);
  ReadNames(config, kAnimCelebrateKey, _iConfig.animCelebrate);
  ReadNames(config, kAnimLostLookKey, _iConfig.animLostLook);
  ReadNames(config, kAnimRefoundKey, _iConfig.animRefound);
  ReadNames(config, kAnimBackOffKey, _iConfig.animBackOff);
  ReadNames(config, kAnimGiveUpKey, _iConfig.animGiveUp);
  ReadNames(config, kAnimSatisfiedKey, _iConfig.animSatisfied);
}

void BehaviorWallyChaseLaser::GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const
{
  const char* list[] = {
    kStartedByVoiceKey, kAnimLookDownKey, kAnimSpottedKey, kAnimPounceKey, kAnimCelebrateKey, kAnimLostLookKey,
    kAnimRefoundKey, kAnimBackOffKey, kAnimGiveUpKey, kAnimSatisfiedKey, kMaxChaseKey, kLostTimeoutKey,
    kCooldownAfterGameKey,
  };
  expectedKeys.insert(std::begin(list), std::end(list));
}

void BehaviorWallyChaseLaser::InitBehavior()
{
  SubscribeToTags({EngineToGameTag::RobotObservedLaserPoint});
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorWallyChaseLaser::CanChaseHere() const
{
  const auto& robotInfo = GetBEI().GetRobotInfo();
  if( robotInfo.IsOnChargerPlatform() || robotInfo.IsPickedUp() ||
      robotInfo.GetOffTreadsState() != OffTreadsState::OnTreads ||
      robotInfo.GetCliffSensorComponent().IsCliffDetected() ) {
    return false;
  }
  return true;
}

bool BehaviorWallyChaseLaser::WantsToBeActivatedBehavior() const
{
  if( !CanChaseHere() ) {
    return false;
  }
  if( _iConfig.startedByVoice ) {
    return true; // the parent answers the intent
  }
  if( _subscribedPeriod == 0 || Now() < _cooldownUntil_s ) {
    return false;
  }
  if( GetBEI().GetRobotInfo().GetBatteryLevel() == BatteryLevel::Low ) {
    return false;
  }
  const float now = Now();
  int recent = 0;
  for( const float t : _sightings_s ) {
    if( now - t <= _iConfig.triggerWindow_s ) {
      ++recent;
    }
  }
  return recent >= _iConfig.triggerSightings;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyChaseLaser::UpdateSubscription()
{
  // Laser detection only runs when it can matter: a little (every 4th image) while he may start a game,
  // every image while playing. Never on the charger, never while cooling down.
  int desired = 0;
  if( IsActivated() ) {
    desired = 2;
  } else if( !_iConfig.startedByVoice && CanChaseHere() && Now() >= _cooldownUntil_s ) {
    desired = 1;
  }
  if( desired == _subscribedPeriod ) {
    return;
  }
  auto& mediator = GetBEI().GetVisionScheduleMediator();
  if( desired == 0 ) {
    mediator.ReleaseAllVisionModeSubscriptions(this);
    _sightings_s.clear();
  } else {
    const EVisionUpdateFrequency freq = (desired == 2) ? EVisionUpdateFrequency::High : EVisionUpdateFrequency::Low;
    mediator.SetVisionModeSubscriptions(this, std::set<VisionModeRequest>{ {VisionMode::Lasers, freq} });
  }
  PRINT_NAMED_WARNING("WallyChaseLaser.Detection", "%s laser detection %s", GetDebugLabel().c_str(),
                      desired == 0 ? "off" : (desired == 1 ? "low" : "every image"));
  _subscribedPeriod = desired;
}

void BehaviorWallyChaseLaser::OnBehaviorLeftActivatableScope()
{
  if( _subscribedPeriod != 0 ) {
    GetBEI().GetVisionScheduleMediator().ReleaseAllVisionModeSubscriptions(this);
    _subscribedPeriod = 0;
    PRINT_NAMED_WARNING("WallyChaseLaser.Detection", "%s laser detection off (left scope)", GetDebugLabel().c_str());
  }
  _sightings_s.clear();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyChaseLaser::AlwaysHandleInScope(const EngineToGameEvent& event)
{
  if( event.GetData().GetTag() != EngineToGameTag::RobotObservedLaserPoint ) {
    return;
  }
  const auto& msg = event.GetData().Get_RobotObservedLaserPoint();
  if( msg.ground_area_fraction <= 0.0f ) {
    return;
  }
  if( !IsActivated() ) {
    if( _subscribedPeriod != 0 ) {
      _sightings_s.push_back(Now());
      while( _sightings_s.size() > 8 ) {
        _sightings_s.pop_front();
      }
    }
    return;
  }
  // While playing, only dots seen with the darkened camera count: everything else is dark then,
  // so a bright red spot that survives is a laser and not a lamp or a white sock.
  if( !_dVars.cameraDark || (u32)msg.timestamp < (u32)_dVars.darkSince + _iConfig.exposureSettle_ms ) {
    return;
  }
  _dVars.lastObsTime = msg.timestamp;
  _dVars.lastObsEngine_s = Now();
  _dVars.lastObsX_mm = msg.ground_x_mm;
  _dVars.lastObsY_mm = msg.ground_y_mm;
  float wx = 0.0f, wy = 0.0f;
  ToWorld(_dVars.lastObsX_mm, _dVars.lastObsY_mm, wx, wy);
  if( !_dVars.everConfirmed ) {
    _dVars.everConfirmed = true;
    _dVars.firstConfirm_s = Now();
    _dVars.firstWorldX = wx;
    _dVars.firstWorldY = wy;
    _falseAlarmCooldown_s = 0.0f;
  } else if( !_dVars.dotMoved &&
             std::hypot(wx - _dVars.firstWorldX, wy - _dVars.firstWorldY) > _iConfig.dotMovedMin_mm ) {
    _dVars.dotMoved = true;
  }
}

void BehaviorWallyChaseLaser::ToWorld(float x_mm, float y_mm, float& wx, float& wy) const
{
  const Pose3d& pose = GetBEI().GetRobotInfo().GetPose();
  const float a = pose.GetRotation().GetAngleAroundZaxis().ToFloat();
  wx = pose.GetTranslation().x() + std::cos(a) * x_mm - std::sin(a) * y_mm;
  wy = pose.GetTranslation().y() + std::sin(a) * x_mm + std::cos(a) * y_mm;
}

bool BehaviorWallyChaseLaser::SawDotSince(float engineTime_s) const
{
  return _dVars.lastObsEngine_s >= 0.0f && _dVars.lastObsEngine_s > engineTime_s;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyChaseLaser::DarkenCamera()
{
  auto& vision = GetBEI().GetVisionComponent();
  const auto current = vision.GetCurrentCameraParams();
  Vision::CameraParams dark(vision.GetMinCameraExposureTime_ms(), vision.GetMinCameraGain(),
                            current.whiteBalanceGainR, current.whiteBalanceGainG, current.whiteBalanceGainB);
  vision.SetAndDisableCameraControl(dark);
  _dVars.cameraDark = true;
  _dVars.darkSince = GetBEI().GetRobotInfo().GetLastImageTimeStamp();
}

void BehaviorWallyChaseLaser::RestoreCamera()
{
  if( _dVars.cameraDark ) {
    auto& vision = GetBEI().GetVisionComponent();
    vision.EnableAutoExposure(true);
    vision.EnableWhiteBalance(true);
    _dVars.cameraDark = false;
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyChaseLaser::SetState(State s, const char* name)
{
  _dVars.state = s;
  _dVars.stateStart_s = Now();
  PRINT_NAMED_WARNING("WallyChaseLaser.State", "%s %s (pounces %d)", GetDebugLabel().c_str(), name, _dVars.pounces);
}

void BehaviorWallyChaseLaser::PlayRandom(const std::vector<std::string>& anims,
                                         void(BehaviorWallyChaseLaser::*next)())
{
  if( anims.empty() ) {
    if( next != nullptr ) {
      (this->*next)();
    }
    return;
  }
  const std::string& name = anims[GetRNG().RandInt((int)anims.size())];
  auto* action = new PlayAnimationAction(name);
  if( next != nullptr ) {
    DelegateIfInControl(action, next);
  } else {
    DelegateIfInControl(action);
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyChaseLaser::OnBehaviorActivated()
{
  _guardIdleSince_s = -1.f;
  _dVars = DynamicVariables();
  _dVars.activatedAt_s = Now();
  _sightings_s.clear();
  UpdateSubscription(); // every image now

  if( _iConfig.startedByVoice ) {
    TransitionToLookDown();
  } else {
    TransitionToConfirming();
  }
}

void BehaviorWallyChaseLaser::OnBehaviorDeactivated()
{
  RestoreCamera();
  // interrupted (cliff, pick-up, voice): don't jump straight back in
  _cooldownUntil_s = std::max(_cooldownUntil_s, Now() + _iConfig.cooldownAfterGame_s);
  _dVars.state = State::Idle;
}

void BehaviorWallyChaseLaser::TransitionToLookDown()
{
  SetState(State::LookDown, "LookDown");
  PlayRandom(_iConfig.animLookDown, &BehaviorWallyChaseLaser::TransitionToSearching);
}

void BehaviorWallyChaseLaser::TransitionToSearching()
{
  SetState(State::Searching, "Searching");
  if( !_dVars.cameraDark ) {
    DarkenCamera();
  }
  DelegateIfInControl(new MoveHeadToAngleAction(MIN_HEAD_ANGLE));
}

void BehaviorWallyChaseLaser::TransitionToConfirming()
{
  // stop where he is and look again with the camera darkened
  SetState(State::Confirming, "Confirming");
  DarkenCamera();
}

void BehaviorWallyChaseLaser::TransitionToSpotted()
{
  SetState(State::Spotted, "Spotted");
  GetBEI().GetMoodManager().TriggerEmotionEvent("KeepawayStarted");
  PlayRandom(_iConfig.animSpotted, &BehaviorWallyChaseLaser::TransitionToTracking);
}

void BehaviorWallyChaseLaser::TransitionToTracking()
{
  SetState(State::Tracking, "Tracking");
  auto* action = new TrackGroundPointAction(ExternalInterface::MessageEngineToGameTag::RobotObservedLaserPoint);
  action->SetStopCriteria(DEG_TO_RAD(10.f), DEG_TO_RAD(15.f), 0.f, _iConfig.pounceDist_mm, _iConfig.pounceHold_s);
  action->SetUpdateTimeout(_iConfig.trackingTimeout_s);
  action->SetPanDuration((float)GetRNG().RandDblInRange(0.2, 0.4));
  action->SetDesiredTimeToReachTarget((float)GetRNG().RandDblInRange(0.6, 0.9));
  action->EnablePredictionWhenLost(true, true, 500);
  action->SetMoveEyes(true);
  DelegateIfInControl(action, [this](ActionResult result) {
    if( result == ActionResult::SUCCESS ) {
      TransitionToPounce();
    } else {
      TransitionToLost();
    }
  });
}

void BehaviorWallyChaseLaser::TransitionToPounce()
{
  ++_dVars.pounces;
  GetBEI().GetMoodManager().TriggerEmotionEvent("KeepawayPounce");

  // where is the dot in the room? a dot that never moves is not a laser
  float wx = 0.0f, wy = 0.0f;
  ToWorld(_dVars.lastObsX_mm, _dVars.lastObsY_mm, wx, wy);
  if( _dVars.pounces > 1 &&
      std::hypot(wx - _dVars.lastPounceWorldX, wy - _dVars.lastPounceWorldY) < _iConfig.staticDot_mm ) {
    ++_dVars.pouncesSameSpot;
  } else {
    _dVars.pouncesSameSpot = 1;
  }
  _dVars.lastPounceWorldX = wx;
  _dVars.lastPounceWorldY = wy;
  if( _dVars.pouncesSameSpot >= _iConfig.maxPouncesSameSpot ) {
    _dVars.staticDot = true;
  }

  // something right in front: no lunge, just a giggle
  const auto& prox = GetBEI().GetComponentWrapper(BEIComponentID::ProxSensor).GetComponent<ProxSensorComponent>();
  const auto& proxData = prox.GetLatestProxData();
  const bool blocked = proxData.foundObject && !proxData.isLiftInFOV && proxData.distance_mm < _iConfig.proxStop_mm;

  SetState(State::Pouncing, blocked ? "Pounce (blocked: giggle)" : "Pounce");
  if( blocked ) {
    PlayRandom(_iConfig.animCelebrate, &BehaviorWallyChaseLaser::TransitionToTracking);
  } else {
    PlayRandom(_iConfig.animPounce, &BehaviorWallyChaseLaser::TransitionToCelebrate);
  }
}

void BehaviorWallyChaseLaser::TransitionToCelebrate()
{
  if( _dVars.staticDot ) {
    PRINT_NAMED_WARNING("WallyChaseLaser.StaticDot", "dot did not move for %d pounces: not a laser, stopping",
                        _dVars.pouncesSameSpot);
    TransitionToGetOut(false);
    return;
  }
  if( GetRNG().RandDbl() < _iConfig.celebrateChance ) {
    SetState(State::Celebrating, "Celebrate");
    PlayRandom(_iConfig.animCelebrate, &BehaviorWallyChaseLaser::TransitionToTracking);
  } else {
    TransitionToTracking();
  }
}

void BehaviorWallyChaseLaser::TransitionToLost()
{
  SetState(State::Lost, "Lost");
  // the look-around clips only move the eyes, so he keeps watching the same floor
  PlayRandom(_iConfig.animLostLook, nullptr);
}

void BehaviorWallyChaseLaser::TransitionToRefound()
{
  SetState(State::Refound, "Refound");
  PlayRandom(_iConfig.animRefound, &BehaviorWallyChaseLaser::TransitionToTracking);
}

void BehaviorWallyChaseLaser::TransitionToBackOff()
{
  ++_dVars.backOffs;
  if( _dVars.backOffs > _iConfig.maxBackOffs ) {
    TransitionToGetOut(true);
    return;
  }
  SetState(State::BackOff, "BackOff (something in front)");
  PlayRandom(_iConfig.animBackOff, &BehaviorWallyChaseLaser::TransitionToTracking);
}

void BehaviorWallyChaseLaser::TransitionToGetOut(bool goodGame)
{
  RestoreCamera();
  if( _dVars.staticDot || (_dVars.everConfirmed && !_dVars.dotMoved) ) {
    // whatever it was never moved: not a laser game, leave it alone for a long while
    _cooldownUntil_s = Now() + _iConfig.cooldownStaticDot_s;
  } else {
    _cooldownUntil_s = Now() + _iConfig.cooldownAfterGame_s;
  }
  _dVars.wasLost = (_dVars.state == State::Lost);
  SetState(State::GetOut, goodGame ? "GetOut (good game)" : "GetOut (gave up)");
  CancelDelegates(false);
  const auto& anims = goodGame ? _iConfig.animSatisfied : _iConfig.animGiveUp;
  if( anims.empty() ) {
    CancelSelf();
    return;
  }
  auto* action = new PlayAnimationAction(anims[GetRNG().RandInt((int)anims.size())]);
  // coming from looking around for the dot (eyes looking down): look back up first, then the get-out
  if( _dVars.state == State::GetOut && _dVars.wasLost && !_iConfig.animBackOff.empty() ) {
    auto* seq = new CompoundActionSequential();
    seq->AddAction(new PlayAnimationAction(_iConfig.animBackOff[GetRNG().RandInt((int)_iConfig.animBackOff.size())]));
    seq->AddAction(action);
    DelegateIfInControl(seq, [this]() { CancelSelf(); });
    return;
  }
  DelegateIfInControl(action, [this]() { CancelSelf(); });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyChaseLaser::BehaviorUpdate()
{
  UpdateSubscription();

  if( !IsActivated() ) {
    return;
  }
  {
    const float guardNow = Now();
    if( _guardIdleSince_s < -0.5f ) { _guardStart_s = guardNow; _guardIdleSince_s = -0.25f; }
    if( IsControlDelegated() ) {
      _guardIdleSince_s = -0.25f;
    } else if( _guardIdleSince_s < 0.f ) {
      _guardIdleSince_s = guardNow;
    }
    const bool idleTooLong = (_guardIdleSince_s >= 0.f) && (guardNow - _guardIdleSince_s > 20.0f);
    if( idleTooLong || (guardNow - _guardStart_s > 180.0f) ) {
      PRINT_NAMED_WARNING("WallyChaseLaser.Guard", "%s: ending", idleTooLong ? "nothing running" : "too long");
      _guardIdleSince_s = -1.f;
      CancelSelf();
      return;
    }
  }

  // safety first: cliff or picked up -> stop at once (the cliff / pick-up reactions take over)
  const auto& robotInfo = GetBEI().GetRobotInfo();
  if( robotInfo.GetCliffSensorComponent().IsCliffDetected() || robotInfo.IsPickedUp() ||
      robotInfo.GetOffTreadsState() != OffTreadsState::OnTreads ) {
    PRINT_NAMED_WARNING("WallyChaseLaser.SafetyStop", "cliff or not on treads");
    RestoreCamera();
    CancelSelf();
    return;
  }

  const float now = Now();
  const float inState = now - _dVars.stateStart_s;

  if( _dVars.state == State::GetOut ) {
    return;
  }

  // a "dot" that sits still for this long is a lamp, an LED or a reflection
  if( _dVars.everConfirmed && !_dVars.dotMoved && now - _dVars.firstConfirm_s > _iConfig.staticGiveUp_s &&
      (_dVars.state == State::Tracking || _dVars.state == State::Lost) ) {
    PRINT_NAMED_WARNING("WallyChaseLaser.StaticDot", "dot has not moved for %.0f s: not a laser, stopping",
                        _iConfig.staticGiveUp_s);
    _dVars.staticDot = true;
    TransitionToGetOut(false);
    return;
  }

  // long enough for his battery and motors
  if( now - _dVars.activatedAt_s > _iConfig.maxChase_s &&
      (_dVars.state == State::Tracking || _dVars.state == State::Lost) ) {
    TransitionToGetOut(_dVars.pounces > 0);
    return;
  }

  switch( _dVars.state ) {
    case State::Confirming:
    {
      if( SawDotSince(_dVars.stateStart_s) ) {
        CancelDelegates(false);
        TransitionToSpotted();
      } else if( inState > _iConfig.confirmTimeout_s ) {
        // false alarm: back to whatever he was doing, and wait longer each time it happens
        _falseAlarmCooldown_s = (_falseAlarmCooldown_s <= 0.0f)
                                  ? _iConfig.cooldownFalseAlarm_s
                                  : std::min(_falseAlarmCooldown_s * 2.0f, _iConfig.cooldownFalseAlarmMax_s);
        PRINT_NAMED_WARNING("WallyChaseLaser.FalseAlarm", "no dot with the dark camera, cooldown %.0f s",
                            _falseAlarmCooldown_s);
        RestoreCamera();
        CancelSelf();
        _cooldownUntil_s = now + _falseAlarmCooldown_s;
      }
      break;
    }
    case State::Searching:
    {
      if( SawDotSince(_dVars.stateStart_s) ) {
        CancelDelegates(false);
        TransitionToSpotted();
      } else if( !IsControlDelegated() && inState > _iConfig.searchLookTime_s ) {
        if( _dVars.searchLook + 1 >= _iConfig.searchLooks ) {
          TransitionToGetOut(false);
        } else {
          ++_dVars.searchLook;
          const float sign = GetRNG().RandBool() ? 1.0f : -1.0f;
          const float turn = DEG_TO_RAD((float)GetRNG().RandDblInRange(30.0, 60.0)) * sign;
          DelegateIfInControl(new TurnInPlaceAction(turn, false), [this]() {
            _dVars.stateStart_s = Now(); // a fresh look from here
          });
        }
      }
      break;
    }
    case State::Tracking:
    {
      const auto& prox = GetBEI().GetComponentWrapper(BEIComponentID::ProxSensor).GetComponent<ProxSensorComponent>();
      const auto& proxData = prox.GetLatestProxData();
      if( proxData.foundObject && !proxData.isLiftInFOV && proxData.distance_mm < _iConfig.proxStop_mm ) {
        CancelDelegates(false);
        TransitionToBackOff();
      }
      break;
    }
    case State::Lost:
    {
      if( SawDotSince(_dVars.stateStart_s) ) {
        CancelDelegates(false);
        TransitionToRefound();
      } else if( inState > _iConfig.lostTimeout_s ) {
        TransitionToGetOut(_dVars.pounces > 0);
      } else if( !IsControlDelegated() ) {
        PlayRandom(_iConfig.animLostLook, nullptr);
      }
      break;
    }
    default:
      break;
  }
}

} // namespace Vector
} // namespace Anki
