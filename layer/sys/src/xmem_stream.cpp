#include "any360/sys/xmem_stream.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace any360::sys {

namespace {

uint32_t Be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }

// Each chunk of a one-shot call's source: `each(data, compressed size, frame)`; false where the title's walk leaves
// the chunks or `each` says so.
template <class Each>
bool WalkChunks(const uint8_t* source, uint32_t source_size, const Each& each) {
  uint32_t left = source_size > 5 ? source_size - 5 : 0;
  while (left) {
    const bool last = source[0] == 0xFF;
    const uint32_t header = last ? 5 : 2;
    if (left < header) return false;
    const uint32_t frame = last ? Be16(source + 1) : LzxDecoder::kFrameSize;
    const uint32_t size = Be16(source + (last ? 3 : 0));
    left -= header;
    source += header;
    if (size > left || !size || !frame || frame > LzxDecoder::kFrameSize) return false;
    if (last) left = size;
    if (!each(source, size, frame)) return false;
    left -= size;
    source += size;
  }
  return true;
}

struct WholeDecoders {
  std::mutex mutex;
  std::vector<std::unique_ptr<LzxDecoder>> spare;
};

}  // namespace

bool XMemDecompressedSize(const uint8_t* source, uint32_t source_size, uint32_t& size) {
  uint64_t total = 0;
  const bool whole = WalkChunks(source, source_size, [&](const uint8_t*, uint32_t, uint32_t frame) {
    total += frame;
    return total <= 0xFFFFFFFFull;
  });
  size = whole ? uint32_t(total) : 0;
  return whole;
}

bool XMemDecompressWhole(uint32_t window_size, uint8_t* destination, const uint8_t* source, uint32_t source_size) {
  if (!std::has_single_bit(window_size)) return false;
  const uint32_t bits = uint32_t(std::countr_zero(window_size));
  if (bits < LzxDecoder::kMinWindowBits || bits > LzxDecoder::kMaxWindowBits) return false;
  WholeDecoders& decoders = Instance<WholeDecoders>::Get();
  std::unique_ptr<LzxDecoder> decoder;
  {
    std::lock_guard lock(decoders.mutex);
    if (!decoders.spare.empty()) {
      decoder = std::move(decoders.spare.back());
      decoders.spare.pop_back();
    }
  }
  if (!decoder) {
    decoder = std::make_unique<LzxDecoder>();
    decoder->set_odd_block_padding(false);
  }
  bool decoded = decoder->Init(bits);
  if (decoded) {
    decoder->Reset();
    decoded = WalkChunks(source, source_size, [&](const uint8_t* data, uint32_t size, uint32_t frame) {
      if (!decoder->Decompress(data, size, destination, frame)) return false;
      destination += frame;
      return true;
    });
  }
  std::lock_guard lock(decoders.mutex);
  decoders.spare.push_back(std::move(decoder));
  return decoded;
}

XMemStream::XMemStream() : frame_(kFrameSize), chunk_(kChunkMax) { decoder_.set_odd_block_padding(false); }

bool XMemStream::Init(uint32_t window_size) {
  if (!std::has_single_bit(window_size)) return false;
  const uint32_t bits = uint32_t(std::countr_zero(window_size));
  if (bits < LzxDecoder::kMinWindowBits || bits > LzxDecoder::kMaxWindowBits || !decoder_.Init(bits)) return false;
  Reset();
  return true;
}

void XMemStream::Reset() {
  decoder_.Reset();
  pending_offset_ = pending_ = kept_ = 0;
  fresh_ = true;
  own_code_ = false;
}

bool XMemStream::DecodeChunk(const uint8_t* data, uint32_t size, uint32_t frame, uint8_t* out) {
  if (decoder_.Decompress(data, size, out, frame)) return true;
  ++failed_chunks_;
  decoder_.Reset();
  return false;
}

void XMemStream::Decompress(uint8_t* destination, uint32_t& destination_size, const uint8_t* source,
                            uint32_t& source_size) {
  const uint32_t room = destination_size, available = source_size;
  uint32_t written = 0, read = 0;
  if (pending_) {
    written = std::min(pending_, room);
    std::memcpy(destination, frame_.data() + pending_offset_, written);
    pending_ -= written;
    pending_offset_ += written;
  }
  if (!available && kept_ <= 1) {
    destination_size = written;
    source_size = read;
    return;
  }
  fresh_ = false;
  uint32_t left = available;
  const uint8_t* chunk = source;
  if (kept_) {
    chunk = chunk_.data();
    const uint32_t header = chunk_[0] == 0xFF ? 5 : 2;
    const uint8_t* size_at = chunk_.data() + (header == 5 ? 3 : 0);
    if (kept_ < header) {
      const uint32_t n = std::min(header - kept_, available);
      std::memcpy(chunk_.data() + kept_, source, n);
      kept_ += n;
      read = n;
      left = available - n;
    }
    if (left) {
      const uint32_t whole = Be16(size_at) + header;
      const uint32_t n = std::min(whole - kept_, available - read);
      std::memcpy(chunk_.data() + kept_, source + read, n);
      kept_ += n;
      read += n;
      left = kept_ < whole ? 0 : whole;
    }
  }
  if (!pending_) {
    while (left) {
      uint32_t header, whole, frame = 0;
      if (chunk[0] == 0xFF) {
        header = 5;
        whole = 5;
        if (left >= 5) {
          frame = Be16(chunk + 1);
          whole = Be16(chunk + 3) + 5;
        }
      } else {
        header = 2;
        whole = 2;
        if (left >= 2) {
          frame = kFrameSize;
          whole = Be16(chunk) + 2;
        }
      }
      if (left < whole) {
        std::memmove(chunk_.data(), chunk, left);
        kept_ = left;
        read += left;
        break;
      }
      const uint32_t space = room - written;
      const bool direct = space >= frame;
      uint8_t* const out = direct ? destination + written : frame_.data();
      const bool decoded = frame <= kFrameSize && frame && DecodeChunk(chunk + header, whole - header, frame, out);
      const uint32_t produced = decoded ? frame : 0;
      if (direct) {
        written += produced;
      } else if (produced) {
        std::memcpy(destination + written, frame_.data(), space);
        written += space;
        pending_offset_ = space;
        pending_ = produced - space;
      }
      if (chunk == chunk_.data()) {
        chunk = source + read;
        kept_ = 0;
      } else {
        chunk += whole;
        read += whole;
      }
      left = available - read;
      if (pending_) break;
    }
  }
  destination_size = written;
  source_size = read;
}

XMemStream* XMemStreams::Create(uint32_t context, uint32_t window_size) {
  std::lock_guard lock(mutex_);
  std::unique_ptr<XMemStream> stream;
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    if (it->context == context) {
      stream = std::move(it->stream);
      entries_.erase(it);
      break;
    }
  }
  if (!stream && !spare_.empty()) {
    stream = std::move(spare_.back());
    spare_.pop_back();
  }
  if (!stream) stream = std::make_unique<XMemStream>();
  if (!stream->Init(window_size)) {
    spare_.push_back(std::move(stream));
    return nullptr;
  }
  XMemStream* const p = stream.get();
  entries_.push_back({context, std::move(stream)});
  return p;
}

XMemStream* XMemStreams::Find(uint32_t context) {
  std::lock_guard lock(mutex_);
  for (const Entry& e : entries_) {
    if (e.context == context) return e.stream.get();
  }
  return nullptr;
}

void XMemStreams::Destroy(uint32_t context) {
  std::lock_guard lock(mutex_);
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    if (it->context == context) {
      spare_.push_back(std::move(it->stream));
      entries_.erase(it);
      return;
    }
  }
}

void XMemStreams::Reset() {
  std::lock_guard lock(mutex_);
  for (Entry& e : entries_) spare_.push_back(std::move(e.stream));
  entries_.clear();
}

size_t XMemStreams::size() const {
  std::lock_guard lock(mutex_);
  return entries_.size();
}

}  // namespace any360::sys
