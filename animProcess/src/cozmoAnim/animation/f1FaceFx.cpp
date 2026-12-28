/**
 * Formula One speed screen, adapted from the WallyOS face effect.
 * Streaks use the current eye colour and stay behind the lit eyes.
 */

#include "cozmoAnim/animation/f1FaceFx.h"

#include "cannedAnimLib/proceduralFace/proceduralFace.h"
#include "coretech/common/engine/colorRGBA.h"
#include "coretech/common/shared/math/point.h"
#include "coretech/vision/engine/image.h"

#include <algorithm>
#include <cmath>

namespace Anki {
namespace Vector {
namespace {

constexpr const char* kF1Anim = "anim_wally_f1_01";
constexpr int kShifts[] = {2280, 2890, 3840, 5090, 7030, 9770, 12050, 13000};
constexpr int kLiftMs = 14280;
constexpr int kDurMs = 15480;
constexpr float kVX = 92.f;
constexpr float kVY = 44.f;

float Clamp01(float x)
{
  return x < 0.f ? 0.f : (x > 1.f ? 1.f : x);
}

float Lerp(float a, float b, float p)
{
  return a + (b - a) * p;
}

struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed) : s(seed | 1u) {}
  uint32_t Next()
  {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  float Unit() { return (Next() & 0xFFFF) / 65535.f; }
};

struct Streak {
  float ang;
  float r;
  float k;
};

uint32_t gInstance = 0;
int gLastT = 0;
float gPhase = 0.f;
Streak gStreaks[34];
Rng gRng(1u);
std::string gAnim;

void Spawn(Streak& streak, bool anywhere)
{
  streak.ang = gRng.Unit() * 6.2832f;
  streak.r = anywhere ? 0.05f + 1.25f * gRng.Unit() : 1.f + 0.3f * gRng.Unit();
  streak.k = 0.6f + 0.6f * gRng.Unit();
}

} // namespace

void ApplyF1FaceFx(const std::string& animName, uint32_t timeMs, Vision::ImageRGB565& face)
{
  if (animName != kF1Anim) {
    gAnim.clear();
    return;
  }
  if (face.GetNumCols() != 184 || face.GetNumRows() != 96) {
    return;
  }

  const int t = static_cast<int>(timeMs);
  if (gAnim != animName || t < gLastT) {
    gAnim = animName;
    ++gInstance;
    gLastT = t;
    gPhase = 0.f;
    gRng = Rng(gInstance * 977u + 3u);
    for (Streak& streak : gStreaks) {
      Spawn(streak, true);
    }
  }

  const float dt = static_cast<float>(std::min(40, std::max(0, t - gLastT)));
  gLastT = t;

  bool burst = false;
  int sinceShift = -1;
  for (int shift : kShifts) {
    const int ts = t - shift;
    if (ts >= 0 && ts < 130) {
      burst = true;
      sinceShift = ts;
    }
  }

  const float speed = (t < kLiftMs) ? 0.25f + 0.75f * Clamp01(t / 2200.f)
                                    : std::max(0.2f, 1.f - (t - kLiftMs) * 0.0011f);
  const float alpha = std::min(Clamp01(t / 300.f), Clamp01((kDurMs - t) / 600.f));
  if (alpha <= 0.f) {
    return;
  }
  const float sp = speed * (burst ? 1.7f : 1.f);

  static Vision::Image layer;
  if (layer.GetNumRows() != 96 || layer.GetNumCols() != 184) {
    layer.Allocate(96, 184);
  }
  layer.FillWith(0);

  for (Streak& streak : gStreaks) {
    const float step = 0.035f * streak.k * sp * (0.4f + streak.r) * dt / 33.f;
    streak.r -= step;
    if (streak.r < 0.04f || streak.r > 1.3f) {
      Spawn(streak, false);
    }
    const float r0 = streak.r * 110.f;
    const float r1 = r0 + 6.f + streak.r * 28.f * sp;
    const float c = std::cos(streak.ang);
    const float sn = std::sin(streak.ang) * 0.62f;
    const int value = static_cast<int>(40.f + std::min(1.f, streak.r) * 150.f);
    const uint8_t v = static_cast<uint8_t>(std::min(255, std::max(0, value)));
    layer.DrawLine(Point2f(kVX + c * r0, kVY + sn * r0),
                   Point2f(kVX + c * r1, kVY + sn * r1),
                   ColorRGBA(v, v, v, static_cast<u8>(255)), 1);
  }

  gPhase -= 0.0009f * (0.4f + 0.6f * speed) * (burst ? 1.5f : 1.f) * dt;
  for (int k = 0; k < 7; ++k) {
    float p = std::fmod(gPhase + k / 7.f, 1.f);
    if (p < 0.f) {
      p += 1.f;
    }
    p = std::pow(p, 1.8f);
    for (int side = -1; side <= 1; side += 2) {
      layer.DrawLine(Point2f(kVX + side * (3.f + p * 95.f), kVY + 6.f + p * 50.f),
                     Point2f(kVX + side * (3.f + (p + 0.05f) * 95.f), kVY + 6.f + (p + 0.05f) * 50.f),
                     ColorRGBA(static_cast<u8>(110), static_cast<u8>(110), static_cast<u8>(110), static_cast<u8>(255)),
                     1 + static_cast<int>(p * 3.f));
    }
  }

  for (int i = 0; i < 96; ++i) {
    uint8_t* row = layer.GetRow(i);
    for (int j = 0; j < 184; ++j) {
      if (row[j] == 0) {
        continue;
      }
      row[j] = static_cast<uint8_t>(std::min(255.f, row[j] * alpha));
      bool eye = false;
      for (int di = -2; di <= 2 && !eye; ++di) {
        const int y = i + di;
        if (y < 0 || y >= 96) {
          continue;
        }
        const Vision::PixelRGB565* faceRow = face.GetRow(y);
        for (int dj = -1; dj <= 1 && !eye; ++dj) {
          const int x = j + dj;
          if (x < 0 || x >= 184) {
            continue;
          }
          eye = std::max(faceRow[x].r(), std::max(faceRow[x].g(), faceRow[x].b())) > 40;
        }
      }
      if (eye) {
        row[j] = 0;
      }
    }
  }

  const uint8_t hue = static_cast<uint8_t>(std::lround(255.f * ProceduralFace::GetHue()));
  const uint8_t sat = static_cast<uint8_t>(std::lround(255.f * ProceduralFace::GetSaturation()));
  static Vision::ImageRGB565 tinted;
  if (tinted.GetNumRows() != 96 || tinted.GetNumCols() != 184) {
    tinted.Allocate(96, 184);
  }
  layer.ConvertV2RGB565(hue, sat, tinted);
  for (int i = 0; i < 96; ++i) {
    const uint8_t* mask = layer.GetRow(i);
    const Vision::PixelRGB565* src = tinted.GetRow(i);
    Vision::PixelRGB565* dst = face.GetRow(i);
    for (int j = 0; j < 184; ++j) {
      if (mask[j] == 0) {
        continue;
      }
      dst[j].SetValue(static_cast<uint8_t>(std::max(dst[j].r(), src[j].r())),
                      static_cast<uint8_t>(std::max(dst[j].g(), src[j].g())),
                      static_cast<uint8_t>(std::max(dst[j].b(), src[j].b())));
    }
  }

  if (sinceShift >= 0 && sinceShift < 70) {
    const float flash = 0.18f * (1.f - sinceShift / 70.f);
    for (int i = 0; i < 96; ++i) {
      Vision::PixelRGB565* row = face.GetRow(i);
      for (int j = 0; j < 184; ++j) {
        row[j].SetValue(static_cast<uint8_t>(std::lround(Lerp(row[j].r(), 255.f, flash))),
                        static_cast<uint8_t>(std::lround(Lerp(row[j].g(), 230.f, flash))),
                        static_cast<uint8_t>(std::lround(Lerp(row[j].b(), 180.f, flash))));
      }
    }
  }
}

} // namespace Vector
} // namespace Anki
