// The XDK's XMemDecompressStream on Any360's LZX decoder (ldi.h's LzxDecoder): a stream of chunks, each a 2-byte
// big-endian compressed size (its frame 32 KiB), or 0xFF, the frame's size and the compressed size (5 bytes, big
// endian), then the chunk's own LZX bitstream. A call takes any number of bytes of the stream and gives any number of
// bytes of output, as the XDK's code does (GTA IV's 829B09E0, read instruction by instruction):
//   - output left from the last call's chunk goes first; while some is left, no input is read;
//   - a chunk is decoded only when all of it is at hand: the bytes of an incomplete one (its header too) are kept
//     and counted as read;
//   - a chunk is decoded straight into the destination when the room left holds its frame, else into the stream's
//     own frame, of which what fits is given and the rest kept for the next call;
//   - every byte of input is read unless output is left over.
// Matches reach back into the decoder's own window, never into the destination: the destination may change between
// calls. Nothing is allocated by a call. An uncompressed block of odd length is followed by the next block's bits
// directly, with no padding byte (the decoder in its XMem mode), as the XDK's decoder reads it (829B1998, 829B1828).
//
// A corrupt chunk (one the decoder fails, a frame over 32 KiB, a compressed size over the chunk buffer) gives no
// output and resets the decoder; it is read whole. The XDK's code then goes on with its decoder's state as it was and,
// when the chunk went to its own frame, gives that frame's stale bytes and keeps a pending size below zero: no title
// can rely on that, and the native does not reproduce it.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "ldi.h"

namespace any360::sys {

// The XDK's one-shot XMemDecompress of a context that is not a stream's (Fable II's 82CCA920, read instruction by
// instruction): the same chunks, the whole of them in one call from a decoder at its start. Of `source_size` bytes the
// last 5 are not chunks (none are chunks when there are 5 or fewer); a 0xFF chunk is the last one. The title checks
// neither the destination's room nor a chunk's result.
//
// The bytes the chunks decode to. false when a chunk or its header does not lie in the chunks' bytes, or its frame is
// not 1 to 32 KiB: nothing the title's code does then can be kept.
bool XMemDecompressedSize(const uint8_t* source, uint32_t source_size, uint32_t& size);
// Decodes them into `destination`, which holds XMemDecompressedSize's bytes: false for a window the decoder does not
// cover or a corrupt chunk, with the destination partly written. Nothing is allocated once a thread at a time has had
// a decoder of the window's size.
bool XMemDecompressWhole(uint32_t window_size, uint8_t* destination, const uint8_t* source, uint32_t source_size);

class XMemStream {
 public:
  static constexpr uint32_t kFrameSize = LzxDecoder::kFrameSize;
  // A chunk's largest size: its header and a compressed size of 0xFFFF.
  static constexpr uint32_t kChunkMax = 5 + 0xFFFF;

  XMemStream();

  // A new stream with a window of `window_size` bytes: false unless a power of two the decoder covers (2^15 to 2^21).
  bool Init(uint32_t window_size);
  // Back to the start of a stream: nothing pending, nothing kept of a chunk, the decoder at its start.
  void Reset();
  // XMemDecompressStream's work: `destination_size` the room in, the bytes written out; `source_size` the bytes at
  // `source` in, the bytes read out. A corrupt chunk counts in failed_chunks().
  void Decompress(uint8_t* destination, uint32_t& destination_size, const uint8_t* source, uint32_t& source_size);

  // Whether the stream is at its start (no chunk decoded or kept since Reset).
  bool fresh() const { return fresh_; }
  uint64_t failed_chunks() const { return failed_chunks_; }
  // Whether the stream is left to the title's own code until the next Reset (its binding decides).
  bool own_code() const { return own_code_; }
  void set_own_code() { own_code_ = true; }

 private:
  bool DecodeChunk(const uint8_t* data, uint32_t size, uint32_t frame, uint8_t* out);

  LzxDecoder decoder_;
  std::vector<uint8_t> frame_, chunk_;
  uint32_t pending_offset_ = 0, pending_ = 0, kept_ = 0;
  bool fresh_ = true, own_code_ = false;
  uint64_t failed_chunks_ = 0;
};

// The streams of the decompression contexts a title made, keyed by the guest address of the context: created when the
// title's own XMemCreateDecompressionContext has made the context, forgotten when it destroys it. The lock is held
// only to find, add or forget a stream: two threads decoding through two contexts do not wait for each other. A
// forgotten stream is kept for the next context: no host allocation once a title has had as many contexts.
class XMemStreams {
 public:
  // The stream for `context` with a window of `window_size`, reset; null (and the context left to the title's code)
  // when the decoder does not cover that window.
  XMemStream* Create(uint32_t context, uint32_t window_size);
  // The stream for `context`, or null.
  XMemStream* Find(uint32_t context);
  void Destroy(uint32_t context);
  // Every stream forgotten (a new title).
  void Reset();
  size_t size() const;

 private:
  struct Entry {
    uint32_t context;
    std::unique_ptr<XMemStream> stream;
  };
  mutable std::mutex mutex_;
  std::vector<Entry> entries_;
  std::vector<std::unique_ptr<XMemStream>> spare_;
};
inline XMemStreams& XMemDecompressStreams() { return Instance<XMemStreams>::Get(); }

}  // namespace any360::sys
