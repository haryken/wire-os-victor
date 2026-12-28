/**
 * File: conditionRoomLit.h
 *
 * Description: True unless the camera's last illumination check found the room dark.
 *              Keeps the illumination check running at a low rate while the condition is in use.
 **/

#ifndef __Engine_AiComponent_BeiConditions_Conditions_ConditionRoomLit_H__
#define __Engine_AiComponent_BeiConditions_Conditions_ConditionRoomLit_H__

#include "engine/aiComponent/beiConditions/iBEICondition.h"

namespace Anki {
namespace Vector {

class ConditionRoomLit : public IBEICondition
{
public:
  explicit ConditionRoomLit(const Json::Value& config);

  virtual void GetRequiredVisionModes(std::set<VisionModeRequest>& requests) const override;

protected:
  virtual bool AreConditionsMetInternal(BehaviorExternalInterface& behaviorExternalInterface) const override;
};

} // namespace
} // namespace

#endif
