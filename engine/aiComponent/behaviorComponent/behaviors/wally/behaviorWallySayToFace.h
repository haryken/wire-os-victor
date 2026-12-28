/**
 * File: behaviorWallySayToFace.h
 *
 * Description: WallyOS. Turn to the best face, optionally play an animation, say a line (one of "texts", picked
 *              at random, or "text"), then play an animation while the head and treads keep following that face.
 *              Optional:
 *                "choices"        list of {text|texts, preAnimName, speakAnimName, animName, animLoops}; one is
 *                                 picked at random each time (dice, coin, magic 8-ball ...)
 *                "speakAnimName"  animation played while he speaks (lift bounces while counting, the result on
 *                                 his face while he says it)
 *                "preText"        said after preAnimName, before the seek step ("Ready or not, here I come!"), with
 *                                 "preSpeakAnimName" playing while he says it
 *                "searchAnimName" with seekFace: played first (looking around); a face he sees after the search
 *                                 started counts even if he had none before (voice hide and seek)
 *                "missText"       said with missAnimName when the seek finds nobody
 *                "noTracking"     true: animName plays as it is (no head/treads following the face)
 *                "lockBodyOnCharger" true: no wheel moves while he is on the charger
 *                "{name}" in any line is the name of the face he sees ("friend" if unknown)
 *                "requireFace"    false: also runs with nobody in view (voice commands); default true
 *                "seekFace"       after the pre-animation, look for the face again; say the line only when
 *                                 he sees it, otherwise play "missAnimName" (hide and seek)
 **/

#ifndef __Engine_Behaviors_BehaviorWallySayToFace_H__
#define __Engine_Behaviors_BehaviorWallySayToFace_H__

#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"
#include "engine/aiComponent/faceSelectionComponent.h"
#include "engine/smartFaceId.h"

#include <string>
#include <vector>

namespace Anki {
namespace Vector {

class BehaviorWallySayToFace : public ICozmoBehavior
{
protected:
  friend class BehaviorFactory;
  explicit BehaviorWallySayToFace(const Json::Value& config);

public:
  virtual ~BehaviorWallySayToFace() override {}
  virtual bool WantsToBeActivatedBehavior() const override;

protected:
  virtual void GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const override;
  virtual void GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const override;
  virtual void OnBehaviorActivated() override;

private:
  struct Choice {
    std::vector<std::string> texts;
    std::string preAnimName;
    std::string speakAnimName;
    std::string animName;
    uint32_t    animLoops = 1;
    std::string thenText;           // said after animName (e.g. the "just kidding" after self-destruct)
    std::string thenSpeakAnimName;  // plays while he says thenText
    std::string preText;            // WallyOS 1.3.5: said after preAnimName, before the seek
    std::string preSpeakAnimName;
  };

  static Choice ParseChoice(const Json::Value& config, const Choice& defaults);

  SmartFaceID GetBestFace() const;
  void PlayPreAnim();
  void SeekFace();
  void SayLine();
  void PlayWhileTracking();
  void SayThen();
  void SayPreText();
  void SearchThenSeek();
  void Missed();
  std::string Fill(const std::string& line) const;
  u8 BodyLock() const;

  struct InstanceConfig {
    std::vector<Choice> choices;
    bool requireFace = true;
    bool seekFace    = false;
    std::string missAnimName;
    std::string searchAnimName;
    std::string missText;
    bool noTracking        = false;
    bool lockBodyOnCharger = false;
    FaceSelectionComponent::FaceSelectionFactorMap faceSelectionCriteria = FaceSelectionComponent::kDefaultSelectionCriteria;
  };
  struct DynamicVariables {
    SmartFaceID face;
    size_t choice = 0;
    bool onCharger = false;
    RobotTimeStamp_t searchStart_ms = 0;
  };

  InstanceConfig   _iConfig;
  DynamicVariables _dVars;
};

} // namespace Vector
} // namespace Anki

#endif
