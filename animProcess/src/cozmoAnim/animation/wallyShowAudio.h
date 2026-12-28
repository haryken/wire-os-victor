/**
 * PCM for the Wild West, Formula One, and How-bad shows. The clips are not in
 * the current Wally bank, so vic-anim plays them with the matching animation
 * and stops them when that animation ends or is aborted.
 */

#ifndef __Anki_Vector_WallyShowAudio_H__
#define __Anki_Vector_WallyShowAudio_H__

#include <string>

namespace Anki {
namespace Vector {

void StartWallyShowAudio(const std::string& animName);
void StopWallyShowAudio();

} // namespace Vector
} // namespace Anki

#endif
