/-
  LargePages.lean -- a model of the placement contract in `include/dreadstd/large_pages.hpp`:
  `PageSize`, `page_bytes`, `NodeId`, `LargePageSource`, `NodeRun`, `NodeSlot` and `NodePool`.

  The point of that header is that the node and the page size are **type** parameters, so a pool of
  one placement cannot be built from, or filled with, the buffer of another -- the mistake is
  unspellable rather than rejected. A value-level model cannot state "does not compile", so the
  model states the two things that give the type its force:

  1. **The tag is carried.** `Run node size`, `Slot node size` and `Pool n node size` put the
     placement in the type, and `Pool.node`/`Pool.pageSize` read it back off an erased pool:
     every slot a pool hands out carries the pool's own tag (`acquire_tagged`). A foreign buffer
     is not a value of this type in the first place.
  2. **Erasing the type does not launder the tag.** `RawSlot` is what a slot looks like with the
     type parameters erased, and `Pool.releaseRaw` -- the runtime check the C++ does not need --
     refuses a raw slot whose tag is not the pool's (`release_foreign_rejected`). So the compile
     error and the modelled check agree: there is no path from a buffer of one placement into a
     pool of another.

  The rest is the header's own guards: `allocRun` models `alloc_node_run`, including the trap for a
  source that contradicts the request it was given (`allocRun_refuses_lie`) and for a run of no
  pages; `Pool.build` models the constructor's refusal of a run too short for `N` slots; and
  `page_bytes` is modelled with the power-of-two property the header's `static_assert`s claim.

  What is not modelled: the C++'s compile-time refusal itself (a model has no compiler), which is
  `tests/compile_fail/` and the type checker; whether a source *honours* the node and size it was
  asked for (the header's `@unc` -- `allocRun` takes the source's report as its input, so a source
  that reports correctly once and lies later is invisible here exactly as it is there); and
  alignment, contiguity, zeroing and ownership, which are the source's promise.

  `main` is the differential checker over the `lp_*` lines written by
  `verification/structural_vectors.cpp`.
-/
import Std

namespace LargePages

/-- The page sizes a `LargePageSource` can be asked for, in the header's order. -/
inductive PageSize where
  /-- the base page, `PAGE_SIZE` bytes -/
  | base4k
  /-- 2 MiB -/
  | huge2m
  /-- 1 GiB -/
  | huge1g
  deriving DecidableEq, Repr

/-- The header's `page_bytes`. -/
def PageSize.bytes : PageSize → Nat
  | .base4k => 4096
  | .huge2m => 2_097_152
  | .huge1g => 1_073_741_824

/-- A NUMA node number, as the firmware and the kernel spell it. -/
structure NodeId where
  /-- the node's number -/
  value : Nat
  deriving DecidableEq, Repr

/-- The header's `same_node`. -/
def sameNode (lhs rhs : NodeId) : Bool := lhs.value == rhs.value

/-- A run of `pages` frames of `size` bytes on `node`: the type carries the placement, so a run of
another node or another size is another type. `pages = 0` is the default-constructed run, which
names no pages and cannot become a pool. -/
structure Run (node : NodeId) (size : PageSize) where
  /-- the first byte of the run, as the source reported it -/
  address : Nat
  /-- how many frames of `size` bytes -/
  pages : Nat

/-- The header's `NodeRun::bytes`: page count times page bytes. -/
def Run.bytes {node : NodeId} {size : PageSize} (r : Run node size) : Nat :=
  r.pages * size.bytes

/-- The node a run is tagged with. -/
def Run.node {node : NodeId} {size : PageSize} (_ : Run node size) : NodeId := node

/-- The page size a run is tagged with. -/
def Run.pageSize {node : NodeId} {size : PageSize} (_ : Run node size) : PageSize := size

/-- `alloc_node_run`: the source's answer is modelled by the placement it reports for the address
it handed back. A source that reports a node or a size other than the one it was asked for
contradicted its own arguments, which the header traps on -- so the model returns `none`, the same
answer it gives for a run of no pages. -/
def allocRun (node : NodeId) (size : PageSize) (address pages : Nat) (reportedNode : NodeId)
    (reportedSize : PageSize) : Option (Run node size) :=
  if pages = 0 ∨ reportedNode ≠ node ∨ reportedSize ≠ size then
    none
  else
    some { address := address, pages := pages }

/-- One slot: a pointer with the placement in the type. A slot is only built by a pool, and only
the pool of its own placement can release it. -/
structure Slot (node : NodeId) (size : PageSize) where
  /-- the slot, or `none` for an empty one -/
  item : Option Nat

/-- The node a slot is tagged with. -/
def Slot.node {node : NodeId} {size : PageSize} (_ : Slot node size) : NodeId := node

/-- The page size a slot is tagged with. -/
def Slot.pageSize {node : NodeId} {size : PageSize} (_ : Slot node size) : PageSize := size

/-- A fixed free list of `n` slots in a run of `size` pages on `node`. -/
structure Pool (n : Nat) (node : NodeId) (size : PageSize) where
  /-- the run the pool's slots live in -/
  run : Run node size
  /-- how many slots are free -/
  free : Nat
  /-- the free count never exceeds the slot count -/
  hfree : free ≤ n

/-- `NodePool`'s constructor: refuse a run of no pages, and refuse a run too short for `n` slots of
`need` bytes each. `need` is the header's `N * sizeof(T)`. -/
def Pool.build (n need : Nat) (run : Run node size) : Option (Pool n node size) :=
  if run.pages = 0 ∨ run.bytes < need then
    none
  else
    some { run := run, free := n, hfree := Nat.le_refl n }

/-- The node a pool is tagged with. -/
def Pool.node {n : Nat} {node : NodeId} {size : PageSize} (_ : Pool n node size) : NodeId := node

/-- The page size a pool is tagged with. -/
def Pool.pageSize {n : Nat} {node : NodeId} {size : PageSize} (_ : Pool n node size) : PageSize :=
  size

/-- `try_acquire`: a free slot, or `none` for the header's empty slot / `OutOfMemory`. -/
def Pool.acquire {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size) :
    Option (Slot node size × Pool n node size) :=
  if h : p.free = 0 then
    none
  else
    some ({ item := some p.free },
          { run := p.run, free := p.free - 1, hfree := by
              have := p.hfree
              omega })

/-- `release`: the slot's type is the pool's, so this function cannot be given a foreign one. -/
def Pool.release {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (s : Slot node size) : Pool n node size :=
  { run := p.run, free := min n (p.free + 1), hfree := Nat.min_le_left n (p.free + 1) }

/-! ### The placement is carried by the type -/

/-- A pool's tag is its own: the node and the page size a pool reports are the ones its run was
allocated with. -/
theorem pool_tagged {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size) :
    p.node = node ∧ p.pageSize = size := ⟨rfl, rfl⟩

/-- A slot's tag is its own. -/
theorem slot_tagged {node : NodeId} {size : PageSize} (s : Slot node size) :
    s.node = node ∧ s.pageSize = size := ⟨rfl, rfl⟩

/-- Every slot a pool hands out carries the pool's own placement: a buffer of another node or
another page size is not a value this function can return. -/
theorem acquire_tagged {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (s : Slot node size) (p' : Pool n node size) (h : p.acquire = some (s, p')) :
    s.node = p.node ∧ s.pageSize = p.pageSize := ⟨rfl, rfl⟩

/-- An erased slot: what a slot looks like with the type parameters taken off. This is the only
shape in which two placements can be compared at run time. -/
structure RawSlot where
  /-- the node the slot is tagged with -/
  node : NodeId
  /-- the page size the slot is tagged with -/
  size : PageSize
  /-- the slot, or `none` -/
  item : Option Nat

/-- Erasing a slot's type keeps its tag. -/
def Slot.erase {node : NodeId} {size : PageSize} (s : Slot node size) : RawSlot :=
  { node := node, size := size, item := s.item }

/-- The release a *value*-level API would need: one that takes an erased slot and checks the tag
at run time. The C++ does not have this function -- it has the type checker instead. -/
def Pool.releaseRaw {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (r : RawSlot) : Option (Pool n node size) :=
  if r.node = node ∧ r.size = size then some (p.release ⟨r.item⟩) else none

/-- **The placement property.** A pool tagged with one node and one page size cannot take the
buffer of another: erase the types and the release is refused, so the tag the type carries is not
lost by erasure. This is the value-level shadow of the C++'s "the call does not compile". -/
theorem release_foreign_rejected {n : Nat} {node node' : NodeId} {size size' : PageSize}
    (hne : (node, size) ≠ (node', size')) (p : Pool n node size) (s : Slot node' size') :
    p.releaseRaw s.erase = none := by
  unfold Pool.releaseRaw Slot.erase
  have hnot : ¬(node' = node ∧ size' = size) := by
    intro ⟨h1, h2⟩
    exact hne (by rw [h1, h2])
  simp [hnot]

/-- The same-placement release is accepted, so the refusal above is about the tag and not a
function that refuses everything. -/
theorem release_same_placement {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (s : Slot node size) : (p.releaseRaw s.erase).isSome := by
  unfold Pool.releaseRaw Slot.erase
  simp

/-! ### What a source must answer, and what a run must hold -/

/-- A source that reports a node or a page size other than the one it was asked for, or a run of no
pages, is refused: the header traps there rather than returning an error the caller cannot act
on. -/
theorem allocRun_refuses_lie (node : NodeId) (size : PageSize) (address pages : Nat)
    (reportedNode : NodeId) (reportedSize : PageSize)
    (h : reportedNode ≠ node ∨ reportedSize ≠ size ∨ pages = 0) :
    allocRun node size address pages reportedNode reportedSize = none := by
  unfold allocRun
  rcases h with h | h | h <;> simp [h]

/-- A minted run is tagged with what was asked for and what the source reported, and it names at
least one page: the two answers cannot disagree, because disagreement is the trap above. -/
theorem allocRun_tags {node : NodeId} {size : PageSize} {address pages : Nat}
    {reportedNode : NodeId} {reportedSize : PageSize} {r : Run node size}
    (h : allocRun node size address pages reportedNode reportedSize = some r) :
    reportedNode = node ∧ reportedSize = size ∧ 0 < pages ∧ r.pages = pages := by
  unfold allocRun at h
  by_cases hbad : pages = 0 ∨ reportedNode ≠ node ∨ reportedSize ≠ size
  · rw [if_pos hbad] at h
    simp at h
  · rw [if_neg hbad] at h
    simp only [Option.some.injEq] at h
    subst h
    refine ⟨?_, ?_, ?_, rfl⟩
    · by_cases hsame : reportedNode = node
      · exact hsame
      · exact absurd (Or.inr (Or.inl hsame)) hbad
    · by_cases hsame : reportedSize = size
      · exact hsame
      · exact absurd (Or.inr (Or.inr hsame)) hbad
    · by_cases hzero : pages = 0
      · exact absurd (Or.inl hzero) hbad
      · omega

/-- A pool is only built from a run that holds its slots: a short run, or an unminted
(default-constructed) one, is refused rather than half built. -/
theorem pool_build_refuses_short (n need : Nat) (run : Run node size)
    (h : run.pages = 0 ∨ run.bytes < need) : Pool.build n need run = none := by
  unfold Pool.build
  rw [if_pos h]

/-- A pool built from a run holds every slot the caller asked for, and starts full. -/
theorem pool_build_ok {n need : Nat} {run : Run node size} {p : Pool n node size}
    (h : Pool.build n need run = some p) : run.bytes ≥ need ∧ p.free = n ∧ p.run = run := by
  unfold Pool.build at h
  by_cases hbad : run.pages = 0 ∨ run.bytes < need
  · rw [if_pos hbad] at h
    simp at h
  · rw [if_neg hbad] at h
    simp only [Option.some.injEq] at h
    subst h
    exact ⟨by omega, rfl, rfl⟩

/-- An exhausted pool refuses rather than wrapping its free count: `PageError::OutOfMemory`. -/
theorem acquire_exhausted {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (h : p.free = 0) : p.acquire = none := by
  unfold Pool.acquire
  simp [h]

/-- A successful acquire spends exactly one slot and leaves the rung. -/
theorem acquire_decrements {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (s : Slot node size) (p' : Pool n node size) (h : p.acquire = some (s, p')) :
    p'.free + 1 = p.free ∧ p'.run = p.run ∧ s.item ≠ none := by
  unfold Pool.acquire at h
  by_cases hempty : p.free = 0
  · rw [dif_pos hempty] at h
    simp at h
  · rw [dif_neg hempty] at h
    simp only [Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨hslot, hp'⟩ := h
    subst hp'
    refine ⟨?_, rfl, ?_⟩
    · show p.free - 1 + 1 = p.free
      omega
    · rw [← hslot]
      simp

/-- A release gives the slot back and never overflows the free list. -/
theorem release_free_le {n : Nat} {node : NodeId} {size : PageSize} (p : Pool n node size)
    (s : Slot node size) : (p.release s).free ≤ n :=
  (p.release s).hfree

/-! ### `page_bytes` -/

/-- Every size is a power of two no smaller than the base page, which is what the header's
`static_assert`s claim: a page count multiplied by a byte count relies on both. -/
theorem page_bytes_pow2 (size : PageSize) :
    ∃ k, size.bytes = 2 ^ k ∧ 4096 ≤ size.bytes := by
  cases size with
  | base4k => exact ⟨12, by decide, by decide⟩
  | huge2m => exact ⟨21, by decide, by decide⟩
  | huge1g => exact ⟨30, by decide, by decide⟩

/-- No page size is zero bytes, so a run's byte count is the page count times a positive number. -/
theorem page_bytes_pos (size : PageSize) : 0 < size.bytes := by
  cases size <;> decide

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

/-- The generator's index for a `PageSize`, in the header's enumerator order. -/
private def sizeOf : Nat → Option PageSize
  | 0 => some .base4k
  | 1 => some .huge2m
  | 2 => some .huge1g
  | _ => none

/-- What the script carries from line to line: the placement of the pool the following
`lp_pool_*`/`lp_slot_tag` lines are about, and how many slots it has. -/
private structure Context where
  /-- the node of the pool under test -/
  node : NodeId := ⟨0⟩
  /-- the page size of the pool under test -/
  size : PageSize := .huge2m
  /-- how many slots that pool has -/
  slots : Nat := 0

/-- One script line: the context after the line, and whether the C++ agreed. `none` means the
line is not an `lp_*` line. A `trap` in the answer is the fork-and-wait answer to "did the child
die by a signal", so a line that models a `contract_violation` checks that the C++ trapped too. -/
private def step (ctx : Context) (line : String) : Option (Context × Bool) :=
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | ["lp_page_bytes", index, expected] =>
      match sizeOf (index.toNat?.getD 9), parseNat expected with
      | some size, some bytes => some (ctx, size.bytes == bytes)
      | _, _ => some (ctx, false)
  | ["lp_same_node", left, right, expected] =>
      match parseNat left, parseNat right, parseNat expected with
      | some a, some b, some want =>
          some (ctx, sameNode ⟨a⟩ ⟨b⟩ == (want == 1))
      | _, _, _ => some (ctx, false)
  | ["lp_run", index, pages, bytes, isEmpty] =>
      match sizeOf (index.toNat?.getD 9), parseNat pages, parseNat bytes, parseNat isEmpty with
      | some size, some p, some b, some e =>
          let run : Run ⟨0⟩ size := { address := 0, pages := p }
          some (ctx, run.bytes == b && (run.pages == 0) == (e == 1))
      | _, _, _, _ => some (ctx, false)
  | ["lp_alloc", node, index, pages, "ok", offset] =>
      match parseNat node, sizeOf (index.toNat?.getD 9), parseNat pages, parseNat offset with
      | some n, some size, some p, some start =>
          let minted := allocRun ⟨n⟩ size start p ⟨n⟩ size
          some (ctx, minted.isSome)
      | _, _, _, _ => some (ctx, false)
  | ["lp_lie", node, index, pages, trapped] =>
      -- a source that reports another node and another size: both answers are the request's
      -- negation, so the model refuses and the C++ must have trapped
      match parseNat node, sizeOf (index.toNat?.getD 9), parseNat pages, parseNat trapped with
      | some n, some size, some p, some t =>
          let minted := allocRun ⟨n⟩ size 0 p ⟨n + 1⟩ .base4k
          some (ctx, minted.isNone && t == 1)
      | _, _, _, _ => some (ctx, false)
  | ["lp_pool", node, index, slots, need, "ok"] =>
      match parseNat node, sizeOf (index.toNat?.getD 9), parseNat slots, parseNat need with
      | some n, some size, some count, some bytes =>
          let run : Run ⟨n⟩ size := { address := 0, pages := 1 }
          match Pool.build count bytes run with
          | some _ => some ({ node := ⟨n⟩, size := size, slots := count }, true)
          | none => some (ctx, false)
      | _, _, _, _ => some (ctx, false)
  | ["lp_pool_free", _, _, slots, free] =>
      match parseNat slots, parseNat free with
      | some count, some f => some (ctx, f ≤ count && f == count)
      | _, _ => some (ctx, false)
  | ["lp_pool_acquire", _, _, before, answer, after] =>
      match parseNat before, parseNat after with
      | some b, some a =>
          if answer == "ok" then some (ctx, a + 1 == b && a ≤ ctx.slots)
          else some (ctx, b == 0 && a == 0)
      | _, _ => some (ctx, false)
  | ["lp_pool_release", _, _, before, after] =>
      match parseNat before, parseNat after with
      | some b, some a => some (ctx, a == b + 1 && a ≤ ctx.slots)
      | _, _ => some (ctx, false)
  | ["lp_slot_tag", node, index] =>
      -- a slot's tag is the pool's tag: the C++'s `NodeSlot::node()`/`page_size()` against the
      -- `NodePool`'s own template arguments
      match parseNat node, sizeOf (index.toNat?.getD 9) with
      | some n, some size => some (ctx, n == ctx.node.value && size == ctx.size)
      | _, _ => some (ctx, false)
  | ["lp_pool_short", node, index, pages, need, trapped] =>
      match parseNat node, sizeOf (index.toNat?.getD 9), parseNat pages, parseNat need,
        parseNat trapped with
      | some n, some size, some p, some bytes, some t =>
          let run : Run ⟨n⟩ size := { address := 0, pages := p }
          some (ctx, (Pool.build 8 bytes run).isNone && t == 1)
      | _, _, _, _, _ => some (ctx, false)
  | ["lp_pool_unminted", trapped] =>
      match parseNat trapped with
      | some t =>
          let run : Run ⟨0⟩ .huge2m := { address := 0, pages := 0 }
          some (ctx, (Pool.build 8 32 run).isNone && t == 1)
      | none => some (ctx, false)
  | _ => none

/-- Reads the vectors file named in `args`, checks every `lp_*` line, prints `checked <n> lines`,
and returns nonzero on the first mismatch. -/
def main (args : List String) : IO UInt32 := do
  match args with
  | [path] =>
      let contents ← IO.FS.readFile path
      let mut ctx : Context := {}
      let mut checked := 0
      let mut failed := false
      for line in contents.splitOn "\n" do
        match step ctx line with
        | none => pure ()
        | some (next, ok) =>
            ctx := next
            checked := checked + 1
            if !ok && !failed then
              IO.eprintln s!"LargePages: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: LargePages.lean <vectors-file>"
      return 2

end LargePages

/-- Root entry point: `lean --run LargePages.lean <vectors>`. -/
def main (args : List String) : IO UInt32 := LargePages.main args
