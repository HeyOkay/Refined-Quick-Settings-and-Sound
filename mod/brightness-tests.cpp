#include "ddc.h"
#include <cstdio>

int main() {
  using namespace native::hdr;
  // Fixtures use Windows' 80-nit unit and 80..480-nit SDR-content slider.
  // The midpoint is 280 nits; treating SDRWhiteLevel as a percentage or
  // omitting the 80-nit minimum would fail these checks.
  if (WhiteLevel(0) != 1000 || WhiteLevel(50) != 3500 || WhiteLevel(100) != 6000 ||
      Percentage(1000) != 0 || Percentage(3500) != 50 || Percentage(6000) != 100) {
    std::puts("FAIL: HDR SDR-white unit conversion");
    return 1;
  }
  if (WhiteLevel(-1) != 1000 || WhiteLevel(101) != 6000 ||
      Percentage(0) != 0 || Percentage(0xffffffffUL) != 100 ||
      Percentage(1024) != 0 || Percentage(1025) != 1) {
    std::puts("FAIL: invalid/out-of-range white level or rounding");
    return 2;
  }
  for (int percent = 0; percent <= 100; ++percent) {
    if (Percentage(WhiteLevel(percent)) != percent) {
      std::puts("FAIL: a slider step loses its value after readback");
      return 3;
    }
  }
  // Advanced Color/ACM can be enabled in SDR. Only the active HDR mode may
  // select the SDR-white backend; WCG must keep real DDC brightness.
  if (IsHdrMode(0) || IsHdrMode(1) || !IsHdrMode(2) || IsHdrMode(0xffffffffUL)) {
    std::puts("FAIL: ACM/WCG is incorrectly routed to HDR brightness");
    return 4;
  }
  std::puts("PASS: HDR units, range limits, slider readback, and ACM/HDR routing");
}
