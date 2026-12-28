/**
 * Self-destruct screen: flashing warning, countdown, old-TV power off, then the
 * explosion flash. Drawn only while the matching self-destruct animations play.
 */

#ifndef __Anki_Vector_SelfDestructFaceFx_H__
#define __Anki_Vector_SelfDestructFaceFx_H__

#include "coretech/vision/engine/image_fwd.h"

#include <cstdint>
#include <string>

namespace Anki {
namespace Vector {

void ApplySelfDestructFaceFx(const std::string& animName, uint32_t timeMs, Vision::ImageRGB565& face);

} // namespace Vector
} // namespace Anki

#endif
