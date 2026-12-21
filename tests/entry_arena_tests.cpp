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
#include <utility>
#include <vector>

#include "firebase/telemetry/persistence/detail/entry.h"
#include "firebase/telemetry/persistence/detail/entry_arena.h"
#include "firebase/telemetry/persistence/detail/types.h"

using namespace firebase::telemetry::persistence;
using namespace detail;

namespace {

struct TestPayload {
  std::uint64_t first;
  std::uint64_t second;
};

static_assert(sizeof (TestPayload) % 8 == 0);

struct WidePayload {
  std::uint64_t words[4];
};

static_assert(sizeof (WidePayload) % 8 == 0);

constexpr std::size_t test_block_size = sizeof (Entry) + sizeof (TestPayload);
constexpr std::size_t wide_block_size = sizeof (Entry) + sizeof (WidePayload);

// Reads an entry straight from the bytes, the way recovery will see it
const Entry& entry_at(const std::byte* data, offset_t offset) {
  return *reinterpret_cast<const Entry *>(data + offset);
}

// Raw access to an entry straight from the bytes, to plant corruption
Entry& entry_at(std::byte* data, offset_t offset) {
  return *reinterpret_cast<Entry *>(data + offset);
}

// Walks the entries from offset 0 like recovery does, independently of the
// arena, and counts the live entries before the terminator or the end of data
std::size_t count_live(const std::byte* data, std::size_t length) {
  std::size_t live = 0;
  offset_t offset = 0;
  while (length - offset >= sizeof (Entry)) {
    const Entry& entry = entry_at(data, offset);
    if (is_terminator(entry)) {
      break;
    }
    if (length - offset - sizeof (Entry) < entry.size) {
      break;
    }
    if (entry.tag != EntryTag::Empty) {
      ++live;
    }
    offset += sizeof (Entry) + entry.size;
  }
  return live;
}

using Call = std::pair<offset_t, EntryTag>;

// Records every callback so a test can assert exactly what compact or
// recover reported, and nothing more
OnEntry record_calls(std::vector<Call>& calls) {
  return [&calls](offset_t offset, Entry entry) {
    calls.emplace_back(offset, EntryTag{entry.tag});
  };
}

// Reads the first word of the payload at `offset`, whichever payload it is
std::uint64_t first_word(const EntryArena& arena, offset_t offset) {
  return arena.entry_at(offset).size == sizeof (TestPayload)
      ? arena.payload<TestPayload>(offset).first
      : arena.payload<WidePayload>(offset).words[0];
}

}  // namespace

TEST(EntryArenaTest, ResetWritesTerminator) {
  alignas(8) std::byte data[64];
  std::memset(data, 0xff, sizeof data);
  EntryArena arena(data, sizeof data);

  arena.reset();

  EXPECT_TRUE(is_terminator(entry_at(data, 0)));
}

TEST(EntryArenaTest, EndIsOnePastTheData) {
  alignas(8) std::byte data[64] = {};
  const EntryArena arena(data, sizeof data);

  EXPECT_EQ(sizeof data, arena.end());
}

TEST(EntryArenaTest, InsertBeforeResetDoesNotFit) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);

  offset_t offset = arena.insert(EntryTag::Span, TestPayload{1, 2});

  EXPECT_EQ(arena.end(), offset);
  EXPECT_EQ(0, count_live(data, sizeof data));
}

TEST(EntryArenaTest, InsertWritesEntryAndTerminator) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  offset_t offset = arena.insert(EntryTag::Span, TestPayload{1, 2});

  EXPECT_EQ(0, offset);
  EXPECT_EQ(EntryTag::Span, entry_at(data, 0).tag);
  EXPECT_EQ(sizeof (TestPayload), entry_at(data, 0).size);
  EXPECT_TRUE(is_terminator(entry_at(data, test_block_size)));
}

TEST(EntryArenaTest, InsertAndPayloadRoundTrip) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  offset_t offset = arena.insert(EntryTag::Span, TestPayload{7, 11});

  const TestPayload& payload = arena.payload<TestPayload>(offset);
  EXPECT_EQ(7, payload.first);
  EXPECT_EQ(11, payload.second);
}

TEST(EntryArenaTest, PayloadConstOverload) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t offset = arena.insert(EntryTag::Log, TestPayload{3, 4});

  const EntryArena& const_arena = arena;
  const TestPayload& payload = const_arena.payload<TestPayload>(offset);

  EXPECT_EQ(3, payload.first);
  EXPECT_EQ(4, payload.second);
}

TEST(EntryArenaTest, PayloadMutableWritesInPlace) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t offset = arena.insert(EntryTag::Span, TestPayload{1, 2});

  arena.payload<TestPayload>(offset).second = 99;

  EXPECT_EQ(99, arena.payload<TestPayload>(offset).second);
  EXPECT_EQ(EntryTag::Span, entry_at(data, 0).tag);
}

TEST(EntryArenaTest, InsertRecordsTag) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  offset_t span = arena.insert(EntryTag::Span, TestPayload{1, 1});
  offset_t log = arena.insert(EntryTag::Log, TestPayload{2, 2});

  EXPECT_EQ(EntryTag::Span, entry_at(data, span).tag);
  EXPECT_EQ(EntryTag::Log, entry_at(data, log).tag);
}

TEST(EntryArenaTest, InsertAppendsInOrder) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  EXPECT_EQ(0 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{1, 0}));
  EXPECT_EQ(1 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{2, 0}));
  EXPECT_EQ(2 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{3, 0}));

  EXPECT_EQ(1, arena.payload<TestPayload>(0 * test_block_size).first);
  EXPECT_EQ(2, arena.payload<TestPayload>(1 * test_block_size).first);
  EXPECT_EQ(3, arena.payload<TestPayload>(2 * test_block_size).first);
  EXPECT_EQ(3, count_live(data, sizeof data));
}

TEST(EntryArenaTest, InsertUntilFullThenDoesNotFit) {
  // Room for two entries plus a terminator, but not a third entry
  alignas(8) std::byte data[2 * test_block_size + sizeof (Entry)] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  EXPECT_EQ(0 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{1, 0}));
  EXPECT_EQ(1 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{2, 0}));
  EXPECT_EQ(arena.end(), arena.insert(EntryTag::Span, TestPayload{3, 0}));

  EXPECT_EQ(2, count_live(data, sizeof data));
  EXPECT_TRUE(is_terminator(entry_at(data, 2 * test_block_size)));
}

TEST(EntryArenaTest, InsertExactFillLeavesNoTerminator) {
  // Exactly two entries, so the end of the data is the terminator
  alignas(8) std::byte data[2 * test_block_size] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  EXPECT_EQ(0 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{1, 0}));
  EXPECT_EQ(1 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{2, 0}));
  EXPECT_EQ(arena.end(), arena.insert(EntryTag::Span, TestPayload{3, 0}));

  EXPECT_EQ(2, count_live(data, sizeof data));
  EXPECT_EQ(EntryTag::Span, entry_at(data, 1 * test_block_size).tag);
}

TEST(EntryArenaTest, ResetAfterInsertsMakesThemUnreachable) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});

  arena.reset();

  EXPECT_EQ(0, count_live(data, sizeof data));
  EXPECT_EQ(0, arena.insert(EntryTag::Span, TestPayload{3, 0}));
  EXPECT_EQ(3, arena.payload<TestPayload>(0).first);
}

TEST(EntryArenaTest, InsertedEntriesSurviveReopen) {
  // A second arena over the same bytes stands in for the next launch
  alignas(8) std::byte data[128] = {};
  {
    EntryArena arena(data, sizeof data);
    arena.reset();
    arena.insert(EntryTag::Span, TestPayload{5, 6});
    arena.insert(EntryTag::Log, TestPayload{7, 8});
  }

  const EntryArena reopened(data, sizeof data);

  EXPECT_EQ(2, count_live(data, sizeof data));
  EXPECT_EQ(5, reopened.payload<TestPayload>(0).first);
  EXPECT_EQ(8, reopened.payload<TestPayload>(test_block_size).second);
}

TEST(EntryArenaTest, ReleaseMakesFreeBlockOfSameSize) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});

  arena.release(first);

  EXPECT_EQ(EntryTag::Empty, entry_at(data, first).tag);
  EXPECT_EQ(sizeof (TestPayload), entry_at(data, first).size);
  EXPECT_EQ(EntryTag::Span, entry_at(data, second).tag);
  EXPECT_EQ(1, count_live(data, sizeof data));
}

TEST(EntryArenaTest, CompactMovesEntryIntoFreeBlock) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 10});
  offset_t second = arena.insert(EntryTag::Log, TestPayload{2, 20});
  arena.release(first);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  // The second entry now lives where the first was, tag and payload intact
  EXPECT_EQ(EntryTag::Log, arena.entry_at(first).tag);
  EXPECT_EQ(2, arena.payload<TestPayload>(first).first);
  EXPECT_EQ(20, arena.payload<TestPayload>(first).second);
  EXPECT_TRUE(is_terminator(entry_at(data, second)));
  EXPECT_EQ(1, count_live(data, sizeof data));

  ASSERT_EQ(1, moves.size());
  EXPECT_EQ(first, moves[0].first);
  EXPECT_EQ(EntryTag::Log, moves[0].second);
}

TEST(EntryArenaTest, CompactCoalescesAdjacentFreeBlocks) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.release(first);
  arena.release(second);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  // Two free blocks became one, so the third entry moved exactly once
  EXPECT_EQ(3, arena.payload<TestPayload>(first).first);
  EXPECT_TRUE(is_terminator(entry_at(data, second)));
  EXPECT_EQ(1, count_live(data, sizeof data));

  ASSERT_EQ(1, moves.size());
  EXPECT_EQ(first, moves[0].first);
  EXPECT_EQ(EntryTag::Span, moves[0].second);
}

TEST(EntryArenaTest, CompactReclaimsTrailingFreeBlock) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.release(second);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  // Nothing moved, the free block simply became the terminator
  EXPECT_TRUE(moves.empty());
  EXPECT_TRUE(is_terminator(entry_at(data, second)));
  EXPECT_EQ(1, count_live(data, sizeof data));

  // The reclaimed space is reused by the next insert
  EXPECT_EQ(second, arena.insert(EntryTag::Span, TestPayload{3, 0}));
  EXPECT_EQ(2, count_live(data, sizeof data));
}

TEST(EntryArenaTest, CompactSkipsLeadingLiveEntries) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  offset_t third = arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.release(second);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  // The first entry is untouched, the third slid into the second's place
  EXPECT_EQ(1, arena.payload<TestPayload>(first).first);
  EXPECT_EQ(3, arena.payload<TestPayload>(second).first);
  EXPECT_TRUE(is_terminator(entry_at(data, third)));
  EXPECT_EQ(2, count_live(data, sizeof data));

  ASSERT_EQ(1, moves.size());
  EXPECT_EQ(second, moves[0].first);
  EXPECT_EQ(EntryTag::Span, moves[0].second);
}

TEST(EntryArenaTest, CompactPassLeavesOnlyLiveEntriesThenTerminator) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t a = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  offset_t c = arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.insert(EntryTag::Log, TestPayload{4, 0});
  arena.release(a);
  arena.release(c);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_EQ(2, arena.payload<TestPayload>(0 * test_block_size).first);
  EXPECT_EQ(4, arena.payload<TestPayload>(1 * test_block_size).first);
  EXPECT_EQ(EntryTag::Span, arena.entry_at(0 * test_block_size).tag);
  EXPECT_EQ(EntryTag::Log, arena.entry_at(1 * test_block_size).tag);
  EXPECT_TRUE(is_terminator(entry_at(data, 2 * test_block_size)));
  EXPECT_EQ(2, count_live(data, sizeof data));
  EXPECT_EQ(2 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{5, 0}));

  // Every moved entry was reported once, in offset order, with its tag
  ASSERT_EQ(2, moves.size());
  EXPECT_EQ(0 * test_block_size, moves[0].first);
  EXPECT_EQ(EntryTag::Span, moves[0].second);
  EXPECT_EQ(1 * test_block_size, moves[1].first);
  EXPECT_EQ(EntryTag::Log, moves[1].second);
}

TEST(EntryArenaTest, CompactWithNoFreeBlocksIsNoOp) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  std::byte before[sizeof data];
  std::memcpy(before, data, sizeof data);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_TRUE(moves.empty());
  EXPECT_EQ(0, std::memcmp(before, data, sizeof data));
  EXPECT_EQ(2, count_live(data, sizeof data));
}

TEST(EntryArenaTest, CompactOnEmptyArenaIsNoOp) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_TRUE(moves.empty());
  EXPECT_TRUE(is_terminator(entry_at(data, 0)));
}

TEST(EntryArenaTest, CompactAgainAfterCompactIsNoOp) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.release(first);
  arena.compact([](offset_t, Entry) {});

  // A second pass must not mistake the freshly inserted entry for a free block
  EXPECT_EQ(test_block_size, arena.insert(EntryTag::Span, TestPayload{3, 0}));
  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_TRUE(moves.empty());
  EXPECT_EQ(2, arena.payload<TestPayload>(0 * test_block_size).first);
  EXPECT_EQ(3, arena.payload<TestPayload>(1 * test_block_size).first);
  EXPECT_EQ(2, count_live(data, sizeof data));
}

TEST(EntryArenaTest, CompactMovesLargerEntryIntoSmallerFreeBlock) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Log, WidePayload{{5, 6, 7, 8}});
  arena.release(first);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_EQ(EntryTag::Log, entry_at(data, first).tag);
  EXPECT_EQ(sizeof (WidePayload), entry_at(data, first).size);
  EXPECT_EQ(5, arena.payload<WidePayload>(first).words[0]);
  EXPECT_EQ(8, arena.payload<WidePayload>(first).words[3]);
  EXPECT_TRUE(is_terminator(entry_at(data, wide_block_size)));
  EXPECT_EQ(1, count_live(data, sizeof data));

  ASSERT_EQ(1, moves.size());
  EXPECT_EQ(first, moves[0].first);
  EXPECT_EQ(EntryTag::Log, moves[0].second);
}

TEST(EntryArenaTest, CompactMovesSmallerEntryIntoLargerFreeBlock) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, WidePayload{{1, 2, 3, 4}});
  arena.insert(EntryTag::Span, TestPayload{9, 10});
  arena.insert(EntryTag::Span, TestPayload{11, 12});
  arena.release(first);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  // Both small entries slid left, the wide gap ended up at the terminator
  EXPECT_EQ(9, arena.payload<TestPayload>(0 * test_block_size).first);
  EXPECT_EQ(11, arena.payload<TestPayload>(1 * test_block_size).first);
  EXPECT_TRUE(is_terminator(entry_at(data, 2 * test_block_size)));
  EXPECT_EQ(2, count_live(data, sizeof data));

  ASSERT_EQ(2, moves.size());
  EXPECT_EQ(0 * test_block_size, moves[0].first);
  EXPECT_EQ(1 * test_block_size, moves[1].first);
}

TEST(EntryArenaTest, CompactReclaimsTrailingFreeBlockWhenFull) {
  alignas(8) std::byte data[2 * test_block_size] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.release(second);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_TRUE(moves.empty());
  EXPECT_TRUE(is_terminator(entry_at(data, second)));
  EXPECT_EQ(1, count_live(data, sizeof data));
  EXPECT_EQ(second, arena.insert(EntryTag::Span, TestPayload{3, 0}));
  EXPECT_EQ(2, count_live(data, sizeof data));
}

TEST(EntryArenaTest, CompactAfterInsertFollowingRelease) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.release(first);
  EXPECT_EQ(2 * test_block_size,
            arena.insert(EntryTag::Log, TestPayload{3, 0}));

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_EQ(2, arena.payload<TestPayload>(0 * test_block_size).first);
  EXPECT_EQ(3, arena.payload<TestPayload>(1 * test_block_size).first);
  EXPECT_EQ(EntryTag::Log, entry_at(data, 1 * test_block_size).tag);
  EXPECT_TRUE(is_terminator(entry_at(data, 2 * test_block_size)));
  EXPECT_EQ(2, count_live(data, sizeof data));

  ASSERT_EQ(2, moves.size());
  EXPECT_EQ(0 * test_block_size, moves[0].first);
  EXPECT_EQ(EntryTag::Span, moves[0].second);
  EXPECT_EQ(1 * test_block_size, moves[1].first);
  EXPECT_EQ(EntryTag::Log, moves[1].second);
}

TEST(EntryArenaTest, CompactWithEveryEntryReleased) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  offset_t third = arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.release(second);
  arena.release(third);
  arena.release(first);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  // Three free blocks became one, which then became the terminator
  EXPECT_TRUE(moves.empty());
  EXPECT_TRUE(is_terminator(entry_at(data, first)));
  EXPECT_EQ(0, count_live(data, sizeof data));
  EXPECT_EQ(first, arena.insert(EntryTag::Span, TestPayload{4, 0}));
}

TEST(EntryArenaTest, CompactMovesEntriesWhenFull) {
  // Exactly three entries, so the moves happen with no terminator in the data
  alignas(8) std::byte data[3 * test_block_size] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Log, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.release(first);

  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_EQ(2, arena.payload<TestPayload>(0 * test_block_size).first);
  EXPECT_EQ(3, arena.payload<TestPayload>(1 * test_block_size).first);
  EXPECT_TRUE(is_terminator(entry_at(data, 2 * test_block_size)));
  EXPECT_EQ(2, count_live(data, sizeof data));

  ASSERT_EQ(2, moves.size());
  EXPECT_EQ(0 * test_block_size, moves[0].first);
  EXPECT_EQ(EntryTag::Log, moves[0].second);
  EXPECT_EQ(1 * test_block_size, moves[1].first);
  EXPECT_EQ(EntryTag::Span, moves[1].second);

  // The reclaimed space fills the data exactly once more
  EXPECT_EQ(2 * test_block_size,
            arena.insert(EntryTag::Span, TestPayload{4, 0}));
  EXPECT_EQ(3, count_live(data, sizeof data));
}

TEST(EntryArenaTest, ResetForgetsFreeBlocks) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.release(first);

  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.insert(EntryTag::Span, TestPayload{4, 0});
  std::byte before[sizeof data];
  std::memcpy(before, data, sizeof data);

  // A pass must not mistake the new first entry for the old free block
  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  EXPECT_TRUE(moves.empty());
  EXPECT_EQ(0, std::memcmp(before, data, sizeof data));
  EXPECT_EQ(2, count_live(data, sizeof data));
}

TEST(EntryArenaTest, CompactCallbackCanReadMovedPayload) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Log, WidePayload{{3, 0, 0, 0}});
  arena.release(first);

  // The entry is already live at its new offset when the callback runs
  std::vector<std::uint64_t> ids;
  std::vector<std::uint32_t> sizes;
  arena.compact([&](offset_t offset, Entry entry) {
    ids.push_back(first_word(arena, offset));
    sizes.push_back(entry.size);
  });

  ASSERT_EQ(2, ids.size());
  EXPECT_EQ(2, ids[0]);
  EXPECT_EQ(sizeof (TestPayload), sizes[0]);
  EXPECT_EQ(3, ids[1]);
  EXPECT_EQ(sizeof (WidePayload), sizes[1]);
}

TEST(EntryArenaTest, RecoverReportsLiveEntriesInOrder) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Log, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  std::byte before[sizeof data];
  std::memcpy(before, data, sizeof data);

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  ASSERT_EQ(3, entries.size());
  EXPECT_EQ(0 * test_block_size, entries[0].first);
  EXPECT_EQ(EntryTag::Span, entries[0].second);
  EXPECT_EQ(1 * test_block_size, entries[1].first);
  EXPECT_EQ(EntryTag::Log, entries[1].second);
  EXPECT_EQ(2 * test_block_size, entries[2].first);
  EXPECT_EQ(EntryTag::Span, entries[2].second);
  EXPECT_EQ(0, std::memcmp(before, data, sizeof data));
}

TEST(EntryArenaTest, RecoverSkipsFreeBlocks) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.release(second);

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  ASSERT_EQ(2, entries.size());
  EXPECT_EQ(0 * test_block_size, entries[0].first);
  EXPECT_EQ(2 * test_block_size, entries[1].first);
  EXPECT_EQ(entries.size(), count_live(data, sizeof data));
}

TEST(EntryArenaTest, RecoverStopsAtTerminator) {
  // Entries from before a reset are still in the bytes, past the terminator
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.reset();
  arena.insert(EntryTag::Log, TestPayload{4, 0});

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  ASSERT_EQ(1, entries.size());
  EXPECT_EQ(0, entries[0].first);
  EXPECT_EQ(EntryTag::Log, entries[0].second);
  // The third old entry is intact past the new terminator, and not reported
  EXPECT_EQ(EntryTag::Span, entry_at(data, 2 * test_block_size).tag);
}

TEST(EntryArenaTest, RecoverStopsAtEndOfDataWhenFull) {
  // Exactly two entries, so there is no terminator for the walk to find
  alignas(8) std::byte data[2 * test_block_size] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Log, TestPayload{2, 0});

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  ASSERT_EQ(2, entries.size());
  EXPECT_EQ(0 * test_block_size, entries[0].first);
  EXPECT_EQ(EntryTag::Span, entries[0].second);
  EXPECT_EQ(1 * test_block_size, entries[1].first);
  EXPECT_EQ(EntryTag::Log, entries[1].second);
}

TEST(EntryArenaTest, RecoverIgnoresInMemoryState) {
  // A fresh arena over the same bytes has never been reset or inserted into
  alignas(8) std::byte data[128] = {};
  {
    EntryArena arena(data, sizeof data);
    arena.reset();
    arena.insert(EntryTag::Span, TestPayload{1, 0});
    arena.insert(EntryTag::Log, TestPayload{2, 0});
  }
  const EntryArena reopened(data, sizeof data);

  std::vector<Call> entries;
  reopened.recover(record_calls(entries));

  ASSERT_EQ(2, entries.size());
  EXPECT_EQ(EntryTag::Span, entries[0].second);
  EXPECT_EQ(EntryTag::Log, entries[1].second);
  EXPECT_EQ(2, reopened.payload<TestPayload>(entries[1].first).first);
}

TEST(EntryArenaTest, RecoverOnZeroedBytesReportsNothing) {
  alignas(8) std::byte data[64] = {};
  const EntryArena arena(data, sizeof data);

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  EXPECT_TRUE(entries.empty());
}

TEST(EntryArenaTest, RecoverOnGarbageBytesReportsNothingAndWritesNothing) {
  alignas(8) std::byte data[64];
  std::memset(data, 0xff, sizeof data);
  std::byte before[sizeof data];
  std::memcpy(before, data, sizeof data);
  const EntryArena arena(data, sizeof data);

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  EXPECT_TRUE(entries.empty());
  EXPECT_EQ(0, std::memcmp(before, data, sizeof data));
}

TEST(EntryArenaTest, RecoverStopsAtCorruptTag) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  entry_at(data, second).tag = static_cast<EntryTag>(7);
  std::byte before[sizeof data];
  std::memcpy(before, data, sizeof data);

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  // The first entry is fine, the corrupt one and everything after it is not
  ASSERT_EQ(1, entries.size());
  EXPECT_EQ(0, entries[0].first);
  EXPECT_EQ(0, std::memcmp(before, data, sizeof data));
}

TEST(EntryArenaTest, RecoverStopsAtMisalignedSize) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  entry_at(data, second).size = 12;

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  ASSERT_EQ(1, entries.size());
  EXPECT_EQ(0, entries[0].first);
}

TEST(EntryArenaTest, RecoverStopsAtSizePastEnd) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 0});
  offset_t second = arena.insert(EntryTag::Span, TestPayload{2, 0});
  arena.insert(EntryTag::Span, TestPayload{3, 0});
  entry_at(data, second).size = UINT32_MAX - 7;  // Aligned, and would wrap

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  ASSERT_EQ(1, entries.size());
  EXPECT_EQ(0, entries[0].first);
}

TEST(EntryArenaTest, RecoverSkipsEntryCoveredByMergedFreeBlock) {
  alignas(8) std::byte data[128] = {};
  {
    EntryArena arena(data, sizeof data);
    arena.reset();
    offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
    arena.insert(EntryTag::Span, TestPayload{2, 0});
    arena.insert(EntryTag::Log, TestPayload{3, 0});
    arena.release(first);
  }
  // A crash right after the first store of a move, where the free block has
  // grown over the entry it was about to move
  entry_at(data, 0).size = sizeof (TestPayload) + test_block_size;
  const EntryArena reopened(data, sizeof data);

  std::vector<Call> entries;
  reopened.recover(record_calls(entries));

  // Only the entry in flight is lost
  ASSERT_EQ(1, entries.size());
  EXPECT_EQ(2 * test_block_size, entries[0].first);
  EXPECT_EQ(EntryTag::Log, entries[0].second);
}

TEST(EntryArenaTest, RecoverAfterCrashBeforeMovedEntryIsRevived) {
  alignas(8) std::byte data[128] = {};
  {
    EntryArena arena(data, sizeof data);
    arena.reset();
    offset_t first = arena.insert(EntryTag::Span, TestPayload{1, 0});
    arena.insert(EntryTag::Log, WidePayload{{5, 6, 7, 8}});
    arena.insert(EntryTag::Span, TestPayload{3, 0});
    arena.release(first);
  }
  // A crash right before the last store of a move. The moved entry has its
  // size but not its tag yet, and the free block already follows it
  entry_at(data, 0) = {EntryTag::Empty, sizeof (WidePayload)};
  entry_at(data, wide_block_size) = {EntryTag::Empty, sizeof (TestPayload)};
  const EntryArena reopened(data, sizeof data);

  std::vector<Call> entries;
  reopened.recover(record_calls(entries));

  // Only the entry in flight is lost
  ASSERT_EQ(1, entries.size());
  EXPECT_EQ(test_block_size + wide_block_size, entries[0].first);
  EXPECT_EQ(EntryTag::Span, entries[0].second);
}

TEST(EntryArenaTest, RecoverAfterCompactReportsTheMovedEntries) {
  alignas(8) std::byte data[128] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t a = arena.insert(EntryTag::Span, TestPayload{1, 0});
  arena.insert(EntryTag::Span, TestPayload{2, 0});
  offset_t c = arena.insert(EntryTag::Span, TestPayload{3, 0});
  arena.insert(EntryTag::Log, TestPayload{4, 0});
  arena.release(a);
  arena.release(c);
  std::vector<Call> moves;
  arena.compact(record_calls(moves));

  std::vector<Call> entries;
  arena.recover(record_calls(entries));

  // Everything compact reported is exactly what recovery finds
  EXPECT_EQ(moves, entries);
  EXPECT_EQ(2, arena.payload<TestPayload>(entries[0].first).first);
  EXPECT_EQ(4, arena.payload<TestPayload>(entries[1].first).first);
}

TEST(EntryArenaDeathTest, InsertEmptyTagDeathTest) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();

  EXPECT_DEATH(arena.insert(EntryTag::Empty, TestPayload{1, 2}),
               "tag != EntryTag::Empty");
}

TEST(EntryArenaDeathTest, PayloadWrongSizeDeathTest) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t offset = arena.insert(EntryTag::Span, TestPayload{1, 2});

  EXPECT_DEATH(arena.payload<std::uint64_t>(offset), "sizeof");
}

TEST(EntryArenaDeathTest, PayloadFreeBlockDeathTest) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t offset = arena.insert(EntryTag::Span, TestPayload{1, 2});
  arena.release(offset);

  EXPECT_DEATH(arena.payload<TestPayload>(offset), "is_live");
}

TEST(EntryArenaDeathTest, ReleaseFreeBlockDeathTest) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  offset_t offset = arena.insert(EntryTag::Span, TestPayload{1, 2});
  arena.release(offset);

  EXPECT_DEATH(arena.release(offset), "is_live");
}

TEST(EntryArenaDeathTest, ReleasePastTerminatorDeathTest) {
  alignas(8) std::byte data[64] = {};
  EntryArena arena(data, sizeof data);
  arena.reset();
  arena.insert(EntryTag::Span, TestPayload{1, 2});

  EXPECT_DEATH(arena.release(test_block_size), "offset < terminator_");
}
