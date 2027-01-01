#pragma once

#include <array>
#include <cstdint>
#include <utility>

extern "C" {
#include <libavutil/pixfmt.h>
}

namespace video {
struct DisplayGeometry {
  int width = 0, height = 0;
  unsigned clockwiseTurns = 0;

  // Map coordinates in the oriented display back into the coded texture.
  void sourceUv(float &u, float &v) const noexcept {
    for (unsigned i = 0; i < clockwiseTurns; ++i) {
      const float previous = u;
      u = v;
      v = 1.0F - previous;
    }
  }
};

using VideoColorRows = std::array<std::array<float, 4>, 3>;

// Both software R8/RG8 uploads and native NV12 surfaces use unsigned
// normalized samples. SDR with an unspecified matrix defaults to BT.601.
[[nodiscard]] inline VideoColorRows videoColorRows(AVColorSpace space, bool fullRange) {
  float kr = 0.299F, kb = 0.114F;
  if (space == AVCOL_SPC_BT709) { kr = 0.2126F; kb = 0.0722F; }
  else if (space == AVCOL_SPC_BT2020_NCL) { kr = 0.2627F; kb = 0.0593F; }
  const float ys = fullRange ? 1.0F : 255.0F / 219.0F;
  const float cs = fullRange ? 1.0F : 255.0F / 224.0F;
  const float yo = fullRange ? 0.0F : 16.0F / 255.0F;
  const float co = 128.0F / 255.0F;
  const float rv = 2.0F * (1.0F - kr) * cs;
  const float bu = 2.0F * (1.0F - kb) * cs;
  const float gu = -2.0F * kb * (1.0F - kb) / (1.0F - kr - kb) * cs;
  const float gv = -2.0F * kr * (1.0F - kr) / (1.0F - kr - kb) * cs;
  return {{{ys, 0, rv, -ys * yo - rv * co},
           {ys, gu, gv, -ys * yo - (gu + gv) * co},
           {ys, bu, 0, -ys * yo - bu * co}}};
}

inline void interleaveChroma(std::uint8_t *destination, const std::uint8_t *u,
                             const std::uint8_t *v, int width, int height,
                             int pitchU, int pitchV) {
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      *destination++ = u[x];
      *destination++ = v[x];
    }
    u += pitchU;
    v += pitchV;
  }
}
} // namespace video
