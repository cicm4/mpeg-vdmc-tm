/* The copyright in this software is being made available under the BSD
 * Licence, included below.  This software may be subject to other third
 * party and contributor rights, including patent rights, and no such
 * rights are granted under this licence.
 *
 * Copyright (c) 2022, ISO/IEC
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * * Redistributions of source code must retain the above copyright
 *   notice, this list of conditions and the following disclaimer.
 *
 * * Redistributions in binary form must reproduce the above copyright
 *   notice, this list of conditions and the following disclaimer in the
 *   documentation and/or other materials provided with the distribution.
 *
 * * Neither the name of the ISO/IEC nor the names of its contributors
 *   may be used to endorse or promote products derived from this
 *   software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

// vdmcTrimCrop: trim a mesh sequence by time (like ffmpeg -ss/-to/-t) and/or
// crop it with a 3D axis-aligned box (--crop-bbox), before encoding.
//
// Without --crop-bbox, mesh and texture files are copied byte for byte (the
// ffmpeg "-c copy" analogue); only material references are rewritten. With
// --crop-bbox, meshes are loaded, cropped and written again.

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include <program-options-lite/program_options_lite.h>

#include "util/mesh.hpp"
#include "util/misc.hpp"
#include "util/trimCrop.hpp"
#include "version.hpp"

namespace fs = std::filesystem;
namespace tc = vmesh::trimcrop;

//============================================================================

struct Parameters {
  std::string srcMesh;
  std::string srcTex;
  std::string dstMesh;
  std::string dstTex;
  std::string framerate = "30";
  std::string ss;
  std::string to;
  std::string duration;
  std::string cropBbox;
  int32_t     startFrameIndex    = 0;
  int32_t     frameCount         = 0;
  int32_t     dstStartFrameIndex = 0;
  bool        dropMaterials      = false;
  bool        overwrite          = false;
  bool        probe              = false;
  bool        cropPerFrame       = false;
};

static const char* kUsage =
  "Trim a mesh sequence by time and/or crop it with a 3D box.\n"
  "\n"
  "  vdmcTrimCrop --srcMesh=in_%04d.obj [--srcTex=in_%04d.png]\n"
  "               [-ss 00:05] [-to 00:10 | -t 5] [--framerate=30]\n"
  "               [--crop-bbox=xmin,ymin,zmin,xmax,ymax,zmax]\n"
  "               --dstMesh=out_%04d.obj [--dstTex=out_%04d.png]\n"
  "\n"
  "Time: frame k (k = 0 is --startFrameIndex) is at k/framerate seconds;\n"
  "frames with -ss <= t < -to are kept (-t D means -to = -ss + D and wins\n"
  "over -to). Times: [HH:]MM:SS[.frac] or seconds[.frac][s|ms|us].\n"
  "Crop: a triangle is kept when all 3 vertices are inside the inclusive\n"
  "box; triangles crossing the box are dropped whole (no clipping). A frame\n"
  "with no triangle left is an error. When every kept frame has the same\n"
  "connectivity (tracked mesh), one face set (inside on every frame) is\n"
  "used for all frames so the output stays tracked; if that set is empty,\n"
  "each frame is cropped on its own (with a warning).\n"
  "--cropPerFrame=1 always crops each frame on its own.\n"
  "Long options take --key=value; -ss, -to, -t take the next argument.\n";

// program_options_lite reads a bare "--key" as "--key=1" and treats an empty
// value as unset, so "--to" or "--crop-bbox=" would silently mean something
// else. Reject both for every option that takes a value.
static bool
checkArgv(int argc, char* argv[]) {
  static const std::set<std::string> valued = {
    "srcMesh", "srcTex", "startFrameIndex", "frameCount", "framerate",
    "ss", "to", "t", "duration", "crop-bbox", "dstMesh", "dstTex",
    "dstStartFrameIndex"};
  static const std::set<std::string> shortOpts = {"-ss", "-to", "-t"};
  bool ok = true;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (shortOpts.count(a)) {
      if (i + 1 >= argc || std::string(argv[i + 1]).empty()) {
        std::cerr << "Error: " << a << " needs a value\n";
        ok = false;
      }
      ++i;
      continue;
    }
    if (a.compare(0, 2, "--") != 0) continue;
    const size_t      eq   = a.find('=');
    const std::string name = a.substr(2, eq == std::string::npos ? eq : eq - 2);
    if (!valued.count(name)) continue;
    if (eq == std::string::npos) {
      std::cerr << "Error: " << a << " needs a value (use " << a
                << "=VALUE)\n";
      ok = false;
    } else if (eq + 1 == a.size()) {
      std::cerr << "Error: " << a << " has an empty value\n";
      ok = false;
    } else if ((name == "startFrameIndex" || name == "frameCount"
                || name == "dstStartFrameIndex")
               && !tc::isDigits(a.substr(eq + 1))) {
      std::cerr << "Error: " << a << " must be a non-negative integer\n";
      ok = false;
    }
  }
  return ok;
}

static bool
parseParameters(int argc, char* argv[], Parameters& p, bool& help) try {
  namespace po = df::program_options_lite;
  help         = false;

  /* clang-format off */
  po::Options opts;
  opts.addOptions()
  ("help", help, false, "This help text")
  (po::Section("Input"))
    ("srcMesh", p.srcMesh, p.srcMesh,
     "Source mesh path or printf pattern (e.g. in_%04d.obj)")
    ("srcTex", p.srcTex, p.srcTex,
     "Source texture path or pattern (optional)")
    ("startFrameIndex", p.startFrameIndex, p.startFrameIndex,
     "File index of the first source frame (time 0)")
    ("frameCount", p.frameCount, p.frameCount,
     "Number of source frames (0: probe files until one is missing)")
    ("framerate", p.framerate, p.framerate,
     "Source frame rate: 30, 29.97 or 30000/1001")
  (po::Section("Trim (ffmpeg syntax)"))
    ("ss,-ss", p.ss, p.ss, "Start time (inclusive)")
    ("to,-to", p.to, p.to, "End time (exclusive)")
    ("t,duration", p.duration, p.duration, "Duration (overrides -to)")
  (po::Section("Crop"))
    ("crop-bbox", p.cropBbox, p.cropBbox,
     "Keep triangles inside xmin,ymin,zmin,xmax,ymax,zmax")
  (po::Section("Output"))
    ("dstMesh", p.dstMesh, p.dstMesh, "Output mesh path or pattern")
    ("dstTex", p.dstTex, p.dstTex,
     "Output texture path or pattern (required with --srcTex)")
    ("dstStartFrameIndex", p.dstStartFrameIndex, p.dstStartFrameIndex,
     "File index of the first output frame")
    ("dropMaterials", p.dropMaterials, p.dropMaterials,
     "Drop material/texture references when no texture is carried")
    ("overwrite", p.overwrite, p.overwrite,
     "Overwrite existing output files (never source files)")
    ("probe", p.probe, p.probe,
     "Print frame range, face counts and bounding box; write nothing")
    ("cropPerFrame", p.cropPerFrame, p.cropPerFrame,
     "Crop each frame on its own even when all frames share connectivity")
  ;
  /* clang-format on */

  po::setDefaults(opts);
  po::ErrorReporter             err;
  const std::list<const char*>& unhandled =
    po::scanArgv(opts, argc, (const char**)argv, err);
  for (const auto* const arg : unhandled) {
    err.error() << "Unhandled argument: " << arg
                << " (long options need --key=value)\n";
  }
  if (argc == 1 || help) {
    std::cout << kUsage << "\n";
    po::doHelp(std::cout, opts, 78);
    help = true;
    return true;
  }
  return !err.is_errored;
} catch (df::program_options_lite::ParseFailure& e) {
  std::cerr << "Error parsing option \"" << e.arg << "\" with argument \""
            << e.val << "\".\n";
  return false;
}

//============================================================================

// Quotes a value for a POSIX shell when it holds anything but safe chars.
static std::string
shellQuote(const std::string& v) {
  if (!v.empty()
      && v.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                             "0123456789_%+-=./,:@")
           == std::string::npos)
    return v;
  std::string q = "'";
  for (char c : v) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return q + "'";
}

static bool
fail(const std::string& msg) {
  std::cerr << "Error: " << msg << '\n';
  return false;
}

static void
warn(const std::string& msg) {
  std::cerr << "Warning: " << msg << '\n';
}

static std::string
meshExt(const std::string& path) {
  const std::string ext = fs::path(path).extension().string();
  return ext.empty() ? ext : ext.substr(1);
}

static bool
hasPattern(const std::string& p) {
  return !p.empty() && vmesh::expandNum(p, 0) != vmesh::expandNum(p, 1);
}

static std::string
expandAbs(const std::string& pattern, int32_t index) {
  return fs::absolute(fs::path(vmesh::expandNum(pattern, index))).string();
}

static std::string
canonicalKey(const std::string& path) {
  std::error_code ec;
  fs::path        c = fs::weakly_canonical(fs::path(path), ec);
  if (ec) c = fs::absolute(fs::path(path));
  return c.lexically_normal().string();
}

// Per kept frame facts gathered in pass 1.
struct FrameInfo {
  int32_t              srcIndex = 0;
  std::string          srcMesh;
  std::string          srcTex;
  std::string          srcMtl;       // resolved source .mtl (OBJ), may be ""
  std::string          material;     // material name to use when carrying
  int64_t              facesIn  = 0;
  int64_t              facesOut = 0;
  int64_t              facesOwn = 0;  // inside the box on this frame alone
  std::string          notCroppable; // probe without crop: why it can't load
};

static bool
loadMesh(const std::string&           path,
         vmesh::TriangleMesh<double>& mesh,
         std::string&                 err) {
  mesh.clear();
  try {
    if (!mesh.load(path)) {
      err = "cannot load " + path;
      return false;
    }
  } catch (const std::exception& e) {
    err = "cannot load " + path + ": " + e.what();
    return false;
  }
  if (!tc::validateMesh(mesh, err)) {
    err = path + ": " + err;
    return false;
  }
  return true;
}

//============================================================================
