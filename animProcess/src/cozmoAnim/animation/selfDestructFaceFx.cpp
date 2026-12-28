/**
 * Self-destruct face effects, adapted from the WallyOS face module.
 * Warning and countdown replace the screen. Power-off, black, and the flash
 * cover the boom animation until he peeks back out. Eye colour is unchanged.
 */

#include "cozmoAnim/animation/selfDestructFaceFx.h"

#include "cannedAnimLib/proceduralFace/proceduralFace.h"
#include "coretech/common/engine/colorRGBA.h"
#include "coretech/common/shared/math/point.h"
#include "coretech/common/shared/math/rect.h"
#include "coretech/vision/engine/image.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace Anki {
namespace Vector {
namespace {

constexpr const char* kCountAnim = "anim_wally_fx_selfdestruct_01";
constexpr const char* kBoomAnim = "anim_wally_fx_selfdestruct_boom_01";

float Clamp01(float x)
{
  return x < 0.f ? 0.f : (x > 1.f ? 1.f : x);
}

float EaseIn(float x)
{
  x = Clamp01(x);
  return x * x;
}

float EaseOut(float x)
{
  x = Clamp01(x);
  return 1.f - (1.f - x) * (1.f - x);
}

void SetRGB(Vision::PixelRGB565& p, int r, int g, int b)
{
  p.SetValue(static_cast<u8>(std::min(255, std::max(0, r))),
             static_cast<u8>(std::min(255, std::max(0, g))),
             static_cast<u8>(std::min(255, std::max(0, b))));
}

void FillBlack(Vision::ImageRGB565& face)
{
  for (int i = 0; i < face.GetNumRows(); ++i) {
    Vision::PixelRGB565* row = face.GetRow(i);
    for (int j = 0; j < face.GetNumCols(); ++j) {
      row[j].SetValue(static_cast<u8>(0), static_cast<u8>(0), static_cast<u8>(0));
    }
  }
}

Vision::Image& Layer()
{
  static Vision::Image layer;
  if (layer.GetNumRows() != 96 || layer.GetNumCols() != 184) {
    layer.Allocate(96, 184);
  }
  return layer;
}

void Composite(Vision::ImageRGB565& face, Vision::Image& layer, u8 hue, u8 sat)
{
  static Vision::ImageRGB565 tinted;
  if (tinted.GetNumRows() != 96 || tinted.GetNumCols() != 184) {
    tinted.Allocate(96, 184);
  }
  layer.ConvertV2RGB565(hue, sat, tinted);
  for (int i = 0; i < 96; ++i) {
    const u8* mask = layer.GetRow(i);
    const Vision::PixelRGB565* src = tinted.GetRow(i);
    Vision::PixelRGB565* dst = face.GetRow(i);
    for (int j = 0; j < 184; ++j) {
      if (mask[j] == 0) {
        continue;
      }
      dst[j].SetValue(static_cast<u8>(std::max(dst[j].r(), src[j].r())),
                      static_cast<u8>(std::max(dst[j].g(), src[j].g())),
                      static_cast<u8>(std::max(dst[j].b(), src[j].b())));
    }
  }
}

void DrawTextCentered(Vision::Image& layer, const std::string& text, float cx, float baseline, float scale, int thick, int value)
{
  const Vec2f size = Vision::Image::GetTextSize(text, scale, thick);
  const u8 v = static_cast<u8>(std::min(255, std::max(0, value)));
  layer.DrawText(Point2f(cx - size.x() * 0.5f, baseline), text, ColorRGBA(v, v, v, static_cast<u8>(255)), scale, false, thick);
}

void DrawDot(Vision::ImageRGB565& face, float cx, float cy, float radius, float bright)
{
  for (int y = std::max(0, static_cast<int>(cy - radius - 3)); y <= std::min(95, static_cast<int>(cy + radius + 3)); ++y) {
    Vision::PixelRGB565* row = face.GetRow(y);
    for (int x = std::max(0, static_cast<int>(cx - radius - 3)); x <= std::min(183, static_cast<int>(cx + radius + 3)); ++x) {
      const float dd = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
      float v = dd <= radius ? 1.f : std::max(0.f, 1.f - (dd - radius) / 3.f) * 0.45f;
      v *= bright;
      if (v > 0.f) {
        SetRGB(row[x], static_cast<int>(255 * v), static_cast<int>(250 * v), static_cast<int>(240 * v));
      }
    }
  }
}

void Warning(Vision::ImageRGB565& face, int t)
{
  const bool on = ((t / 250) % 2) == 0;
  Vision::Image& layer = Layer();
  layer.FillWith(0);
  if (on) {
    for (int i = 0; i < 96; ++i) {
      Vision::PixelRGB565* row = face.GetRow(i);
      for (int j = 0; j < 184; ++j) {
        SetRGB(row[j], 70, 0, 0);
      }
    }
    layer.DrawRect(Rectangle<s32>(2, 2, 179, 91), ColorRGBA(static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255)), 3);
    std::vector<Point2i> tri = {Point2i(92, 8), Point2i(79, 31), Point2i(105, 31)};
    layer.DrawFilledConvexPolygon(tri, ColorRGBA(static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255)));
    Composite(face, layer, 0, 255);
    layer.FillWith(0);
    layer.DrawFilledRect(Rectangle<s32>(91, 15, 3, 9), ColorRGBA(static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255)));
    layer.DrawFilledRect(Rectangle<s32>(91, 26, 3, 3), ColorRGBA(static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255)));
    for (int i = 0; i < 96; ++i) {
      const u8* mask = layer.GetRow(i);
      Vision::PixelRGB565* row = face.GetRow(i);
      for (int j = 0; j < 184; ++j) {
        if (mask[j]) {
          SetRGB(row[j], 50, 0, 0);
        }
      }
    }
    layer.FillWith(0);
    DrawTextCentered(layer, "WARNING", 92.f, 62.f, 1.05f, 2, 255);
    DrawTextCentered(layer, "SELF-DESTRUCT", 92.f, 84.f, 0.5f, 1, 230);
    Composite(face, layer, 0, 40);
  } else {
    layer.DrawRect(Rectangle<s32>(2, 2, 179, 91), ColorRGBA(static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255)), 2);
    Composite(face, layer, 0, 255);
  }
}

void Countdown(Vision::ImageRGB565& face, int t)
{
  const int n = std::max(1, 10 - t / 1000);
  const int local = t % 1000;
  const float eyes = (t < 250) ? 1.f - t / 250.f : 0.f;
  for (int i = 0; i < 96; ++i) {
    Vision::PixelRGB565* row = face.GetRow(i);
    for (int j = 0; j < 184; ++j) {
      SetRGB(row[j],
             static_cast<int>(row[j].r() * eyes),
             static_cast<int>(row[j].g() * eyes),
             static_cast<int>(row[j].b() * eyes));
    }
  }

  Vision::Image& layer = Layer();
  layer.FillWith(0);
  const float pop = 1.f + 0.28f * (1.f - EaseOut(local / 160.f));
  const float scale = 2.5f * pop;
  const std::string text = std::to_string(n);
  const Vec2f size = Vision::Image::GetTextSize(text, scale, 6);
  layer.DrawText(Point2f(92.f - size.x() * 0.5f, 48.f + size.y() * 0.5f),
                 text,
                 ColorRGBA(static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255), static_cast<u8>(255)),
                 scale, false, 6);

  const int ticks = 12;
  const int lit = ticks - (local * ticks) / 1000;
  for (int k = 0; k < lit; ++k) {
    const float ang = -1.5708f + k * 6.2832f / ticks;
    layer.DrawLine(Point2f(92.f + 40.f * std::cos(ang), 48.f + 40.f * std::sin(ang)),
                   Point2f(92.f + 45.f * std::cos(ang), 48.f + 45.f * std::sin(ang)),
                   ColorRGBA(static_cast<u8>(150), static_cast<u8>(150), static_cast<u8>(150), static_cast<u8>(255)), 2);
  }

  const u8 hue = (n <= 3) ? 0 : static_cast<u8>(std::lround(255.f * ProceduralFace::GetHue()));
  const u8 sat = (n <= 3) ? 255 : static_cast<u8>(std::lround(255.f * ProceduralFace::GetSaturation()));
  Composite(face, layer, hue, sat);
}

void PowerOff(Vision::ImageRGB565& face, int t, int d)
{
  const int a = static_cast<int>(d * 0.38f);
  const int b = static_cast<int>(d * 0.3f);
  const float cy = 48.f;
  const float cx = 92.f;
  if (t < a) {
    const float k = EaseIn(static_cast<float>(t) / a);
    const float sy = 1.f - 0.97f * k;
    const float white = 0.75f * k;
    static Vision::ImageRGB565 src;
    if (src.GetNumRows() != 96 || src.GetNumCols() != 184) {
      src.Allocate(96, 184);
    }
    for (int i = 0; i < 96; ++i) {
      std::copy(face.GetRow(i), face.GetRow(i) + 184, src.GetRow(i));
    }
    for (int y = 0; y < 96; ++y) {
      Vision::PixelRGB565* dst = face.GetRow(y);
      const int syi = static_cast<int>(std::lround(cy + (y - cy) / sy));
      for (int x = 0; x < 184; ++x) {
        if (syi < 0 || syi >= 96) {
          SetRGB(dst[x], 0, 0, 0);
          continue;
        }
        const Vision::PixelRGB565& p = src.GetRow(syi)[x];
        SetRGB(dst[x],
               p.r() + static_cast<int>((255 - p.r()) * white),
               p.g() + static_cast<int>((255 - p.g()) * white),
               p.b() + static_cast<int>((255 - p.b()) * white));
      }
    }
  } else if (t < a + b) {
    const float k = EaseIn(static_cast<float>(t - a) / b);
    const float half = 92.f * (1.f - k) * (1.f - k) + 3.f;
    FillBlack(face);
    for (int y = static_cast<int>(cy) - 1; y <= static_cast<int>(cy) + 1; ++y) {
      const float v = (y == static_cast<int>(cy)) ? 1.f : 0.45f;
      Vision::PixelRGB565* row = face.GetRow(y);
      for (int x = std::max(0, static_cast<int>(cx - half)); x < std::min(184, static_cast<int>(cx + half)); ++x) {
        SetRGB(row[x], static_cast<int>(240 * v), static_cast<int>(240 * v), static_cast<int>(255 * v));
      }
    }
  } else {
    const float k = Clamp01(static_cast<float>(t - a - b) / std::max(1, d - a - b));
    FillBlack(face);
    DrawDot(face, cx, cy, 2.5f * (1.f - k) + 0.5f, 1.f - 0.7f * k);
  }
}

void Flash(Vision::ImageRGB565& face, int t, int d)
{
  const float k = Clamp01(static_cast<float>(t) / d);
  const float a = (1.f - k) * (1.f - k);
  const float cx = 92.f;
  const float cy = 48.f;
  const float maxD = std::sqrt(cx * cx + cy * cy);
  const float ring = maxD * EaseOut(k * 2.5f);
  for (int y = 0; y < 96; ++y) {
    Vision::PixelRGB565* row = face.GetRow(y);
    for (int x = 0; x < 184; ++x) {
      const float dd = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
      float v = a * (1.f - 0.55f * dd / maxD);
      const float rr = std::abs(dd - ring);
      const float ringV = (k < 0.4f && rr < 4.f) ? (1.f - rr / 4.f) * (1.f - k / 0.4f) : 0.f;
      v = std::max(0.f, v);
      SetRGB(row[x],
             static_cast<int>(255 * v + 255 * ringV),
             static_cast<int>(235 * v + 150 * ringV),
             static_cast<int>(200 * v + 40 * ringV));
    }
  }
}

} // namespace

void ApplySelfDestructFaceFx(const std::string& animName, uint32_t timeMs, Vision::ImageRGB565& face)
{
  if (face.GetNumCols() != 184 || face.GetNumRows() != 96) {
    return;
  }
  const int t = static_cast<int>(timeMs);
  if (animName == kCountAnim) {
    if (t < 1500) {
      Warning(face, t);
    } else if (t < 11500) {
      Countdown(face, t - 1500);
    }
    return;
  }
  if (animName != kBoomAnim) {
    return;
  }
  if (t < 700) {
    PowerOff(face, t, 700);
  } else if (t < 900) {
    FillBlack(face);
  } else if (t < 1700) {
    Flash(face, t - 900, 800);
  } else if (t < 3200) {
    FillBlack(face);
  }
}

} // namespace Vector
} // namespace Anki
