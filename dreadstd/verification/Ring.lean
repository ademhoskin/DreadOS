/-
  Ring.lean -- a model of `dreadstd::RingBuffer` from `include/dreadstd/ring.hpp`.

  The model is the index arithmetic, which is where the header's correctness
  lives: `head` and `tail` are monotonic byte counts, `capacity` is a nonzero
  power of two, and `mask` is `capacity - 1`. `saturating_sub` is the header's
  `detail::saturating_sub`; `push_count` and `pop_count` are the two `min`
  expressions; `slot` is the `index & mask` that selects a byte.

  The invariant `tail <= head` and `head - tail <= capacity` is what the header
  maintains and what `commit`/`release` trap to protect. The theorems show push
  and pop preserve it, that neither moves more than the caller offered, that
  the masked index stays below capacity, and that the wrap case splits a push
  into the two chunks the header copies.

  `main` is the differential checker over the vectors file written by
  `verification/structural_vectors.cpp`.
-/
import Std.Tactic.BVDecide

namespace Ring

/-- `dreadstd::detail::saturating_sub`: `a - b`, or `0` when `b > a`. -/
def saturatingSub (a b : Nat) : Nat := if a > b then a - b else 0

/-- The header's `readable()`: `saturating_sub head tail`. -/
def readable (_cap head tail : Nat) : Nat := saturatingSub head tail

/-- The header's `writable()`: `capacity - saturating_sub head tail`. -/
def writable (cap head tail : Nat) : Nat := cap - readable cap head tail

/-- The byte count `push` accepts: `min input.size space`. -/
def pushCount (cap head tail inputLen : Nat) : Nat :=
  min inputLen (writable cap head tail)

/-- The byte count `pop` returns: `min output.size available`. -/
def popCount (cap head tail outputLen : Nat) : Nat :=
  min outputLen (readable cap head tail)

/-- The write index after `push`. -/
def pushHead (cap head tail inputLen : Nat) : Nat := head + pushCount cap head tail inputLen

/-- The read index after `pop`. -/
def popTail (cap head tail outputLen : Nat) : Nat := tail + popCount cap head tail outputLen

/-- The byte slot selected by a monotonic index: `index & (capacity - 1)`. -/
def slot (cap head : Nat) : Nat := head &&& (cap - 1)

/-- The first contiguous chunk of a copy: `min count (capacity - start)`. -/
def firstChunk (cap head count : Nat) : Nat :=
  min count (cap - slot cap head)

/-- The second chunk of a copy, after the wrap: the rest of the count. -/
def secondChunk (cap head count : Nat) : Nat := count - firstChunk cap head count

/-- The header's invariant: indices are ordered and the live byte count is at
most capacity. -/
def Inv (cap head tail : Nat) : Prop := tail ≤ head ∧ head - tail ≤ cap

/-- Under the invariant, `saturating_sub` is plain subtraction. -/
theorem readable_eq (cap head tail : Nat) (_h : Inv cap head tail) :
    readable cap head tail = head - tail := by
  unfold readable saturatingSub
  split
  · omega
  · omega

/-- The live byte count never exceeds capacity: `head - tail` stays in
`[0, capacity]`. -/
theorem readable_le_capacity (cap head tail : Nat) (h : Inv cap head tail) :
    readable cap head tail ≤ cap := by
  rw [readable_eq cap head tail h]
  exact h.2

/-- A push moves at most what the caller offered: `count` is
`min input.size space`. -/
theorem push_count_le_input (cap head tail inputLen : Nat) :
    pushCount cap head tail inputLen ≤ inputLen :=
  Nat.min_le_left _ _

/-- A push moves at most the free space. -/
theorem push_count_le_writable (cap head tail inputLen : Nat) :
    pushCount cap head tail inputLen ≤ writable cap head tail :=
  Nat.min_le_right _ _

/-- A push preserves the invariant: the write index advances by an accepted
count that is at most the free space, so `head - tail` stays within capacity. -/
theorem push_preserves_inv (cap head tail inputLen : Nat) (h : Inv cap head tail) :
    Inv cap (pushHead cap head tail inputLen) tail := by
  obtain ⟨hle, hcap⟩ := h
  have hs : saturatingSub head tail = head - tail := by
    unfold saturatingSub
    split <;> omega
  unfold Inv pushHead pushCount writable readable
  rw [hs]
  constructor
  · omega
  · omega

/-- A pop moves at most what the caller's buffer can hold. -/
theorem pop_count_le_output (cap head tail outputLen : Nat) :
    popCount cap head tail outputLen ≤ outputLen :=
  Nat.min_le_left _ _

/-- A pop moves at most the readable byte count. -/
theorem pop_count_le_readable (cap head tail outputLen : Nat) :
    popCount cap head tail outputLen ≤ readable cap head tail :=
  Nat.min_le_right _ _

/-- A pop preserves the invariant: the read index never overtakes the write
index, because the accepted count is at most `readable`. -/
theorem pop_preserves_inv (cap head tail outputLen : Nat) (h : Inv cap head tail) :
    Inv cap head (popTail cap head tail outputLen) := by
  obtain ⟨hle, hcap⟩ := h
  have hs : saturatingSub head tail = head - tail := by
    unfold saturatingSub
    split <;> omega
  unfold Inv popTail popCount readable
  rw [hs]
  constructor
  · omega
  · omega

/-- When the ring is empty, `readable` is zero. -/
theorem readable_eq_zero_iff (cap head tail : Nat) (h : Inv cap head tail) :
    readable cap head tail = 0 ↔ head = tail := by
  obtain ⟨hle, hcap⟩ := h
  rw [readable_eq cap head tail ⟨hle, hcap⟩]
  constructor
  · intro hz
    omega
  · intro he
    omega

/-- When the ring is full, `writable` is zero. -/
theorem writable_eq_zero_iff (cap head tail : Nat) (h : Inv cap head tail) :
    writable cap head tail = 0 ↔ head - tail = cap := by
  obtain ⟨hle, hcap⟩ := h
  unfold writable
  rw [readable_eq cap head tail ⟨hle, hcap⟩]
  constructor
  · intro hz
    omega
  · intro hf
    omega

/-- For a power-of-two capacity, the masked index is the index modulo
capacity: the slot the header's copy starts at. -/
theorem slot_eq_mod (cap head k : Nat) (hcap : cap = 2 ^ k) (_hk : 1 ≤ k) :
    slot cap head = head % cap := by
  unfold slot
  rw [hcap, Nat.and_two_pow_sub_one_eq_mod]

/-- The masked index selects a slot inside the buffer. -/
theorem slot_lt_capacity (cap head k : Nat) (hcap : cap = 2 ^ k) (hk : 1 ≤ k)
    (hcap_pos : 0 < cap) :
    slot cap head < cap := by
  rw [slot_eq_mod cap head k hcap hk]
  exact Nat.mod_lt _ hcap_pos

/-- The index after a push, masked, is the start slot advanced by the accepted
count, modulo capacity. -/
theorem push_head_slot (cap head count k : Nat) (hcap : cap = 2 ^ k) (hk : 1 ≤ k) :
    slot cap (head + count) = (slot cap head + count) % cap := by
  rw [slot_eq_mod cap (head + count) k hcap hk, slot_eq_mod cap head k hcap hk,
    Nat.add_mod, Nat.add_mod (head % cap) count cap, Nat.mod_mod]

/-- The wrap case, explicit: when the start slot plus the count runs past the
capacity, the first chunk stops at the end of the buffer and the second chunk
is exactly the overflow, written from slot zero. -/
theorem wrap_second_chunk (cap head count k : Nat) (hcap : cap = 2 ^ k) (hk : 1 ≤ k)
    (_hcount : count ≤ cap) (hwrap : cap ≤ slot cap head + count) :
    secondChunk cap head count = slot cap head + count - cap := by
  have hstart : slot cap head < cap := slot_lt_capacity cap head k hcap hk (by
    rw [hcap]; exact Nat.two_pow_pos k)
  have hfirst : firstChunk cap head count = cap - slot cap head := by
    unfold firstChunk
    rw [Nat.min_eq_right]
    omega
  unfold secondChunk
  rw [hfirst]
  omega

/-- The first chunk never exceeds the count. -/
theorem first_chunk_le_count (cap head count : Nat) :
    firstChunk cap head count ≤ count := by
  unfold firstChunk
  exact Nat.min_le_left _ _

/-- The two chunks add back to the count: the header copies all accepted bytes
across the wrap. -/
theorem chunks_add (cap head count : Nat) :
    firstChunk cap head count + secondChunk cap head count = count := by
  unfold secondChunk
  exact Nat.add_sub_cancel' (first_chunk_le_count cap head count)

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

private def parseNats : List String → Option (List Nat)
  | [] => some []
  | s :: rest => do
      let n ← parseNat s
      let ns ← parseNats rest
      return n :: ns

private def checkLine (line : String) : IO (Option Bool) := do
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | ["ring_push", cap, head, tail, inputLen, expected] =>
      match parseNats [cap, head, tail, inputLen, expected] with
      | some [c, h, t, i, e] =>
          return some (pushCount c h t i == e && pushHead c h t i == h + e)
      | _ => return some false
  | ["ring_pop", cap, head, tail, outputLen, expected] =>
      match parseNats [cap, head, tail, outputLen, expected] with
      | some [c, h, t, o, e] =>
          return some (popCount c h t o == e && popTail c h t o == t + e)
      | _ => return some false
  | ["ring_readable", cap, head, tail, expected] =>
      match parseNats [cap, head, tail, expected] with
      | some [c, h, t, e] => return some (readable c h t == e)
      | _ => return some false
  | ["ring_writable", cap, head, tail, expected] =>
      match parseNats [cap, head, tail, expected] with
      | some [c, h, t, e] => return some (writable c h t == e)
      | _ => return some false
  | ["ring_slot", cap, head, expected] =>
      match parseNats [cap, head, expected] with
      | some [c, h, e] => return some (slot c h == e)
      | _ => return some false
  | _ => return none

/-- Reads the vectors file named in `args`, checks every `ring_*` line, prints
`checked <n> lines`, and returns nonzero on the first mismatch. -/
def main (args : List String) : IO UInt32 := do
  match args with
  | [path] =>
      let contents ← IO.FS.readFile path
      let mut checked := 0
      let mut failed := false
      for line in contents.splitOn "\n" do
        let result ← checkLine line
        match result with
        | none => pure ()
        | some ok =>
            checked := checked + 1
            if !ok && !failed then
              IO.eprintln s!"Ring: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: Ring.lean <vectors-file>"
      return 2

end Ring

/-- Root entry point: . -/
def main (args : List String) : IO UInt32 := Ring.main args
