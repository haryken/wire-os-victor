/**
 * Formula One screen: streaks rush past behind the live eyes, with a flash on
 * each gear shift. Drawn only while anim_wally_f1_01 is playing.
 */

#ifndef __Anki_Vector_F1FaceFx_H__
#define __Anki_Vector_F1FaceFx_H__

#include "coretech/vision/engine/image_fwd.h"

#include <cstdint>
#include <string>

namespace Anki {
namespace Vector {

void ApplyF1FaceFx(const std::string& animName, uint32_t timeMs, Vision::ImageRGB565& face);

} // namespace Vector
} // namespace Anki

#endif
