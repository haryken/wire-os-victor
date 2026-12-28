/**
 * Dog and cat imitation sounds. The pet-detection animations still post the
 * original Cozmo event IDs, which are absent from the current Vector banks.
 * vic-anim plays the matching PCM when those events fire.
 */

#ifndef __Anki_Vector_PetAudio_H__
#define __Anki_Vector_PetAudio_H__

#include <cstdint>

namespace Anki {
namespace Vector {

// Returns true when eventId is a dog/cat imitation event and playback was started
// or intentionally skipped. Other animation events are left to the sound banks.
bool PlayPetAudioEvent(uint32_t eventId);
void StopPetAudio();

} // namespace Vector
} // namespace Anki

#endif
