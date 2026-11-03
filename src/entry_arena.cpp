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
    : data_(data), length_(length), end_(length), first_free_(length) {
  assert(length % 8 == 0);
}

void EntryArena::recover(const OnEntry& on_entry) const {
  offset_t offset = 0;
  while (is_valid_entry(offset)) {
    const Entry* entry = entry_at(offset);
    if (is_terminator(*entry)) {
      return;
    }

    if (entry->tag != EntryTag::Empty) {
      on_entry(offset, *entry);
    }
    offset += sizeof (Entry) + entry->size;
  }
}

void EntryArena::reset() {
  write_terminator_at(0);
  first_free_ = length_;
}

Entry EntryArena::entry(offset_t offset) const {
  assert(offset < end_);
  return *entry_at(offset);
}

void EntryArena::release(offset_t offset) {
  assert(offset < end_);
  const Entry* entry = entry_at(offset);
  assert(entry->tag != EntryTag::Empty);

  // One store, so a crash leaves the entry either live or free
  write_entry_at(offset, {EntryTag::Empty, entry->size});

  first_free_ = std::min(first_free_, offset);
}

void EntryArena::compact(const OnEntry& on_moved) {
  while (first_free_ < end_) {
    offset_t offset = first_free_;
    first_free_ = compact_at(first_free_);
    Entry entry = *entry_at(offset);
    if (entry.tag != EntryTag::Empty) {
      on_moved(offset, entry);
    }
  }

  first_free_ = length_;
}

offset_t EntryArena::compact_at(offset_t offset) {
  Entry original_free_block = *entry_at(offset);
  assert(original_free_block.tag == EntryTag::Empty);
  assert(original_free_block.size > 0);  // The terminator has nothing after it
  assert(in_bounds(offset, original_free_block.size));

  offset_t next_offset = offset + sizeof (Entry) + original_free_block.size;
  if (next_offset >= end_) {
    // Nothing follows but the terminator, so become the terminator
    write_terminator_at(offset);
    return offset;
  }

  Entry original_entry = *entry_at(next_offset);
  assert(original_entry.tag != EntryTag::Empty || original_entry.size > 0);

  // If a crash occurs after this assignment, the free block has swallowed the
  // next entry and the walk skips over both. Only that entry is lost
  std::uint32_t absorbed_size =
      original_free_block.size + sizeof (Entry) + original_entry.size;
  write_entry_at(offset, {EntryTag::Empty, absorbed_size});

  if (original_entry.tag == EntryTag::Empty) {
    // Two free blocks are now coalesced into one, nothing was lost
    return offset;
  }

  // If a crash occurs during the move, only that entry is lost. The payload
  // is never read in a corrupt state because the entire block is marked empty
  std::memmove(data_ + offset + sizeof (Entry),
               data_ + next_offset + sizeof (Entry), original_entry.size);

  // Keep data recoverable if a crash occurs after either of these assignments
  offset_t moved_free_block = offset + sizeof (Entry) + original_entry.size;
  write_entry_at(moved_free_block, {EntryTag::Empty, original_free_block.size});
  write_entry_at(offset, original_entry);

  return moved_free_block;
}

Entry* EntryArena::entry_at(offset_t offset) {
  assert(offset % 8 == 0);
  assert(offset + sizeof (Entry) <= length_);

  return reinterpret_cast<Entry *>(data_ + offset);
}

const Entry* EntryArena::entry_at(offset_t offset) const {
  assert(offset % 8 == 0);
  assert(offset + sizeof (Entry) <= length_);

  return reinterpret_cast<const Entry *>(data_ + offset);
}

std::byte* EntryArena::payload_at(offset_t offset) {
  Entry* entry = entry_at(offset);
  assert(in_bounds(offset, entry->size));

  return reinterpret_cast<std::byte *>(entry + 1);
}

const std::byte* EntryArena::payload_at(offset_t offset) const {
  const Entry* entry = entry_at(offset);
  assert(in_bounds(offset, entry->size));

  return reinterpret_cast<const std::byte *>(entry + 1);
}

void EntryArena::write_entry_at(offset_t offset, Entry entry) {
  assert(entry.size % 8 == 0);
  assert(in_bounds(offset, entry.size));

  Entry* dest = entry_at(offset);

  // Don't overwrite a live entry with another live entry by accident
  assert(entry.tag == EntryTag::Empty || dest->tag == EntryTag::Empty);

  // Keep data recoverable if a crash occurs after any of these assignments
  dest->tag = EntryTag::Empty;
  dest->size = entry.size;
  dest->tag = entry.tag;
}

void EntryArena::write_terminator_at(offset_t offset) {
  write_entry_at(offset, {EntryTag::Empty, 0});
  end_ = offset;
}

bool EntryArena::in_bounds(offset_t offset, std::uint32_t size) const {
  assert(offset + sizeof (Entry) <= length_);
  return size <= length_ - offset - sizeof (Entry);
}

bool EntryArena::is_valid_entry(offset_t offset) const {
  if (offset + sizeof (Entry) > length_) {
    return false;
  }
  const Entry* entry = entry_at(offset);
  return is_tag_valid(entry->tag)
      && entry->size % 8 == 0
      && in_bounds(offset, entry->size);
}

}  // namespace firebase::telemetry::persistence::detail
