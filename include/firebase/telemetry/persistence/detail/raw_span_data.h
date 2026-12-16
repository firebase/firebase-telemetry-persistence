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

#ifndef __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_RAW_SPAN_DATA_H__
#define __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_RAW_SPAN_DATA_H__

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include "firebase/telemetry/persistence/detail/copy_string.h"
#include "firebase/telemetry/persistence/detail/entry.h"
#include "firebase/telemetry/persistence/detail/entry_arena.h"
#include "firebase/telemetry/persistence/detail/header.h"
#include "firebase/telemetry/persistence/detail/managed_mmap.h"
#include "firebase/telemetry/persistence/detail/marked_span.h"
#include "firebase/telemetry/persistence/detail/memory_layout.h"
#include "firebase/telemetry/persistence/detail/mmap_config.h"
#include "firebase/telemetry/persistence/detail/types.h"
#include "firebase/telemetry/persistence/mmap_size.h"
#include "firebase/telemetry/persistence/span.h"

namespace firebase::telemetry::persistence::detail {

// Represents the raw mmap backed span data
template <MmapSize Size>
class RawSpanData {
public:
  explicit RawSpanData(ManagedMmap<MemoryLayout<Size>> layout);

  // Recovers all active spans
  std::vector<Span> recover() const;

  // Gets the number of active spans
  std::uint64_t count() const;

  // Gets the maximum number of active spans supported
  std::size_t max_count() const;

  // Gets the raw mmap size of the memory layout
  MmapSize size() const;

  // Adds the span and returns its raw index
  index_t add(const Span& span);

  // Set an attribute on the raw span at the given raw index, returns attr index
  // This does a linear scan. Local testing shows it's faster for under 42 attrs
  // Returns `max_attributes` if the attribute could not be set
  index_t set_attribute_on_span(index_t raw_index,
                                std::string_view key,
                                std::string_view value);

  // Set the end time on the raw span at the given raw index
  void set_end_time(index_t raw_index, std::uint64_t end_time);

  // Gets the mark at the raw index
  mark_t get_mark(index_t raw_index) const;

  // Gets the raw span from the raw index
  const RawSpan<Size>& get_raw_span(index_t raw_index) const;

  // Copies and gets the span from the raw_index
  Span get(index_t raw_index) const;

  // Clears the marked span at the raw index by moving the last active span
  // into this slot. Returns the moved span id, or 0 if no span was moved
  std::uint64_t remove(index_t raw_index);

  // Clears all the marked spans
  void remove_all();

private:
  static offset_t to_offset(index_t index);

  RawSpan<Size>& payload(index_t index);
  const RawSpan<Size>& payload(index_t index) const;

  ManagedMmap<MemoryLayout<Size>> layout_;
  EntryArena arena_;  // View on `layout_`, must be declared after it
};

// Implementation --------------------------------------------------------------

template <MmapSize Size>
RawSpanData<Size>::RawSpanData(ManagedMmap<MemoryLayout<Size>> layout)
    : layout_(std::move(layout)),
      arena_(layout_->data, sizeof (layout_->data)) {
  assert(layout_.is_initialized());
}

template <MmapSize Size>
std::vector<Span> RawSpanData<Size>::recover() const {
  // A corrupt header can claim more spans than the layout can hold
  std::size_t expected_span_count = static_cast<std::size_t>(
      std::min<std::uint64_t>(count(), max_count()));

  std::vector<Span> spans;
  spans.reserve(expected_span_count);
  arena_.recover([&](offset_t offset, Entry entry) {
    if (entry.tag == EntryTag::Span && entry.size == sizeof (RawSpan<Size>)) {
      spans.emplace_back(arena_.payload<RawSpan<Size>>(offset));
    }
  });
  return spans;
}

template <MmapSize Size>
std::uint64_t RawSpanData<Size>::count() const {
  return layout_->header.active_span_count;
}

template <MmapSize Size>
std::size_t RawSpanData<Size>::max_count() const {
  return mmap_config<Size>.max_spans;
}

template <MmapSize Size>
MmapSize RawSpanData<Size>::size() const {
  assert(layout_->header.mmap_size == Size);
  return Size;
}

template <MmapSize Size>
index_t RawSpanData<Size>::add(const Span& span) {
  index_t raw_index = count();
  assert(raw_index < max_count());
  assert(arena_.entry_at(to_offset(raw_index)).tag == EntryTag::Empty);

  // If a crash occurs here, this span will be lost in the worst case. A
  // recovered span will never be inconsistent because the mark is written only
  // after the entire raw span and the recovery process will skip unmarked spans
  layout_->get_marked_span(raw_index).unmark();
  layout_->get_marked_span(raw_index).span = span.to_raw_span<Size>();
  layout_->get_marked_span(raw_index).mark();
  layout_->header.active_span_count += 1;

  return raw_index;
}

template <MmapSize Size>
index_t RawSpanData<Size>::set_attribute_on_span(index_t raw_index,
                                                 std::string_view key,
                                                 std::string_view value) {
  RawSpan<Size>& raw_span = payload(raw_index);

  // If a crash occurs here, this value will be lost in the worst case. An
  // attribute will never be inconsistent because the string is zeroed before
  // copying
  for (index_t i = 0; i < raw_span.attr_count; ++i) {
    if (key_equals(key, raw_span.attributes[i].key)) {
      copy_string(value, raw_span.attributes[i].value);
      return i;
    }
  }

  // If a crash occurs here, this attribute will be lost in the worst case. An
  // attribute will never be inconsistent because both strings are zeroed before
  // copying the key and value. If the value is not copied, the attribute will
  // be ignored due to being empty when recovering from a crash
  if (raw_span.attr_count < mmap_config<Size>.max_attributes) {
    index_t i = raw_span.attr_count;
    copy_string2(key, raw_span.attributes[i].key,
                 value, raw_span.attributes[i].value);
    raw_span.attr_count += 1;
    return i;
  }

  return mmap_config<Size>.max_attributes;
}

template <MmapSize Size>
void RawSpanData<Size>::set_end_time(index_t raw_index,
                                     std::uint64_t end_time) {
  assert(raw_index < count());
  assert(arena_.entry_at(to_offset(raw_index)).tag == EntryTag::Span);
  payload(raw_index).end_time = end_time;
}

template <MmapSize Size>
std::uint64_t RawSpanData<Size>::get_mark(index_t raw_index) const {
  return arena_.entry_at(to_offset(raw_index)).tag == EntryTag::Span ? 1 : 0;
}

template <MmapSize Size>
const RawSpan<Size>& RawSpanData<Size>::get_raw_span(index_t raw_index) const {
  assert(arena_.entry_at(to_offset(raw_index)).tag == EntryTag::Span);
  return payload(raw_index);
}

template <MmapSize Size>
Span RawSpanData<Size>::get(index_t raw_index) const {
  assert(arena_.entry_at(to_offset(raw_index)).tag == EntryTag::Span);
  return static_cast<Span>(payload(raw_index));
}

template <MmapSize Size>
std::uint64_t RawSpanData<Size>::remove(index_t raw_index) {
  assert(raw_index < max_count());
  assert(arena_.entry_at(to_offset(raw_index)).tag == EntryTag::Span);
  assert(raw_index < layout_->header.active_span_count);

  std::uint64_t last_index = layout_->header.active_span_count - 1;
  assert(arena_.entry_at(to_offset(last_index)).tag == EntryTag::Span);
  if (raw_index == last_index) {
    layout_->get_marked_span(raw_index).unmark();
    layout_->header.active_span_count -= 1;
    return 0;
  }

  // This is safe if a crash occurs anywhere in here. A recovered span will
  // never be lost or inconsistent because the raw index's mark is cleared
  // before the swap, and the swapped mark is written after the entire raw span
  std::uint64_t last_span_id =
      layout_->get_marked_span(last_index).span.span_id;
  layout_->get_marked_span(raw_index).unmark();

  layout_->get_marked_span(raw_index).span =
      layout_->get_marked_span(last_index).span;

  // If a crash occurs here, the last span will be duplicated in the worst case
  // because the stale copy and swapped copy might both be marked
  layout_->get_marked_span(raw_index).mark();
  layout_->get_marked_span(last_index).unmark();

  layout_->header.active_span_count -= 1;

  return last_span_id;
}

template <MmapSize Size>
void RawSpanData<Size>::remove_all() {
  layout_->header.active_span_count = 0;

  std::memset(layout_->data, 0, sizeof (layout_->data));
}

template <MmapSize Size>
offset_t RawSpanData<Size>::to_offset(index_t index) {
  return static_cast<offset_t>(index) * sizeof (MarkedSpan<Size>);
}

template <MmapSize Size>
RawSpan<Size>& RawSpanData<Size>::payload(index_t index) {
  return arena_.payload<RawSpan<Size>>(to_offset(index));
}

template <MmapSize Size>
const RawSpan<Size>& RawSpanData<Size>::payload(index_t index) const {
  return arena_.payload<RawSpan<Size>>(to_offset(index));
}

}  // namespace firebase::telemetry::persistence::detail

#endif  // __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_RAW_SPAN_DATA_H__
