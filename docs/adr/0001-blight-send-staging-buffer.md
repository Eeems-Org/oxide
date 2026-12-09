# Fixed-logical staging ring with lazy physical segments for the Blight send path

The display server's `Connection` send path buffers whole message frames destined for a client when the server→client ring (`buffer1`) is full. `buffer1` is a fixed ring of 256 × `PacketSmall`. We back the staging buffer with a ring that has a fixed logical size and lazy physical segments, built on `RingBufferBase`. The design fixes the logical ring at 1 MiB (256 slots × 4 KiB), and it never grows. Addressing uses a mask, `slot = (counter & 0xFFFFF) >> 12`, so the monotonic counter laps the loop without stretching it. The write path allocates each physical 4 KiB segment lazily, when a slot first takes a frame. The flush thread reclaims a segment once the tail clears it. Real memory therefore tracks occupancy (`head - tail`), not the counter's absolute value. Because the design fixes capacity, growth and shrink never shift the modulo or corrupt existing entries. We need no re-linearization in either direction.

## Considered Options

- **Contiguous wrapping ring with runtime capacity** (`RingBuffer<T,Size>`-style, `h % capacity`): a true ring, but growing capacity shifts `% capacity` and corrupts existing entries. Every growth needs a manual re-linearize copy. Shrinking needs one too.
- **Linear buffer** (direct `values[h]`, no wrap): `std::vector::resize` handles growth cleanly, but it is not a true ring. Memory grows monotonically and is never reclaimed. Dead space sits below the tail.
- **Segmented ring with append-on-full growth** (pure-shift `counter >> 12`): counters and slots grow unboundedly, so memory is never reused. It cannot reclaim, which defeats the "bounded below cap" goal.
- **Fixed-logical ring + lazy/reclaimed physical segments** (chosen): a true ring that wraps a fixed 1 MiB loop. The write path allocates a segment per occupied slot, and the flush thread frees it. `RingBufferBase`'s absolute-counter machinery (occupancy = `h - t`, futex on head/tail) works unchanged. We need no re-linearization, because the design fixes capacity.

## Consequences

- The design fixes logical capacity at 1 MiB (256 slots × 4 KiB). A staging write that cannot accept the frame forces the connection closed via `Connection::close()`, from the enqueue path only.
- The flush thread reclaims physical segments once the tail clears them. They go onto a free pool that `write` reallocates from. A small overshoot hysteresis avoids boundary thrash. Real memory stays bounded by occupancy, below the cap.
- The flush thread starts on the first staging success, drains staging, and ends its loop once staging empties. The next enqueue starts a fresh thread. It stops only on `close()` or a null connection. Shutdown polls with a 500 ms timeout and re-checks `m_stop` every iteration, so the thread notices stop promptly. Parking stays possible only in the known one-slot write hole, so `terminate()` remains as the fallback there.
- The flush loop consumes without blocking through `RingBufferBase::tryConsume()`, so an empty result ends the loop. That keeps the direct-write fast path alive between bursts.
- Enqueue allocates. The flush thread frees. A small mutex guards the slot
  table and the free pool on both paths: the consumer takes it only when a read
  crosses the hysteresis frontier, with a bounded walk, and the producer takes
  it per null slot. Producers (ping timer, read thread)
  serialize behind a send mutex, so `write` stays atomic end-to-end. Single
  consumer, FIFO preserved.
- A flush-in-flight guard blocks direct writes. A newer frame cannot bypass a staged frame.