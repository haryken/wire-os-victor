/**
 * File: conditionRoomLit.cpp
 *
 * Description: True unless the camera last saw a darkened room.
 **/

#include "engine/aiComponent/beiConditions/conditions/conditionRoomLit.h"

#include "clad/types/imageTypes.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/behaviorExternalInterface.h"
#include "engine/components/visionComponent.h"
#include "engine/components/visionScheduleMediator/iVisionModeSubscriber.h"

namespace Anki {
namespace Vector {

ConditionRoomLit::ConditionRoomLit(const Json::Value& config)
  : IBEICondition(config)
{
}

void ConditionRoomLit::GetRequiredVisionModes(std::set<VisionModeRequest>& requests) const
{
  requests.insert({ VisionMode::Illumination, EVisionUpdateFrequency::Low });
}

bool ConditionRoomLit::AreConditionsMetInternal(BehaviorExternalInterface& bei) const
{
  if( !bei.HasVisionComponent() ) {
    return true;
  }
  return bei.GetVisionComponent().GetLastIlluminationState() != IlluminationState::Darkened;
}

} // namespace
} // namespace
