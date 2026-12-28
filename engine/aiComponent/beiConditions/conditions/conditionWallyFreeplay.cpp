/**
 * File: conditionWallyFreeplay.cpp
 *
 * Description: Reads the Wally free-play switch about once a second.
 **/

#include "engine/aiComponent/beiConditions/conditions/conditionWallyFreeplay.h"

#include "coretech/common/engine/utils/timer.h"

#include <cstdio>
#include <cstring>

namespace Anki {
namespace Vector {

namespace {
  const char* kPath = "/data/data/com.anki.victor/persistent/wireos/wally_freeplay";
  float sCheckedAt_s = -1.0f;
  bool  sEnabled = true;

  bool ReadEnabled()
  {
    const float now_s = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
    if( (sCheckedAt_s >= 0.0f) && ((now_s - sCheckedAt_s) < 1.0f) ) {
      return sEnabled;
    }
    sCheckedAt_s = now_s;
    sEnabled = true;
    if( FILE* fp = std::fopen(kPath, "r") ) {
      char buf[16] = {};
      if( std::fgets(buf, sizeof(buf), fp) != nullptr ) {
        if( (std::strncmp(buf, "0", 1) == 0) || (std::strncmp(buf, "off", 3) == 0) ) {
          sEnabled = false;
        }
      }
      std::fclose(fp);
    }
    return sEnabled;
  }
}

ConditionWallyFreeplay::ConditionWallyFreeplay(const Json::Value& config)
  : IBEICondition(config)
{
}

bool ConditionWallyFreeplay::AreConditionsMetInternal(BehaviorExternalInterface& bei) const
{
  (void)bei;
  return ReadEnabled();
}

} // namespace
} // namespace
