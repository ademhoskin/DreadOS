/-
  StatVector.lean -- a model of `dreadstd::stat_vector<T, N>` from
  `include/dreadstd/stat_vector.hpp`.

  The model is the length invariant plus the storage the header writes: `len`
  with a proof `len <= N`, and `store : Nat -> Nat` standing in for the `T[N]`
  array (the differential checker uses the small naturals the generator pushes).
  `push` is the header's `full()` branch followed by the slot store and the
  length increment; `pop` is the header's `empty()` trap followed by the length
  decrement and the read of the last live slot.

  Theorems: the length stays in `[0, N]`; `push` increments the length exactly
  when it succeeds and reports `none` exactly at capacity; `pop` returns the last
  live element and decrements; an empty `pop` is the `contract_violation` trap
  (`none`), never a wrapped length.

  `main` is the differential checker over the vectors file written by
  `verification/structural_vectors.cpp`.
-/
import Std.Tactic.BVDecide

namespace StatVector

/-- The vector's state: a length with its invariant, and the storage. -/
structure Model (N : Nat) where
  /-- the number of live elements -/
  len : Nat
  /-- the invariant `len <= N` -/
  hlen : len ≤ N
  /-- the storage; only `[0, len)` is live -/
  store : Nat → Nat

/-- The header's `push`: `VectorError::Full` when the vector is already at
capacity, otherwise store at `len` and increment. -/
def push {N : Nat} (m : Model N) (v : Nat) : Option (Model N) :=
  if h : m.len < N then
    some { len := m.len + 1, hlen := Nat.succ_le_of_lt h,
           store := fun i => if i = m.len then v else m.store i }
  else
    none

/-- The header's `pop_back`: `contract_violation` when empty, otherwise
decrement and return the element that was last live. -/
def pop {N : Nat} (m : Model N) : Option (Nat × Model N) :=
  if h : m.len = 0 then
    none
  else
    let hm : m.len ≤ N := m.hlen
    some (m.store (m.len - 1),
          { len := m.len - 1, hlen := by omega, store := m.store })

/-- The header's `full()`. -/
def full {N : Nat} (m : Model N) : Bool := m.len == N

/-- The header's `empty()`. -/
def empty {N : Nat} (m : Model N) : Bool := m.len == 0

/-- An empty state whose storage holds `i + 1` at slot `i`; this is the shape
the differential checker builds by pushing `1, 2, ...`. -/
def zeros (N : Nat) : Model N :=
  { len := 0, hlen := Nat.zero_le N, store := fun i => i + 1 }

/-- Applies `n` pushes of `1, 2, ...` to a model. -/
def pushMany {N : Nat} : Nat → Model N → Model N
  | 0, m => m
  | n + 1, m =>
      match push m (m.len + 1) with
      | some m' => pushMany n m'
      | none => m

/-- The length is always in `[0, N]`: `0 <= len` is `Nat`, and the upper bound
is the structure's invariant. -/
theorem length_within_capacity {N : Nat} (m : Model N) : m.len ≤ N := m.hlen

/-- `push` succeeds and increments the length exactly when the vector is not
full. -/
theorem push_increments_iff {N : Nat} (m : Model N) (v : Nat) :
    (∃ m', push m v = some m' ∧ m'.len = m.len + 1) ↔ m.len < N := by
  constructor
  · intro ⟨m', hpush, hlen⟩
    unfold push at hpush
    split at hpush
    · assumption
    · simp at hpush
  · intro h
    have hp : push m v = some ⟨m.len + 1, Nat.succ_le_of_lt h,
        fun i => if i = m.len then v else m.store i⟩ := by
      unfold push
      simp [h]
    exact ⟨_, hp, rfl⟩

/-- At capacity, `push` is `VectorError::Full` and the length is unchanged. -/
theorem push_full {N : Nat} (m : Model N) (v : Nat) (h : m.len = N) :
    push m v = none := by
  unfold push
  have : ¬m.len < N := by omega
  simp [this]

/-- Below capacity, `push` stores the value and leaves everything else alone. -/
theorem push_some_len {N : Nat} (m : Model N) (v : Nat) (m' : Model N)
    (h : push m v = some m') : m'.len = m.len + 1 := by
  unfold push at h
  split at h
  · simp at h
    subst h
    rfl
  · simp at h

/-- The value `push` stored is readable at the old length while it remains
live. -/
theorem push_stores {N : Nat} (m : Model N) (v : Nat) (m' : Model N)
    (h : push m v = some m') (hlt : m.len < N) : m'.store m.len = v := by
  unfold push at h
  simp [hlt] at h
  subst h
  simp

/-- An empty `pop` is the header's `contract_violation`: it returns `none`
rather than wrapping `len - 1`. -/
theorem pop_empty {N : Nat} (m : Model N) (h : m.len = 0) : pop m = none := by
  unfold pop
  simp [h]

/-- A non-empty `pop` returns the last live element and decrements the
length. -/
theorem pop_last {N : Nat} (m : Model N) (v : Nat) (m' : Model N)
    (h : pop m = some (v, m')) :
    v = m.store (m.len - 1) ∧ m'.len = m.len - 1 ∧ m.len ≠ 0 := by
  unfold pop at h
  split at h
  · simp at h
  · rename_i hne
    simp at h
    exact ⟨h.1.symm, by rw [← h.2], hne⟩

/-- `pop_back` after a successful `push` returns the pushed value: the last
live element. -/
theorem pop_push_last {N : Nat} (m : Model N) (v : Nat) (h : m.len < N) :
    (push m v).bind (fun m' => (pop m').map (·.1)) = some v := by
  unfold push pop
  simp [h]

/-- `pop` decrements the length when it succeeds. -/
theorem pop_decrements {N : Nat} (m : Model N) (v : Nat) (m' : Model N)
    (h : pop m = some (v, m')) : m'.len + 1 = m.len := by
  obtain ⟨_, hlen, hne⟩ := pop_last m v m' h
  have hsub : m.len - 1 + 1 = m.len := Nat.sub_one_add_one hne
  omega

/-- The empty test is `len == 0`; the full test is `len == N`. -/
theorem full_iff {N : Nat} (m : Model N) : full m = true ↔ m.len = N := by
  unfold full
  rw [beq_iff_eq]

/-- The empty test agrees with the length. -/
theorem empty_iff {N : Nat} (m : Model N) : empty m = true ↔ m.len = 0 := by
  unfold empty
  rw [beq_iff_eq]

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

private def parseNats : List String → Option (List Nat)
  | [] => some []
  | s :: rest => do
      let n ← parseNat s
      let ns ← parseNats rest
      return n :: ns

/-- Builds the state with `len` live elements `1, 2, ...`. -/
private def state (N len : Nat) (hlen : len ≤ N) : Model N :=
  { len := len, hlen := hlen, store := fun i => i + 1 }

private def checkLine (line : String) : IO (Option Bool) := do
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | ["stat_push", n, len, "full"] =>
      match parseNats [n, len] with
      | some [nn, l] =>
          if hl : l ≤ nn then return some ((push (state nn l hl) (l + 1)).isNone)
          else return some false
      | _ => return some false
  | ["stat_push", n, len, expected] =>
      match parseNats [n, len, expected] with
      | some [nn, l, e] =>
          if hl : l ≤ nn then
            return some (match push (state nn l hl) (l + 1) with
              | some m' => m'.len == e
              | none => false)
          else return some false
      | _ => return some false
  | ["stat_pop", n, len, "trap"] =>
      match parseNats [n, len] with
      | some [nn, l] =>
          if hl : l ≤ nn then return some ((pop (state nn l hl)).isNone)
          else return some false
      | _ => return some false
  | ["stat_pop", n, len, expectedValue, expectedLen] =>
      match parseNats [n, len, expectedValue, expectedLen] with
      | some [nn, l, ev, el] =>
          if hl : l ≤ nn then
            return some (match pop (state nn l hl) with
              | some (v, m') => v == ev && m'.len == el
              | none => false)
          else return some false
      | _ => return some false
  | ["stat_full", n, len, expected] =>
      match parseNats [n, len, expected] with
      | some [nn, l, e] =>
          if hl : l ≤ nn then return some ((full (state nn l hl)) == (e == 1))
          else return some false
      | _ => return some false
  | ["stat_empty", n, len, expected] =>
      match parseNats [n, len, expected] with
      | some [nn, l, e] =>
          if hl : l ≤ nn then return some ((empty (state nn l hl)) == (e == 1))
          else return some false
      | _ => return some false
  | _ => return none

/-- Reads the vectors file named in `args`, checks every `stat_*` line, prints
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
              IO.eprintln s!"StatVector: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: StatVector.lean <vectors-file>"
      return 2

end StatVector

/-- Root entry point: . -/
def main (args : List String) : IO UInt32 := StatVector.main args
