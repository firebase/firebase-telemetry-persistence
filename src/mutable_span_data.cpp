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

#include "firebase/telemetry/persistence/mutable_span_data.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>

#include "firebase/telemetry/persistence/detail/entry.h"
#include "firebase/telemetry/persistence/detail/span_data_impl.h"
#include "firebase/telemetry/persistence/detail/types.h"
#include "firebase/telemetry/persistence/span.h"

namespace firebase::telemetry::persistence {

MutableSpanData::MutableSpanData(detail::SpanDataImpl& impl) : impl_(impl) {}

std::uint64_t MutableSpanData::count() const {
  return impl_.count();
}

void MutableSpanData::add(const Span& span) {
  if (span.span_id() == 0 || contains(span.span_id())) {
    return;
  }

  if (is_full()) {
    evict_oldest_span();
  }

  // TODO(mrober): Track free blocks and insert by offset to avoid compacting
  detail::offset_t offset = impl_.add(span);
  if (!is_in_bounds(offset)) {
    compact();
    offset = impl_.add(span);
  }

  assert(is_in_bounds(offset));
  span_id_to_offset_.insert({span.span_id(), offset});
}

void MutableSpanData::set_attribute_on_span(std::uint64_t span_id,
                                            const std::string& key,
                                            const std::string& value) {
  auto iterator = span_id_to_offset_.find(span_id);
  if (iterator != span_id_to_offset_.end()) {
    impl_.set_attribute_on_span(iterator->second, key, value);
  }
}

void MutableSpanData::remove(std::uint64_t span_id) {
  auto iterator = span_id_to_offset_.find(span_id);
  if (iterator != span_id_to_offset_.end()) {
    detail::offset_t offset = iterator->second;
    span_id_to_offset_.erase(iterator);
    impl_.remove(offset);
  }
}

void MutableSpanData::end(std::uint64_t span_id, std::uint64_t end_time) {
  auto iterator = span_id_to_offset_.find(span_id);
  if (iterator != span_id_to_offset_.end()) {
    detail::offset_t offset = iterator->second;

    if (end_time == 0) {
      end_time = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::system_clock::now().time_since_epoch()
          ).count());
    }

    impl_.set_end_time(offset, end_time);
  }
}

bool MutableSpanData::contains(std::uint64_t span_id) const {
  return span_id_to_offset_.find(span_id) != span_id_to_offset_.end();
}

bool MutableSpanData::is_full() const {
  return impl_.count() >= impl_.max_count();
}

bool MutableSpanData::is_in_bounds(detail::offset_t offset) const {
  return offset < impl_.end();
}

void MutableSpanData::evict_oldest_span() {
  // Evict the span with the earliest start time, breaking ties by lowest offset
  std::uint64_t oldest_span_id = 0;
  std::uint64_t oldest_start_time = 0;
  detail::offset_t oldest_offset = 0;
  for (const auto& [span_id, offset] : span_id_to_offset_) {
    std::uint64_t start_time = impl_.get_start_time(offset);
    if (oldest_span_id == 0
        || start_time < oldest_start_time
        || (start_time == oldest_start_time && offset < oldest_offset)) {
      oldest_span_id = span_id;
      oldest_start_time = start_time;
      oldest_offset = offset;
    }
  }

  remove(oldest_span_id);
}

void MutableSpanData::compact() {
  impl_.compact([this](detail::offset_t new_offset, detail::Entry entry) {
    if (detail::is_span(entry)) {
      span_id_to_offset_[impl_.get_span_id(new_offset)] = new_offset;
    }
  });
}

}  // namespace firebase::telemetry::persistence
