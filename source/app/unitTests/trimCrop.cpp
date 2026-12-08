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

#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "util/trimCrop.hpp"

using namespace vmesh;
using namespace vmesh::trimcrop;

namespace {

int64_t
us(const std::string& s) {
  int64_t     v = -1;
  std::string err;
  EXPECT_TRUE(parseTimeUs(s, v, err)) << s << ": " << err;
  return v;
}

bool
timeFails(const std::string& s) {
  int64_t     v = 0;
  std::string err;
  return !parseTimeUs(s, v, err) && !err.empty();
}

struct Range {
  bool        ok = false;
  int32_t     start = -1, count = -1;
  std::string err, warn;
};

Range
range(int32_t n, TrimRequest r) {
  Range out;
  out.ok = resolveTrimRange(n, r, out.start, out.count, out.err, out.warn);
  return out;
}

TrimRequest
req(const char* ss, const char* to, const char* t, const char* fps = "30") {
  TrimRequest r;
  std::string err;
  EXPECT_TRUE(parseFrameRate(fps, r.fpsNum, r.fpsDen, err)) << err;
  if (ss) r.hasSs = parseTimeUs(ss, r.ssUs, err);
  if (to) r.hasTo = parseTimeUs(to, r.toUs, err);
  if (t) r.hasT = parseTimeUs(t, r.tUs, err);
  return r;
}

// Two triangles sharing an edge, plus a third one far away.
//   v0(0,0,0) v1(1,0,0) v2(0,1,0) v3(1,1,0) v4(5,5,5) v5(6,5,5) v6(5,6,5)
TriangleMesh<double>
sampleMesh() {
  TriangleMesh<double> m;
  m.addPoint(0, 0, 0);
  m.addPoint(1, 0, 0);
  m.addPoint(0, 1, 0);
  m.addPoint(1, 1, 0);
  m.addPoint(5, 5, 5);
  m.addPoint(6, 5, 5);
  m.addPoint(5, 6, 5);
  m.addTriangle(0, 1, 2);
  m.addTriangle(1, 3, 2);
  m.addTriangle(4, 5, 6);
  return m;
}

std::string
tmpPath(const std::string& name) {
  return ::testing::TempDir() + "trimCrop_" + name;
}

void
writeText(const std::string& path, const std::string& text) {
  std::ofstream o(path, std::ios::binary);
  o << text;
}

std::string
readText(const std::string& path) {
  std::ifstream      i(path, std::ios::binary);
  std::ostringstream s;
  s << i.rdbuf();
  return s.str();
}

}  // namespace

//============================================================================

TEST(TrimCrop, TimeSyntax) {
  EXPECT_EQ(us("5"), 5000000);
  EXPECT_EQ(us("5.5"), 5500000);
  EXPECT_EQ(us(".25"), 250000);
  EXPECT_EQ(us("00:05"), 5000000);
  EXPECT_EQ(us("01:02:03.5"), 3723500000LL);
  EXPECT_EQ(us("100:00:00"), 360000000000LL);
  EXPECT_EQ(us("1500ms"), 1500000);
  EXPECT_EQ(us("1.5ms"), 1500);
  EXPECT_EQ(us("250000us"), 250000);
  EXPECT_EQ(us("2s"), 2000000);
  EXPECT_EQ(us("0.1234567"), 123456);  // truncated like ffmpeg
  EXPECT_TRUE(timeFails("abc"));
  EXPECT_TRUE(timeFails("-1"));
  EXPECT_TRUE(timeFails("1:60"));
  EXPECT_TRUE(timeFails("90:00"));
  EXPECT_TRUE(timeFails(""));
  EXPECT_TRUE(timeFails("1:2:3:4"));
  EXPECT_TRUE(timeFails("5x"));
  EXPECT_TRUE(timeFails("99999999999999999999"));
}

TEST(TrimCrop, FrameRate) {
  int64_t     n = 0, d = 0;
  std::string err;
  ASSERT_TRUE(parseFrameRate("30", n, d, err));
  EXPECT_EQ(n, 30);
  EXPECT_EQ(d, 1);
  ASSERT_TRUE(parseFrameRate("29.97", n, d, err));
  EXPECT_EQ(n, 2997);
  EXPECT_EQ(d, 100);
  ASSERT_TRUE(parseFrameRate("30000/1001", n, d, err));
  EXPECT_EQ(n, 30000);
  EXPECT_EQ(d, 1001);
  ASSERT_TRUE(parseFrameRate("60/2", n, d, err));
  EXPECT_EQ(n, 30);
  EXPECT_EQ(d, 1);
  EXPECT_FALSE(parseFrameRate("0", n, d, err));
  EXPECT_FALSE(parseFrameRate("-1", n, d, err));
  EXPECT_FALSE(parseFrameRate("1/0", n, d, err));
  EXPECT_FALSE(parseFrameRate("fast", n, d, err));
}

TEST(TrimCrop, RangeHalfOpen) {
  // -ss 00:05 -to 00:10 at 30 fps keeps offsets 150..299.
  Range r = range(600, req("00:05", "00:10", nullptr));
  ASSERT_TRUE(r.ok) << r.err;
  EXPECT_EQ(r.start, 150);
  EXPECT_EQ(r.count, 150);
  // -ss 1 -t 1 is the same as -ss 1 -to 2.
  r = range(600, req("1", nullptr, "1"));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 30);
  EXPECT_EQ(r.count, 30);
}

TEST(TrimCrop, RangeDefaultsAndClamp) {
  Range r = range(40, req(nullptr, nullptr, nullptr));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 0);
  EXPECT_EQ(r.count, 40);
  r = range(40, req("1", "100", nullptr));  // -to past the end is clamped
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 30);
  EXPECT_EQ(r.count, 10);
  r = range(40, req(nullptr, "0.5", nullptr));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 0);
  EXPECT_EQ(r.count, 15);
}

TEST(TrimCrop, RangeTOverridesTo) {
  Range r = range(600, req("1", "10", "1"));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.count, 30);
  EXPECT_FALSE(r.warn.empty());
}

TEST(TrimCrop, RangeErrors) {
  EXPECT_FALSE(range(600, req("2", "1", nullptr)).ok);  // -to < -ss
  EXPECT_FALSE(range(600, req("2", "2", nullptr)).ok);  // -to == -ss
  EXPECT_FALSE(range(600, req(nullptr, nullptr, "0")).ok);
  EXPECT_FALSE(range(40, req("2", nullptr, nullptr)).ok);  // past the end
  EXPECT_FALSE(range(0, req(nullptr, nullptr, nullptr)).ok);
  // [0.01, 0.02) holds no frame at 30 fps.
  EXPECT_FALSE(range(600, req("0.01", "0.02", nullptr)).ok);
}

TEST(TrimCrop, RangeExactBoundaries) {
  // 0.1 s * 30 fps is exactly frame 3: kept as the first frame.
  Range r = range(600, req("0.1", "0.2", nullptr));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 3);
  EXPECT_EQ(r.count, 3);
  // At 30000/1001 fps, frame 30 is at 1.001 s.
  r = range(600, req("1.001", nullptr, nullptr, "30000/1001"));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 30);
  r = range(600, req("1.000999", nullptr, nullptr, "30000/1001"));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 30);
  r = range(600, req("1.001001", nullptr, nullptr, "30000/1001"));
  ASSERT_TRUE(r.ok);
  EXPECT_EQ(r.start, 31);
}

TEST(TrimCrop, CropBoxParsing) {
  CropBox     b;
  std::string err;
  ASSERT_TRUE(parseCropBox("-1, -2,-3, 1,2 ,3", b, err)) << err;
  EXPECT_EQ(b.min[0], -1);
  EXPECT_EQ(b.min[2], -3);
  EXPECT_EQ(b.max[1], 2);
  EXPECT_TRUE(parseCropBox("0,0,0,0,1,1", b, err));  // min == max allowed
  EXPECT_FALSE(parseCropBox("1,2,3,4,5", b, err));
  EXPECT_FALSE(parseCropBox("1,2,3,4,5,6,7", b, err));
  EXPECT_FALSE(parseCropBox("2,0,0,1,1,1", b, err));  // xmin > xmax
  EXPECT_FALSE(parseCropBox("nan,0,0,1,1,1", b, err));
  EXPECT_FALSE(parseCropBox("inf,0,0,1,1,1", b, err));
  EXPECT_FALSE(parseCropBox("a,0,0,1,1,1", b, err));
  EXPECT_FALSE(parseCropBox("0,,0,1,1,1", b, err));
}

TEST(TrimCrop, FaceMask) {
  const auto  m = sampleMesh();
  CropBox     b;
  std::string err;
  ASSERT_TRUE(parseCropBox("0,0,0,1,1,1", b, err));  // boundary inclusive
  auto keep = cropFaceMask(m, b);
  EXPECT_EQ(keep, (std::vector<uint8_t>{1, 1, 0}));
  ASSERT_TRUE(parseCropBox("0,0,0,0.9,1,1", b, err));  // v1, v3 outside
  keep = cropFaceMask(m, b);
  EXPECT_EQ(keep, (std::vector<uint8_t>{0, 0, 0}));
  // A box strictly inside a triangle (no vertex inside) drops it.
  ASSERT_TRUE(parseCropBox("0.1,0.1,-1,0.2,0.2,1", b, err));
  keep = cropFaceMask(m, b);
  EXPECT_EQ(countKept(keep), 0);
}

TEST(TrimCrop, CompactionPositionsUVsNormalsMaterials) {
  auto m = sampleMesh();
  // Indexed UVs: one UV per corner.
  for (int i = 0; i < 9; ++i) m.addTexCoord(0.1 * i, 0.2 * i);
  m.addTexCoordTriangle(0, 1, 2);
  m.addTexCoordTriangle(3, 4, 5);
  m.addTexCoordTriangle(6, 7, 8);
  // Indexed normals, shared.
  m.addNormal(0, 0, 1);
  m.addNormal(1, 0, 0);
  m.addNormalTriangle(0, 0, 0);
  m.addNormalTriangle(0, 0, 0);
  m.addNormalTriangle(1, 1, 1);
  for (int i = 0; i < 7; ++i) m.addColour(i, i, i);
  m.addMaterialIdx(0);
  m.addMaterialIdx(0);
  m.addMaterialIdx(1);
  m.setMaterialNames({"a", "b"});

  TriangleMesh<double> out;
  applyFaceMask(m, std::vector<uint8_t>{0, 0, 1}, out);
  ASSERT_EQ(out.pointCount(), 3);
  ASSERT_EQ(out.triangleCount(), 1);
  EXPECT_EQ(out.point(0), Vec3<double>(5, 5, 5));
  EXPECT_EQ(out.triangle(0), Vec3<int>(0, 1, 2));
  EXPECT_EQ(out.colourCount(), 3);
  EXPECT_EQ(out.colour(0), Vec3<double>(4, 4, 4));
  ASSERT_EQ(out.texCoordCount(), 3);
  EXPECT_DOUBLE_EQ(out.texCoord(0)[0], 0.6);
  EXPECT_EQ(out.texCoordTriangle(0), Vec3<int>(0, 1, 2));
  ASSERT_EQ(out.normalCount(), 1);
  EXPECT_EQ(out.normal(0), Vec3<double>(1, 0, 0));
  EXPECT_EQ(out.normalTriangle(0), Vec3<int>(0, 0, 0));
  ASSERT_EQ(out.materialIdxs().size(), 1u);
  EXPECT_EQ(out.materialIdxs()[0], 1);
  EXPECT_EQ(out.materialNames().size(), 2u);
  std::string err;
  EXPECT_TRUE(validateMesh(out, err)) << err;
}

TEST(TrimCrop, CompactionPerVertexUVsAndNormals) {
  auto m = sampleMesh();
  for (int i = 0; i < 7; ++i) {
    m.addTexCoord(0.1 * i, 0.0);  // per-vertex (PLY texture_u/v)
    m.addNormal(0, 0, i);         // per-vertex normals
  }
  TriangleMesh<double> out;
  applyFaceMask(m, std::vector<uint8_t>{1, 1, 0}, out);
  ASSERT_EQ(out.pointCount(), 4);
  ASSERT_EQ(out.texCoordCount(), 4);
  ASSERT_EQ(out.texCoordTriangles().size(), 2u);  // now indexed
  EXPECT_EQ(out.texCoordTriangles(), out.triangles());
  EXPECT_DOUBLE_EQ(out.texCoord(out.triangle(1)[1])[0], 0.3);  // v3
  ASSERT_EQ(out.normalCount(), 4);
  EXPECT_TRUE(out.normalTriangles().empty());
  EXPECT_EQ(out.normal(out.triangle(1)[1]), Vec3<double>(0, 0, 3));
}

TEST(TrimCrop, ConnectivityAndValidation) {
  auto a = sampleMesh();
  auto b = sampleMesh();
  b.point(0) = Vec3<double>(9, 9, 9);
  EXPECT_TRUE(sameConnectivity(a, b));
  b.triangles()[0] = Vec3<int>(0, 2, 1);
  EXPECT_FALSE(sameConnectivity(a, b));

  std::string err;
  EXPECT_TRUE(validateMesh(a, err));
  a.triangles()[2] = Vec3<int>(4, 5, 7);
  EXPECT_FALSE(validateMesh(a, err));
  TriangleMesh<double> empty;
  EXPECT_FALSE(validateMesh(empty, err));
  auto c = sampleMesh();
  c.addTexCoord(0, 0);
  c.addTexCoordTriangle(0, 0, 0);  // 1 UV face for 3 faces
  EXPECT_FALSE(validateMesh(c, err));
}

TEST(TrimCrop, UnionBoxNegative) {
  TriangleMesh<double> m;
  m.addPoint(-3, -2, -1);
  m.addPoint(-1, -5, -2);
  UnionBox u;
  u.add(m);
  EXPECT_EQ(u.min[0], -3);
  EXPECT_EQ(u.min[1], -5);
  EXPECT_EQ(u.max[0], -1);
  EXPECT_EQ(u.max[2], -1);
}

TEST(TrimCrop, WriteObjExactRoundTrips) {
  TriangleMesh<double> m;
  m.addPoint(0.1, 1884.3812345678901, -2.5e-9);
  m.addPoint(1.0 / 3.0, 2, 3);
  m.addPoint(4, 5, 6);
  m.addTriangle(0, 1, 2);
  m.addTexCoord(0.123456789012, 0.5);
  m.addTexCoord(0.25, 0.75);
  m.addTexCoord(1, 0);
  m.addTexCoordTriangle(0, 1, 2);
  const std::string path = tmpPath("exact.obj");
  std::string       err;
  ASSERT_TRUE(writeObjExact(m, path, "exact.mtl", "mat", err)) << err;
  const std::string text = readText(path);
  EXPECT_NE(text.find("mtllib exact.mtl\n"), std::string::npos);
  EXPECT_NE(text.find("usemtl mat\n"), std::string::npos);
  EXPECT_NE(text.find("v 0.1 "), std::string::npos);  // shortest form
  TriangleMesh<double> r;
  ASSERT_TRUE(r.load(path));
  ASSERT_EQ(r.pointCount(), 3);
  for (int i = 0; i < 3; ++i) EXPECT_EQ(r.point(i), m.point(i));
  ASSERT_EQ(r.texCoordCount(), 3);
  for (int i = 0; i < 3; ++i) EXPECT_EQ(r.texCoord(i), m.texCoord(i));
  EXPECT_EQ(r.texCoordTriangle(0), Vec3<int>(0, 1, 2));
  std::remove(path.c_str());
}

TEST(TrimCrop, ScanObj) {
  const std::string path = tmpPath("scan.obj");
  ObjInfo           info;
  std::string       err;

  writeText(path, "mtllib a.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl m1\n"
                  "f 1 2 3\nusemtl m1\nf 1 2 3\n");
  ASSERT_TRUE(scanObj(path, info, err));
  EXPECT_EQ(info.mtllib, "a.mtl");
  EXPECT_EQ(info.materials, (std::vector<std::string>{"m1"}));
  EXPECT_TRUE(info.unsupported.empty()) << info.unsupported;

  auto flags = [&](const std::string& text) {
    writeText(path, text);
    EXPECT_TRUE(scanObj(path, info, err));
    return !info.unsupported.empty();
  };
  EXPECT_TRUE(flags("v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nf 1//1 2//1 3//1\n"));
  EXPECT_TRUE(flags("v 0 0 0\nv 1 0 0\nv 0 1 0\nf -3 -2 -1\n"));
  EXPECT_TRUE(flags("v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nf 1 2 3 4\n"));
  EXPECT_TRUE(flags("v 0 0 0 1 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
  EXPECT_TRUE(flags("v 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\nf 1 2 3\r\n"));
  EXPECT_TRUE(flags("v 0 0 0\n   \nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
  EXPECT_TRUE(flags("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2/1 3\n"));
  EXPECT_FALSE(flags("v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nf 1/1 2/1 3/1\n"));
  std::remove(path.c_str());
}

TEST(TrimCrop, CopyObjRewriting) {
  const std::string src = tmpPath("copy_src.obj");
  const std::string dst = tmpPath("copy_dst.obj");
  std::string       err;
  const std::string body = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";

  // Rewrites mtllib, keeps the rest byte for byte.
  writeText(src, "# c\nmtllib old.mtl\nusemtl m\n" + body);
  ASSERT_TRUE(copyObjRewriting(src, dst, "new.mtl", "m", false, err));
  EXPECT_EQ(readText(dst), "# c\nmtllib new.mtl\nusemtl m\n" + body);

  // Inserts mtllib at the top and usemtl before the first face.
  writeText(src, body);
  ASSERT_TRUE(copyObjRewriting(src, dst, "new.mtl", "mat0", false, err));
  EXPECT_EQ(readText(dst),
            "mtllib new.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl mat0\n"
            "f 1 2 3\n");

  // Drops material statements.
  writeText(src, "mtllib old.mtl\nusemtl m\n" + body);
  ASSERT_TRUE(copyObjRewriting(src, dst, "", "", true, err));
  EXPECT_EQ(readText(dst), body);

  // No material work: verbatim, including CRLF and a missing final newline.
  writeText(src, "v 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\nf 1 2 3");
  ASSERT_TRUE(copyObjRewriting(src, dst, "", "", false, err));
  EXPECT_EQ(readText(dst), "v 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\nf 1 2 3");
  std::remove(src.c_str());
  std::remove(dst.c_str());
}

TEST(TrimCrop, WriteMtl) {
  const std::string src = tmpPath("src.mtl");
  const std::string dst = tmpPath("dst.mtl");
  std::string       err;
  writeText(src, "newmtl a\nKd 1 1 1\nmap_Kd a.png\nmap_Bump n.png\n\n"
                 "  newmtl\tb\nNs 5\n");
  EXPECT_EQ(firstMaterialName(src), "a");
  bool dropped = false;
  ASSERT_TRUE(writeMtl(src, dst, "a", "out.png", err, &dropped)) << err;
  EXPECT_EQ(readText(dst),
            "newmtl a\nKd 1 1 1\nmap_Kd out.png\n\n  newmtl\tb\nNs 5\n");
  EXPECT_TRUE(dropped);  // map_Bump pointed next to the source
  // Other materials lose their (now dangling) maps; 'b' gets the texture.
  ASSERT_TRUE(writeMtl(src, dst, "b", "out.png", err)) << err;
  EXPECT_EQ(readText(dst),
            "newmtl a\nKd 1 1 1\n\n  newmtl\tb\nNs 5\nmap_Kd out.png\n");
  ASSERT_TRUE(writeMtl(src, dst, "zzz", "out.png", err));
  EXPECT_EQ(readText(dst),
            "newmtl a\nKd 1 1 1\n\n  newmtl\tb\nNs 5\n"
            "\nnewmtl zzz\nmap_Kd out.png\n");
  ASSERT_TRUE(writeMtl("", dst, "material0000", "t.png", err));
  EXPECT_NE(readText(dst).find("map_Kd t.png\n"), std::string::npos);
  std::remove(src.c_str());
  std::remove(dst.c_str());
}

TEST(TrimCrop, PlyHeaderAndTextureComment) {
  const std::string src = tmpPath("src.ply");
  const std::string dst = tmpPath("dst.ply");
  std::string       err;
  const std::string header =
    "ply\nformat binary_little_endian 1.0\ncomment TextureFile old.png\n"
    "element vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
    "element face 1\nproperty list uchar int vertex_indices\n"
    "property list uchar float texcoord\nend_header\n";
  const std::string bin("\x01\x02\n\x00\xff", 5);
  writeText(src, header + bin);

  PlyInfo info;
  ASSERT_TRUE(scanPlyHeader(src, info, err)) << err;
  EXPECT_EQ(info.vertexCount, 3);
  EXPECT_EQ(info.faceCount, 1);
  EXPECT_TRUE(info.hasVertexIndices);
  EXPECT_EQ(info.texcoordType, "float");
  EXPECT_EQ(info.textureFile, "old.png");
  EXPECT_TRUE(plyUnsupported(info).empty());

  ASSERT_TRUE(copyPlyRewritingTexture(src, dst, "new.png", false, err));
  std::string expect = header;
  expect.replace(expect.find("old.png"), 7, "new.png");
  EXPECT_EQ(readText(dst), expect + bin);

  ASSERT_TRUE(copyPlyRewritingTexture(src, dst, "", true, err));
  std::string dropped = header;
  dropped.erase(dropped.find("comment TextureFile"),
                std::string("comment TextureFile old.png\n").size());
  EXPECT_EQ(readText(dst), dropped + bin);

  // No TextureFile comment: inserted after the format line.
  writeText(src, dropped + bin);
  ASSERT_TRUE(copyPlyRewritingTexture(src, dst, "t.png", false, err));
  EXPECT_EQ(readText(dst), header.substr(0, header.find("comment"))
                             + "comment TextureFile t.png\n"
                             + header.substr(header.find("element vertex"))
                             + bin);

  writeText(src, "ply\nformat ascii 1.0\nelement vertex 0\nend_header\n");
  ASSERT_TRUE(scanPlyHeader(src, info, err));
  EXPECT_FALSE(plyUnsupported(info).empty());
  writeText(src, "not a ply\n");
  EXPECT_FALSE(scanPlyHeader(src, info, err));
  std::remove(src.c_str());
  std::remove(dst.c_str());
}

TEST(TrimCrop, PlyFaceListLengths) {
  const std::string path = tmpPath("lists.ply");
  std::string       err;
  auto              head = [](int faces) {
    return "ply\nformat binary_little_endian 1.0\nelement vertex 4\n"
           "property float x\nproperty float y\nproperty float z\n"
           "element face "
           + std::to_string(faces)
           + "\nproperty list uchar int vertex_indices\nend_header\n";
  };
  std::string verts(4 * 12, '\0');
  auto        face = [](std::initializer_list<int> idx) {
    std::string f(1, static_cast<char>(idx.size()));
    for (int i : idx) f.append(reinterpret_cast<const char*>(&i), 4);
    return f;
  };
  PlyInfo info;
  writeText(path, head(2) + verts + face({0, 1, 2}) + face({1, 3, 2}));
  ASSERT_TRUE(scanPlyHeader(path, info, err)) << err;
  EXPECT_TRUE(checkPlyFaceLists(path, info, err)) << err;
  // A 2-index face followed by a 4-index face fills 6 slots: rejected.
  writeText(path, head(2) + verts + face({0, 1}) + face({0, 1, 2, 3}));
  ASSERT_TRUE(scanPlyHeader(path, info, err));
  EXPECT_FALSE(checkPlyFaceLists(path, info, err));
  // Truncated body.
  writeText(path, head(2) + verts + face({0, 1, 2}));
  ASSERT_TRUE(scanPlyHeader(path, info, err));
  EXPECT_FALSE(checkPlyFaceLists(path, info, err));
  // ASCII.
  writeText(path,
            "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\n"
            "property float y\nproperty float z\nelement face 1\n"
            "property list uchar int vertex_indices\nend_header\n"
            "0 0 0\n1 0 0\n0 1 0\n4 0 1 2 0\n");
  ASSERT_TRUE(scanPlyHeader(path, info, err));
  EXPECT_FALSE(checkPlyFaceLists(path, info, err));
  std::remove(path.c_str());
}

TEST(TrimCrop, ScanObjMatchesLoaderTokenizing) {
  const std::string path = tmpPath("indent.obj");
  ObjInfo           info;
  std::string       err;
  writeText(path, "  mtllib a b.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
                  "   usemtl m\n  f 1 2 3 4\n");
  ASSERT_TRUE(scanObj(path, info, err));
  EXPECT_EQ(info.mtllib, "a b.mtl");
  EXPECT_EQ(info.materials, (std::vector<std::string>{"m"}));
  EXPECT_FALSE(info.unsupported.empty());  // indented quad
  writeText(path, "v\t0\t0\t0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
  ASSERT_TRUE(scanObj(path, info, err));
  EXPECT_FALSE(info.unsupported.empty());  // tabs
  std::remove(path.c_str());
}

TEST(TrimCrop, LargeTimesDoNotOverflow) {
  int64_t k = 0;
  // 100 hours at 2997002997/100000000 fps: the product exceeds int64.
  ASSERT_TRUE(frameIndexCeil(360000000000LL, 2997002997LL, 100000000LL, k));
  EXPECT_EQ(k, 10789211LL);
  std::string err;
  int64_t     v = 0;
  EXPECT_FALSE(parseTimeUs("9223372036854775807", v, err));
  EXPECT_FALSE(parseTimeUs("2562047788:00:00", v, err));
}

TEST(TrimCrop, EmptyFractionAccepted) {
  std::string err;
  int64_t     v = 0;
  ASSERT_TRUE(parseTimeUs("5.", v, err));
  EXPECT_EQ(v, 5000000);
  ASSERT_TRUE(parseTimeUs("00:05.", v, err));
  EXPECT_EQ(v, 5000000);
  EXPECT_FALSE(parseTimeUs(".", v, err));
  EXPECT_FALSE(parseTimeUs("5.x", v, err));
}

TEST(TrimCrop, ObjFacesWithoutUVsStayWithoutUVs) {
  // OBJ "f 1 2 3" with as many vt as v lines: the vt are not face UVs.
  TriangleMesh<double> m;
  for (int i = 0; i < 3; ++i) {
    m.addPoint(i, 0, 0);
    m.addTexCoord(0.1 * i, 0.2);
  }
  m.addTriangle(0, 1, 2);
  TriangleMesh<double> out;
  applyFaceMask(m, std::vector<uint8_t>{1}, out, /*perVertexAttrs=*/false);
  EXPECT_EQ(out.texCoordCount(), 0);
  EXPECT_TRUE(out.texCoordTriangles().empty());
  applyFaceMask(m, std::vector<uint8_t>{1}, out);  // PLY texture_u/v
  EXPECT_EQ(out.texCoordCount(), 3);
  EXPECT_EQ(out.texCoordTriangles().size(), 1u);
}

TEST(TrimCrop, CopyObjCollapsesSeveralMtllib) {
  const std::string src = tmpPath("multi_src.obj");
  const std::string dst = tmpPath("multi_dst.obj");
  writeText(src, "mtllib a.mtl\nmtllib b.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\n"
                 "usemtl m\nf 1 2 3\n");
  std::string err;
  ASSERT_TRUE(copyObjRewriting(src, dst, "out.mtl", "m", false, err)) << err;
  std::string data;
  ASSERT_TRUE(readFile(dst, data, err));
  EXPECT_EQ(data, "mtllib out.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl m\n"
                  "f 1 2 3\n");
  std::remove(src.c_str());
  std::remove(dst.c_str());
}
