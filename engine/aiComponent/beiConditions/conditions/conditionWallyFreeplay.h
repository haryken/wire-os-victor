/**
 * File: conditionWallyFreeplay.h
 *
 * Description: True while the bot-settings switch for Wally free-play moments is on.
 *              The web UI writes persistent/wireos/wally_freeplay. Missing file means on.
 **/

#ifndef __Engine_AiComponent_BeiConditions_Conditions_ConditionWallyFreeplay_H__
#define __Engine_AiComponent_BeiConditions_Conditions_ConditionWallyFreeplay_H__

#include "engine/aiComponent/beiConditions/iBEICondition.h"

namespace Anki {
namespace Vector {

class ConditionWallyFreeplay : public IBEICondition
{
public:
  explicit ConditionWallyFreeplay(const Json::Value& config);

protected:
  virtual bool AreConditionsMetInternal(BehaviorExternalInterface& behaviorExternalInterface) const override;
};

} // namespace
} // namespace

#endif
