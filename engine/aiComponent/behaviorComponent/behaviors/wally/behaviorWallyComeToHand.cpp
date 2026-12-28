/**
 * File: behaviorWallyComeToHand.cpp
 *
 * Description: WallyOS. "Come to my hand" and the "pick me up!" ask (see the header).
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/wally/behaviorWallyComeToHand.h"

#include "clad/types/behaviorComponent/behaviorTimerTypes.h"
#include "engine/actions/animActions.h"
#include "engine/actions/basicActions.h"
#include "engine/actions/compoundActions.h"
#include "engine/actions/sayTextAction.h"
#include "engine/aiComponent/aiComponent.h"
#include "engine/aiComponent/behaviorComponent/behaviorTimers.h"
#include "engine/aiComponent/behaviorComponent/behaviors/wally/wallyPerson.h"
#include "engine/components/sensors/cliffSensorComponent.h"
#include "engine/components/sensors/proxSensorComponent.h"
#include "util/logging/logging.h"
#include "util/math/math.h"
#include "anki/cozmo/shared/cozmoConfig.h"

#include <algorithm>
#include <cmath>

#define LOG_CHANNEL "Behaviors"

namespace Anki {
namespace Vector {

namespace {
  const char* kPickMeOnlyKey      = "pickMeOnly";
  const char* kCooldownMinKey     = "cooldownMin_s";
  const char* kCooldownMaxKey     = "cooldownMax_s";
  const char* kFirstAfterBootKey  = "firstAfterBoot_s";
  const char* kMaxFaceDistKey     = "maxFaceDist_mm";

  // animations (wallyos/tools/gen_hand.py)
  const char* kAnimComing     = "anim_wally_coming_01";
  const char* kAnimWaitHand   = "anim_wally_hand_wait_01";
  const char* kAnimConfused   = "anim_wally_hand_confused_01";
  const char* kAnimHandHold   = "anim_wally_handhold_01";
  const char* kAnimShy        = "anim_wally_hand_shy_01";
  const char* kAnimPickMeAsk  = "anim_wally_pickme_ask_01";
  const char* kAnimPickMeWait = "anim_wally_pickme_wait_01";
  const char* kAnimPickMePlead = "anim_wally_pickme_plead_01";
  const char* kAnimShrug      = "anim_wally_pickme_shrug_01";
  const std::vector<std::string> kAnimNuzzle = {"anim_wally_nuzzle_01", "anim_wally_nuzzle_02"};

  constexpr u32   kRecentFace_ms     = 3000;
  constexpr float kVoiceMaxAge_s     = 25.0f;
  constexpr float kLookUp_deg        = 22.0f;
  constexpr float kDriveHead_deg     = 14.0f;
  constexpr float kGiveUp_s          = 20.0f;   // no face / no hand by then: confused, give up
  constexpr float kStopShort_mm      = 200.0f;  // the hand is in front of the person
  constexpr float kMaxDrive_mm       = 700.0f;
  constexpr float kBlindDrive_mm     = 350.0f;
  constexpr float kApproachSpeed     = 80.0f;   // mm/s
  constexpr float kCreepSpeed        = 30.0f;   // mm/s, gentle
  constexpr float kSlowDown_mm       = 170.0f;  // prox: something in front -> creep
  constexpr float kStop_mm           = 58.0f;   // prox: stop here (3-6 cm from the hand)
  constexpr float kArrived_mm        = 75.0f;
  constexpr int   kMaxCreeps         = 5;
  constexpr float kPickMeWait_s      = 20.0f;   // the second, more pleading ask half way
  // what he says (short and childlike; always says what he wants)
  const std::vector<std::string> kSayAsk     = {"Pick me up!", "Up, up!", "Can I have a cuddle?", "Carry me?"};
  const std::vector<std::string> kSayPlead   = {"Pleeease pick me up!", "Up? Pretty please?", "Pleeease? Up, up!"};
  const std::vector<std::string> kSayShrug   = {"Aww...", "Aww, okay...", "Oh... okay."};
  const std::vector<std::string> kSayNuzzle  = {"I like your hand!", "Hehe, your hand!", "Hello, hand!"};
  const std::vector<std::string> kSayShy     = {"Hehe... hi.", "Hi...", "Hehe."};
  const std::vector<std::string> kSayHold    = {"Hold my hand!", "Hi, hand!", "Holding hands!"};
  const std::vector<std::string> kSayConfused = {"Where are you?", "Hmm? Where did you go?"};
  constexpr float kAskWindow_s       = 3.0f;    // picked up within this long after asking -> happy snuggle
  constexpr float kAfterVoiceRun_s   = 600.0f;  // no "pick me up" on his own soon after a voice run

  // these clips have no head or wheel keyframes, so they play next to the turn / head action. (An animation
  // action LOCKS the tracks it is given for itself, so passing HEAD/BODY here would block the turn.)
  const u8 kAnimNoTracks = (u8)AnimTrackFlag::NO_TRACKS;

  // shared by both instances (voice and "on his own")
  float sAskingUntil_s     = -1.0f;
  float sNextSpontaneous_s = -1.0f;
  int   sLastEnding        = -1;
}

bool BehaviorWallyComeToHand::AskedToBePickedUp()
{
  return sAskingUntil_s > 0.0f && WallyPerson::Now_s() <= sAskingUntil_s;
}

bool BehaviorWallyComeToHand::TakeAskedToBePickedUp()
{
  if( AskedToBePickedUp() ) {
    sAskingUntil_s = -1.0f;
    return true;
  }
  return false;
}

BehaviorWallyComeToHand::BehaviorWallyComeToHand(const Json::Value& config)
: ICozmoBehavior(config)
{
  _iConfig.pickMeOnly = config.get(kPickMeOnlyKey, false).asBool();
  _iConfig.cooldownMin_s = config.get(kCooldownMinKey, _iConfig.cooldownMin_s).asFloat();
  _iConfig.cooldownMax_s = std::max(_iConfig.cooldownMin_s, config.get(kCooldownMaxKey, _iConfig.cooldownMax_s).asFloat());
  _iConfig.firstAfterBoot_s = config.get(kFirstAfterBootKey, _iConfig.firstAfterBoot_s).asFloat();
  _iConfig.maxFaceDist_mm = config.get(kMaxFaceDistKey, _iConfig.maxFaceDist_mm).asFloat();
}

void BehaviorWallyComeToHand::GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const
{
  const char* list[] = { kPickMeOnlyKey, kCooldownMinKey, kCooldownMaxKey, kFirstAfterBootKey, kMaxFaceDistKey };
  expectedKeys.insert(std::begin(list), std::end(list));
}

void BehaviorWallyComeToHand::InitBehavior()
{
  if( _iConfig.pickMeOnly && sNextSpontaneous_s < 0.0f ) {
    sNextSpontaneous_s = WallyPerson::Now_s() + _iConfig.firstAfterBoot_s;
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorWallyComeToHand::WantsToBeActivatedBehavior() const
{
  const auto& robotInfo = GetBEI().GetRobotInfo();
  if( robotInfo.IsOnChargerPlatform() || robotInfo.IsPickedUp() ||
      robotInfo.GetOffTreadsState() != OffTreadsState::OnTreads ||
      robotInfo.GetCliffSensorComponent().IsCliffDetected() ) {
    return false;
  }
  if( !_iConfig.pickMeOnly ) {
    return true; // the voice command parent answers the intent
  }
  if( WallyPerson::Now_s() < sNextSpontaneous_s || robotInfo.GetBatteryLevel() == BatteryLevel::Low ) {
    return false;
  }
  // someone he knows, close by, right now
  SmartFaceID face;
  float dist = -1.0f;
  return WallyPerson::RecentFace(GetBEI(), 1000, true, face, &dist) && dist > 0.0f && dist <= _iConfig.maxFaceDist_mm;
}

void BehaviorWallyComeToHand::SetState(State s, const char* name)
{
  _dVars.state = s;
  _dVars.stateStart_s = WallyPerson::Now_s();
  PRINT_NAMED_WARNING("WallyComeToHand.State", "%s %s (%.1f s)", GetDebugLabel().c_str(), name,
                      _dVars.stateStart_s - _dVars.activatedAt_s);
}

bool BehaviorWallyComeToHand::ProxClose(float within_mm, float& dist_mm) const
{
  const auto& prox = GetBEI().GetComponentWrapper(BEIComponentID::ProxSensor).GetComponent<ProxSensorComponent>();
  const auto& data = prox.GetLatestProxData();
  dist_mm = (float)data.distance_mm;
  return data.foundObject && !data.isLiftInFOV && dist_mm < within_mm;
}

void BehaviorWallyComeToHand::KeepOthersAway()
{
  // a hand moving in front of him is what he wants here: no obstacle startle, no pouncing on it
  GetBEI().GetAIComponent().SuppressSuddenObstacle(WallyPerson::Now_s() + 0.6f);
  GetBEI().GetBehaviorTimerManager().GetTimer(BehaviorTimerTypes::PounceOnMotion).Reset();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyComeToHand::OnBehaviorActivated()
{
  _guardIdleSince_s = -1.f;
  _dVars = DynamicVariables();
  _dVars.activatedAt_s = WallyPerson::Now_s();
  KeepOthersAway();

  if( _iConfig.pickMeOnly ) {
    sNextSpontaneous_s = _dVars.activatedAt_s +
                         (float)GetRNG().RandDblInRange(_iConfig.cooldownMin_s, _iConfig.cooldownMax_s);
    SetState(State::FaceTurn, "On his own: pick me up");
    float dist = -1.0f;
    if( WallyPerson::RecentFace(GetBEI(), 1500, true, _dVars.face, &dist) ) {
      _dVars.haveFace = true;
      auto* turn = new TurnTowardsFaceAction(_dVars.face, M_PI_F);
      turn->SetRequireFaceConfirmation(false);
      DelegateIfInControl(turn, [this]() { TransitionToPickMeAsk(); });
    } else {
      TransitionToPickMeAsk();
    }
    return;
  }

  // a voice run: don't also ask on his own right after it
  sNextSpontaneous_s = std::max(sNextSpontaneous_s, _dVars.activatedAt_s + kAfterVoiceRun_s);
  TransitionToGetIn();
}

void BehaviorWallyComeToHand::OnBehaviorDeactivated()
{
  const float now = WallyPerson::Now_s();
  if( _dVars.state == State::PickMeAsk || _dVars.state == State::PickMeWait ) {
    // ended while asking (most likely picked up): the pick-up reaction is a happy one
    sAskingUntil_s = std::max(sAskingUntil_s, now + kAskWindow_s);
  }
  // the hand going away again is no "sudden obstacle" either
  GetBEI().GetAIComponent().SuppressSuddenObstacle(now + 1.5f);
  _dVars.state = State::Idle;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyComeToHand::TransitionToGetIn()
{
  SetState(State::GetIn, "GetIn: coming!");
  auto& bei = GetBEI();
  IActionRunner* turn = nullptr;
  float heading = 0.0f;
  if( WallyPerson::RecentFace(bei, kRecentFace_ms, false, _dVars.face, &_dVars.faceDist_mm) ) {
    _dVars.haveFace = true;
    auto* a = new TurnTowardsFaceAction(_dVars.face, M_PI_F);
    a->SetRequireFaceConfirmation(false);
    turn = a;
    PRINT_NAMED_WARNING("WallyComeToHand.Start", "turning to a face seen a moment ago (%.0f mm)", _dVars.faceDist_mm);
  } else if( WallyPerson::VoiceHeading(bei, kVoiceMaxAge_s, heading) ) {
    turn = new PanAndTiltAction(Radians(heading), Radians(DEG_TO_RAD(kLookUp_deg)), true, true);
    PRINT_NAMED_WARNING("WallyComeToHand.Start", "turning %.0f deg to the voice",
                        RAD_TO_DEG(WallyPerson::TurnTo(bei, heading)));
  } else {
    turn = new MoveHeadToAngleAction(DEG_TO_RAD(kLookUp_deg));
    PRINT_NAMED_WARNING("WallyComeToHand.Start", "no face or voice direction: looking up");
  }
  auto* both = new CompoundActionParallel();
  both->AddAction(new PlayAnimationAction(kAnimComing, 1, true, kAnimNoTracks));
  both->AddAction(turn);
  DelegateIfInControl(both, [this]() {
    if( _dVars.haveFace ) {
      TransitionToApproach();
    } else {
      TransitionToFindFace();
    }
  });
}

void BehaviorWallyComeToHand::TransitionToFindFace()
{
  SetState(State::FindFace, "FindFace");
  _dVars.searchStep = 0;
  DelegateIfInControl(new MoveHeadToAngleAction(DEG_TO_RAD(kLookUp_deg)));
}

void BehaviorWallyComeToHand::TransitionToFaceTurn()
{
  _dVars.haveFace = true;
  SetState(State::FaceTurn, "FaceTurn (face found)");
  CancelDelegates(false);
  auto* a = new TurnTowardsFaceAction(_dVars.face, M_PI_F);
  a->SetRequireFaceConfirmation(false);
  DelegateIfInControl(a, [this]() {
    const Vision::TrackedFace* f = GetBEI().GetFaceWorld().GetFace(_dVars.face);
    if( f != nullptr ) {
      _dVars.faceDist_mm = WallyPerson::FaceDistance_mm(GetBEI(), *f);
    }
    TransitionToApproach();
  });
}

void BehaviorWallyComeToHand::TransitionToApproach()
{
  float dist = kBlindDrive_mm;
  if( _dVars.haveFace && _dVars.faceDist_mm > 0.0f ) {
    dist = Util::Clamp(_dVars.faceDist_mm - kStopShort_mm, 0.0f, kMaxDrive_mm);
  }
  SetState(State::Approach, _dVars.haveFace ? "Approach (to the face)" : "Approach (voice direction, no face)");
  PRINT_NAMED_WARNING("WallyComeToHand.Approach", "face %.0f mm, driving up to %.0f mm", _dVars.faceDist_mm, dist);
  float prox = 0.0f;
  if( ProxClose(kSlowDown_mm, prox) ) {
    TransitionToCreep(prox);
    return;
  }
  if( dist < 30.0f ) {
    TransitionToWaitHand();
    return;
  }
  auto* seq = new CompoundActionSequential();
  seq->AddAction(new MoveHeadToAngleAction(DEG_TO_RAD(kDriveHead_deg)));
  seq->AddAction(new DriveStraightAction(dist, kApproachSpeed, true));
  DelegateIfInControl(seq, [this]() { TransitionToWaitHand(); });
}

void BehaviorWallyComeToHand::TransitionToCreep(float dist_mm)
{
  CancelDelegates(false);
  ++_dVars.creeps;
  _dVars.proxLostSince_s = -1.0f;
  if( dist_mm <= kArrived_mm ) {
    TransitionToArrived();
    return;
  }
  SetState(State::Creep, "Creep (something close in front)");
  const float drive = std::min(dist_mm - 45.0f, 160.0f);
  auto* action = new DriveStraightAction(drive, kCreepSpeed, false);
  DelegateIfInControl(action, [this]() {
    float d = 0.0f;
    if( ProxClose(kArrived_mm, d) ) {
      TransitionToArrived();
    } else {
      TransitionToWaitHand();
    }
  });
}

void BehaviorWallyComeToHand::TransitionToWaitHand()
{
  CancelDelegates(false);
  SetState(State::WaitHand, "WaitHand (where's your hand?)");
  _dVars.lastWaitAnim_s = WallyPerson::Now_s();
  DelegateIfInControl(new PlayAnimationAction(kAnimWaitHand));
}

void BehaviorWallyComeToHand::TransitionToArrived()
{
  CancelDelegates(false);
  // pick an ending, not the same one as last time
  const float weights[NumEndings] = { 1.0f, 1.0f, 1.0f, 0.6f };
  float total = 0.0f;
  for( int i = 0; i < NumEndings; ++i ) {
    total += (i == sLastEnding) ? 0.0f : weights[i];
  }
  float r = (float)GetRNG().RandDblInRange(0.0, total);
  int ending = Nuzzle;
  for( int i = 0; i < NumEndings; ++i ) {
    if( i == sLastEnding ) {
      continue;
    }
    if( r < weights[i] ) {
      ending = i;
      break;
    }
    r -= weights[i];
    ending = i;
  }
  sLastEnding = ending;

  float d = 0.0f;
  ProxClose(1000.0f, d);
  switch( ending ) {
    case HandHold:
      SetState(State::Ending, "Arrived: hand hold");
      PlayThenEnd(kAnimHandHold, kSayHold);
      break;
    case PickMe:
      TransitionToPickMeAsk();
      break;
    case Shy:
    {
      SetState(State::Ending, "Arrived: shy, then nuzzle");
      auto* seq = new CompoundActionSequential();
      seq->AddAction(WithLine(kAnimShy, kSayShy));
      seq->AddAction(new PlayAnimationAction(kAnimNuzzle[GetRNG().RandInt((int)kAnimNuzzle.size())]));
      DelegateIfInControl(seq, [this]() { CancelSelf(); });
      break;
    }
    default:
      SetState(State::Ending, "Arrived: nuzzle");
      PlayThenEnd(kAnimNuzzle[GetRNG().RandInt((int)kAnimNuzzle.size())], kSayNuzzle);
      break;
  }
  PRINT_NAMED_WARNING("WallyComeToHand.Arrived", "hand at %.0f mm, ending %d", d, ending);
}

void BehaviorWallyComeToHand::TransitionToPickMeAsk()
{
  CancelDelegates(false);
  SetState(State::PickMeAsk, "PickMeAsk (pick me up!)");
  sAskingUntil_s = WallyPerson::Now_s() + kAskWindow_s;
  _dVars.pleaded = false;
  DelegateIfInControl(WithLine(kAnimPickMeAsk, kSayAsk), [this]() { TransitionToPickMeWait(); });
}

void BehaviorWallyComeToHand::TransitionToPlead()
{
  CancelDelegates(false);
  _dVars.pleaded = true;
  sAskingUntil_s = WallyPerson::Now_s() + kAskWindow_s;
  PRINT_NAMED_WARNING("WallyComeToHand.Plead", "asking again, pleading");
  DelegateIfInControl(WithLine(kAnimPickMePlead, kSayPlead));
}

void BehaviorWallyComeToHand::TransitionToPickMeWait()
{
  SetState(State::PickMeWait, "PickMeWait");
  DelegateIfInControl(new PlayAnimationAction(kAnimPickMeWait));
}

void BehaviorWallyComeToHand::TransitionToShrug()
{
  CancelDelegates(false);
  sAskingUntil_s = -1.0f;
  SetState(State::Shrug, "Shrug (nobody picked me up)");
  PlayThenEnd(kAnimShrug, kSayShrug);
}

void BehaviorWallyComeToHand::TransitionToGiveUp(const char* why)
{
  CancelDelegates(false);
  SetState(State::GiveUp, why);
  PlayThenEnd(kAnimConfused, kSayConfused);
}

IActionRunner* BehaviorWallyComeToHand::WithLine(const std::string& anim, const std::vector<std::string>& lines)
{
  const std::string& line = lines[GetRNG().RandInt((int)lines.size())];
  return new CompoundActionParallel({ new PlayAnimationAction(anim), new SayTextAction(line) });
}

void BehaviorWallyComeToHand::PlayThenEnd(const std::string& anim, const std::vector<std::string>& lines)
{
  DelegateIfInControl(WithLine(anim, lines), [this]() { CancelSelf(); });
}

void BehaviorWallyComeToHand::PlayThenEnd(const std::vector<std::string>& anims)
{
  const std::string& name = anims[GetRNG().RandInt((int)anims.size())];
  DelegateIfInControl(new PlayAnimationAction(name), [this]() { CancelSelf(); });
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorWallyComeToHand::BehaviorUpdate()
{
  if( !IsActivated() ) {
    return;
  }
  {
    const float guardNow = WallyPerson::Now_s();
    if( _guardIdleSince_s < -0.5f ) { _guardStart_s = guardNow; _guardIdleSince_s = -0.25f; }
    if( IsControlDelegated() ) {
      _guardIdleSince_s = -0.25f;
    } else if( _guardIdleSince_s < 0.f ) {
      _guardIdleSince_s = guardNow;
    }
    const bool idleTooLong = (_guardIdleSince_s >= 0.f) && (guardNow - _guardIdleSince_s > 15.0f);
    if( idleTooLong || (guardNow - _guardStart_s > 90.0f) ) {
      PRINT_NAMED_WARNING("WallyComeToHand.Guard", "%s: ending", idleTooLong ? "nothing running" : "too long");
      _guardIdleSince_s = -1.f;
      CancelSelf();
      return;
    }
  }
  KeepOthersAway();
  const float now = WallyPerson::Now_s();
  const bool asking = (_dVars.state == State::PickMeAsk || _dVars.state == State::PickMeWait);
  if( asking ) {
    sAskingUntil_s = now + kAskWindow_s;
  }

  // safety first: cliff or picked up -> stop at once, the normal reactions take over
  // (picked up while asking: WallyPickedUp plays the happy snuggle)
  const auto& robotInfo = GetBEI().GetRobotInfo();
  if( robotInfo.GetCliffSensorComponent().IsCliffDetected() || robotInfo.IsPickedUp() ||
      robotInfo.GetOffTreadsState() != OffTreadsState::OnTreads ) {
    PRINT_NAMED_WARNING("WallyComeToHand.Stop", "%s%s", robotInfo.GetCliffSensorComponent().IsCliffDetected() ? "cliff" : "picked up",
                        asking ? " (after asking: happy)" : "");
    CancelSelf();
    return;
  }

  const float inState = now - _dVars.stateStart_s;
  const bool searching = (_dVars.state == State::GetIn || _dVars.state == State::FindFace ||
                          _dVars.state == State::FaceTurn || _dVars.state == State::Approach ||
                          _dVars.state == State::Creep || _dVars.state == State::WaitHand);
  if( searching && !_iConfig.pickMeOnly && now - _dVars.activatedAt_s > kGiveUp_s ) {
    TransitionToGiveUp(_dVars.haveFace || _dVars.blind ? "GiveUp (no hand)" : "GiveUp (no face)");
    return;
  }

  float prox = 0.0f;
  switch( _dVars.state ) {
    case State::FindFace:
    {
      const u32 last = (u32)robotInfo.GetLastImageTimeStamp();
      const RobotTimeStamp_t since = (RobotTimeStamp_t)(last > 400 ? last - 400 : 0);
      const auto faces = GetBEI().GetFaceWorld().GetSmartFaceIDs(since);
      if( !faces.empty() ) {
        _dVars.face = faces.front();
        TransitionToFaceTurn();
        break;
      }
      if( IsControlDelegated() ) {
        break;
      }
      // look, turn a little left, look, a little right, look, back to the middle
      const float turns_deg[] = { 35.0f, -70.0f, 35.0f };
      if( inState > 1.6f ) {
        if( _dVars.searchStep < 3 ) {
          auto* turn = new TurnInPlaceAction(DEG_TO_RAD(turns_deg[_dVars.searchStep]), false);
          turn->SetMaxSpeed(DEG_TO_RAD(120.0f));
          ++_dVars.searchStep;
          DelegateIfInControl(turn, [this]() { _dVars.stateStart_s = WallyPerson::Now_s(); });
        } else {
          float heading = 0.0f;
          if( WallyPerson::VoiceHeading(GetBEI(), kVoiceMaxAge_s + kGiveUp_s, heading) ) {
            // no face, but he knows where the voice came from: go that way and feel for the hand
            _dVars.blind = true;
            SetState(State::FaceTurn, "FaceTurn (no face: back to the voice)");
            DelegateIfInControl(new PanAndTiltAction(Radians(heading), Radians(DEG_TO_RAD(kDriveHead_deg)), true, true),
                                [this]() { TransitionToApproach(); });
          } else {
            TransitionToGiveUp("GiveUp (no face, no voice direction)");
          }
        }
      }
      break;
    }
    case State::Approach:
    {
      if( ProxClose(kSlowDown_mm, prox) ) {
        TransitionToCreep(prox);
      }
      break;
    }
    case State::Creep:
    {
      if( ProxClose(kStop_mm, prox) ) {
        TransitionToArrived();
      } else if( !ProxClose(kSlowDown_mm + 60.0f, prox) ) {
        // whatever it was went away
        if( _dVars.proxLostSince_s < 0.0f ) {
          _dVars.proxLostSince_s = now;
        } else if( now - _dVars.proxLostSince_s > 0.5f ) {
          TransitionToWaitHand();
        }
      } else {
        _dVars.proxLostSince_s = -1.0f;
      }
      break;
    }
    case State::WaitHand:
    {
      if( _dVars.creeps < kMaxCreeps && ProxClose(kSlowDown_mm + 10.0f, prox) ) {
        TransitionToCreep(prox);
      } else if( !IsControlDelegated() ) {
        DelegateIfInControl(new PlayAnimationAction(kAnimWaitHand));
      }
      break;
    }
    case State::PickMeWait:
    {
      if( inState > kPickMeWait_s ) {
        TransitionToShrug();
      } else if( !_dVars.pleaded && inState > 0.5f * kPickMeWait_s ) {
        TransitionToPlead();
      } else if( !IsControlDelegated() ) {
        DelegateIfInControl(new PlayAnimationAction(kAnimPickMeWait));
      }
      break;
    }
    default:
      break;
  }
}

} // namespace Vector
} // namespace Anki
