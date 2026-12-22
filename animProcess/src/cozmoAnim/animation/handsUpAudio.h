/**
 * Hands-up / dodge-gun PCM follows the same lifecycle as lion-dance music.
 * vic-anim prepares the clip before the first frame, starts the speaker with
 * that frame, and stops the clip when the matching visual ends or is cut.
 */

#ifndef __Anki_Vector_HandsUpAudio_H__
#define __Anki_Vector_HandsUpAudio_H__

#include <string>

namespace Anki {
namespace Vector {

void PrepareHandsUpReadyAudio(const std::string& animName);
void StartHandsUpReadyAudio(const std::string& animName);
void StopHandsUpReadyAudio();
void EnsureHandsUpAudioService();

} // namespace Vector
} // namespace Anki

#endif
