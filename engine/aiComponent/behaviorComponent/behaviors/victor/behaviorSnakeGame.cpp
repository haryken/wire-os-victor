/**
 * File: BehaviorSnakeGame.cpp
 *
 * Description: victor plays the game snake. his solver is greedy, so it eventually fails
 *
 * Wally idle keeps Anki's game and solver. The plain dev behavior stays as it was.
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/victor/behaviorSnakeGame.h"

#include "anki/cozmo/shared/cozmoConfig.h"
#include "coretech/common/engine/colorRGBA.h"
#include "coretech/common/engine/utils/timer.h"
#include "coretech/vision/engine/image.h"
#include "engine/actions/animActions.h"
#include "engine/actions/basicActions.h"
#include "engine/actions/compoundActions.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/behaviorExternalInterface.h"
#include "engine/audio/engineRobotAudioClient.h"
#include "engine/components/animationComponent.h"
#include "engine/components/battery/batteryComponent.h"
#include "engine/components/mics/micComponent.h"
#include "engine/aiComponent/behaviorComponent/behaviors/victor/snakeGame.h"
#include "engine/aiComponent/behaviorComponent/behaviors/victor/snakeGameSolver.h"
#include "clad/audio/audioEventTypes.h"
#include "util/fileUtils/fileUtils.h"
#include "util/logging/logging.h"

#include <cstdlib>
#include <ctime>

namespace Anki {
namespace Vector {
  
namespace {
  unsigned int kTicksPerGameUpdate = 1;
  unsigned int kScalingFactor = 2*2;

  const char* kWallyIdleKey     = "wallyIdle";
  const char* kMaxGameKey       = "maxGame_s";
  const char* kQuietBeforeKey   = "quietBefore_s";
  const char* kMinGapKey        = "minGap_s";
  const char* kAnimGetIn        = "anim_wally_snake_getin_01";
  const char* kAnimWin          = "anim_wally_snake_win_01";
  const char* kAnimOk           = "anim_wally_snake_ok_01";
  const char* kAnimLose         = "anim_wally_snake_lose_01";
  const uint32_t kSnakeScoreEvent = 53620599u;
  const int   kGoodScore = 20;
  const int   kOkScore = 6;
  const float kLiftMoveGap_s = 0.45f;
  const char* kBestFile = "/data/data/com.anki.victor/persistent/wally/snake_best";
  float sNextAllowed_s = 900.0f;
  const char* kNextFile = "/data/data/com.anki.victor/persistent/wally/snake_next";
  const double kClockValid = 1.7e9;
  bool   sNextWallLoaded = false;
  double sNextWall = 0.0;

  double WallNow() { return static_cast<double>( std::time(nullptr) ); }

  bool WallGapOver(float minGap_s)
  {
    if( !sNextWallLoaded ) {
      sNextWallLoaded = true;
      const std::string str = Util::FileUtils::ReadFile( kNextFile );
      if( !str.empty() ) {
        sNextWall = std::atof( str.c_str() );
      }
    }
    const double now = WallNow();
    if( now < kClockValid ) {
      return false;
    }
    return (now >= sNextWall) || (sNextWall - now > minGap_s);
  }

  void SaveWallNext(float minGap_s)
  {
    const double now = WallNow();
    if( now < kClockValid ) {
      return;
    }
    sNextWall = now + minGap_s;
    Util::FileUtils::CreateDirectory( "/data/data/com.anki.victor/persistent/wally", false, true );
    Util::FileUtils::WriteFile( kNextFile, std::to_string( static_cast<long long>(sNextWall) ) );
  }

  using AMD_GE_GE = AudioMetaData::GameEvent::GenericEvent;
  using AMD_GOT = AudioMetaData::GameObjectType;

  float Now() { return BaseStationTimer::getInstance()->GetCurrentTimeInSeconds(); }
}

BehaviorSnakeGame::BehaviorSnakeGame(const Json::Value& config)
 : ICozmoBehavior(config)
{
  _iConfig.wallyIdle     = config.get(kWallyIdleKey, false).asBool();
  _iConfig.maxGame_s     = config.get(kMaxGameKey, _iConfig.maxGame_s).asFloat();
  _iConfig.quietBefore_s = config.get(kQuietBeforeKey, _iConfig.quietBefore_s).asFloat();
  _iConfig.minGap_s      = config.get(kMinGapKey, _iConfig.minGap_s).asFloat();
}

BehaviorSnakeGame::~BehaviorSnakeGame()
{
}

void BehaviorSnakeGame::GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const
{
  expectedKeys.insert( kWallyIdleKey );
  expectedKeys.insert( kMaxGameKey );
  expectedKeys.insert( kQuietBeforeKey );
  expectedKeys.insert( kMinGapKey );
}

bool BehaviorSnakeGame::WantsToBeActivatedBehavior() const
{
  if( !_iConfig.wallyIdle ) {
    return true;
  }
  const float now = Now();
  if( (now < sNextAllowed_s) || !WallGapOver(_iConfig.minGap_s) ) {
    return false;
  }
  const float lastVoice = GetBEI().GetMicComponent().GetLastVoiceCommandTime();
  if( (lastVoice >= 0.0f) && (now - lastVoice < _iConfig.quietBefore_s) ) {
    return false;
  }
  if( GetBEI().GetRobotInfo().GetBatteryComponent().IsBatteryLow() ) {
    return false;
  }
  return true;
}

void BehaviorSnakeGame::GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const
{
  modifiers.wantsToBeActivatedWhenOnCharger = true;
  modifiers.wantsToBeActivatedWhenOffTreads = false;
  modifiers.behaviorAlwaysDelegates = false;
}

void BehaviorSnakeGame::GetAllDelegates(std::set<IBehavior*>& delegates) const
{
}

void BehaviorSnakeGame::OnBehaviorActivated()
{
  _dVars = DynamicVariables();
  _dVars.start_s = Now();

  if( _iConfig.wallyIdle ) {
    sNextAllowed_s = _dVars.start_s + _iConfig.minGap_s;
    SaveWallNext(_iConfig.minGap_s);
    PRINT_NAMED_WARNING("BehaviorSnakeGame.WallyStart", "playing snake (on charger %d)",
                        GetBEI().GetRobotInfo().IsOnChargerContacts());
    auto* getIn = new CompoundActionSequential();
    getIn->AddAction( new PlayAnimationAction( kAnimGetIn ), true );
    getIn->AddAction( new MoveHeadToAngleAction( M_PI/4 ), true );
    DelegateIfInControl(getIn, [this](ActionResult result) { StartGame(); });
    return;
  }

  auto* action = new MoveHeadToAngleAction( M_PI/4 );
  DelegateIfInControl(action, [this](ActionResult result) { StartGame(); });
}

void BehaviorSnakeGame::StartGame()
{
  auto& rng = GetBEI().GetRNG();

  unsigned int initLength = 10;

  unsigned int snakeWidth = (FACE_DISPLAY_WIDTH - 2*kScalingFactor)/kScalingFactor;
  unsigned int snakeHeight = (FACE_DISPLAY_HEIGHT - 2*kScalingFactor)/kScalingFactor;

  _dVars.image.reset( new Vision::Image( FACE_DISPLAY_HEIGHT, FACE_DISPLAY_WIDTH, NamedColors::BLACK ) );
  _dVars.game.reset( new SnakeGame( snakeWidth, snakeHeight, initLength, rng ) );
  const float probMistakePerLength = 0.001f;
  _dVars.solver.reset( new SnakeGameSolver( *_dVars.game.get(), 0.0f, probMistakePerLength, 0.0f, rng ) );
  _dVars.start_s = Now();
}

void BehaviorSnakeGame::OnBehaviorDeactivated()
{
  if( _iConfig.wallyIdle ) {
    PRINT_NAMED_WARNING("BehaviorSnakeGame.WallyStop", "score %d after %.0f s", _dVars.points, Now() - _dVars.start_s);
  }
}

void BehaviorSnakeGame::BehaviorUpdate()
{
  if( !IsActivated() ) {
    return;
  }
  if( _dVars.image == nullptr ) {
    return;
  }
  if( _dVars.lost ) {
    return;
  }

  auto& image = *_dVars.image.get();

  ++_dVars.gameTicks;
  if( _dVars.gameTicks >= kTicksPerGameUpdate ) {
    _dVars.gameTicks = 0;

    _dVars.game->Update();

    if( _dVars.game->GameOver() ) {
      EndGame( "lost" );
      return;
    }
    if( _iConfig.wallyIdle && (Now() - _dVars.start_s > _iConfig.maxGame_s) ) {
      EndGame( "time" );
      return;
    }

    if( _iConfig.wallyIdle && (_dVars.game->GetScore() != _dVars.points) ) {
      _dVars.points = _dVars.game->GetScore();
      GetBEI().GetRobotAudioClient().PostEvent( static_cast<AMD_GE_GE>(kSnakeScoreEvent), AMD_GOT::Behavior );
    }

    auto oldDirection = _dVars.game->GetDirection();
    _dVars.solver->ChooseAndApplyMove();
    auto newDirection = _dVars.game->GetDirection();

    if( oldDirection != newDirection ) {
      AnimateDirection( static_cast<uint8_t>(newDirection) );
    }

    image = Vision::Image( FACE_DISPLAY_HEIGHT, FACE_DISPLAY_WIDTH, NamedColors::BLACK );
    DrawGame( image );
  }

  GetBEI().GetAnimationComponent().DisplayFaceImage( image, 1.0f, true );
}

void BehaviorSnakeGame::EndGame( const char* why )
{
  _dVars.lost = true;
  CancelDelegates(false);

  if( !_iConfig.wallyIdle ) {
    auto* newAction = new TriggerLiftSafeAnimationAction( AnimationTrigger::AudioOnlyHuh );
    DelegateIfInControl(newAction, [this](ActionResult result) {
      CancelSelf();
    });
    return;
  }

  int best = 0;
  const std::string bestStr = Util::FileUtils::ReadFile( kBestFile );
  if( !bestStr.empty() ) {
    best = std::atoi( bestStr.c_str() );
  }
  const bool newBest = (_dVars.points > best) && (_dVars.points >= kOkScore);
  if( _dVars.points > best ) {
    Util::FileUtils::CreateDirectory( "/data/data/com.anki.victor/persistent/wally", false, true );
    Util::FileUtils::WriteFile( kBestFile, std::to_string(_dVars.points) );
  }

  const char* anim = kAnimLose;
  if( newBest || (_dVars.points >= kGoodScore) ) {
    anim = kAnimWin;
  } else if( _dVars.points >= kOkScore ) {
    anim = kAnimOk;
  }
  PRINT_NAMED_WARNING("BehaviorSnakeGame.WallyEnd", "%s: score %d (best %d) -> %s", why, _dVars.points, best, anim);
  DelegateIfInControl(new PlayAnimationAction( anim ), [this](ActionResult result) {
    CancelSelf();
  });
}

void BehaviorSnakeGame::DrawGame( Vision::Image& image ) const
{
  if( !ANKI_VERIFY(_dVars.game != nullptr, "", "") )
  {
    return;
  }

  const auto& game = *_dVars.game.get();

  int height = image.GetNumRows();
  int width = image.GetNumCols();
  if( !ANKI_VERIFY( (width == kScalingFactor*(2+game.GetWidth())) && (height == kScalingFactor*(2+game.GetHeight())) ,
                    "",
                    "") )
  {
    return;
  }

  auto* pImg = image.GetRawDataPointer();

  auto setImg = [pImg,width](int i, int j, u8 value) {
    *(pImg + (j*width) + i) = value;
  };

  for( int j=0; j<height; ++j ) {
    for( int i=0; i<width; ++i ) {
      unsigned int snakeI = (i-1)/kScalingFactor;
      unsigned int snakeJ = (j-1)/kScalingFactor;
      if( i<kScalingFactor || j<kScalingFactor || i>=width-kScalingFactor || j>=height-kScalingFactor ) {
        setImg(i,j, 255);
        continue;
      }
      if( game.GetSnake().IsSnakeAt(snakeI, snakeJ) ) {
        setImg(i,j, 255);
      } else if( game.GetFood().x == snakeI && game.GetFood().y == snakeJ ) {
        setImg(i,j, 255);
      }
    }
  }
}

void BehaviorSnakeGame::AnimateDirection( uint8_t directionInt )
{
  auto direction = static_cast<SnakeGame::Direction>(directionInt);

  if( _iConfig.wallyIdle ) {
    const float now = Now();
    if( now < _dVars.nextLiftMove_s ) {
      return;
    }
    _dVars.nextLiftMove_s = now + kLiftMoveGap_s;
    _dVars.liftUp = !_dVars.liftUp;
    auto* liftAction = new MoveLiftToHeightAction( _dVars.liftUp ? 42.0f : 32.0f );
    CancelDelegates(false);
    DelegateIfInControl(liftAction);
    return;
  }

  if( (direction == SnakeGame::Direction::LEFT)
      || (direction == SnakeGame::Direction::RIGHT) )
  {
    float degrees = 0.0f;
    if( direction == SnakeGame::Direction::LEFT ) {
      degrees = -10.f;
    } else {
      degrees = 10.f;
    }
    auto turnAction = new TurnInPlaceAction( DEG_TO_RAD(degrees), false );
    turnAction->SetAccel(MAX_BODY_ROTATION_ACCEL_RAD_PER_SEC2);
    turnAction->SetMaxSpeed(MAX_BODY_ROTATION_SPEED_RAD_PER_SEC);
    CancelDelegates();
    DelegateIfInControl(turnAction);
  } else {
    IAction* liftAction;
    if( direction == SnakeGame::Direction::UP ) {
      liftAction = new MoveLiftToHeightAction(10.0f);
    } else {
      liftAction = new MoveLiftToHeightAction(MoveLiftToHeightAction::Preset::LOW_DOCK);
    }
    CancelDelegates();
    DelegateIfInControl(liftAction);
  }
}

}
}
