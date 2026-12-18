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

#include "firebase/telemetry/persistence/detail/entry.h"
#include "firebase/telemetry/persistence/detail/types.h"

namespace firebase::telemetry::persistence::detail {

EntryArena::EntryArena(std::byte* data, std::size_t length)
    : data_(data), length_(length), terminator_(end()), first_free_(end()) {
  assert(length % 8 == 0);
}

void EntryArena::recover(const OnEntry& on_entry) const {
  assert(on_entry);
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
  place_terminator_at(0);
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

  // Keeps size intact, so a crash leaves the entry either live or free
  write_entry_at(offset, {EntryTag::Empty, entry.size});

  first_free_ = std::min(first_free_, offset);
}

void EntryArena::compact(const OnEntry& on_moved) {
  assert(on_moved);
  while (first_free_ < terminator_) {
    first_free_ = compact_at(first_free_, on_moved);
  }

  first_free_ = end();
}

offset_t EntryArena::compact_at(offset_t free_block, const OnEntry& on_moved) {
  offset_t next = next_offset(free_block);

  if (next >= terminator_) {
    // Nothing is left to move, so the free block becomes the terminator
    place_terminator_at(free_block);
    return end();
  }

  if (entry_at(next).tag == EntryTag::Empty) {
    // Two free blocks are coalesced into one at the same offset
    coalesce_with_next(free_block);
    return free_block;
  }

  offset_t destination = free_block;
  offset_t moved_free_block = move_next_entry_into(destination);
  on_moved(destination, entry_at(destination));

  return moved_free_block;
}

offset_t EntryArena::next_offset(offset_t offset) const {
  return offset + sizeof (Entry) + entry_at(offset).size;
}

void EntryArena::coalesce_with_next(offset_t free_block) {
  Entry free_block_entry = entry_at(free_block);
  assert(free_block_entry.tag == EntryTag::Empty);
  assert(free_block_entry.size > 0);  // The terminator has nothing after it

  Entry next_entry = entry_at(next_offset(free_block));
  assert(!is_terminator(next_entry));

  // If a crash occurs after this write, the free block covers the next block
  // and the walk skips over both. If it was a live entry, only that is lost
  std::uint32_t merged_size = static_cast<std::uint32_t>(
      free_block_entry.size + sizeof (Entry) + next_entry.size);
  write_entry_at(free_block, {EntryTag::Empty, merged_size});
}

offset_t EntryArena::move_next_entry_into(offset_t free_block) {
  // Read both blocks before the free block grows over the entry
  offset_t next = next_offset(free_block);
  Entry next_entry = entry_at(next);
  assert(next_entry.tag != EntryTag::Empty);
  std::uint32_t free_size = entry_at(free_block).size;

  // If a crash occurs during the move, only that entry is lost. The payload
  // is never read in a corrupt state because the entire block is marked free
  coalesce_with_next(free_block);
  std::memmove(payload_at(free_block), payload_at(next), next_entry.size);

  // Keep data recoverable if a crash occurs after either of these writes
  offset_t moved_free_block = free_block + sizeof (Entry) + next_entry.size;
  write_entry_at(moved_free_block, {EntryTag::Empty, free_size});
  write_entry_at(free_block, next_entry);

  return moved_free_block;
}

std::byte* EntryArena::payload_at(offset_t offset) {
  assert(payload_fits(offset, entry_at(offset).size));

  return data_ + offset + sizeof (Entry);
}

const std::byte* EntryArena::payload_at(offset_t offset) const {
  assert(payload_fits(offset, entry_at(offset).size));

  return data_ + offset + sizeof (Entry);
}

void EntryArena::write_entry_at(offset_t offset, Entry entry) {
  assert(offset % 8 == 0);
  assert(entry.size % 8 == 0);
  assert(payload_fits(offset, entry.size));

  Entry* dest = reinterpret_cast<Entry *>(data_ + offset);

  // Don't overwrite a live entry with another live entry by accident
  assert(entry.tag == EntryTag::Empty || dest->tag == EntryTag::Empty);

  // Keep data recoverable if a crash occurs after any of these assignments
  dest->tag = EntryTag::Empty;
  dest->size = entry.size;
  dest->tag = entry.tag;
}

void EntryArena::place_terminator_at(offset_t offset) {
  assert(offset <= length_);
  if (offset < length_) {
    write_entry_at(offset, {EntryTag::Empty, 0});
  }
  terminator_ = offset;
}

bool EntryArena::payload_fits(offset_t offset, std::uint32_t size) const {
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
      && payload_fits(offset, entry.size);
}

}  // namespace firebase::telemetry::persistence::detail
