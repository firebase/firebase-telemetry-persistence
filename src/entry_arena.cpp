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

#include "firebase/telemetry/persistence/detail/entry_arena.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace firebase::telemetry::persistence::detail {

EntryArena::EntryArena(std::byte* data, std::size_t length)
    : data_(data), length_(length), terminator_(end()), first_free_(end()) {
  assert(length % 8 == 0);
}

void EntryArena::recover(const OnEntry& on_entry) const {
  offset_t offset = 0;
  while (is_well_formed_entry(offset)) {
    Entry entry = entry_at(offset);
    if (is_terminator(entry)) {
      return;
    }

    if (entry.tag != EntryTag::Empty) {
      on_entry(offset, entry);
    }
    offset += sizeof (Entry) + entry.size;
  }
}

void EntryArena::reset() {
  write_terminator_at(0);
  first_free_ = end();
}

Entry EntryArena::entry_at(offset_t offset) const {
  assert(offset % 8 == 0);
  assert(offset <= terminator_);
  assert(offset + sizeof (Entry) <= length_);

  return *reinterpret_cast<const Entry *>(data_ + offset);
}

offset_t EntryArena::end() const {
  return length_;
}

void EntryArena::release(offset_t offset) {
  assert(offset < terminator_);
  Entry entry = entry_at(offset);
  assert(entry.tag != EntryTag::Empty);

  // One store, so a crash leaves the entry either live or free
  write_entry_at(offset, {EntryTag::Empty, entry.size});

  first_free_ = std::min(first_free_, offset);
}

void EntryArena::compact(const OnEntry& on_moved) {
  while (first_free_ < terminator_) {
    offset_t free_block = first_free_;
    first_free_ = compact_at(first_free_);
    Entry entry = entry_at(free_block);
    if (entry.tag != EntryTag::Empty) {
      on_moved(free_block, entry);
    }
  }

  first_free_ = end();
}

offset_t EntryArena::compact_at(offset_t free_block) {
  Entry free_block_entry = entry_at(free_block);
  assert(free_block_entry.tag == EntryTag::Empty);
  assert(free_block_entry.size > 0);  // The terminator has nothing after it
  assert(in_bounds(free_block, free_block_entry.size));

  offset_t next = free_block + sizeof (Entry) + free_block_entry.size;
  if (next >= terminator_) {
    write_terminator_at(free_block);
    return terminator_;
  }

  Entry next_entry = entry_at(next);
  assert(!is_terminator(next_entry));

  // If a crash occurs after this write, the free block covers the next block
  // and the walk skips over both. If it was a live entry, only that is lost
  std::uint32_t merged_size =
      free_block_entry.size + sizeof (Entry) + next_entry.size;
  write_entry_at(free_block, {EntryTag::Empty, merged_size});

  if (next_entry.tag == EntryTag::Empty) {
    // Two free blocks are now coalesced into one, nothing was lost
    return free_block;
  }

  // If a crash occurs during the move, only that entry is lost. The payload
  // is never read in a corrupt state because the entire block is marked free
  std::memmove(data_ + free_block + sizeof (Entry),
               data_ + next + sizeof (Entry), next_entry.size);

  // Keep data recoverable if a crash occurs after either of these writes
  offset_t moved_free_block = free_block + sizeof (Entry) + next_entry.size;
  write_entry_at(moved_free_block, {EntryTag::Empty, free_block_entry.size});
  write_entry_at(free_block, next_entry);

  return moved_free_block;
}

std::byte* EntryArena::payload_at(offset_t offset) {
  assert(in_bounds(offset, entry_at(offset).size));

  return data_ + offset + sizeof (Entry);
}

const std::byte* EntryArena::payload_at(offset_t offset) const {
  assert(in_bounds(offset, entry_at(offset).size));

  return data_ + offset + sizeof (Entry);
}

void EntryArena::write_entry_at(offset_t offset, Entry entry) {
  assert(offset % 8 == 0);
  assert(entry.size % 8 == 0);
  assert(in_bounds(offset, entry.size));

  Entry* dest = reinterpret_cast<Entry *>(data_ + offset);

  // Don't overwrite a live entry with another live entry by accident
  assert(entry.tag == EntryTag::Empty || dest->tag == EntryTag::Empty);

  // Keep data recoverable if a crash occurs after any of these assignments
  dest->tag = EntryTag::Empty;
  dest->size = entry.size;
  dest->tag = entry.tag;
}

void EntryArena::write_terminator_at(offset_t offset) {
  assert(offset <= length_);
  if (offset < length_) {
    write_entry_at(offset, {EntryTag::Empty, 0});
  }
  terminator_ = offset;
}

bool EntryArena::in_bounds(offset_t offset, std::uint32_t size) const {
  assert(offset + sizeof (Entry) <= length_);
  return size <= length_ - offset - sizeof (Entry);
}

bool EntryArena::is_well_formed_entry(offset_t offset) const {
  if (offset + sizeof (Entry) > length_) {
    return false;
  }
  Entry entry = entry_at(offset);
  return is_tag_valid(entry.tag)
      && entry.size % 8 == 0
      && in_bounds(offset, entry.size);
}

}  // namespace firebase::telemetry::persistence::detail
