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
