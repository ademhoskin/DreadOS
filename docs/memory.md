# Persistent kernel memory state: design

Status for what is built and gated lives in `dread gates status` (and
`./dread status`), not in this document. This doc states the design and links
out; it copies no gate result.

## Problem

Boot builds a usable map of physical memory from the firmware handoff, then
hands it to an allocator that must outlive `kmain`. The two halves of that
handoff live in different namespaces with different lifetimes and different
context rules: boot-only map shaping and a bump allocator, then the persistent
runtime allocator that later kernel code will call. This document records how
the pieces fit, what each owns, and what is deliberately not caught.

The code is the source of truth for the full contract set: each header or
class docblock carries its `@unc` block stating what the code does not catch.
This document is the map, not a copy of those docblocks.

## Namespace split

Two namespaces split by lifetime:

- `dreados::boot::mm` (`dreados/kernel/boot/mm/`) is boot-only:
  `BootRegion`, `UsableMap`, `build_usable_map`, `exclude` in
  [`memmap.hpp`](../dreados/kernel/boot/mm/memmap.hpp), and `BumpAllocator` in
  [`bump_alloc.hpp`](../dreados/kernel/boot/mm/bump_alloc.hpp). No boot
  primitive here runs after the handoff to the runtime allocator.
- `dreados::mm` (`dreados/kernel/mm/`) is runtime: `FrameAllocator` in
  [`page_alloc.hpp`](../dreados/kernel/mm/page_alloc.hpp) and `KernelMemory`
  plus the free entry points in
  [`kernel_mem.hpp`](../dreados/kernel/mm/kernel_mem.hpp).

Both compile hosted with no privileged instructions and carry native tests.
Only `dreados/kernel/arch/x86_64/` holds inline assembly, MSRs, port I/O and
control registers.

## Boot handoff

1. `kmain()` copies the Limine usable entries into a fixed `BootRegion` array
   and calls `build_usable_map()`. That keeps only usable entries, clips each
   to whole pages, sorts and merges adjacent or overlapping spans, and bounds
   the result at `MAX_USABLE_RANGES` (128); a larger result traps.
2. `metadata_for(map.span())` says how large the allocator's metadata carve
   must be. The boot path picks the first usable span at least as large as the
   page-rounded carve.
3. `BumpAllocator::over()` sits over that span and `take_carve_out()` advances
   the cursor past the frame-rounded carve, returning its physical start.
4. `exclude(map, chosen->start, consumed)` removes every byte the bump
   allocator took (the carve plus any handed-out frames) from the usable map,
   splitting a span if the carve sits in its middle.
5. `kernel_memory().init(map, carve_base, hhdm)` copies the post-exclude map and
   calls `FrameAllocator::attach()`. Boot verifies the HHDM offset and the
   carved physical base are both cache-line aligned before the handoff, because
   the metadata tables live at the virtual base `hhdm + carve_base` and every
   table entry is cache-line aligned; a misaligned value fails boot.

## `KernelMemory`

`KernelMemory` is the kernel's one persistent memory state, returned by
`kernel_memory()` as a `constinit` singleton in `.bss` (no global constructor).
It owns a copy of the post-exclude `UsableMap`, the `FrameAllocator`, the HHDM
base pointer and a readiness flag.

- `init()` copies the map, attaches the allocator over the carve and sets
  `m_ready`. It assumes single-threaded boot: nothing synchronizes `m_ready` or
  protects concurrent `init`. Calling `init` again re-attaches over existing
  state and forgets previously handed-out frames.
- `alloc_pages` and `free_pages` trip `contract_violation()` before `init`.
- `view_hhdm_base()` returns the HHDM base (a mutable pointer) after `init`,
  null before it.
- `dreados::mm::alloc_pages` and `free_pages` are thin lock-free entry points
  over the singleton; concurrency safety is the allocator's CAS. They are never
  for an interrupt path.
- `KernelMemory` satisfies `PageSource`.

## `FrameAllocator`

The LLFREE-lower bitfield allocator. The full algorithm and its invariants live
in the [`page_alloc.hpp`](../dreados/kernel/mm/page_alloc.hpp) docblock; the
essentials:

- One 512-bit `ChunkBits` bitmap per 2 MiB chunk (a set bit is a free frame),
  one cache line (64 bytes) aligned so per-chunk bitmaps do not false-share.
  Each `ChunkEntry` (the chunk's free count and Huge2m flag) and `RegionEntry`
  (a 1 GiB region's fully-free chunk count and Huge1g flag) is one word in its
  own 64-byte cache line, so state updates in one chunk or region never
  false-share with another. Every state transition is one CAS on the entry
  word; true sharing within a single chunk remains.
- The metadata tables are cache-line isolated per chunk and region: bits take
  64 bytes per chunk, entries 64 bytes per chunk, regions 64 bytes per region.
  The virtual metadata table base, `hhdm_base + carve_base`, and
  `metadata_for(map).bytes` are both cache-line aligned (equivalently both
  `hhdm_base` and `carve_base` are; boot checks both).
  `m_hint` sits on its own cache line so hint writes do not invalidate the
  line holding the read-mostly table pointers. There is one shared hint, not a
  per-CPU one.
- Hands out zeroed frames (allocated and freed runs are zeroed through the
  HHDM) and satisfies both `PageSource` and `LargePageSource`.
- The metadata tables sit inside the boot carve: `metadata_for` sizes it,
  `tables` places the three tables in it. `init` returns a `FrameAllocator` by
  value; `attach` initializes a long-lived one in place. Both share the same
  `fill_tables` routine.
- A double free (a bit already set), a free into a span held as a huge page,
  and a bad count trap; freeing a frame whose bit is clear succeeds. A free of
  a run this allocator never handed out is trapped only when its bits are
  already set, and is otherwise accepted.

## Smoke proof

`prove_multi_page_smoke` in [`main.cpp`](../dreados/kernel/boot/main.cpp)
proves the allocator end to end on the QEMU boot path:

1. Allocate four one-page frames, each aligned and distinct from the others.
2. Paint every frame with a distinct byte pattern through the HHDM.
3. Verify every frame still holds its own pattern (this catches aliasing).
4. Free all four, then allocate once more and assert the recycled frame is
   zeroed.

`kmain()` prints these boot markers in order, and the QEMU matrix asserts
them:

```
dread: boot ok
dread: memmap ok
dread: mm init ok
dread: test smoke ok
```

The same contracts are covered natively in
[`test_kernel_mem.cpp`](../dreados/tests/host/test_kernel_mem.cpp): zeroed and
aligned pages, distinct live frames whose bytes survive until free, trapping
before `init`, `view_hhdm_base` null/after, and the singleton entry points.

## Limits: what is not caught

- `init` assumes single-threaded boot. Concurrent init or use races with
  `m_ready` are not caught.
- A forged `(address, count)` pair, a double free or a count mismatch is handled
  by the allocator's traps where it can cheaply recognize them and by the host
  suite's bitmap oracle for the rest, not by the wrapper.
- The HHDM base is trusted to map physical 0; `view_hhdm_base()` hands back a
  mutable pointer.
- Paging is still Limine's page tables; the kernel has no page-table code yet.
- Allocation is not for an interrupt path.
