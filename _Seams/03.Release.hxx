// Copyright AStarship <https://astarship.net>.
#include <_Config.h>
#if _Seam >= _SubsecondDbRelease
using namespace _;

// Release seam: run the full SubsecondDb tree (Core + VectorDb) and return a
// single "PASS"/"FAIL" status string. The two sub-seams are defined in
// 01.Core.hxx and 02.VectorDb.hxx (included before this file).
const CHA* SubsecondDbReleaseRun(const CHA* args) {
  const CHA* core = SubsecondDbGpuSeamRun(args);
  const CHA* vdb  = SubsecondDbVectorDbSeamRun(args);
  const CHA* result = (core[0] == 'P' && vdb[0] == 'P') ? "PASS" : "FAIL";
  static CHA status[8];
  ISN n = 0;
  while (result[n] && n < 7) { status[n] = result[n]; ++n; }
  status[n] = 0;
  return status;
}
#endif
