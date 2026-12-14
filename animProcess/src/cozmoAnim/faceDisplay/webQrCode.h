/**
 * File: webQrCode.h
 *
 * Minimal ISO/IEC 18004 QR Code Version 2-L (25x25, up to 32 bytes) encoder
 * for displaying the WireOS web UI URL (http://<ip>:8080) on Vector's OLED.
 */

#ifndef __AnimProcess_CozmoAnim_FaceDisplay_WebQrCode_H_
#define __AnimProcess_CozmoAnim_FaceDisplay_WebQrCode_H_

#include <cstdint>
#include <cstring>
#include <string>

namespace Anki {
namespace Vector {

class WebQrCodeV2 {
public:
  static constexpr int kSize = 25;

  // Encodes up to 32 ASCII/UTF-8 bytes into a 25x25 QR Version 2-L matrix.
  // Returns false if text is empty or > 32 bytes.
  bool Encode(const std::string& text) {
    if (text.empty() || text.size() > 32) {
      return false;
    }
    std::memset(_modules, 0, sizeof(_modules));
    std::memset(_isFunc, 0, sizeof(_isFunc));

    // 1. Build 34 data codewords (Byte mode: 4-bit mode 0100, 8-bit len, data, terminator, pad)
    uint8_t data[34];
    std::memset(data, 0, sizeof(data));
    int bitPos = 0;
    auto pushBits = [&](uint32_t val, int n) {
      for (int i = n - 1; i >= 0; --i) {
        if ((val >> i) & 1u) {
          data[bitPos >> 3] |= static_cast<uint8_t>(1u << (7 - (bitPos & 7)));
        }
        ++bitPos;
      }
    };

    pushBits(0x4, 4); // Byte mode
    pushBits(static_cast<uint32_t>(text.size()), 8);
    for (unsigned char ch : text) {
      pushBits(ch, 8);
    }
    // Terminator (up to 4 zero bits)
    const int maxBits = 34 * 8;
    int term = maxBits - bitPos;
    if (term > 4) term = 4;
    bitPos += term;
    // Pad to byte boundary
    if (bitPos & 7) {
      bitPos += 8 - (bitPos & 7);
    }
    // Pad codewords 0xEC, 0x11
    int byteIdx = bitPos >> 3;
    bool alt = false;
    while (byteIdx < 34) {
      data[byteIdx++] = alt ? 0x11 : 0xEC;
      alt = !alt;
    }

    // 2. Compute 10 Reed-Solomon ECC codewords over GF(256) poly 0x11D
    // Generator polynomial for degree 10:
    // prod_{i=0..9} (x - alpha^i) = x^10 + g[0]*x^9 + ... + g[9]
    uint8_t gen[11] = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t root = 1;
    for (int i = 0; i < 10; ++i) {
      for (int j = i + 1; j >= 1; --j) {
        gen[j] = static_cast<uint8_t>(gen[j] ^ gfMul(gen[j - 1], root));
      }
      root = gfMul(root, 2);
    }
    uint8_t ecc[10] = {0};
    for (int i = 0; i < 34; ++i) {
      uint8_t factor = static_cast<uint8_t>(data[i] ^ ecc[0]);
      std::memmove(ecc, ecc + 1, 9);
      ecc[9] = 0;
      for (int j = 0; j < 10; ++j) {
        ecc[j] = static_cast<uint8_t>(ecc[j] ^ gfMul(gen[j + 1], factor));
      }
    }

    uint8_t codewords[44];
    std::memcpy(codewords, data, 34);
    std::memcpy(codewords + 34, ecc, 10);

    // 3. Place function patterns
    drawFinder(0, 0);
    drawFinder(kSize - 7, 0);
    drawFinder(0, kSize - 7);
    drawAlignment(18, 18);

    // Timing patterns
    for (int i = 8; i < kSize - 8; ++i) {
      setFunc(i, 6, (i % 2) == 0);
      setFunc(6, i, (i % 2) == 0);
    }
    // Dark module
    setFunc(8, 4 * 2 + 9, true);

    // Reserve format info areas
    for (int i = 0; i <= 8; ++i) {
      if (i != 6) {
        _isFunc[8][i] = true;
        _isFunc[i][8] = true;
      }
    }
    for (int i = kSize - 8; i < kSize; ++i) {
      _isFunc[8][i] = true;
      _isFunc[i][8] = true;
    }

    // 4. Place data + ECC bits in standard upward/downward 2-column zigzag
    int bitIdx = 0;
    const int totalBits = 44 * 8;
    for (int right = kSize - 1; right >= 1; right -= 2) {
      if (right == 6) right = 5; // skip vertical timing column
      for (int vert = 0; vert < kSize; ++vert) {
        int y = (((right + 1) & 2) == 0) ? (kSize - 1 - vert) : vert;
        for (int j = 0; j < 2; ++j) {
          int x = right - j;
          if (_isFunc[y][x]) continue;
          bool dark = false;
          if (bitIdx < totalBits) {
            dark = ((codewords[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1u) != 0;
            ++bitIdx;
          }
          // Apply Mask 0: (x + y) % 2 == 0
          if (((x + y) & 1) == 0) {
            dark = !dark;
          }
          _modules[y][x] = dark ? 1 : 0;
        }
      }
    }

    // 5. Write format info for ECC-L (01), Mask 0 (000) -> 0x77C4 (111011111000100)
    // ISO/IEC 18004: bit 14 is MSB, bit 0 is LSB.
    static constexpr uint16_t kFormatBits = 0x77C4;
    auto fmtBit = [](int idx) -> uint8_t {
      return ((kFormatBits >> idx) & 1u) ? 1 : 0;
    };
    // Around top-left finder: (0..5,8)=14..9, (7,8)=8, (8,8)=7, (8,7)=6, (8,5..0)=5..0
    for (int i = 0; i <= 5; ++i) {
      _modules[8][i] = fmtBit(14 - i);
    }
    _modules[8][7] = fmtBit(8);
    _modules[8][8] = fmtBit(7);
    _modules[7][8] = fmtBit(6);
    for (int i = 0; i <= 5; ++i) {
      _modules[5 - i][8] = fmtBit(5 - i);
    }
    // Bottom-left vertical: (8, kSize-1..kSize-7) = bits 14..8
    for (int i = 0; i < 7; ++i) {
      _modules[kSize - 1 - i][8] = fmtBit(14 - i);
    }
    // Top-right horizontal: (kSize-8..kSize-1, 8) = bits 7..0
    for (int i = 0; i < 8; ++i) {
      _modules[8][kSize - 8 + i] = fmtBit(7 - i);
    }

    return true;
  }

  bool GetModule(int x, int y) const {
    if (x < 0 || x >= kSize || y < 0 || y >= kSize) return false;
    return _modules[y][x] != 0;
  }

  int Size() const { return kSize; }

private:
  uint8_t _modules[kSize][kSize];
  bool _isFunc[kSize][kSize];

  static uint8_t gfMul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; ++i) {
      if (b & 1u) r ^= a;
      bool hi = (a & 0x80u) != 0;
      a = static_cast<uint8_t>(a << 1);
      if (hi) a ^= 0x1Du;
      b >>= 1;
    }
    return r;
  }

  void setFunc(int x, int y, bool dark) {
    if (x < 0 || x >= kSize || y < 0 || y >= kSize) return;
    _modules[y][x] = dark ? 1 : 0;
    _isFunc[y][x] = true;
  }

  void drawFinder(int ox, int oy) {
    for (int dy = -1; dy <= 7; ++dy) {
      for (int dx = -1; dx <= 7; ++dx) {
        int x = ox + dx;
        int y = oy + dy;
        if (x < 0 || x >= kSize || y < 0 || y >= kSize) continue;
        bool inOuter = (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6);
        bool dark = inOuter && (dx == 0 || dx == 6 || dy == 0 || dy == 6 ||
                                (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4));
        setFunc(x, y, dark);
      }
    }
  }

  void drawAlignment(int cx, int cy) {
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        bool dark = (dx == -2 || dx == 2 || dy == -2 || dy == 2 || (dx == 0 && dy == 0));
        setFunc(cx + dx, cy + dy, dark);
      }
    }
  }
};

// Byte-mode QR, ECC L, versions 1-5. Version 5 holds up to 106 bytes,
// enough for an open-network WIFI join payload with a long SSID.
class WebQrCode {
public:
  static constexpr int kMaxSize = 37;

  bool Encode(const std::string& text) {
    if (text.empty() || text.size() > 106) {
      return false;
    }
    const VersionSpec versions[5] = {
        {1, 21, 19, 7, 0, 17},
        {2, 25, 34, 10, 18, 32},
        {3, 29, 55, 15, 22, 53},
        {4, 33, 80, 20, 26, 78},
        {5, 37, 108, 26, 30, 106},
    };
    const VersionSpec* spec = nullptr;
    for (const VersionSpec& candidate : versions) {
      if (static_cast<int>(text.size()) <= candidate.byteCapacity) {
        spec = &candidate;
        break;
      }
    }
    if (spec == nullptr) {
      return false;
    }
    _size = spec->size;
    _version = spec->version;
    std::memset(_modules, 0, sizeof(_modules));
    std::memset(_isFunc, 0, sizeof(_isFunc));

    const int dataLen = spec->dataCodewords;
    uint8_t data[108];
    std::memset(data, 0, sizeof(data));
    int bitPos = 0;
    auto pushBits = [&](uint32_t val, int n) {
      for (int i = n - 1; i >= 0; --i) {
        if ((val >> i) & 1u) {
          data[bitPos >> 3] |= static_cast<uint8_t>(1u << (7 - (bitPos & 7)));
        }
        ++bitPos;
      }
    };
    pushBits(0x4, 4);
    pushBits(static_cast<uint32_t>(text.size()), 8);
    for (unsigned char ch : text) {
      pushBits(ch, 8);
    }
    const int maxBits = dataLen * 8;
    int term = maxBits - bitPos;
    if (term > 4) term = 4;
    bitPos += term;
    if (bitPos & 7) {
      bitPos += 8 - (bitPos & 7);
    }
    int byteIdx = bitPos >> 3;
    bool alt = false;
    while (byteIdx < dataLen) {
      data[byteIdx++] = alt ? 0x11 : 0xEC;
      alt = !alt;
    }

    const int ecLen = spec->ecCodewords;
    uint8_t gen[27];
    std::memset(gen, 0, sizeof(gen));
    gen[0] = 1;
    uint8_t root = 1;
    for (int i = 0; i < ecLen; ++i) {
      for (int j = i + 1; j >= 1; --j) {
        gen[j] = static_cast<uint8_t>(gen[j] ^ gfMul(gen[j - 1], root));
      }
      root = gfMul(root, 2);
    }
    uint8_t ecc[26];
    std::memset(ecc, 0, sizeof(ecc));
    for (int i = 0; i < dataLen; ++i) {
      uint8_t factor = static_cast<uint8_t>(data[i] ^ ecc[0]);
      std::memmove(ecc, ecc + 1, static_cast<size_t>(ecLen - 1));
      ecc[ecLen - 1] = 0;
      for (int j = 0; j < ecLen; ++j) {
        ecc[j] = static_cast<uint8_t>(ecc[j] ^ gfMul(gen[j + 1], factor));
      }
    }

    uint8_t codewords[134];
    std::memcpy(codewords, data, static_cast<size_t>(dataLen));
    std::memcpy(codewords + dataLen, ecc, static_cast<size_t>(ecLen));

    drawFinder(0, 0);
    drawFinder(_size - 7, 0);
    drawFinder(0, _size - 7);
    if (_version >= 2) {
      const int last = spec->align;
      const int centers[2] = {6, last};
      for (int cy : centers) {
        for (int cx : centers) {
          const bool overlapsFinder =
              (cx <= 8 && cy <= 8) ||
              (cx <= 8 && cy >= _size - 9) ||
              (cx >= _size - 9 && cy <= 8);
          if (!overlapsFinder) {
            drawAlignment(cx, cy);
          }
        }
      }
    }
    for (int i = 8; i < _size - 8; ++i) {
      setFunc(i, 6, (i % 2) == 0);
      setFunc(6, i, (i % 2) == 0);
    }
    setFunc(8, 4 * _version + 9, true);

    for (int i = 0; i <= 8; ++i) {
      if (i != 6) {
        _isFunc[8][i] = true;
        _isFunc[i][8] = true;
      }
    }
    for (int i = _size - 8; i < _size; ++i) {
      _isFunc[8][i] = true;
      _isFunc[i][8] = true;
    }

    int bitIdx = 0;
    const int totalBits = (dataLen + ecLen) * 8;
    for (int right = _size - 1; right >= 1; right -= 2) {
      if (right == 6) right = 5;
      for (int vert = 0; vert < _size; ++vert) {
        int y = (((right + 1) & 2) == 0) ? (_size - 1 - vert) : vert;
        for (int j = 0; j < 2; ++j) {
          int x = right - j;
          if (_isFunc[y][x]) continue;
          bool dark = false;
          if (bitIdx < totalBits) {
            dark = ((codewords[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1u) != 0;
            ++bitIdx;
          }
          if (((x + y) & 1) == 0) {
            dark = !dark;
          }
          _modules[y][x] = dark ? 1 : 0;
        }
      }
    }

    static constexpr uint16_t kFormatBits = 0x77C4;
    auto fmtBit = [](int idx) -> uint8_t {
      return ((kFormatBits >> idx) & 1u) ? 1 : 0;
    };
    for (int i = 0; i <= 5; ++i) {
      _modules[8][i] = fmtBit(14 - i);
    }
    _modules[8][7] = fmtBit(8);
    _modules[8][8] = fmtBit(7);
    _modules[7][8] = fmtBit(6);
    for (int i = 0; i <= 5; ++i) {
      _modules[5 - i][8] = fmtBit(5 - i);
    }
    for (int i = 0; i < 7; ++i) {
      _modules[_size - 1 - i][8] = fmtBit(14 - i);
    }
    for (int i = 0; i < 8; ++i) {
      _modules[8][_size - 8 + i] = fmtBit(7 - i);
    }
    return true;
  }

  bool GetModule(int x, int y) const {
    if (x < 0 || x >= _size || y < 0 || y >= _size) return false;
    return _modules[y][x] != 0;
  }

  int Size() const { return _size; }

private:
  struct VersionSpec {
    int version;
    int size;
    int dataCodewords;
    int ecCodewords;
    int align;
    int byteCapacity;
  };
  int _size = 0;
  int _version = 0;
  uint8_t _modules[kMaxSize][kMaxSize];
  bool _isFunc[kMaxSize][kMaxSize];

  static uint8_t gfMul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; ++i) {
      if (b & 1u) r ^= a;
      bool hi = (a & 0x80u) != 0;
      a = static_cast<uint8_t>(a << 1);
      if (hi) a ^= 0x1Du;
      b >>= 1;
    }
    return r;
  }

  void setFunc(int x, int y, bool dark) {
    if (x < 0 || x >= _size || y < 0 || y >= _size) return;
    _modules[y][x] = dark ? 1 : 0;
    _isFunc[y][x] = true;
  }

  void drawFinder(int ox, int oy) {
    for (int dy = -1; dy <= 7; ++dy) {
      for (int dx = -1; dx <= 7; ++dx) {
        int x = ox + dx;
        int y = oy + dy;
        if (x < 0 || x >= _size || y < 0 || y >= _size) continue;
        bool inOuter = (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6);
        bool dark = inOuter && (dx == 0 || dx == 6 || dy == 0 || dy == 6 ||
                                (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4));
        setFunc(x, y, dark);
      }
    }
  }

  void drawAlignment(int cx, int cy) {
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        bool dark = (dx == -2 || dx == 2 || dy == -2 || dy == 2 || (dx == 0 && dy == 0));
        setFunc(cx + dx, cy + dy, dark);
      }
    }
  }
};

} // namespace Vector
} // namespace Anki

#endif // __AnimProcess_CozmoAnim_FaceDisplay_WebQrCode_H_
