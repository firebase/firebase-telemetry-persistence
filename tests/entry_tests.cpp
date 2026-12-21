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

#include "firebase/telemetry/persistence/detail/entry.h"

using namespace firebase::telemetry::persistence;
using namespace detail;

TEST(EntryTest, Layout) {
  EXPECT_EQ(8, sizeof (Entry));
  EXPECT_EQ(0, offsetof(Entry, tag));
  EXPECT_EQ(4, offsetof(Entry, size));
}

TEST(EntryTest, TagValues) {
  // These values are persisted on disk, so they must never change
  EXPECT_EQ(0, static_cast<std::uint32_t>(EntryTag::Empty));
  EXPECT_EQ(1, static_cast<std::uint32_t>(EntryTag::Span));
  EXPECT_EQ(2, static_cast<std::uint32_t>(EntryTag::Log));
}

TEST(EntryTest, IsTagValid) {
  EXPECT_TRUE(is_tag_valid(EntryTag::Empty));
  EXPECT_TRUE(is_tag_valid(EntryTag::Span));
  EXPECT_TRUE(is_tag_valid(EntryTag::Log));

  EXPECT_FALSE(is_tag_valid(static_cast<EntryTag>(3)));
  EXPECT_FALSE(is_tag_valid(static_cast<EntryTag>(UINT32_MAX)));
}

TEST(EntryTest, IsTerminator) {
  EXPECT_TRUE(is_terminator({EntryTag::Empty, 0}));

  EXPECT_FALSE(is_terminator({EntryTag::Empty, 8}));
  EXPECT_FALSE(is_terminator({EntryTag::Span, 0}));
  EXPECT_FALSE(is_terminator({EntryTag::Log, 8}));
}

TEST(EntryTest, IsFreeBlock) {
  EXPECT_TRUE(is_free_block({EntryTag::Empty, 8}));

  EXPECT_FALSE(is_free_block({EntryTag::Empty, 0}));
  EXPECT_FALSE(is_free_block({EntryTag::Span, 8}));
  EXPECT_FALSE(is_free_block({EntryTag::Log, 8}));
}

TEST(EntryTest, IsLive) {
  EXPECT_TRUE(is_live({EntryTag::Span, 0}));
  EXPECT_TRUE(is_live({EntryTag::Span, 8}));
  EXPECT_TRUE(is_live({EntryTag::Log, 8}));

  EXPECT_FALSE(is_live({EntryTag::Empty, 0}));
  EXPECT_FALSE(is_live({EntryTag::Empty, 8}));
}

TEST(EntryTest, IsSpan) {
  EXPECT_TRUE(is_span({EntryTag::Span, 0}));
  EXPECT_TRUE(is_span({EntryTag::Span, 8}));

  EXPECT_FALSE(is_span({EntryTag::Empty, 0}));
  EXPECT_FALSE(is_span({EntryTag::Empty, 8}));
  EXPECT_FALSE(is_span({EntryTag::Log, 8}));
}

TEST(EntryTest, BlockSize) {
  EXPECT_EQ(sizeof (Entry), block_size(Entry{EntryTag::Empty, 0}));
  EXPECT_EQ(sizeof (Entry) + 24, block_size(Entry{EntryTag::Span, 24}));
}
