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
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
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

  // The offset one past the end of the arena
  offset_t end() const;

  // Adds the span and returns its offset, or `end()` if it does not fit
  //
  // Must call reset before the first add
  offset_t add(const Span& span);

  // Set an attribute on the raw span at `offset`, returns attr index
  //
  // This does a linear scan. Local testing shows it's faster for under 42 attrs
  // Returns `max_attributes` if the attribute could not be set
  std::size_t set_attribute_on_span(offset_t offset,
                                    std::string_view key,
                                    std::string_view value);

  // Set the end time on the raw span at `offset`
  void set_end_time(offset_t offset, std::uint64_t end_time);

  // Gets the raw span at `offset`
  const RawSpan<Size>& get_raw_span(offset_t offset) const;

  // Copies and gets the span at `offset`
  Span get(offset_t offset) const;

  // Releases the span at `offset`
  void remove(offset_t offset);

  // Moves live entries left to reclaim released space, calling on_moved once
  // per entry that moved
  void compact(const OnEntry& on_moved);

  // Resets the span data to an empty state. Must be called once before add
  void reset();

private:
  // Returns whether recovery can trust `entry` as a RawSpan<Size>
  static bool is_well_formed_span(Entry entry);

  RawSpan<Size>& raw_span_at(offset_t offset);

  ManagedMmap<MemoryLayout<Size>> layout_;
  EntryArena arena_;  // View on `layout_`, must be declared after it
};

// Implementation --------------------------------------------------------------

template <MmapSize Size>
RawSpanData<Size>::RawSpanData(ManagedMmap<MemoryLayout<Size>> layout)
    : layout_(std::move(layout)),
      arena_(layout_->data, sizeof (layout_->data)) {
  assert(layout_.is_initialized());
  assert(layout_->header.mmap_size == Size);
}

template <MmapSize Size>
std::vector<Span> RawSpanData<Size>::recover() const {
  // A corrupt header can claim more spans than the layout can hold
  std::size_t expected_span_count = static_cast<std::size_t>(
      std::min<std::uint64_t>(count(), max_count()));

  std::vector<Span> spans;
  spans.reserve(expected_span_count);
  arena_.recover([&](offset_t offset, Entry entry) {
    if (is_well_formed_span(entry)) {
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
offset_t RawSpanData<Size>::end() const {
  return arena_.end();
}

template <MmapSize Size>
offset_t RawSpanData<Size>::add(const Span& span) {
  assert(count() < max_count());

  // EntryArena::insert publishes the tag only after writing the new terminator
  // and payload, so a crash here loses this span in the worst case
  offset_t offset = arena_.insert(EntryTag::Span, span.to_raw_span<Size>());
  if (offset != arena_.end()) {
    layout_->header.active_span_count += 1;
  }

  return offset;
}

template <MmapSize Size>
std::size_t RawSpanData<Size>::set_attribute_on_span(offset_t offset,
                                                     std::string_view key,
                                                     std::string_view value) {
  RawSpan<Size>& raw_span = raw_span_at(offset);

  // If a crash occurs here, this value will be lost in the worst case. An
  // attribute will never be inconsistent because the string is zeroed before
  // copying
  for (std::size_t i = 0; i < raw_span.attr_count; ++i) {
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
    std::size_t i = static_cast<std::size_t>(raw_span.attr_count);
    copy_string2(key, raw_span.attributes[i].key,
                 value, raw_span.attributes[i].value);
    std::atomic_thread_fence(std::memory_order_acq_rel);
    raw_span.attr_count += 1;
    return i;
  }

  return mmap_config<Size>.max_attributes;
}

template <MmapSize Size>
void RawSpanData<Size>::set_end_time(offset_t offset, std::uint64_t end_time) {
  raw_span_at(offset).end_time = end_time;
}

template <MmapSize Size>
const RawSpan<Size>& RawSpanData<Size>::get_raw_span(offset_t offset) const {
  assert(is_span(arena_.entry_at(offset)));
  return arena_.payload<RawSpan<Size>>(offset);
}

template <MmapSize Size>
Span RawSpanData<Size>::get(offset_t offset) const {
  return static_cast<Span>(get_raw_span(offset));
}

template <MmapSize Size>
void RawSpanData<Size>::remove(offset_t offset) {
  assert(is_span(arena_.entry_at(offset)));
  assert(count() > 0);

  arena_.release(offset);
  layout_->header.active_span_count -= 1;
}

template <MmapSize Size>
void RawSpanData<Size>::compact(const OnEntry& on_moved) {
  arena_.compact(on_moved);
}

template <MmapSize Size>
void RawSpanData<Size>::reset() {
  // Zero active_span_count before resetting so a crash mid-reset
  // never leaves stale entries recoverable
  layout_->header.active_span_count = 0;
  std::atomic_thread_fence(std::memory_order_acq_rel);
  arena_.reset();
}

template <MmapSize Size>
bool RawSpanData<Size>::is_well_formed_span(Entry entry) {
  return is_span(entry) && entry.size == sizeof (RawSpan<Size>);
}

template <MmapSize Size>
RawSpan<Size>& RawSpanData<Size>::raw_span_at(offset_t offset) {
  assert(is_span(arena_.entry_at(offset)));
  return arena_.payload<RawSpan<Size>>(offset);
}

}  // namespace firebase::telemetry::persistence::detail

#endif  // __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_RAW_SPAN_DATA_H__
