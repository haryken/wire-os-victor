/**
 * File: wallyPerson.h
 *
 * Description: WallyOS. Small helpers shared by Wally's "find the person" behaviours (come to my hand, look at
 *              the person before a photo): the most recently seen face and where the last voice command came from.
 **/

#ifndef __Engine_Behaviors_WallyPerson_H__
#define __Engine_Behaviors_WallyPerson_H__

#include "coretech/common/engine/math/pose.h"
#include "coretech/common/engine/utils/timer.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/behaviorExternalInterface.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/components/mics/micComponent.h"
#include "engine/faceWorld.h"
#include "engine/smartFaceId.h"

#include <cmath>

namespace Anki {
namespace Vector {
namespace WallyPerson {

inline float Now_s() { return BaseStationTimer::getInstance()->GetCurrentTimeInSeconds(); }

// Distance (on the floor) from the robot to a face, mm; < 0 if the face is not in the robot's current frame.
inline float FaceDistance_mm(BehaviorExternalInterface& bei, const Vision::TrackedFace& face)
{
  Pose3d wrtRobot;
  if( !face.GetHeadPose().GetWithRespectTo(bei.GetRobotInfo().GetPose(), wrtRobot) ) {
    return -1.0f;
  }
  return std::hypot(wrtRobot.GetTranslation().x(), wrtRobot.GetTranslation().y());
}

// The most recently seen face (seen within maxAge_ms). namedOnly: only faces he knows by name.
inline bool RecentFace(BehaviorExternalInterface& bei, u32 maxAge_ms, bool namedOnly, SmartFaceID& out,
                       float* dist_mm = nullptr)
{
  const auto& faceWorld = bei.GetFaceWorld();
  const RobotTimeStamp_t lastImage = bei.GetRobotInfo().GetLastImageTimeStamp();
  const RobotTimeStamp_t since = ((u32)lastImage > maxAge_ms) ? (RobotTimeStamp_t)((u32)lastImage - maxAge_ms) : 0;
  bool found = false;
  TimeStamp_t newest = 0;
  for( const auto& id : faceWorld.GetSmartFaceIDs(since) ) {
    const Vision::TrackedFace* face = faceWorld.GetFace(id);
    if( face == nullptr || (namedOnly && !face->HasName()) ) {
      continue;
    }
    if( !found || face->GetTimeStamp() > newest ) {
      const float d = FaceDistance_mm(bei, *face);
      if( d < 0.0f ) {
        continue;
      }
      found = true;
      newest = face->GetTimeStamp();
      out = id;
      if( dist_mm != nullptr ) {
        *dist_mm = d;
      }
    }
  }
  return found;
}

// World heading (rad) the last voice command came from, if it was heard within maxAge_s.
inline bool VoiceHeading(BehaviorExternalInterface& bei, float maxAge_s, float& heading_rad)
{
  return bei.GetMicComponent().GetLastVoiceHeading(Now_s(), maxAge_s, heading_rad);
}

// How far (rad, signed) he would have to turn to face a world heading.
inline float TurnTo(BehaviorExternalInterface& bei, float heading_rad)
{
  const Radians current = bei.GetRobotInfo().GetPose().GetRotationAngle<'Z'>();
  return (Radians(heading_rad) - current).ToFloat();
}

} // namespace WallyPerson
} // namespace Vector
} // namespace Anki

#endif
