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

#ifndef __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_SPAN_DATA_IMPL_H__
#define __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_SPAN_DATA_IMPL_H__

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <variant>
#include <vector>

#include "firebase/telemetry/persistence/detail/entry_arena.h"
#include "firebase/telemetry/persistence/detail/header.h"
#include "firebase/telemetry/persistence/detail/managed_mmap.h"
#include "firebase/telemetry/persistence/detail/raw_span_data.h"
#include "firebase/telemetry/persistence/detail/types.h"
#include "firebase/telemetry/persistence/mmap_size.h"
#include "firebase/telemetry/persistence/span.h"

namespace firebase::telemetry::persistence::detail {

// Represents the file-backed span data
class SpanDataImpl {
public:
  explicit SpanDataImpl(ManagedMmap<Header> header);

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

  // Gets the span id at `offset`
  std::uint64_t get_span_id(offset_t offset) const;

  // Gets the start time at `offset`
  std::uint64_t get_start_time(offset_t offset) const;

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
  using DataVariant = std::variant<RawSpanData<MmapSize::Small>,
                                   RawSpanData<MmapSize::Medium>,
                                   RawSpanData<MmapSize::Large>>;

  static DataVariant make_data(ManagedMmap<Header> header);

  DataVariant data_;
};

}  // namespace firebase::telemetry::persistence::detail

#endif  // __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_SPAN_DATA_IMPL_H__
