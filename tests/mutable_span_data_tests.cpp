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

#include <cstdint>
#include <string>
#include <vector>

#include "firebase/telemetry/persistence/detail/span_data_impl.h"
#include "firebase/telemetry/persistence/mmap_size.h"
#include "firebase/telemetry/persistence/mutable_span_data.h"
#include "firebase/telemetry/persistence/span.h"
#include "tests/test_utils.h"

using namespace firebase::telemetry::persistence;
using namespace detail;

TEST(MutableSpanDataTest, OverwriteSpan) {
  SpanDataImpl impl = make_span_data(MmapSize::Medium);
  MutableSpanData mutable_span_data(impl);
  mutable_span_data.add(simple_span(100, "Original", {{"a", "b"}}));
  mutable_span_data.add(simple_span(100, "Overwrite", {{"c", "d"}}));

  EXPECT_EQ(1, impl.count());
  std::vector<Span> recovered = impl.recover();
  ASSERT_EQ(1, recovered.size());
  EXPECT_EQ("Original", recovered[0].name());
  EXPECT_EQ("b", get_attribute(recovered[0], "a"));
}

TEST(MutableSpanDataTest, SwapAndRemove) {
  SpanDataImpl impl = make_span_data(MmapSize::Small);
  MutableSpanData mutable_span_data(impl);

  Span span1 = simple_span(100, "Span1");
  Span span2 = simple_span(200, "Span2");
  Span span3 = simple_span(300, "Span3");

  mutable_span_data.add(span1);
  mutable_span_data.add(span2);
  mutable_span_data.add(span3);
  EXPECT_EQ(3, mutable_span_data.count());

  // Remove span 200, raw data swaps in span 300
  mutable_span_data.remove(200);
  EXPECT_EQ(2, mutable_span_data.count());

  mutable_span_data.set_attribute_on_span(300, "swapped_key", "swapped_val");

  std::vector<Span> recovered = impl.recover();
  ASSERT_EQ(2, recovered.size());
  EXPECT_EQ(100, recovered[0].span_id());

  EXPECT_EQ(300, recovered[1].span_id());
  EXPECT_EQ("Span3", recovered[1].name());
  EXPECT_EQ("swapped_val", get_attribute(recovered[1], "swapped_key"));
}

TEST(MutableSpanDataTest, RecoverAfterMutations) {
  SpanDataImpl impl = make_span_data(MmapSize::Medium);
  MutableSpanData mutable_span_data(impl);
  mutable_span_data.add(simple_span(100, "RecoverMe", {{"a", "b"}}));
  mutable_span_data.add(simple_span(200, "RecoverMe2", {{"c", "d"}}));
  mutable_span_data.add(simple_span(300, "RecoverMe3"));

  mutable_span_data.set_attribute_on_span(100, "new_key", "new_value");
  mutable_span_data.set_attribute_on_span(100, "a", "new_value_for_a");
  mutable_span_data.remove(200);
  mutable_span_data.set_attribute_on_span(300, "e", "f");

  std::vector<Span> recovered = impl.recover();
  ASSERT_EQ(2, recovered.size());
  EXPECT_EQ("RecoverMe", recovered[0].name());
  EXPECT_EQ("new_value_for_a", get_attribute(recovered[0], "a"));
  EXPECT_EQ("new_value", get_attribute(recovered[0], "new_key"));

  EXPECT_EQ("RecoverMe3", recovered[1].name());
  EXPECT_EQ("f", get_attribute(recovered[1], "e"));
}

TEST(MutableSpanDataTest, AddWhenFullPrunes) {
  SpanDataImpl impl = make_span_data(MmapSize::Small);
  MutableSpanData mutable_span_data(impl);

  // Fill the data with start times in insertion order
  for (int i = 1; i <= impl.max_count(); ++i) {
    Span src = simple_span(i, "Span_" + std::to_string(i), {}, i);
    mutable_span_data.add(src);
  }
  EXPECT_EQ(impl.max_count(), mutable_span_data.count());

  // Then add another one when full
  mutable_span_data.add(simple_span(999, "NewestSpan", {}, 999));
  EXPECT_EQ(impl.max_count(), mutable_span_data.count());

  mutable_span_data.set_attribute_on_span(1, "key", "should_be_ignored");
  mutable_span_data.set_attribute_on_span(999, "key", "updated_value");

  std::vector<Span> recovered = impl.recover();
  EXPECT_EQ(impl.max_count(), recovered.size());

  bool found_1 = false;
  bool found_999 = false;
  for (const Span& span : recovered) {
    if (span.span_id() == 1) found_1 = true;
    if (span.span_id() == 999) {
      found_999 = true;
      EXPECT_EQ("updated_value", get_attribute(span, "key"));
    }
  }

  EXPECT_FALSE(found_1);   // Span 1 had the earliest start time
  EXPECT_TRUE(found_999);  // Span 999 was just added and should be present
}

TEST(MutableSpanDataTest, AddWhenFullPrunesEarliestStartTimeNotFirstAdded) {
  SpanDataImpl impl = make_span_data(MmapSize::Small);
  MutableSpanData mutable_span_data(impl);

  // Fill the data with start times in reverse insertion order, last is oldest
  for (std::uint64_t i = 1; i <= impl.max_count(); ++i) {
    mutable_span_data.add(simple_span(i, "", {}, 1000 - i));
  }
  std::uint64_t last_added = impl.max_count();

  mutable_span_data.add(simple_span(999, "NewestSpan", {}, 2000));
  EXPECT_EQ(impl.max_count(), mutable_span_data.count());

  std::vector<Span> recovered = impl.recover();
  bool found_first = false;
  bool found_last = false;
  for (const Span& span : recovered) {
    std::uint64_t id = span.span_id();
    if (id == 1) found_first = true;
    if (id == last_added) found_last = true;
  }

  EXPECT_TRUE(found_first);  // First added, but not the earliest start time
  EXPECT_FALSE(found_last);  // Last added, but the earliest start time
}

TEST(MutableSpanDataTest, AddWhenFullBreaksStartTimeTiesByLowestOffset) {
  SpanDataImpl impl = make_span_data(MmapSize::Small);
  MutableSpanData mutable_span_data(impl);

  for (std::uint64_t i = 1; i <= impl.max_count(); ++i) {
    mutable_span_data.add(simple_span(i, "", {}, 500));
  }

  mutable_span_data.add(simple_span(999, "NewestSpan", {}, 500));

  std::vector<Span> recovered = impl.recover();
  ASSERT_EQ(impl.max_count(), recovered.size());
  bool found_1 = false;
  bool found_999 = false;
  for (const Span& span : recovered) {
    if (span.span_id() == 1) found_1 = true;
    if (span.span_id() == 999) found_999 = true;
  }
  EXPECT_FALSE(found_1);
  EXPECT_TRUE(found_999);
}

TEST(MutableSpanDataTest, StressTest) {
  SpanDataImpl impl = make_span_data(MmapSize::Small);
  MutableSpanData mutable_span_data(impl);

  // Run 200 steps of adding 2 spans, and removing 1
  for (std::uint64_t i = 1; i <= 200; ++i) {
    mutable_span_data.add(simple_span(2 * i - 1, "", {}, 2 * i - 1));
    mutable_span_data.add(simple_span(2 * i, "", {}, 2 * i));
    mutable_span_data.remove(i);
  }

  std::vector<Span> recovered = impl.recover();
  EXPECT_EQ(100, recovered.size());  // max_spans for Small size is 100

  std::uint64_t min_id = UINT64_MAX;
  std::uint64_t max_id = 0;
  std::uint64_t sum_ids = 0;

  for (const Span& span : recovered) {
    std::uint64_t id = span.span_id();
    if (id < min_id) {
      min_id = id;
    }
    if (id > max_id) {
      max_id = id;
    }
    sum_ids += id;
  }

  EXPECT_EQ(301, min_id);
  EXPECT_EQ(400, max_id);
  EXPECT_EQ(35050, sum_ids);  // Expect 100 * (301 + 400) / 2
}

TEST(MutableSpanDataTest, EndSpanSetsEndTime) {
  SpanDataImpl impl = make_span_data(MmapSize::Small);
  MutableSpanData mutable_span_data(impl);

  Span span = simple_span(100, "SpanToEnd", {}, 1000);
  mutable_span_data.add(span);
  EXPECT_EQ(0, span.end_time());

  mutable_span_data.end(100, /*end_time=*/2000);

  std::vector<Span> recovered = impl.recover();
  ASSERT_EQ(1, recovered.size());
  EXPECT_EQ(100, recovered[0].span_id());
  EXPECT_EQ(2000, recovered[0].end_time());
}
