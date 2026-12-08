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

static bool
run(const Parameters& p) {
  // ---- argument checks --------------------------------------------------
  if (p.srcMesh.empty()) return fail("--srcMesh is required");
  if (!p.probe && p.dstMesh.empty()) return fail("--dstMesh is required");
  if (!p.probe && p.srcTex.empty() != p.dstTex.empty())
    return fail("--srcTex and --dstTex must be given together");
  if (p.startFrameIndex < 0 || p.frameCount < 0 || p.dstStartFrameIndex < 0)
    return fail("frame indices and counts must be >= 0");
  const std::string ext = meshExt(p.srcMesh);
  if (ext != "obj" && ext != "ply")
    return fail("--srcMesh must end in .obj or .ply (lowercase)");
  if (!p.probe && meshExt(p.dstMesh) != ext)
    return fail("--dstMesh must have the same extension as --srcMesh (."
                + ext + "); format conversion is not supported");
  const bool isObj = ext == "obj";
  const bool crop  = !p.cropBbox.empty();
  const bool carry = !p.srcTex.empty() && !p.probe;
  if (carry && p.dropMaterials)
    return fail("--dropMaterials cannot be combined with --srcTex/--dstTex");
  if (carry && meshExt(p.dstTex) != meshExt(p.srcTex))
    return fail("--dstTex must have the same extension as --srcTex; textures "
                "are copied, not converted");

  std::string     err, warnMsg;
  tc::TrimRequest req;
  if (!tc::parseFrameRate(p.framerate, req.fpsNum, req.fpsDen, err))
    return fail(err);
  if (!p.ss.empty()) {
    req.hasSs = true;
    if (!tc::parseTimeUs(p.ss, req.ssUs, err)) return fail("-ss: " + err);
  }
  if (!p.to.empty()) {
    req.hasTo = true;
    if (!tc::parseTimeUs(p.to, req.toUs, err)) return fail("-to: " + err);
  }
  if (!p.duration.empty()) {
    req.hasT = true;
    if (!tc::parseTimeUs(p.duration, req.tUs, err)) return fail("-t: " + err);
  }
  tc::CropBox box;
  if (crop && !tc::parseCropBox(p.cropBbox, box, err)) return fail(err);

  // ---- source length ----------------------------------------------------
  const int32_t s0         = p.startFrameIndex;
  const bool    srcPattern = hasPattern(p.srcMesh);
  int32_t       n          = p.frameCount;
  if (!srcPattern) {
    if (n > 1)
      return fail("--srcMesh has no frame pattern (e.g. %04d) but "
                  "--frameCount is "
                  + std::to_string(n));
    n = 1;
  } else if (n == 0) {
    while (n < std::numeric_limits<int32_t>::max() - s0
           && fs::exists(vmesh::expandNum(p.srcMesh, s0 + n)))
      ++n;
    if (n == 0)
      return fail("no source mesh at " + vmesh::expandNum(p.srcMesh, s0)
                  + "; set --startFrameIndex to the number of the first file");
  }

  if (static_cast<int64_t>(s0) + n - 1 > std::numeric_limits<int32_t>::max())
    return fail("--startFrameIndex + --frameCount overflows the frame index");
  int32_t kStart = 0, kCount = 0;
  if (!tc::resolveTrimRange(n, req, kStart, kCount, err, warnMsg))
    return fail(err);
  if (!warnMsg.empty()) warn(warnMsg);
  if (static_cast<int64_t>(p.dstStartFrameIndex) + kCount - 1
      > std::numeric_limits<int32_t>::max())
    return fail("--dstStartFrameIndex + kept frames overflows the frame index");

  if (kCount > 1) {
    if (!p.probe && !hasPattern(p.dstMesh))
      return fail("--dstMesh needs a frame pattern (e.g. out_%04d." + ext
                  + ") when several frames are kept");
    if (carry && !hasPattern(p.dstTex))
      return fail("--dstTex needs a frame pattern when several frames are "
                  "kept");
  }

  // ---- pass 1: inspect every kept frame --------------------------------
  std::vector<FrameInfo>       frames(kCount);
  tc::UnionBox                 ubox;
  bool                         sameConn = true;
  std::vector<vmesh::Vec3<int>> firstTris;
  std::vector<uint8_t>         shared;
  vmesh::TriangleMesh<double>  mesh;
  const bool                   load = crop || p.probe;
  for (int32_t i = 0; i < kCount; ++i) {
    FrameInfo& f = frames[i];
    f.srcIndex   = s0 + kStart + i;
    f.srcMesh    = expandAbs(p.srcMesh, f.srcIndex);
    if (!fs::exists(f.srcMesh))
      return fail("missing source mesh " + f.srcMesh);
    if (!p.srcTex.empty()) {
      f.srcTex = expandAbs(p.srcTex, f.srcIndex);
      if (!fs::exists(f.srcTex))
        return fail("missing source texture " + f.srcTex);
    }
    if (isObj) {
      tc::ObjInfo info;
      if (!tc::scanObj(f.srcMesh, info, err)) return fail(err);
      if (load && !info.unsupported.empty()) {
        if (crop) return fail(info.unsupported);
        f.notCroppable = info.unsupported;
      }
      const bool references = !info.mtllib.empty() || !info.materials.empty();
      if (!info.mtllib.empty())
        f.srcMtl =
          (fs::path(f.srcMesh).parent_path() / fs::path(info.mtllib)).string();
      if (carry) {
        if (info.materials.size() > 1)
          return fail(f.srcMesh + " uses " + std::to_string(info.materials.size())
                      + " materials; only single-texture meshes are supported");
        f.material = info.materials.size() == 1 ? info.materials[0]
                                                : tc::firstMaterialName(f.srcMtl);
        if (f.material.empty()) f.material = "material0000";
      } else if (references && !p.dropMaterials && !p.probe) {
        return fail(f.srcMesh
                    + " references a material; pass --srcTex/--dstTex to "
                      "carry its texture or --dropMaterials=1 to drop it");
      }
    } else {
      tc::PlyInfo info;
      if (!tc::scanPlyHeader(f.srcMesh, info, err)) return fail(err);
      if (load) {
        std::string why = tc::plyUnsupported(info);
        if (!why.empty()) why = f.srcMesh + ": " + why;
        else if (!tc::checkPlyFaceLists(f.srcMesh, info, err)) why = err;
        if (!why.empty()) {
          if (crop) return fail(why);
          f.notCroppable = why;
        }
      }
      if (!carry && info.hasTextureFile && !info.textureFile.empty()
          && !p.dropMaterials && !p.probe)
        return fail(f.srcMesh
                    + " names a texture (comment TextureFile); pass "
                      "--srcTex/--dstTex to carry it or --dropMaterials=1 "
                      "to drop it");
    }
    if (!load || !f.notCroppable.empty()) continue;
    if (!loadMesh(f.srcMesh, mesh, err)) {
      if (crop) return fail(err);
      f.notCroppable = err;  // probe without a box: report, keep going
      continue;
    }
    ubox.add(mesh);
    f.facesIn = mesh.triangleCount();
    if (!crop) {
      f.facesOut = f.facesIn;
      continue;
    }
    // Per-frame masks are recomputed in pass 2; only the shared one is kept.
    const std::vector<uint8_t> mask = tc::cropFaceMask(mesh, box);
    f.facesOut                      = tc::countKept(mask);
    if (i == 0) {
      firstTris = mesh.triangles();
      shared    = mask;
    } else if (sameConn && mesh.triangles() == firstTris) {
      for (size_t t = 0; t < shared.size(); ++t) shared[t] &= mask[t];
    } else if (sameConn) {
      sameConn = false;
      firstTris.clear();
      shared.clear();
    }
  }
  // A tracked mesh (same connectivity on every kept frame) gets one face set:
  // the triangles inside the box on every frame. If that set is empty, fall
  // back to per-frame face sets (the output is then no longer tracked).
  bool useShared = crop && sameConn && kCount > 1 && !p.cropPerFrame;
  if (useShared) {
    const int64_t kept = tc::countKept(shared);
    bool everyFrameKeeps = true;
    for (const auto& f : frames) everyFrameKeeps &= f.facesOut > 0;
    if (kept == 0) {
      // Skip the warning when the per-frame crop is about to fail anyway.
      if (everyFrameKeeps || p.probe)
        warn("the frames share one connectivity (tracked mesh) but no "
             "triangle is inside the box on every frame; cropping each frame "
             "on its own, so the output connectivity changes from frame to "
             "frame");
      useShared = false;
    } else {
      int64_t worst = 0, worstFrame = 0;
      for (auto& f : frames) {
        f.facesOwn = f.facesOut;
        f.facesOut = kept;
        if (f.facesOwn - kept > worst) {
          worst      = f.facesOwn - kept;
          worstFrame = f.srcIndex;
        }
      }
      if (worst > 0)
        warn("the shared face set (tracked mesh) drops up to "
             + std::to_string(worst) + " faces that are inside the box on "
             "their own frame (frame " + std::to_string(worstFrame)
             + "): a triangle is kept only if it is inside on every kept "
               "frame. Use --cropPerFrame=1 to keep them (the output is "
               "then no longer tracked)");
    }
  }
  if (crop && !useShared && !p.probe) {
    for (const auto& f : frames)
      if (f.facesOut == 0)
        return fail("--crop-bbox keeps no triangle of frame "
                    + std::to_string(f.srcIndex) + " (" + f.srcMesh + ")");
  }

  // ---- summary ----------------------------------------------------------
  const double fps = double(req.fpsNum) / double(req.fpsDen);
  std::cout << "Source: " << n << " frames from index " << s0 << " at "
            << req.fpsNum << "/" << req.fpsDen << " fps\n";
  std::cout << "Kept:   " << kCount << " frames, source indices "
            << s0 + kStart << ".." << s0 + kStart + kCount - 1 << " (t = "
            << kStart / fps << " s .. " << (kStart + kCount) / fps
            << " s, end exclusive)\n";
  int32_t loaded = 0;
  for (const auto& f : frames) loaded += f.notCroppable.empty() ? 1 : 0;
  if (load && loaded > 0) {
    int64_t inMin = std::numeric_limits<int64_t>::max(), inMax = 0;
    int64_t outMin = std::numeric_limits<int64_t>::max(), outMax = 0;
    for (const auto& f : frames) {
      if (!f.notCroppable.empty()) continue;
      inMin  = std::min(inMin, f.facesIn);
      inMax  = std::max(inMax, f.facesIn);
      outMin = std::min(outMin, f.facesOut);
      outMax = std::max(outMax, f.facesOut);
    }
    std::cout << "Faces:  " << inMin << ".." << inMax << " per frame in";
    if (crop)
      std::cout << ", " << outMin << ".." << outMax << " kept"
                << (useShared ? " (shared face set, tracked mesh)" : "");
    std::cout << "\nBBox:   " << tc::formatExact(ubox.min[0]) << ","
              << tc::formatExact(ubox.min[1]) << ","
              << tc::formatExact(ubox.min[2]) << ","
              << tc::formatExact(ubox.max[0]) << ","
              << tc::formatExact(ubox.max[1]) << ","
              << tc::formatExact(ubox.max[2])
              << " (union of kept source frames)\n";
  }
  if (p.probe) {
    for (const auto& f : frames) {
      if (!f.notCroppable.empty()) {
        std::cout << "  frame " << f.srcIndex
                  << ": can be trimmed but not cropped: " << f.notCroppable
                  << '\n';
        continue;
      }
      std::cout << "  frame " << f.srcIndex << ": " << f.facesIn << " faces";
      if (crop && useShared)
        std::cout << ", " << f.facesOwn << " inside the box, " << f.facesOut
                  << " kept (shared face set)";
      else if (crop)
        std::cout << ", " << f.facesOut << " inside the box";
      std::cout << '\n';
    }
    return true;
  }

  // ---- destination checks ----------------------------------------------
  struct Dst {
    std::string mesh, tex, mtl;
  };
  std::vector<Dst> dsts(kCount);
  for (int32_t i = 0; i < kCount; ++i) {
    Dst& d = dsts[i];
    d.mesh = expandAbs(p.dstMesh, p.dstStartFrameIndex + i);
    if (carry) {
      d.tex = expandAbs(p.dstTex, p.dstStartFrameIndex + i);
      if (isObj) {
        d.mtl = fs::path(d.mesh).replace_extension(".mtl").string();
        // The repo's OBJ/MTL readers split names on " ,;:/".
        for (const std::string* path : {&d.tex, &d.mtl})
          if (fs::path(*path).filename().string().find_first_of(" ,;:")
              != std::string::npos)
            return fail("OBJ output file names cannot contain spaces, ',', "
                        "';' or ':' (the MTL reader splits on them): "
                        + *path);
        if (canonicalKey(fs::path(d.tex).parent_path().string())
            != canonicalKey(fs::path(d.mesh).parent_path().string()))
          return fail("--dstTex must be in the same directory as --dstMesh "
                      "for OBJ output (the MTL reader cannot follow paths): "
                      + d.tex);
      }
    }
  }
  std::set<std::string> sources;
  for (int32_t k = 0; k < n; ++k) {
    const std::string m = vmesh::expandNum(p.srcMesh, s0 + k);
    if (fs::exists(m)) sources.insert(canonicalKey(m));
    if (isObj) {
      // Frames outside the range are not scanned; protect their usual
      // same-stem material file.
      const std::string mtl = fs::path(m).replace_extension(".mtl").string();
      if (fs::exists(mtl)) sources.insert(canonicalKey(mtl));
    }
    if (!p.srcTex.empty()) {
      const std::string t = vmesh::expandNum(p.srcTex, s0 + k);
      if (fs::exists(t)) sources.insert(canonicalKey(t));
    }
  }
  for (const auto& f : frames)
    if (!f.srcMtl.empty() && fs::exists(f.srcMtl))
      sources.insert(canonicalKey(f.srcMtl));
  // An existing output MTL could be the material file of a frame outside the
  // kept range under any name; only then scan those frames for mtllib.
  bool mtlExists = false;
  for (const auto& d : dsts) mtlExists |= !d.mtl.empty() && fs::exists(d.mtl);
  if (mtlExists) {
    for (int32_t k = 0; k < n; ++k) {
      if (k >= kStart && k < kStart + kCount) continue;
      const std::string m = vmesh::expandNum(p.srcMesh, s0 + k);
      tc::ObjInfo       info;
      std::string       scanErr;
      if (!fs::exists(m) || !tc::scanObj(m, info, scanErr)
          || info.mtllib.empty())
        continue;
      const fs::path mtl = fs::path(m).parent_path() / fs::path(info.mtllib);
      if (fs::exists(mtl)) sources.insert(canonicalKey(mtl.string()));
    }
  }
  // Paths of every source file, to catch hard links to a source.
  std::vector<std::string> sourcePaths(sources.begin(), sources.end());
  auto isSource = [&](const std::string& path, const std::string& key) {
    if (sources.count(key)) return true;
    std::error_code ec;
    const auto      links = fs::hard_link_count(path, ec);
    if (ec || links <= 1) return false;
    for (const auto& src : sourcePaths)
      if (fs::equivalent(path, src, ec) && !ec) return true;
    return false;
  };
  std::set<std::string>    seen;
  std::vector<std::string> linkedOutputs;  // existing outputs with hard links
  for (const auto& d : dsts) {
    for (const std::string* path : {&d.mesh, &d.tex, &d.mtl}) {
      if (path->empty()) continue;
      const std::string key = canonicalKey(*path);
      if (!seen.insert(key).second)
        return fail("two outputs would be written to " + *path);
      if (fs::exists(*path)) {
        std::error_code ec;
        if (fs::hard_link_count(*path, ec) > 1 && !ec) {
          for (const auto& other : linkedOutputs)
            if (fs::equivalent(*path, other, ec) && !ec)
              return fail("outputs " + other + " and " + *path
                          + " are the same file (hard link)");
          linkedOutputs.push_back(*path);
        }
        if (isSource(*path, key))
          return fail("output " + *path
                      + " is a source file of this sequence; refusing to "
                        "overwrite it");
        if (!p.overwrite)
          return fail("output " + *path
                      + " exists (use --overwrite=1 to replace it)");
      }
    }
  }
  for (const auto& d : dsts) {
    for (const std::string* path : {&d.mesh, &d.tex}) {
      if (path->empty()) continue;
      std::error_code ec;
      fs::create_directories(fs::path(*path).parent_path(), ec);
      if (ec)
        return fail("cannot create directory "
                    + fs::path(*path).parent_path().string() + ": "
                    + ec.message());
    }
  }

  // ---- pass 2: write ----------------------------------------------------
  vmesh::TriangleMesh<double> out;
  bool                        warnedMaps = false;
  for (int32_t i = 0; i < kCount; ++i) {
    const FrameInfo& f = frames[i];
    const Dst&       d = dsts[i];
    // OBJ: the texture sits next to the mesh (checked above). PLY: the
    // TextureFile comment holds the texture path relative to the mesh.
    std::string texName;
    if (carry)
      texName = isObj ? fs::path(d.tex).filename().string()
                      : fs::path(canonicalKey(d.tex))
                          .lexically_relative(fs::path(
                            canonicalKey(fs::path(d.mesh).parent_path().string())))
                          .generic_string();
    const std::string mtlName =
      d.mtl.empty() ? std::string() : fs::path(d.mtl).filename().string();
    if (carry) {
      std::error_code ec;
      fs::copy_file(f.srcTex, d.tex, fs::copy_options::overwrite_existing, ec);
      if (ec) return fail("cannot copy " + f.srcTex + ": " + ec.message());
    }
    if (!crop) {
      bool ok = true;
      if (isObj && (carry || p.dropMaterials)) {
        ok = tc::copyObjRewriting(
          f.srcMesh, d.mesh, mtlName, f.material, p.dropMaterials, err);
      } else if (!isObj && (carry || p.dropMaterials)) {
        ok = tc::copyPlyRewritingTexture(
          f.srcMesh, d.mesh, texName, p.dropMaterials, err);
      } else {
        std::error_code ec;
        fs::copy_file(
          f.srcMesh, d.mesh, fs::copy_options::overwrite_existing, ec);
        if (ec) err = "cannot copy " + f.srcMesh + ": " + ec.message();
        ok = !ec;
      }
      if (!ok) return fail(err);
    } else {
      if (!loadMesh(f.srcMesh, mesh, err)) return fail(err);
      std::vector<uint8_t> own;
      if (!useShared) own = tc::cropFaceMask(mesh, box);
      const std::vector<uint8_t>& keep = useShared ? shared : own;
      if (static_cast<int32_t>(keep.size()) != mesh.triangleCount()
          || tc::countKept(keep) != f.facesOut)
        return fail(f.srcMesh + " changed since it was inspected");
      tc::applyFaceMask(mesh, keep, out, /*perVertexAttrs=*/!isObj);
      if (isObj) {
        if (!tc::writeObjExact(out,
                               d.mesh,
                               mtlName,
                               carry ? f.material : std::string(),
                               err))
          return fail(err);
      } else {
        // The PLY writer always emits "comment TextureFile <lib>"; with no
        // texture to carry, write to a temporary file and drop that line.
        std::string target = d.mesh;
        if (!carry) {
          for (int k = 0;; ++k) {
            target = d.mesh + ".vdmcTrimCrop" + std::to_string(k) + ".tmp.ply";
            std::error_code ec;
            if (!fs::exists(target, ec) && !ec
                && !sources.count(canonicalKey(target)))
              break;
            if (k > 1000) return fail("cannot pick a temporary file name");
          }
        }
        out.setMaterialLibrary(texName);
        std::string saveErr;
        try {
          if (!out.save(target, true)) saveErr = "cannot write " + target;
        } catch (const std::exception& e) {
          saveErr = "cannot write " + target + ": " + e.what();
        }
        if (!saveErr.empty()) {
          std::error_code ec;
          if (target != d.mesh) fs::remove(target, ec);
          return fail(saveErr);
        }
        if (!carry) {
          const bool ok =
            tc::copyPlyRewritingTexture(target, d.mesh, "", true, err);
          std::error_code ec;
          fs::remove(target, ec);
          if (!ok) return fail(err);
        }
      }
    }
    if (carry && isObj) {
      bool dropped = false;
      if (!tc::writeMtl(f.srcMtl, d.mtl, f.material, texName, err, &dropped))
        return fail(err);
      if (dropped && !warnedMaps) {
        warn("texture maps other than map_Kd were removed from the copied "
             "MTL files (only the --srcTex texture is carried)");
        warnedMaps = true;
      }
    }
  }

  std::cout << "Wrote:  " << kCount << " frames, output indices "
            << p.dstStartFrameIndex << ".."
            << p.dstStartFrameIndex + kCount - 1 << "\n";
  std::cout << "Encode with: " << shellQuote("--srcMesh=" + p.dstMesh);
  if (carry) std::cout << " " << shellQuote("--srcAttrs=" + p.dstTex);
  std::cout << " --startFrameIndex=" << p.dstStartFrameIndex
            << " --frameCount=" << kCount
            << " --framerate=" << tc::formatExact(fps)
            << (crop && !useShared && kCount > 1 ? " --trackedMode=0" : "")
            << "\n";
  return true;
}

//============================================================================

int
main(int argc, char* argv[]) {
  std::cout << "MPEG VMESH version " << ::vmesh::version << '\n';
  Parameters p;
  bool       help = false;
  if (!checkArgv(argc, argv) || !parseParameters(argc, argv, p, help))
    return 1;
  if (help) return 0;
  return run(p) ? 0 : 1;
}
