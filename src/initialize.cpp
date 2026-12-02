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

#include "firebase/telemetry/persistence/initialize.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "firebase/telemetry/persistence/detail/header.h"
#include "firebase/telemetry/persistence/detail/managed_mmap.h"
#include "firebase/telemetry/persistence/detail/memory_layout.h"
#include "firebase/telemetry/persistence/detail/page_size.h"
#include "firebase/telemetry/persistence/detail/span_data_impl.h"
#include "firebase/telemetry/persistence/detail/types.h"
#include "firebase/telemetry/persistence/mmap_size.h"
#include "firebase/telemetry/persistence/mutable_span_data.h"
#include "firebase/telemetry/persistence/recovered_span_data.h"
#include "firebase/telemetry/persistence/span.h"

namespace firebase::telemetry::persistence {

namespace {

std::size_t get_aligned_size(MmapSize size) {
  std::size_t page_size = detail::get_page_size();
  std::size_t layout_size = detail::get_memory_layout_size(size);
  return ((layout_size + page_size - 1) / page_size) * page_size;
}

bool should_recover(const detail::ManagedMmap<detail::Header>& header,
                    std::size_t mapped_size) {
  if (!detail::is_header_valid(header) ||
      !detail::is_header_version_current(header)) {
    return false;
  }

  if (mapped_size < detail::get_memory_layout_size(header->mmap_size)) {
    return false;
  }

  return header->active_span_count > 0;
}

std::vector<Span> copy_marked_spans(
    const detail::SpanDataImpl& span_data_impl) {
  RecoveredSpanData recovered_span_data(span_data_impl);

  // A corrupt header can claim more spans than the layout has slots
  detail::index_t count = std::min<detail::index_t>(
      recovered_span_data.count(), recovered_span_data.max_count());

  std::vector<Span> spans;
  spans.reserve(static_cast<std::size_t>(count));
  for (detail::index_t i = 0; i < count; ++i) {
    if (recovered_span_data.get_mark(i)) {
      spans.push_back(recovered_span_data.get(i));
    }
  }
  return spans;
}

}  // namespace

namespace detail {

class Context {
public:
  explicit Context(SpanDataImpl span_data_impl)
      : span_data_impl_(std::move(span_data_impl)),
        mutable_span_data_(span_data_impl_) {
  }

  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;

  Context(Context&&) = delete;
  Context& operator=(Context&&) = delete;

  MutableSpanData* mutable_span_data() {
    return &mutable_span_data_;
  }

private:
  SpanDataImpl span_data_impl_;
  MutableSpanData mutable_span_data_;
};

}  // namespace detail

std::vector<Span> recover_spans(const std::string& path) {
  int fd = open(path.c_str(), O_RDONLY);
  if (fd == -1) {
    return {};
  }

  struct stat st;
  if (fstat(fd, &st) == -1) {
    close(fd);
    return {};
  }
  std::size_t file_size = static_cast<std::size_t>(st.st_size);

  // An initialized file can never be smaller than a page
  if (file_size < detail::get_page_size()) {
    close(fd);
    return {};
  }

  detail::ManagedMmap<detail::Header> header(
      nullptr, file_size, PROT_READ, MAP_SHARED, fd, 0);
  close(fd);

  if (!should_recover(header, file_size)) {
    return {};
  }

  return copy_marked_spans(detail::SpanDataImpl(std::move(header)));
}

unspecified_context_t* initialize_span_data(const std::string& path,
                                            MmapSize target_size) {
  int fd = open(path.c_str(), O_RDWR | O_CREAT, 0600);
  if (fd == -1) {
    return nullptr;
  }

  std::size_t required_size = get_aligned_size(target_size);
  if (ftruncate(fd, static_cast<off_t>(required_size)) == -1) {
    close(fd);
    return nullptr;
  }

  detail::ManagedMmap<detail::Header> header(
      nullptr, required_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);

  if (!header.is_initialized()) {
    return nullptr;
  }

  // Reset the header first, so old spans never recover under the new layout
  reset_header(header, target_size);
  detail::SpanDataImpl span_data_impl(std::move(header));
  span_data_impl.remove_all();

  return new detail::Context(std::move(span_data_impl));
}

MutableSpanData* get_mutable_span_data(unspecified_context_t* context) {
  if (context == nullptr) {
    return nullptr;
  }

  return context->mutable_span_data();
}

void release_span_data(unspecified_context_t*& context) {
  if (context != nullptr) {
    delete context;
    // Set the given context to nullptr
    context = nullptr;
  }
}

}  // namespace firebase::telemetry::persistence
