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

// Helpers for trimming (by time) and cropping (by 3D box) mesh sequences.
// Semantics follow ffmpeg where they apply: -ss/-to/-t time syntax, half-open
// [start, end) selection, -t overriding -to. Header-only and C++14 clean.

#pragma once

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "util/mesh.hpp"

namespace vmesh {
namespace trimcrop {

//============================================================================
// Small string helpers

inline std::string
trimSpaces(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return std::string();
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

inline bool
isDigits(const std::string& s) {
  if (s.empty()) return false;
  for (char c : s)
    if (c < '0' || c > '9') return false;
  return true;
}

// Parses a run of decimal digits into a non-negative int64. Fails on
// overflow or empty input.
inline bool
parseDigits(const std::string& s, int64_t& out) {
  if (!isDigits(s)) return false;
  out = 0;
  for (char c : s) {
    const int64_t d = c - '0';
    if (out > (std::numeric_limits<int64_t>::max() - d) / 10) return false;
    out = out * 10 + d;
  }
  return true;
}

// Fraction digits scaled to `scaleDigits` digits (truncated, like ffmpeg).
inline int64_t
fractionScaled(const std::string& frac, int scaleDigits) {
  int64_t v = 0;
  for (int i = 0; i < scaleDigits; ++i) {
    v *= 10;
    if (i < static_cast<int>(frac.size())) v += frac[i] - '0';
  }
  return v;
}

inline bool
mulOverflows(int64_t a, int64_t b) {
  return a != 0 && b > std::numeric_limits<int64_t>::max() / a;
}

//============================================================================
// Time parsing (ffmpeg duration syntax), result in microseconds.
//   [HH:]MM:SS[.m...]      MM and SS must be < 60, HH unbounded
//   S+[.m...][s|ms|us]
// Negative durations are rejected (they make no sense for trimming).

inline bool
parseTimeUs(const std::string& input, int64_t& us, std::string& err) {
  const std::string s = trimSpaces(input);
  if (s.empty()) {
    err = "empty time value";
    return false;
  }
  if (s[0] == '-') {
    err = "negative time '" + s + "' is not allowed";
    return false;
  }
  const std::string bad = "invalid time '" + s
                          + "' (expected [HH:]MM:SS[.frac] or "
                            "seconds[.frac][s|ms|us])";
  std::string body = s;
  std::string frac;
  if (s.find(':') != std::string::npos) {
    const size_t dot = body.find('.');
    if (dot != std::string::npos) {
      frac = body.substr(dot + 1);
      body = body.substr(0, dot);
      // "MM:SS." (empty fraction) is accepted, as av_parse_time does.
      if (!frac.empty() && !isDigits(frac)) {
        err = bad;
        return false;
      }
    }
    std::vector<std::string> parts;
    size_t                   prev = 0;
    for (;;) {
      const size_t pos = body.find(':', prev);
      parts.push_back(body.substr(prev, pos - prev));
      if (pos == std::string::npos) break;
      prev = pos + 1;
    }
    if (parts.size() < 2 || parts.size() > 3) {
      err = bad;
      return false;
    }
    int64_t h = 0, m = 0, sec = 0;
    if (parts.size() == 3 && !parseDigits(parts[0], h)) {
      err = bad;
      return false;
    }
    if (!parseDigits(parts[parts.size() - 2], m)
        || !parseDigits(parts.back(), sec)) {
      err = bad;
      return false;
    }
    if (m >= 60 || sec >= 60) {
      err = "invalid time '" + s + "': minutes and seconds must be < 60";
      return false;
    }
    // The minutes/seconds/fraction part is below 3.6e9 us.
    if (h > (std::numeric_limits<int64_t>::max() - 3600000000LL)
              / 3600000000LL) {
      err = "time '" + s + "' is too large";
      return false;
    }
    us = h * 3600000000LL + m * 60000000LL + sec * 1000000LL
         + fractionScaled(frac, 6);
    return true;
  }

  int64_t scale = 1000000;  // units -> microseconds
  int     fracDigits = 6;
  if (body.size() > 2 && body.compare(body.size() - 2, 2, "ms") == 0) {
    body.resize(body.size() - 2);
    scale      = 1000;
    fracDigits = 3;
  } else if (body.size() > 2
             && body.compare(body.size() - 2, 2, "us") == 0) {
    body.resize(body.size() - 2);
    scale      = 1;
    fracDigits = 0;
  } else if (body.size() > 1 && body.back() == 's') {
    body.resize(body.size() - 1);
  }
  const size_t dot = body.find('.');
  std::string  whole = body;
  if (dot != std::string::npos) {
    whole = body.substr(0, dot);
    frac  = body.substr(dot + 1);
    // "5." is accepted (as av_parse_time does); "." alone is not.
    if ((!frac.empty() && !isDigits(frac)) || (frac.empty() && whole.empty())) {
      err = bad;
      return false;
    }
    if (whole.empty()) whole = "0";
  }
  int64_t w = 0;
  if (!parseDigits(whole, w)) {
    err = bad;
    return false;
  }
  const int64_t f = fractionScaled(frac, fracDigits);  // < scale
  if (mulOverflows(w, scale)
      || w * scale > std::numeric_limits<int64_t>::max() - f) {
    err = "time '" + s + "' is too large";
    return false;
  }
  us = w * scale + f;
  return true;
}

inline std::string
formatSeconds(int64_t us) {
  char buf[64];
  snprintf(buf,
           sizeof(buf),
           "%lld.%06lld",
           static_cast<long long>(us / 1000000),
           static_cast<long long>(us % 1000000));
  return buf;
}

//============================================================================
// Frame rate parsing: "30", "29.97", "30000/1001". Result reduced by gcd.

inline int64_t
gcd64(int64_t a, int64_t b) {
  while (b != 0) {
    const int64_t t = a % b;
    a               = b;
    b               = t;
  }
  return a;
}

inline bool
parseFrameRate(const std::string& input,
               int64_t&           num,
               int64_t&           den,
               std::string&       err) {
  const std::string s   = trimSpaces(input);
  const std::string bad = "invalid frame rate '" + s
                          + "' (expected e.g. 30, 29.97 or 30000/1001)";
  const size_t slash = s.find('/');
  if (slash != std::string::npos) {
    if (!parseDigits(s.substr(0, slash), num)
        || !parseDigits(s.substr(slash + 1), den)) {
      err = bad;
      return false;
    }
  } else {
    const size_t dot   = s.find('.');
    std::string  whole = s, frac;
    if (dot != std::string::npos) {
      whole = s.substr(0, dot);
      frac  = s.substr(dot + 1);
      if (whole.empty()) whole = "0";
      if (!isDigits(frac) || frac.size() > 9) {
        err = bad;
        return false;
      }
    }
    int64_t w = 0, f = 0;
    if (!parseDigits(whole, w) || (!frac.empty() && !parseDigits(frac, f))) {
      err = bad;
      return false;
    }
    den = 1;
    for (size_t i = 0; i < frac.size(); ++i) den *= 10;
    if (mulOverflows(w, den)
        || w * den > std::numeric_limits<int64_t>::max() - f) {
      err = bad;
      return false;
    }
    num = w * den + f;
  }
  if (num <= 0 || den <= 0) {
    err = "frame rate must be positive: '" + s + "'";
    return false;
  }
  const int64_t g = gcd64(num, den);
  num /= g;
  den /= g;
  return true;
}

//============================================================================
// Time range -> frame range.
//
// Frame k of the source (k = 0 is the first frame) has timestamp k/fps.
// Frames with  start <= k/fps < end  are kept. start = -ss (default 0);
// end = -ss + -t if -t is given (it overrides -to, as in ffmpeg), else -to,
// else the end of the sequence. -to past the end is clamped.

struct TrimRequest {
  bool    hasSs  = false;
  bool    hasTo  = false;
  bool    hasT   = false;
  int64_t ssUs   = 0;
  int64_t toUs   = 0;
  int64_t tUs    = 0;
  int64_t fpsNum = 30;
  int64_t fpsDen = 1;
};

// ceil(timeUs * fpsNum / (fpsDen * 1e6)) for timeUs >= 0, fps > 0.
// Fails only if the result does not fit in int64.
inline bool
frameIndexCeil(int64_t timeUs, int64_t fpsNum, int64_t fpsDen, int64_t& k) {
#if defined(__SIZEOF_INT128__)
  const __int128 a = static_cast<__int128>(timeUs) * fpsNum;
  const __int128 d = static_cast<__int128>(fpsDen) * 1000000;
  const __int128 q = a / d + ((a % d) != 0 ? 1 : 0);
  if (q > std::numeric_limits<int64_t>::max()) return false;
  k = static_cast<int64_t>(q);
  return true;
#else
  // Exact while the products fit in int64; otherwise long double (only
  // reachable with extreme times or frame-rate precision).
  if (!mulOverflows(timeUs, fpsNum) && !mulOverflows(fpsDen, 1000000LL)) {
    const int64_t a = timeUs * fpsNum, d = fpsDen * 1000000LL;
    k               = a / d + ((a % d) != 0 ? 1 : 0);
    return true;
  }
  const long double q = std::ceil(static_cast<long double>(timeUs) * fpsNum
                                  / (static_cast<long double>(fpsDen) * 1e6L));
  if (q > static_cast<long double>(std::numeric_limits<int64_t>::max()))
    return false;
  k = static_cast<int64_t>(q);
  return true;
#endif
}

inline bool
resolveTrimRange(int32_t            srcFrameCount,
                 const TrimRequest& r,
                 int32_t&           kStart,
                 int32_t&           kCount,
                 std::string&       err,
                 std::string&       warn) {
  warn.clear();
  if (srcFrameCount <= 0) {
    err = "the source sequence has no frames";
    return false;
  }
  if (r.fpsNum <= 0 || r.fpsDen <= 0) {
    err = "frame rate must be positive";
    return false;
  }
  const int64_t start = r.hasSs ? r.ssUs : 0;
  bool          open  = true;  // no end given
  int64_t       end   = 0;
  if (r.hasT) {
    if (r.tUs <= 0) {
      err = "-t must be greater than 0";
      return false;
    }
    if (r.hasTo)
      warn = "-t and -to are both set; using -t (as ffmpeg does)";
    if (start > std::numeric_limits<int64_t>::max() - r.tUs) {
      err = "-ss + -t is too large";
      return false;
    }
    end  = start + r.tUs;
    open = false;
  } else if (r.hasTo) {
    if (r.toUs <= start) {
      err = "-to (" + formatSeconds(r.toUs)
            + " s) must be greater than -ss (" + formatSeconds(start)
            + " s)";
      return false;
    }
    end  = r.toUs;
    open = false;
  }
  int64_t k0 = 0, k1 = srcFrameCount;
  if (!frameIndexCeil(start, r.fpsNum, r.fpsDen, k0)) {
    err = "-ss is too large";
    return false;
  }
  if (k0 >= srcFrameCount) {
    err = "-ss (" + formatSeconds(start)
          + " s) is at or past the end of the sequence ("
          + std::to_string(srcFrameCount) + " frames)";
    return false;
  }
  if (!open) {
    int64_t kEnd = 0;
    if (!frameIndexCeil(end, r.fpsNum, r.fpsDen, kEnd)) kEnd = srcFrameCount;
    if (kEnd < k1) k1 = kEnd;
  }
  if (k1 <= k0) {
    err = "the time range [" + formatSeconds(start) + ", "
          + formatSeconds(end) + ") s contains no frame at this frame rate";
    return false;
  }
  kStart = static_cast<int32_t>(k0);
  kCount = static_cast<int32_t>(k1 - k0);
  return true;
}

//============================================================================
// Crop box: "xmin,ymin,zmin,xmax,ymax,zmax", inclusive bounds.

struct CropBox {
  double min[3] = {0, 0, 0};
  double max[3] = {0, 0, 0};
};

inline bool
parseCropBox(const std::string& input, CropBox& box, std::string& err) {
  std::vector<double> v;
  size_t              prev = 0;
  for (;;) {
    const size_t      pos = input.find(',', prev);
    const std::string tok = trimSpaces(input.substr(prev, pos - prev));
    if (tok.empty()) {
      err = "invalid --crop-bbox '" + input
            + "' (expected xmin,ymin,zmin,xmax,ymax,zmax)";
      return false;
    }
    char*  endp = nullptr;
    errno       = 0;
    double d    = std::strtod(tok.c_str(), &endp);
    if (endp == tok.c_str() || *endp != '\0' || errno == ERANGE
        || !std::isfinite(d)) {
      err = "invalid number '" + tok + "' in --crop-bbox";
      return false;
    }
    v.push_back(d);
    if (pos == std::string::npos) break;
    prev = pos + 1;
  }
  if (v.size() != 6) {
    err = "--crop-bbox needs 6 values (xmin,ymin,zmin,xmax,ymax,zmax), got "
          + std::to_string(v.size());
    return false;
  }
  static const char* axis = "xyz";
  for (int k = 0; k < 3; ++k) {
    box.min[k] = v[k];
    box.max[k] = v[k + 3];
    if (box.min[k] > box.max[k]) {
      err = std::string("--crop-bbox: ") + axis[k] + "min > " + axis[k]
            + "max";
      return false;
    }
  }
  return true;
}

template<typename T>
inline bool
insideBox(const Vec3<T>& p, const CropBox& b) {
  for (int k = 0; k < 3; ++k) {
    const double c = static_cast<double>(p[k]);
    if (!(c >= b.min[k] && c <= b.max[k])) return false;
  }
  return true;
}

// A triangle is kept when its three vertices are inside the box (the rule
// used by Open3D TriangleMesh::crop and PCL CropBox). Triangles that cross
// the box boundary are dropped whole.
template<typename T>
std::vector<uint8_t>
cropFaceMask(const TriangleMesh<T>& mesh, const CropBox& box) {
  const int32_t        pc = mesh.pointCount();
  std::vector<uint8_t> inside(pc, 0);
  for (int32_t i = 0; i < pc; ++i) inside[i] = insideBox(mesh.point(i), box);
  const auto&          tris = mesh.triangles();
  std::vector<uint8_t> keep(tris.size(), 0);
  for (size_t f = 0; f < tris.size(); ++f)
    keep[f] = inside[tris[f][0]] && inside[tris[f][1]] && inside[tris[f][2]];
  return keep;
}

inline int64_t
countKept(const std::vector<uint8_t>& keep) {
  int64_t n = 0;
  for (uint8_t k : keep) n += k ? 1 : 0;
  return n;
}

template<typename T>
bool
sameConnectivity(const TriangleMesh<T>& a, const TriangleMesh<T>& b) {
  return a.triangles() == b.triangles();
}

// Checks every index is in range and per-face arrays are consistent.
template<typename T>
bool
validateMesh(const TriangleMesh<T>& m, std::string& err) {
  const int32_t f  = m.triangleCount();
  auto          ck = [&](const std::vector<Vec3<int>>& idx,
                int32_t                       count,
                const char*                   what) {
    if (idx.empty()) return true;
    if (static_cast<int32_t>(idx.size()) != f) {
      err = std::string(what) + " index count (" + std::to_string(idx.size())
            + ") differs from face count (" + std::to_string(f) + ")";
      return false;
    }
    for (size_t t = 0; t < idx.size(); ++t)
      for (int k = 0; k < 3; ++k)
        if (idx[t][k] < 0 || idx[t][k] >= count) {
          err = std::string(what) + " index " + std::to_string(idx[t][k])
                + " out of range in face " + std::to_string(t);
          return false;
        }
    return true;
  };
  if (m.pointCount() == 0 || f == 0) {
    err = "mesh has no vertices or no faces";
    return false;
  }
  return ck(m.triangles(), m.pointCount(), "position")
         && ck(m.texCoordTriangles(), m.texCoordCount(), "texcoord")
         && ck(m.normalTriangles(), m.normalCount(), "normal");
}

// Copies the faces flagged in `keep` into `dst` and drops every vertex, UV
// and normal no kept face references. Per-vertex UVs (PLY texture_u/v) are
// turned into indexed UVs so both the OBJ and the PLY writers emit them.
// perVertexAttrs=false (OBJ input) never treats UVs or normals without face
// indices as per-vertex: an OBJ "f a b c" face has no UV even when the
// file happens to hold as many vt as v lines.
template<typename T>
void
applyFaceMask(const TriangleMesh<T>&      src,
              const std::vector<uint8_t>& keep,
              TriangleMesh<T>&            dst,
              bool                        perVertexAttrs = true) {
  dst.clear();
  const int32_t pc         = src.pointCount();
  const int32_t fc         = src.triangleCount();
  const bool    idxUV      = !src.texCoordTriangles().empty();
  const bool    vtxUV =
    perVertexAttrs && !idxUV && pc > 0 && src.texCoordCount() == pc;
  const bool    idxN       = !src.normalTriangles().empty();
  const bool    vtxN =
    perVertexAttrs && !idxN && pc > 0 && src.normalCount() == pc;
  const bool    vtxC       = pc > 0 && src.colourCount() == pc;
  const bool    vtxD       = pc > 0 && src.displacementCount() == pc;
  const bool    faceMat    = static_cast<int32_t>(src.materialIdxs().size()) == fc;
  const bool    faceIdsOk  = static_cast<int32_t>(src.faceIds().size()) == fc;
  std::vector<int32_t> vmap(pc, -1);
  std::vector<int32_t> uvmap(idxUV ? src.texCoordCount() : 0, -1);
  std::vector<int32_t> nmap(idxN ? src.normalCount() : 0, -1);
  for (int32_t f = 0; f < fc; ++f) {
    if (!keep[f]) continue;
    const auto tri = src.triangle(f);
    Vec3<int>  nt;
    for (int k = 0; k < 3; ++k) {
      const int32_t v = tri[k];
      if (vmap[v] < 0) {
        vmap[v] = dst.pointCount();
        dst.addPoint(src.point(v));
        if (vtxC) dst.addColour(src.colour(v));
        if (vtxD) dst.addDisplacement(src.displacement(v));
        if (vtxUV) dst.addTexCoord(src.texCoord(v));
        if (vtxN) dst.addNormal(src.normal(v));
      }
      nt[k] = vmap[v];
    }
    dst.addTriangle(nt);
    if (vtxUV) dst.addTexCoordTriangle(nt);
    if (idxUV) {
      const auto t = src.texCoordTriangle(f);
      Vec3<int>  nu;
      for (int k = 0; k < 3; ++k) {
        if (uvmap[t[k]] < 0) {
          uvmap[t[k]] = dst.texCoordCount();
          dst.addTexCoord(src.texCoord(t[k]));
        }
        nu[k] = uvmap[t[k]];
      }
      dst.addTexCoordTriangle(nu);
    }
    if (idxN) {
      const auto t = src.normalTriangle(f);
      Vec3<int>  nn;
      for (int k = 0; k < 3; ++k) {
        if (nmap[t[k]] < 0) {
          nmap[t[k]] = dst.normalCount();
          dst.addNormal(src.normal(t[k]));
        }
        nn[k] = nmap[t[k]];
      }
      dst.addNormalTriangle(nn);
    }
    if (faceMat) dst.addMaterialIdx(src.materialIdxs()[f]);
    if (faceIdsOk) dst.addFaceId(src.faceIds()[f]);
  }
  dst.setMaterialLibrary(src.materialLibrary());
  dst.setMaterialNames(src.materialNames());
  dst.setTextureMapUrls(src.textureMapUrls());
}

//============================================================================
// Union bounding box (TriangleMesh::boundingBox() initialises max with
// numeric_limits<T>::min(), which is wrong for negative coordinates).

struct UnionBox {
  double min[3] = {std::numeric_limits<double>::max(),
                   std::numeric_limits<double>::max(),
                   std::numeric_limits<double>::max()};
  double max[3] = {std::numeric_limits<double>::lowest(),
                   std::numeric_limits<double>::lowest(),
                   std::numeric_limits<double>::lowest()};

  template<typename T>
  void add(const TriangleMesh<T>& m) {
    for (const auto& p : m.points()) {
      for (int k = 0; k < 3; ++k) {
        const double c = static_cast<double>(p[k]);
        if (c < min[k]) min[k] = c;
        if (c > max[k]) max[k] = c;
      }
    }
  }
};

//============================================================================
// Exact OBJ writing: shortest decimal that round-trips each double.

inline std::string
formatExact(double v) {
  char buf[64];
  for (int p = 6; p <= 17; ++p) {
    snprintf(buf, sizeof(buf), "%.*g", p, v);
    if (std::strtod(buf, nullptr) == v) break;
  }
  return buf;
}

// Writes `m` as OBJ. If `material` is non-empty, `mtllib` and one
// `usemtl material` are emitted; otherwise no material statements.
template<typename T>
bool
writeObjExact(const TriangleMesh<T>& m,
              const std::string&     path,
              const std::string&     mtllib,
              const std::string&     material,
              std::string&           err) {
  std::ofstream out(path, std::ios::binary);
  if (!out) {
    err = "cannot write " + path;
    return false;
  }
  const int32_t pc   = m.pointCount();
  const bool    vtxC = pc > 0 && m.colourCount() == pc;
  const bool    hasUV =
    !m.texCoordTriangles().empty() && m.texCoordCount() > 0;
  const bool hasIdxN = !m.normalTriangles().empty();
  if (!material.empty() && !mtllib.empty()) out << "mtllib " << mtllib << '\n';
  for (int32_t i = 0; i < pc; ++i) {
    const auto& p = m.point(i);
    out << "v " << formatExact(p[0]) << ' ' << formatExact(p[1]) << ' '
        << formatExact(p[2]);
    if (vtxC) {
      const auto& c = m.colour(i);
      out << ' ' << formatExact(c[0]) << ' ' << formatExact(c[1]) << ' '
          << formatExact(c[2]);
    }
    out << '\n';
  }
  if (hasUV)
    for (const auto& uv : m.texCoords())
      out << "vt " << formatExact(uv[0]) << ' ' << formatExact(uv[1]) << '\n';
  for (const auto& n : m.normals())
    out << "vn " << formatExact(n[0]) << ' ' << formatExact(n[1]) << ' '
        << formatExact(n[2]) << '\n';
  if (!material.empty()) out << "usemtl " << material << '\n';
  const int32_t fc = m.triangleCount();
  for (int32_t f = 0; f < fc; ++f) {
    const auto t = m.triangle(f);
    out << 'f';
    for (int k = 0; k < 3; ++k) {
      out << ' ' << (t[k] + 1);
      if (hasUV && hasIdxN)
        out << '/' << (m.texCoordTriangle(f)[k] + 1) << '/'
            << (m.normalTriangle(f)[k] + 1);
      else if (hasUV) out << '/' << (m.texCoordTriangle(f)[k] + 1);
      else if (hasIdxN) out << "//" << (m.normalTriangle(f)[k] + 1);
    }
    out << '\n';
  }
  if (!out) {
    err = "error while writing " + path;
    return false;
  }
  return true;
}

//============================================================================
// OBJ text scan.

struct ObjInfo {
  std::string              mtllib;     // as written after "mtllib "
  std::vector<std::string> materials;  // distinct usemtl names, in order
  std::string              unsupported;  // first problem for the loader
};

inline bool
readFile(const std::string& path, std::string& data, std::string& err) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    err = "cannot read " + path;
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  data = ss.str();
  return true;
}

inline std::vector<std::string>
splitWs(const std::string& s) {
  std::vector<std::string> out;
  std::istringstream       is(s);
  std::string              t;
  while (is >> t) out.push_back(t);
  return out;
}

// Records mtllib and usemtl names, and the first construct that the repo's
// OBJ loader (TriangleMesh::loadFromOBJ) would silently mis-read.
inline bool
scanObj(const std::string& path, ObjInfo& info, std::string& err) {
  std::string data;
  if (!readFile(path, data, err)) return false;
  info = ObjInfo();
  size_t pos    = 0;
  int    lineNo = 0;
  auto   flag   = [&](const std::string& what) {
    if (info.unsupported.empty())
      info.unsupported = path + ":" + std::to_string(lineNo) + ": " + what;
  };
  while (pos < data.size()) {
    size_t eol = data.find('\n', pos);
    if (eol == std::string::npos) eol = data.size();
    std::string line = data.substr(pos, eol - pos);
    pos              = eol + 1;
    ++lineNo;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
      flag("CRLF line endings");
    }
    if (line.empty()) continue;
    if (line.find_first_not_of(" ,;:/") == std::string::npos) {
      flag("line with only spaces or separators");
      continue;
    }
    const auto tok = splitWs(line);
    if (tok.empty() || tok[0][0] == '#') continue;
    const std::string& kw = tok[0];
    // Argument text after the keyword (names may contain spaces).
    const std::string rest =
      trimSpaces(line.substr(line.find(kw) + kw.size()));
    if (kw == "mtllib") {
      info.mtllib = rest;
      continue;
    }
    if (kw == "usemtl") {
      const std::string name = rest;
      bool              seen = false;
      for (const auto& n : info.materials) seen = seen || n == name;
      if (!seen) info.materials.push_back(name);
      continue;
    }
    // The loader splits on " ,;:/" only, so tabs hide the keyword from it
    // and leading separators are skipped.
    if (line.find('\t') != std::string::npos) flag("tab characters");
    const bool geo = kw == "v" || kw == "vt" || kw == "vn" || kw == "f";
    if (geo && line.find('#') != std::string::npos) flag("inline comment");
    if (kw == "v" && tok.size() > 4)
      flag("vertex with more than 3 values (vertex colours are not "
           "supported by the OBJ loader; use PLY)");
    if (kw == "f") {
      if (tok.size() != 4) {
        flag("face with " + std::to_string(tok.size() - 1)
             + " corners (only triangles are supported)");
        continue;
      }
      int form = -1;
      for (size_t c = 1; c < tok.size(); ++c) {
        const std::string& corner = tok[c];
        if (corner.find("//") != std::string::npos) {
          flag("face corner '" + corner
               + "' uses v//vn, which the OBJ loader mis-reads");
          break;
        }
        std::vector<std::string> idx;
        size_t                   p = 0;
        for (;;) {
          const size_t q = corner.find('/', p);
          idx.push_back(corner.substr(p, q - p));
          if (q == std::string::npos) break;
          p = q + 1;
        }
        bool ok = idx.size() <= 3;
        for (const auto& s : idx) {
          int64_t v = 0;
          ok        = ok && parseDigits(s, v) && v > 0;
        }
        if (!ok) {
          flag("face corner '" + corner
               + "' (indices must be positive integers)");
          break;
        }
        if (form >= 0 && form != static_cast<int>(idx.size())) {
          flag("face mixes corner formats");
          break;
        }
        form = static_cast<int>(idx.size());
      }
    }
  }
  return true;
}

// Copies an OBJ byte for byte except for material statements:
//  - dropMaterials: removes mtllib and usemtl lines.
//  - otherwise, if newMtllib is non-empty: rewrites the mtllib line (or
//    inserts one at the top) and, when the source has no usemtl, inserts
//    "usemtl <insertUsemtl>" before the first face.
inline bool
copyObjRewriting(const std::string& src,
                 const std::string& dst,
                 const std::string& newMtllib,
                 const std::string& insertUsemtl,
                 bool               dropMaterials,
                 std::string&       err) {
  std::string data;
  if (!readFile(src, data, err)) return false;
  bool hasMtllib = false, hasUsemtl = false;
  {
    size_t pos = 0;
    while (pos < data.size()) {
      size_t eol = data.find('\n', pos);
      if (eol == std::string::npos) eol = data.size();
      const std::string kw = splitWs(data.substr(pos, eol - pos)).empty()
                               ? std::string()
                               : splitWs(data.substr(pos, eol - pos))[0];
      hasMtllib            = hasMtllib || kw == "mtllib";
      hasUsemtl            = hasUsemtl || kw == "usemtl";
      pos                  = eol + 1;
    }
  }
  std::string out;
  out.reserve(data.size() + 128);
  const bool carry = !dropMaterials && !newMtllib.empty();
  if (carry && !hasMtllib) out += "mtllib " + newMtllib + "\n";
  bool   usemtlDone    = hasUsemtl || insertUsemtl.empty() || !carry;
  bool   mtllibWritten = false;  // several mtllib lines collapse into one
  size_t pos           = 0;
  while (pos < data.size()) {
    size_t eol = data.find('\n', pos);
    const bool hasNl = eol != std::string::npos;
    if (!hasNl) eol = data.size();
    std::string line = data.substr(pos, eol - pos);
    pos              = eol + 1;
    const bool  cr   = !line.empty() && line.back() == '\r';
    const auto  tok  = splitWs(line);
    const std::string kw  = tok.empty() ? std::string() : tok[0];
    const std::string nl  = std::string(cr ? "\r" : "") + (hasNl ? "\n" : "");
    if (kw == "mtllib") {
      if (carry) {
        if (!mtllibWritten) out += "mtllib " + newMtllib + nl;
        mtllibWritten = true;
      } else if (!dropMaterials) {
        out += line + (hasNl ? "\n" : "");
      }
      continue;
    }
    if (kw == "usemtl" && dropMaterials) continue;
    if (kw == "f" && !usemtlDone) {
      out += "usemtl " + insertUsemtl + (cr ? "\r\n" : "\n");
      usemtlDone = true;
    }
    out += line + (hasNl ? "\n" : "");
  }
  std::ofstream o(dst, std::ios::binary);
  if (!o) {
    err = "cannot write " + dst;
    return false;
  }
  o << out;
  if (!o) {
    err = "error while writing " + dst;
    return false;
  }
  return true;
}

//============================================================================
// MTL helpers.

// Keyword (first whitespace token) and the trimmed text after it.
inline std::string
lineKeyword(const std::string& line, std::string* rest = nullptr) {
  const auto tok = splitWs(line);
  if (tok.empty()) return std::string();
  if (rest) *rest = trimSpaces(line.substr(line.find(tok[0]) + tok[0].size()));
  return tok[0];
}

// Name of the first "newmtl" in an MTL file, or "" if none / unreadable.
inline std::string
firstMaterialName(const std::string& mtlPath) {
  std::string data, err;
  if (!readFile(mtlPath, data, err)) return std::string();
  std::istringstream is(data);
  std::string        line, rest;
  while (std::getline(is, line))
    if (lineKeyword(line, &rest) == "newmtl") return rest;
  return std::string();
}

// MTL statements that reference other image files (relative to the source
// MTL, so they would dangle next to the output).
inline bool
isTextureMapKeyword(const std::string& kw) {
  return kw.compare(0, 4, "map_") == 0 || kw == "bump" || kw == "disp"
         || kw == "decal" || kw == "refl" || kw == "norm";
}

// Writes dstMtl. If srcMtl is readable it is copied, the map_Kd of
// `material` is set to `texture` (the map_Kd line, or the whole material, is
// added if missing) and other texture-map statements are removed (they point
// at files next to the source); *droppedMaps tells whether any was removed.
// Otherwise a minimal MTL with that material is generated.
inline bool
writeMtl(const std::string& srcMtl,
         const std::string& dstMtl,
         const std::string& material,
         const std::string& texture,
         std::string&       err,
         bool*              droppedMaps = nullptr) {
  if (droppedMaps) *droppedMaps = false;
  std::string data, readErr;
  std::string out;
  if (!srcMtl.empty() && readFile(srcMtl, data, readErr)) {
    std::istringstream is(data);
    std::string        line, rest;
    bool               inBlock = false, done = false;
    while (std::getline(is, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const std::string kw = lineKeyword(line, &rest);
      if (kw == "newmtl") {
        if (inBlock && !done) {
          out += "map_Kd " + texture + "\n";
          done = true;
        }
        inBlock = rest == material;
      } else if (kw == "map_Kd" && inBlock) {
        if (!done) out += "map_Kd " + texture + "\n";
        done = true;
        continue;
      } else if (isTextureMapKeyword(kw)) {
        if (droppedMaps) *droppedMaps = true;
        continue;
      }
      out += line + "\n";
    }
    if (inBlock && !done) {
      out += "map_Kd " + texture + "\n";
      done = true;
    }
    if (!done) {
      // The OBJ names a material the source MTL does not define: add it.
      out += "\nnewmtl " + material + "\nmap_Kd " + texture + "\n";
    }
  } else {
    std::ostringstream m;
    m << "newmtl " << material << "\n"
      << "Ka 1.0 1.0 1.0\nKd 1.0 1.0 1.0\nKs 1.0 1.0 1.0\n"
      << "Tr 1.0\nillum 2\nNs 0.0\n"
      << "map_Kd " << texture << "\n";
    out = m.str();
  }
  std::ofstream o(dstMtl, std::ios::binary);
  if (!o) {
    err = "cannot write " + dstMtl;
    return false;
  }
  o << out;
  if (!o) {
    err = "error while writing " + dstMtl;
    return false;
  }
  return true;
}

}  // namespace trimcrop
}  // namespace vmesh
