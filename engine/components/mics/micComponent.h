/***********************************************************************************************************************
 *
 *  MicComponent
 *  Victor / Engine
 *
 *  Created by Jarrod Hatfield on 4/4/2018
 *
 *  Description
 *  + Component to access mic data and to interface with playback and recording
 *
 **********************************************************************************************************************/

#ifndef __Engine_Components_MicComponent_H_
#define __Engine_Components_MicComponent_H_

#include "engine/robotComponents_fwd.h"
#include "util/entityComponent/iDependencyManagedComponent.h"
#include "clad/cloud/mic.h"


namespace Anki {
namespace Vector {

class MicDirectionHistory;
class VoiceMessageSystem;
class Robot;

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
class MicComponent : public IDependencyManagedComponent<RobotComponentID>
{
public:

  MicComponent();
  ~MicComponent();

  
  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  // IDependencyManagedComponent functions

  virtual void InitDependent( Vector::Robot* robot, const RobotCompMap& dependentComps ) override;
  virtual void GetInitDependencies( RobotCompIDSet& dependencies ) const override;
  virtual void GetUpdateDependencies( RobotCompIDSet& dependencies ) const override {};


  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  // Component API

  MicDirectionHistory& GetMicDirectionHistory() { return *_micHistory; }
  const MicDirectionHistory& GetMicDirectionHistory() const { return *_micHistory; }

  VoiceMessageSystem& GetVoiceMessageSystem() { return *_messageSystem; }
  const VoiceMessageSystem& GetVoiceMessageSystem() const { return *_messageSystem; }

  // set / get the fullness of the audio processing buffer on the robot (float from 0 to 1)
  void  SetBufferFullness(float val);
  float GetBufferFullness() const { return _fullness; }

  // Where the last voice command came from (world heading, rad) and when (engine time, s).
  void  SetLastVoiceHeading(float heading_rad, float time_s) { _voiceHeading_rad = heading_rad; _voiceHeadingTime_s = time_s; }
  bool  GetLastVoiceHeading(float now_s, float maxAge_s, float& heading_rad) const {
    if( _voiceHeadingTime_s < 0.0f || (now_s - _voiceHeadingTime_s) > maxAge_s ) { return false; }
    heading_rad = _voiceHeading_rad;
    return true;
  }
  // Engine time (s) of the last voice command, or -1 if none since boot.
  float GetLastVoiceCommandTime() const { return _voiceHeadingTime_s; }

private:

  // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  // Member Data
  MicDirectionHistory*      _micHistory;
  VoiceMessageSystem*       _messageSystem;
  Robot*                    _robot;
  float                     _fullness;
  float                     _voiceHeading_rad = 0.0f;
  float                     _voiceHeadingTime_s = -1.0f;
  
};

} // namespace Vector
} // namespace Anki

#endif // __Engine_Components_MicComponent_H_
