/**
 * Lion-dance music follows the lion animation the same way singing and
 * Happy New Year audio follow theirs: vic-anim starts the clip when
 * anim_voice_lion_dance_01 starts, and stops it when that animation ends
 * or is aborted.
 */

#ifndef __Anki_Vector_LionDanceAudio_H__
#define __Anki_Vector_LionDanceAudio_H__

#include <string>

namespace Anki {
namespace Vector {

void PrepareLionDanceAudio(const std::string& animName);
void StartLionDanceAudio(const std::string& animName);
void StopLionDanceAudio();

} // namespace Vector
} // namespace Anki

#endif
