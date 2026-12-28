/**
 * File: behaviorSnakeGame.h
 *
 * Description: victor plays the game snake. his solver is greedy, so it eventually fails
 *
 * Wally idle: rare free-play game on his screen, no wheels, score blips, endings by score.
 **/

#ifndef __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorSnakeGame__
#define __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorSnakeGame__

#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"

namespace Anki {

namespace Vision {
class Image;
}
  
namespace Vector {
  
class SnakeGame;
class SnakeGameSolver;

class BehaviorSnakeGame : public ICozmoBehavior
{
public: 
  virtual ~BehaviorSnakeGame();

protected:

  friend class BehaviorFactory;
  explicit BehaviorSnakeGame(const Json::Value& config);  

  virtual void GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const override;
  virtual void GetAllDelegates(std::set<IBehavior*>& delegates) const override ;
  virtual void GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const override;
  
  virtual bool WantsToBeActivatedBehavior() const override;
  virtual void OnBehaviorActivated() override;
  virtual void OnBehaviorDeactivated() override;
  virtual void BehaviorUpdate() override;

private:
  
  void StartGame();
  void DrawGame( Vision::Image& image ) const;
  void AnimateDirection( uint8_t direction );
  void EndGame( const char* why );

  struct InstanceConfig {
    bool  wallyIdle = false;
    float maxGame_s = 75.0f;
    float quietBefore_s = 180.0f;
    float minGap_s = 3600.0f;
  };

  struct DynamicVariables {
    std::unique_ptr<Vision::Image> image;
    std::unique_ptr<SnakeGame> game;
    std::unique_ptr<SnakeGameSolver> solver;
    unsigned int gameTicks = 0;
    bool lost = false;
    int  points = 0;
    float start_s = 0.0f;
    float nextLiftMove_s = 0.0f;
    bool  liftUp = false;
  };

  InstanceConfig _iConfig;
  DynamicVariables _dVars;
  
};

}
}

#endif
