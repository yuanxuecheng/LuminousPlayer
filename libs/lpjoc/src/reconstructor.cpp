// lp-joc 对象重建器实现（ETSI TS 103 420 V1.1.1 §6.6.6 伪代码 7）。
#include "lpjoc/reconstructor.h"

#include <complex>

namespace lpjoc {

void reconstructObjects(const std::complex<float>* x, int numCh, int numTs,
                        const float* mixMtxInterp, int numObj,
                        std::complex<float>* z) {
  // 输出缓冲先清零（伪代码中 z 累加）。
  for (int o = 0; o < numObj; ++o) {
    for (int ts = 0; ts < numTs; ++ts) {
      for (int sb = 0; sb < 64; ++sb) {
        z[(o * numTs + ts) * 64 + sb] = std::complex<float>(0.f, 0.f);
      }
    }
  }

  for (int o = 0; o < numObj; ++o) {
    for (int ch = 0; ch < numCh; ++ch) {
      const float* m = mixMtxInterp + ((o * numCh + ch) * numTs) * 64;
      for (int ts = 0; ts < numTs; ++ts) {
        const std::complex<float>* xc = x + (ch * numTs + ts) * 64;
        std::complex<float>* zo = z + (o * numTs + ts) * 64;
        const float* mt = m + ts * 64;
        for (int sb = 0; sb < 64; ++sb) {
          zo[sb] += xc[sb] * mt[sb];
        }
      }
    }
  }
}

}  // namespace lpjoc
