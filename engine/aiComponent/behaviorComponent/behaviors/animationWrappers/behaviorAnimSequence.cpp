/**
 * File: behaviorAnimSequence
 *
 * Author: Mark Wesley
 * Created: 11/03/15
 *
 * Description: Simple Behavior to play an animation
 *
 * Copyright: Anki, Inc. 2015
 *
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/animationWrappers/behaviorAnimSequence.h"
#include "engine/aiComponent/behaviorComponent/behaviors/dispatch/helpers/wallyRecall.h"

#include "coretech/common/engine/utils/timer.h"
#include "engine/actions/animActions.h"
#include "engine/aiComponent/behaviorComponent/behaviorContainer.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/behaviorExternalInterface.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/aiComponent/behaviorComponent/behaviorTypesWrapper.h"
#include "engine/aiComponent/behaviorComponent/userIntentComponent.h"
#include "engine/aiComponent/behaviorComponent/userIntents.h"
#include "util/cladHelpers/cladFromJSONHelpers.h"
#include "util/logging/logging.h"
#include "util/random/randomGenerator.h"

#include <cstdio>

namespace Anki {
namespace Vector {
  
using namespace ExternalInterface;
  
namespace{
const char* kAnimTriggerKey = "animTriggers";
const char* kAnimNamesKey   = "animNames";
const char* kLoopsKey       = "num_loops";
const char* kTracksToLock   = "tracksToLock";
const char* kRenderInEyeHue = "renderInEyeHue";
const char* kOwnCooldownKey = "ownCooldown_s";
const char* kLockOnChargerOnlyKey = "lockTracksOnChargerOnly";
const char* kListenAfterKey = "listenAfter";

bool MicMuted()
{
  char c = '0';
  if( FILE* fp = fopen("/tmp/wally_mic_muted", "r") ) {
    c = (char)fgetc(fp);
    fclose(fp);
  }
  return c == '1';
}
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorAnimSequence::InstanceConfig::InstanceConfig() :
  numLoops(0),
  tracksToLock(static_cast<u8>(AnimTrackFlag::NO_TRACKS)),
  renderInEyeHue(true)
{

}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorAnimSequence::DynamicVariables::DynamicVariables() :
  sequenceLoopsDone(0)
{

}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorAnimSequence::BehaviorAnimSequence(const Json::Value& config)
: ICozmoBehavior(config)
{
  // load anim triggers, if they exist
  for (const auto& trigger : config[kAnimTriggerKey])
  {
    _iConfig.animTriggers.push_back(AnimationTriggerFromString(trigger.asString()));
  }

  // load animations by name, if they exist
  for (const auto& animName : config[kAnimNamesKey])
  {
    _iConfig.animationNames.emplace_back( animName.asString() );
  }
  
  DEV_ASSERT_MSG(_iConfig.animTriggers.empty() != _iConfig.animationNames.empty(),
                 "BehaviorAnimSequence.Ctor.InvalidConfig",
                 "Behavior '%s' invalid config. Must specify either animations or triggers, but not both",
                 GetDebugLabel().c_str());

  // load loop count
  _iConfig.numLoops = config.get(kLoopsKey, 1).asInt();
  
  _iConfig.tracksToLock = (u8)AnimTrackFlag::NO_TRACKS;
  if( !config[kTracksToLock].isNull() ) {
    for( const auto& trackStr : config[kTracksToLock] ) {
      if( ANKI_VERIFY(trackStr.isString(), "BehaviorAnimSequence.Ctor.TrackNotString", "Must be array of track strings" ) ) {
        AnimTrackFlag flag = AnimTrackFlag::NO_TRACKS;
        if( ANKI_VERIFY( AnimTrackFlagFromString(trackStr.asString(), flag),
                         "BehaviorAnimSequence.Ctor.InvalidTrack",
                         "Track '%s' is not a track", trackStr.asString().c_str() ) )
        {
          _iConfig.tracksToLock = _iConfig.tracksToLock | static_cast<u8>(flag);
        }
      }
    }
  }

  _iConfig.renderInEyeHue = config.get(kRenderInEyeHue, true).asBool();
  _iConfig.ownCooldown_s = config.get(kOwnCooldownKey, 0.0f).asFloat();
  _iConfig.lockOnChargerOnly = config.get(kLockOnChargerOnlyKey, false).asBool();
  const Json::Value& listen = config[kListenAfterKey];
  if( listen.isObject() ) {
    _iConfig.listenPromptID   = listen.get("prompt", "").asString();
    _iConfig.listenIntent     = listen.get("intent", "").asString();
    _iConfig.listenResponseID = listen.get("response", "").asString();
  }
}

void BehaviorAnimSequence::InitBehavior()
{
  if( _iConfig.listenPromptID.empty() ) {
    return;
  }
  const auto& bc = GetBEI().GetBehaviorContainer();
  _iConfig.listenPrompt   = bc.FindBehaviorByID( BehaviorTypesWrapper::BehaviorIDFromString(_iConfig.listenPromptID) );
  _iConfig.listenResponse = bc.FindBehaviorByID( BehaviorTypesWrapper::BehaviorIDFromString(_iConfig.listenResponseID) );
  ANKI_VERIFY( _iConfig.listenPrompt != nullptr && _iConfig.listenResponse != nullptr &&
               UserIntentTagFromString(_iConfig.listenIntent) != UserIntentTag::INVALID,
               "BehaviorAnimSequence.InitBehavior.BadListenAfter", "%s: listenAfter needs prompt, intent and response",
               GetDebugLabel().c_str() );
}

void BehaviorAnimSequence::GetAllDelegates(std::set<IBehavior*>& delegates) const
{
  if( _iConfig.listenPrompt != nullptr )   { delegates.insert(_iConfig.listenPrompt.get()); }
  if( _iConfig.listenResponse != nullptr ) { delegates.insert(_iConfig.listenResponse.get()); }
}

void BehaviorAnimSequence::ListenAfter()
{
  if( _iConfig.listenPrompt == nullptr || _iConfig.listenResponse == nullptr || MicMuted() ) {
    return;
  }
  if( !_iConfig.listenPrompt->WantsToBeActivated() ) {
    return;
  }
  PRINT_NAMED_WARNING("WallyListenAfter.Start", "%s: listening for %s", GetDebugLabel().c_str(), _iConfig.listenIntent.c_str());
  DelegateIfInControl(_iConfig.listenPrompt.get(), &BehaviorAnimSequence::OnListenDone);
}

void BehaviorAnimSequence::OnListenDone()
{
  UserIntentComponent& uic = GetBehaviorComp<UserIntentComponent>();
  const UserIntentTag tag = UserIntentTagFromString(_iConfig.listenIntent);
  const bool heard = uic.IsUserIntentPending(tag);
  PRINT_NAMED_WARNING("WallyListenAfter.Done", "%s: %s", GetDebugLabel().c_str(), heard ? "heard it" : "nothing");
  if( heard && _iConfig.listenResponse->WantsToBeActivated() ) {
    DelegateIfInControl(_iConfig.listenResponse.get(), [this]() { CancelSelf(); });
    return;
  }
  CancelSelf();
}

void BehaviorAnimSequence::OnAnimationsComplete()
{
  ListenAfter();
  if( !IsControlDelegated() ) {
    CancelSelf();
  }
}
  
  
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorAnimSequence::GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const
{
  const char* list[] = {
    kAnimTriggerKey,
    kAnimNamesKey,
    kLoopsKey,
    kTracksToLock,
    kRenderInEyeHue,
    kOwnCooldownKey,
    kLockOnChargerOnlyKey,
    kListenAfterKey,
  };
  expectedKeys.insert( std::begin(list), std::end(list) );
}
  
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
BehaviorAnimSequence::~BehaviorAnimSequence()
{
}
 
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorAnimSequence::WantsToBeActivatedBehavior() const
{
  const bool hasAnims = !_iConfig.animTriggers.empty() || !_iConfig.animationNames.empty();
  if( _iConfig.ownCooldown_s > 0.0f ) {
    const float now_s = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
    if( !_ownRecalled ) {
      const float remaining_s = WallyRecall::Remaining_s( "anim/" + GetDebugLabel() );
      if( remaining_s >= 0.0f ) {
        _ownRecalled = true;
        if( now_s + remaining_s > _ownUntil_s ) { _ownUntil_s = now_s + remaining_s; }
      }
    }
    if( now_s < _ownUntil_s ) {
      return false;
    }
  }
  return hasAnims && WantsToBeActivatedAnimSeqInternal();
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorAnimSequence::OnBehaviorActivated()
{
  if( _iConfig.ownCooldown_s > 0.0f ) {
    _ownUntil_s = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds() + _iConfig.ownCooldown_s;
    WallyRecall::SetRemaining( "anim/" + GetDebugLabel(), _iConfig.ownCooldown_s );
  }
  StartPlayingAnimations();
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorAnimSequence::StartPlayingAnimations()
{
  if(IsSequenceLoop()){
    _dVars.sequenceLoopsDone = 0;    
    StartSequenceLoop();
  }else{
    IActionRunner* action = GetAnimationAction();    
    DelegateIfInControl(action, [this]() {
      CallToListeners();
      ListenAfter();
      if( !IsControlDelegated() ) {
        CancelSelf();
      }
    });
  }
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorAnimSequence::StartSequenceLoop()
{
  // if not done, start another sequence
  if ( _iConfig.numLoops == 0 ||
       _dVars.sequenceLoopsDone < _iConfig.numLoops)
  {
    IActionRunner* action = GetAnimationAction();
    // count already that the loop is done for the next time
    ++_dVars.sequenceLoopsDone;
    // start it and come back here next time to check for more loops
    DelegateIfInControl(action, [this]() {
        CallToListeners();
        StartSequenceLoop();
      });
  } else {
    OnAnimationsComplete();
  }
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
IActionRunner* BehaviorAnimSequence::GetAnimationAction()
{
  u32 numLoops = _iConfig.numLoops; 
  if(IsSequenceLoop()){
    numLoops = 1; // just one loop per animation, so we can loop the entire sequence together
  }

  const bool interruptRunning = true;
  const u8 tracksToLock = GetTracksToLock();
  
  // create sequence with all triggers
  CompoundActionSequential* sequenceAction = new CompoundActionSequential();
  for (AnimationTrigger trigger : _iConfig.animTriggers) {
    ReselectingLoopAnimationAction* playAnim = new ReselectingLoopAnimationAction(trigger,
                                                           numLoops,
                                                           interruptRunning,
                                                           tracksToLock);
    playAnim->SetRenderInEyeHue(_iConfig.renderInEyeHue);
    sequenceAction->AddAction(playAnim);
  }

  for (const auto& entry : _iConfig.animationNames) {
    std::string name = entry;
    if( entry.find('|') != std::string::npos ) {
      std::vector<std::string> alts;
      size_t start = 0;
      size_t bar;
      while( (bar = entry.find('|', start)) != std::string::npos ) {
        alts.push_back(entry.substr(start, bar - start));
        start = bar + 1;
      }
      alts.push_back(entry.substr(start));
      name = alts[ GetRNG().RandInt( (int)alts.size() ) ];
    }
    PlayAnimationAction* playAnim = new PlayAnimationAction(name,
                                                numLoops,
                                                interruptRunning,
                                                tracksToLock);
    playAnim->SetRenderInEyeHue(_iConfig.renderInEyeHue);
    sequenceAction->AddAction(playAnim);
  }
  return sequenceAction;
}


// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool BehaviorAnimSequence::IsSequenceLoop()
{
  return (_iConfig.animTriggers.size() > 1) || 
         (_iConfig.animationNames.size() > 1);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorAnimSequence::AddListener(ISubtaskListener* listener)
{
  _dVars.listeners.insert(listener);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void BehaviorAnimSequence::CallToListeners()
{
  for(auto& listener : _dVars.listeners)
  {
    listener->AnimationComplete();
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
u8 BehaviorAnimSequence::GetTracksToLock() const
{
  if( _iConfig.lockOnChargerOnly && !GetBEI().GetRobotInfo().IsOnChargerContacts() ) {
    return static_cast<u8>(AnimTrackFlag::NO_TRACKS);
  }
  return _iConfig.tracksToLock;
}


} // namespace Vector
} // namespace Anki
