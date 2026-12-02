// Copyright AStarship <https://astarship.net>.
#include "pch.h"

// ASCIICrabs base seam table (1..24). SubsecondDb depends on ASCIICrabs type
// headers, which gate on `#if _Seam >= _CrabsXXX`, so these macros must be
// defined before <_Config.h> un-gates them.
#define _CrabsCore          1
#define _CrabsIToS          2
#define _CrabsFToS          3
#define _CrabsUniprinter    4
#define _CrabsClock         5
#define _CrabsArray         6
#define _CrabsStack         7
#define _CrabsString        8
#define _CrabsRegEx         9
#define _CrabsLoom          10
#define _CrabsList          11
#define _CrabsBook          12
#define _CrabsMap           13
#define _CrabsTable         14
#define _CrabsDictionary    15
#define _CrabsOp            16
#define _CrabsRoom          17
#define _CrabsMathCore      18
#define _CrabsRandom        19
#define _CrabsFile          20
#define _CrabsPromise       21
#define _CrabsScript        22
#define _CrabsPassword      23
#define _CrabsRelease       24

// SubsecondDb seams continue after the ASCIICrabs table.
#define _SubsecondDbCore       25
#define _SubsecondDbVectorDb   26
#define _SubsecondDbRelease    27

#define _SeamN _SubsecondDbRelease

#include <_Config.h>
#include <unistd.h>

#include "01.Core.hxx"
#include "02.VectorDb.hxx"
#include "03.Release.hxx"

using namespace ::_;

ISN main(ISN arg_count, CHA** args) {
  (void)arg_count;
  const CHA* status = SubsecondDbReleaseRun(args ? args[0] : "");
  ISN len = 0;
  while (status[len]) ++len;
  if (write(1, status, (unsigned long)len) < 0) { /* best-effort */ }
  if (write(1, "\n", 1) < 0) { /* best-effort */ }
  // Release seam reports PASS/FAIL as its first char.
  return status[0] == 'P' ? 0 : 1;
}
