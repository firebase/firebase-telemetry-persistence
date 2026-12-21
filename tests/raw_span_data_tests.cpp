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
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "firebase/telemetry/persistence/detail/entry.h"
#include "firebase/telemetry/persistence/detail/entry_arena.h"
#include "firebase/telemetry/persistence/detail/header.h"
#include "firebase/telemetry/persistence/detail/managed_mmap.h"
#include "firebase/telemetry/persistence/detail/marked_span.h"
#include "firebase/telemetry/persistence/detail/memory_layout.h"
#include "firebase/telemetry/persistence/detail/mmap_config.h"
#include "firebase/telemetry/persistence/detail/raw_span_data.h"
#include "firebase/telemetry/persistence/detail/types.h"
#include "firebase/telemetry/persistence/mmap_size.h"
#include "firebase/telemetry/persistence/span.h"
#include "tests/test_utils.h"

using namespace firebase::telemetry::persistence;
using namespace firebase::telemetry::persistence::detail;

namespace {

using MovedEntry = std::pair<offset_t, EntryTag>;

constexpr std::size_t span_entry_size = get_span_entry_size<MmapSize::Small>();

OnEntry record_moves(std::vector<MovedEntry>& moves) {
  return [&moves](offset_t new_offset, Entry entry) {
    moves.emplace_back(new_offset, EntryTag{entry.tag});
  };
}

}  // namespace

TEST(RawSpanDataTest, HeaderValidationAndReset) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  EXPECT_FALSE(is_header_valid(header));

  reset_header(header, MmapSize::Small);
  EXPECT_TRUE(is_header_valid(header));

  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  EXPECT_EQ(0, raw_data.count());
}

TEST(RawSpanDataTest, SetAndGetSpan) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span src = simple_span(1, "TestSpan", {{"k", "v"}});

  offset_t offset = raw_data.add(src);

  Span result = raw_data.get(offset);
  EXPECT_EQ("TestSpan", result.name());
  EXPECT_EQ("v", get_attribute(result, "k"));
}

TEST(RawSpanDataTest, RemoveSpan) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span src = simple_span(1, "ToRemove");
  offset_t offset = raw_data.add(src);

  EXPECT_EQ("ToRemove", raw_data.get(offset).name());

  raw_data.remove(offset);
  EXPECT_EQ(0, raw_data.count());
  EXPECT_TRUE(raw_data.recover().empty());
}

TEST(RawSpanDataTest, RemoveSpanFirst) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span span1 = simple_span(100, "Span1");
  Span span2 = simple_span(200, "Span2");
  Span span3 = simple_span(300, "Span3");

  offset_t first = raw_data.add(span1);
  offset_t second = raw_data.add(span2);
  offset_t third = raw_data.add(span3);
  EXPECT_EQ(3, raw_data.count());

  raw_data.remove(first);

  EXPECT_EQ(2, raw_data.count());
  EXPECT_EQ(200, raw_data.get(second).span_id());
  EXPECT_EQ("Span2", raw_data.get(second).name());
  EXPECT_EQ(300, raw_data.get(third).span_id());
  EXPECT_EQ("Span3", raw_data.get(third).name());
  EXPECT_EQ(2, raw_data.recover().size());
}

TEST(RawSpanDataTest, RemoveSpanMiddle) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span span1 = simple_span(100, "Span1");
  Span span2 = simple_span(200, "Span2");
  Span span3 = simple_span(300, "Span3");

  offset_t first = raw_data.add(span1);
  offset_t second = raw_data.add(span2);
  offset_t third = raw_data.add(span3);
  EXPECT_EQ(3, raw_data.count());

  raw_data.remove(second);

  EXPECT_EQ(2, raw_data.count());
  EXPECT_EQ(100, raw_data.get(first).span_id());
  EXPECT_EQ("Span1", raw_data.get(first).name());
  EXPECT_EQ(300, raw_data.get(third).span_id());
  EXPECT_EQ("Span3", raw_data.get(third).name());
  EXPECT_EQ(2, raw_data.recover().size());
}

TEST(RawSpanDataTest, RemoveSpanLast) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span span1 = simple_span(100, "Span1");
  Span span2 = simple_span(200, "Span2");
  Span span3 = simple_span(300, "Span3");

  offset_t first = raw_data.add(span1);
  offset_t second = raw_data.add(span2);
  offset_t third = raw_data.add(span3);
  EXPECT_EQ(3, raw_data.count());

  raw_data.remove(third);

  EXPECT_EQ(2, raw_data.count());
  EXPECT_EQ(100, raw_data.get(first).span_id());
  EXPECT_EQ("Span1", raw_data.get(first).name());
  EXPECT_EQ(200, raw_data.get(second).span_id());
  EXPECT_EQ("Span2", raw_data.get(second).name());
  EXPECT_EQ(2, raw_data.recover().size());
}

TEST(RawSpanDataTest, AttributeManipulation) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span src = simple_span(1, "AttrTest");
  offset_t offset = raw_data.add(src);

  std::size_t attr_index =
      raw_data.set_attribute_on_span(offset, "key", "val");
  EXPECT_LT(attr_index, mmap_config<MmapSize::Small>.max_attributes);

  Span span = raw_data.get(offset);
  EXPECT_EQ("val", get_attribute(span, "key"));

  raw_data.set_attribute_on_span(offset, "key", "updated_val");
  EXPECT_EQ("updated_val", get_attribute(raw_data.get(offset), "key"));
}

TEST(RawSpanDataTest, AttributeReuseLimit) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  Span src = simple_span(1, "LimitTest");
  offset_t offset = raw_data.add(src);

  std::size_t max_attrs = mmap_config<MmapSize::Small>.max_attributes;

  for (std::size_t i = 0; i < max_attrs; ++i) {
    raw_data.set_attribute_on_span(offset, "k" + std::to_string(i), "v");
  }

  auto raw1 = raw_data.get_raw_span(offset);
  EXPECT_EQ(max_attrs, raw1.attr_count);

  std::size_t fail_idx =
      raw_data.set_attribute_on_span(offset, "too_many", "val");
  EXPECT_EQ(max_attrs, fail_idx);
}

TEST(RawSpanDataTest, RecoverSkipsFreeNonSpanAndWrongSizedEntries) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  ManagedMmap<MemoryLayout<MmapSize::Small>> layout(std::move(header));

  EntryArena arena(layout->data, sizeof (layout->data));
  arena.reset();
  arena.insert(EntryTag::Span,
               simple_span(1, "First").to_raw_span<MmapSize::Small>());
  offset_t removed = arena.insert(
      EntryTag::Span,
      simple_span(2, "Removed").to_raw_span<MmapSize::Small>());
  arena.insert(EntryTag::Log, std::uint64_t{42});
  arena.insert(EntryTag::Span, std::uint64_t{99});  // Wrong size for a RawSpan
  arena.insert(EntryTag::Span,
               simple_span(3, "Last", {{"k", "v"}})
                   .to_raw_span<MmapSize::Small>());
  arena.release(removed);

  const RawSpanData<MmapSize::Small> raw_data(std::move(layout));
  std::vector<Span> recovered = raw_data.recover();

  ASSERT_EQ(2, recovered.size());
  EXPECT_EQ(1, recovered[0].span_id());
  EXPECT_EQ("First", recovered[0].name());
  EXPECT_EQ(3, recovered[1].span_id());
  EXPECT_EQ("Last", recovered[1].name());
  EXPECT_EQ("v", get_attribute(recovered[1], "k"));
}

TEST(RawSpanDataTest, AddReturnsEndAfterRemoveUntilCompacted) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  std::size_t max_spans = raw_data.max_count();
  for (std::uint64_t i = 1; i <= max_spans; ++i) {
    raw_data.add(simple_span(i));
  }

  raw_data.remove(0);
  EXPECT_EQ(max_spans - 1, raw_data.count());
  EXPECT_EQ(raw_data.end(), raw_data.add(simple_span(999)));
  EXPECT_EQ(max_spans - 1, raw_data.count());

  std::vector<MovedEntry> moves;
  raw_data.compact(record_moves(moves));

  ASSERT_EQ(max_spans - 1, moves.size());
  EXPECT_EQ(MovedEntry(0, EntryTag::Span), moves.front());
  EXPECT_EQ(MovedEntry((max_spans - 2) * span_entry_size, EntryTag::Span),
            moves.back());
  EXPECT_EQ((max_spans - 1) * span_entry_size, raw_data.add(simple_span(999)));
  EXPECT_EQ(max_spans, raw_data.count());
}

TEST(RawSpanDataTest, ResetOverGarbageBytes) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  ManagedMmap<MemoryLayout<MmapSize::Small>> layout(std::move(header));
  std::memset(layout->data, 0xff, sizeof (layout->data));
  layout->header.active_span_count = 42;

  RawSpanData<MmapSize::Small> raw_data(std::move(layout));
  raw_data.reset();
  EXPECT_EQ(0, raw_data.count());
  EXPECT_EQ(0, raw_data.add(simple_span(7, "Clean")));

  std::vector<Span> recovered = raw_data.recover();
  ASSERT_EQ(1, recovered.size());
  EXPECT_EQ(7, recovered[0].span_id());
  EXPECT_EQ("Clean", recovered[0].name());
}

TEST(RawSpanDataTest, RemoveCrashAfterReleaseBeforeCompactSkipsRemovedSpan) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  ManagedMmap<MemoryLayout<MmapSize::Small>> layout(std::move(header));

  EntryArena arena(layout->data, sizeof (layout->data));
  arena.reset();
  offset_t first = arena.insert(
      EntryTag::Span, simple_span(1, "First").to_raw_span<MmapSize::Small>());
  arena.insert(EntryTag::Span,
               simple_span(2, "Second").to_raw_span<MmapSize::Small>());
  arena.insert(EntryTag::Span,
               simple_span(3, "Third").to_raw_span<MmapSize::Small>());
  arena.release(first);
  layout->header.active_span_count = 2;

  const RawSpanData<MmapSize::Small> raw_data(std::move(layout));
  std::vector<Span> recovered = raw_data.recover();
  ASSERT_EQ(2, recovered.size());
  EXPECT_EQ(2, recovered[0].span_id());
  EXPECT_EQ(3, recovered[1].span_id());
}

TEST(RawSpanDataTest, RemoveCrashMidCompactDropsOnlyInFlightSpan) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  ManagedMmap<MemoryLayout<MmapSize::Small>> layout(std::move(header));

  EntryArena arena(layout->data, sizeof (layout->data));
  arena.reset();
  arena.insert(EntryTag::Span,
               simple_span(1, "First").to_raw_span<MmapSize::Small>());
  arena.insert(EntryTag::Span,
               simple_span(2, "Second").to_raw_span<MmapSize::Small>());
  arena.insert(EntryTag::Span,
               simple_span(3, "Third").to_raw_span<MmapSize::Small>());
  layout->header.active_span_count = 2;

  // Simulate a crash after coalescing the released slot 0 over slot 1
  constexpr std::uint32_t merged_size = static_cast<std::uint32_t>(
      sizeof (RawSpan<MmapSize::Small>)
          + get_span_entry_size<MmapSize::Small>());
  *reinterpret_cast<Entry *>(layout->data) = {EntryTag::Empty, merged_size};

  const RawSpanData<MmapSize::Small> raw_data(std::move(layout));
  std::vector<Span> recovered = raw_data.recover();
  ASSERT_EQ(1, recovered.size());
  EXPECT_EQ(3, recovered[0].span_id());
}

TEST(RawSpanDataDeathTest, AddWhenFullDeathTest) {
  ManagedMmap<Header> header = make_header(MmapSize::Small);
  reset_header(header, MmapSize::Small);
  RawSpanData<MmapSize::Small> raw_data(std::move(header));
  raw_data.reset();

  // Fill the data
  for (int i = 1; i <= raw_data.max_count(); ++i) {
    Span src = simple_span(i);
    raw_data.add(src);
  }
  EXPECT_EQ(raw_data.max_count(), raw_data.count());

  // Then add another one when full
  EXPECT_DEATH(
      { raw_data.add(simple_span(999)); },
      "count\\(\\) < max_count\\(\\)");
}

TEST(RawSpanDataDeathTest, WrongSizeDeathTestTooSmall) {
  EXPECT_DEATH(
      { RawSpanData<MmapSize::Small>(make_header(MmapSize::Medium)); },
      "layout_->header.mmap_size == Size");
}

TEST(RawSpanDataDeathTest, WrongSizeDeathTestTooLarge) {
  EXPECT_DEATH(
      { RawSpanData<MmapSize::Medium> raw_data(make_header(MmapSize::Small)); },
      "<= required_size");
}
