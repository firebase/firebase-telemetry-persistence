// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <gtest/gtest.h>

#include <cstddef>
#include <utility>
#include <vector>

#include "firebase/telemetry/persistence/detail/header.h"
#include "firebase/telemetry/persistence/detail/managed_mmap.h"
#include "firebase/telemetry/persistence/detail/mmap_config.h"
#include "firebase/telemetry/persistence/detail/span_data_impl.h"
#include "firebase/telemetry/persistence/detail/types.h"
#include "firebase/telemetry/persistence/mmap_size.h"
#include "firebase/telemetry/persistence/span.h"
#include "tests/test_utils.h"

using namespace firebase::telemetry::persistence;
using namespace firebase::telemetry::persistence::detail;

TEST(SpanDataImplTest, HeaderValidationAndReset) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  EXPECT_FALSE(is_header_valid(header));

  reset_header(header, MmapSize::Small);
  EXPECT_TRUE(is_header_valid(header));

  SpanDataImpl span_data(std::move(header));
  EXPECT_EQ(0, span_data.count());
}

TEST(SpanDataImplTest, SetAndGetSpan) {
  ManagedMmap<Header> header = make_header(MmapSize::Medium);
  reset_header(header, MmapSize::Medium);
  SpanDataImpl span_data(std::move(header));
  span_data.reset();

  Span src = simple_span(1, "TestSpan", {{"k", "v"}}, 42);

  offset_t offset = span_data.add(src);

  Span result = span_data.get(offset);
  EXPECT_EQ("TestSpan", result.name());
  EXPECT_EQ("v", get_attribute(result, "k"));

  EXPECT_EQ(1, span_data.get_span_id(offset));
  EXPECT_EQ(42, span_data.get_start_time(offset));
}

TEST(SpanDataImplTest, MaxSpanCount) {
  ManagedMmap<Header> header = make_header(MmapSize::Large);
  SpanDataImpl span_data(std::move(header));

  EXPECT_EQ(1000, span_data.max_count());
}

TEST(SpanDataImplTest, ClearSpan) {
  ManagedMmap<Header> header = make_header(MmapSize::Large);
  reset_header(header, MmapSize::Large);
  SpanDataImpl span_data(std::move(header));
  span_data.reset();

  Span src = simple_span(1, "ToClear");
  offset_t offset = span_data.add(src);

  EXPECT_EQ("ToClear", span_data.get(offset).name());

  span_data.remove(offset);
  EXPECT_EQ(0, span_data.count());
  EXPECT_TRUE(span_data.recover().empty());
}

TEST(SpanDataImplTest, AttributeManipulation) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  SpanDataImpl span_data(std::move(header));
  span_data.reset();

  Span src = simple_span(1, "AttrTest");
  offset_t offset = span_data.add(src);

  std::size_t attr_index =
      span_data.set_attribute_on_span(offset, "key", "val");
  EXPECT_LT(attr_index, mmap_config<MmapSize::Small>.max_attributes);

  Span span = span_data.get(offset);
  EXPECT_EQ("val", get_attribute(span, "key"));

  span_data.set_attribute_on_span(offset, "key", "updated_val");
  EXPECT_EQ("updated_val", get_attribute(span_data.get(offset), "key"));
}

TEST(SpanDataImplTest, RecoverMultipleSpans) {
  SpanDataImpl span_data = make_span_data(MmapSize::Medium);
  span_data.add(Span({1, 2}, 3, 4, 5, 0, "RecoverMe", {{"a", "b"}}));
  span_data.add(simple_span(2, "RecoverMe2", {{"c", "d"}}));
  span_data.add(simple_span(4, "RecoverMe3"));

  std::vector<Span> recovered = span_data.recover();
  ASSERT_EQ(3, recovered.size());
  EXPECT_EQ(3, recovered[0].span_id());
  EXPECT_EQ("RecoverMe", recovered[0].name());
  EXPECT_EQ("b", get_attribute(recovered[0], "a"));

  EXPECT_EQ("RecoverMe2", recovered[1].name());
  EXPECT_EQ("d", get_attribute(recovered[1], "c"));

  EXPECT_EQ("RecoverMe3", recovered[2].name());
  EXPECT_TRUE(recovered[2].attributes().empty());
}

TEST(SpanDataImplDeathTest, GetRemovedSpanDeathTest) {
  SpanDataImpl span_data = make_span_data(MmapSize::Small);
  offset_t first = span_data.add(simple_span(100, "RecoverMe", {{"a", "b"}}));
  offset_t second = span_data.add(simple_span(200, "DeleteMe", {{"c", "e"}}));
  span_data.remove(second);

  EXPECT_EQ("RecoverMe", span_data.get(first).name());
  EXPECT_DEATH({ span_data.get(second); }, "tag == EntryTag::Span");
}
