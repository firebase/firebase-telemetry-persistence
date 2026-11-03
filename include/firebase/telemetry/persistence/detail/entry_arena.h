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

#ifndef __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_ENTRY_ARENA_H__
#define __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_ENTRY_ARENA_H__

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <type_traits>

#include "firebase/telemetry/persistence/detail/entry.h"
#include "firebase/telemetry/persistence/detail/types.h"

namespace firebase::telemetry::persistence::detail {

// Operates on the raw data bytes while keeping it recoverable after a crash
class EntryArena {
public:
  using OnEntry = std::function<void (offset_t offset, Entry entry)>;

  EntryArena(std::byte* data, std::size_t length);

  // Walks the data from offset 0 and calls on_entry for every live entry, in
  // offset order. Stops at the terminator, the end of the data, or the first
  // invalid Entry
  void recover(const OnEntry& on_entry) const;

  // Resets the arena to an empty state. Must be called once before insert
  void reset();

  // The Entry at `offset`, which must be the start of an entry
  Entry entry(offset_t offset) const;

  // Mutable payload of the live entry at `offset`
  //
  // In-place writes must stay recoverable at all times, e.g. use copy_string
  // instead of std::memcpy
  template <typename T,
            typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
  T& payload(offset_t offset);

  // Read-only payload of the entry at `offset`
  template <typename T,
            typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
  const T& payload(offset_t offset) const;

  // Inserts a copy of `value` as a new entry and returns its offset, or
  // `length` if it does not fit
  //
  // Must call reset before the first insert
  template <typename T,
            typename = std::enable_if_t<std::is_trivially_copyable_v<T>>>
  offset_t insert(EntryTag tag, const T& value);

  // Turns the live entry at `offset` into a free block of the same size
  void release(offset_t offset);

  // Moves every live entry left, replacing free blocks. Afterwards, only live
  // entries exist, followed by the terminator. Calls on_moved once per entry
  // that moved. The on_moved callback must not modify the data
  void compact(const OnEntry& on_moved);

private:
  Entry* entry_at(offset_t offset);
  const Entry* entry_at(offset_t offset) const;

  std::byte* payload_at(offset_t offset);
  const std::byte* payload_at(offset_t offset) const;

  void write_entry_at(offset_t offset, Entry entry);

  void write_terminator_at(offset_t offset);

  // Returns whether the Entry at `offset`, which must itself be in bounds,
  // plus a `size` byte payload fits within the region
  bool in_bounds(offset_t offset, std::uint32_t size) const;

  // Returns whether the bytes at `offset` can be trusted as a valid Entry
  bool is_valid_entry(offset_t offset) const;

  // Absorbs whatever follows the free block at `offset`
  //
  // - A live entry is moved left into the free block
  // - Another free block is coalesced into the free block
  // - The terminator turns the free block into the terminator
  //
  // Returns the offset of the resulting free block, so a pass can continue
  // For the terminator case, it returns the terminator's offset instead
  offset_t compact_at(offset_t offset);

  std::byte* const data_;
  const std::size_t length_;

  offset_t end_;         // Offset of the terminator, or length until reset
  offset_t first_free_;  // Lowest free block, or length if none
};

// Implementation --------------------------------------------------------------

template <typename T, typename>
T& EntryArena::payload(offset_t offset) {
  assert(offset < end_);
  assert(entry_at(offset)->size == sizeof (T));

  return *reinterpret_cast<T *>(payload_at(offset));
}

template <typename T, typename>
const T& EntryArena::payload(offset_t offset) const {
  assert(offset < end_);
  assert(entry_at(offset)->size == sizeof (T));

  return *reinterpret_cast<const T *>(payload_at(offset));
}

template <typename T, typename>
offset_t EntryArena::insert(EntryTag tag, const T& value) {
  assert(tag != EntryTag::Empty);

  constexpr std::uint32_t size = static_cast<std::uint32_t>(sizeof (T));
  static_assert(size % 8 == 0);

  offset_t offset = end_;
  offset_t next = offset + sizeof (Entry) + size;
  if (next > length_) {
    return length_;
  }

  // Alignment means an exact fill leaves no room for a terminator
  if (next < length_) {
    write_entry_at(next, {EntryTag::Empty, 0});
  }

  // If a crash occurs before the final assignment, this entry is left as a
  // free block and will be skipped on recovery, nothing else will be lost
  write_entry_at(offset, {EntryTag::Empty, size});
  std::memcpy(payload_at(offset), &value, size);  // T is trivially copyable
  write_entry_at(offset, {tag, size});

  end_ = next;
  return offset;
}

}  // namespace firebase::telemetry::persistence::detail

#endif  // __FIREBASE_TELEMETRY_PERSISTENCE_DETAIL_ENTRY_ARENA_H__
