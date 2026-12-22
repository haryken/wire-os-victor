/**
 * Christmas-song music follows the Christmas animation the same way lion
 * dance audio follows its clip: vic-anim starts the PCM when
 * anim_voice_merry_christmas_01 starts, and stops it when that animation
 * ends or is aborted.
 */

#ifndef __Anki_Vector_ChristmasAudio_H__
#define __Anki_Vector_ChristmasAudio_H__

#include <string>

namespace Anki {
namespace Vector {

void PrepareChristmasAudio(const std::string& animName);
void StartChristmasAudio(const std::string& animName);
void StopChristmasAudio();

} // namespace Vector
} // namespace Anki

#endif
