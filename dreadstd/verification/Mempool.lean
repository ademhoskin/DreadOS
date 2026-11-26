/-
  Mempool.lean -- a model of `dreadstd::mempool<T, Backing>` from `include/dreadstd/mempool.hpp`.

  The pool moves objects between three places and never creates or destroys one, so the model is
  three counters: `backing` (objects still in the caller's free list), `cache` (objects the pool
  holds for its core) and `outstanding` (objects it has handed out and not got back). Their sum is
  what makes "nothing is lost and nothing is invented" a theorem: `Model.total`.

  `refill` is the header's loop -- pop until the cache is at `k_cache_capacity` or the backing
  says it is empty -- `topped` is the header's watermark branch (refill only when the cache cannot
  serve a bulk), `take` is at most one bulk off the top of the cache, `put` is the bulk onto the
  cache with a flush of one bulk when it will not fit, and `flush` is the 32 releases of the
  header's newest bulk.

  Theorems: the cache never exceeds `k_cache_capacity` (`get_keeps_capacity`,
  `put_keeps_capacity` -- the second is what the flush exists for); `total` is invariant, so a
  bulk handed out is one the backing lost, not a new one; `get` is answered without touching the
  backing whenever the cache already holds a bulk (`get_serves_from_cache`, the "one refill in 32
  bulks" claim); and `get` is `Exhausted` exactly when the cache it would serve from is empty,
  never for a partial bulk.

  What is not modelled, because the header states it as undetected: a `put` of a pointer from
  another pool, of one already put, or of one the caller still holds. `put` takes the header's
  `@pre` as its own hypothesis (`n ≤ outstanding`), so the model describes a legal caller; the
  misuse is the header's `@unc`, not a behaviour either the C++ or the model defines.

  `main` is the differential checker over the `mempool_*` lines written by
  `verification/structural_vectors.cpp`. Those lines are a *script*: the generator drives a real
  pool through a sequence of operations and prints what each one returned and what the backing
  was left holding, and the checker replays the same sequence over the model in file order.
-/
import Std

namespace Mempool

/-- The header's `k_bulk`: objects in one bulk, and the watermark below which the cache cannot
serve one. -/
def kBulk : Nat := 32

/-- The header's `k_cache_capacity`: two bulks, so a refill answers a bulk and leaves one. -/
def kCacheCapacity : Nat := 64

/-- The header's three counts, and the sum that makes conservation a statement. -/
structure Model where
  /-- objects the cache holds, `m_count` in the header -/
  cache : Nat
  /-- objects still in the caller's free list -/
  backing : Nat
  /-- objects handed out to the caller and not yet given back -/
  outstanding : Nat

/-- Every object in the system: in the cache, in the backing, or out with the caller. -/
def Model.total (m : Model) : Nat := m.cache + m.backing + m.outstanding

/-- `min` written as a condition, so the arithmetic below is linear over `Nat`. -/
def minNat (a b : Nat) : Nat := if a ≤ b then a else b

/-- The header's `flush`: one bulk of what the cache already held goes back to the backing. Its
`@pre` is the header's: `flush` is reached only when the cache holds more than a bulk. -/
def flush (m : Model) : Model :=
  { cache := m.cache - kBulk, backing := m.backing + kBulk, outstanding := m.outstanding }

/-- The header's `refill`: pop until the cache is at capacity or the backing reports itself
empty. -/
def refill (m : Model) : Model :=
  let got := minNat (kCacheCapacity - m.cache) m.backing
  { cache := m.cache + got, backing := m.backing - got, outstanding := m.outstanding }

/-- The header's watermark branch: refill only when the cache cannot serve a whole bulk. -/
def topped (m : Model) : Model := if m.cache < kBulk then refill m else m

/-- The header's hand-out: up to one bulk off the top of the cache, or `Exhausted`. -/
def take (t : Model) : Model × Option Nat :=
  if t.cache = 0 then
    (t, none)
  else
    let n := minNat t.cache kBulk
    ({ cache := t.cache - n, backing := t.backing, outstanding := t.outstanding + n }, some n)

/-- The header's `get`: the watermark, then the hand-out. -/
def get (m : Model) : Model × Option Nat := take (topped m)

/-- The header's `put`: onto the cache, after a flush when the bulk will not fit. `n` is
`in.size()`, and the theorem hypotheses carry the header's `@pre`: at most a bulk, and every
object in it came from this pool. -/
def put (m : Model) (n : Nat) : Model :=
  let m := if kCacheCapacity - m.cache < n then flush m else m
  { cache := m.cache + n, backing := m.backing, outstanding := m.outstanding - n }

/-! ### Conservation -/

theorem flush_total (m : Model) (h : kBulk ≤ m.cache) : (flush m).total = m.total := by
  have hb : kBulk = 32 := rfl
  simp only [flush, Model.total]
  omega

theorem refill_total (m : Model) : (refill m).total = m.total := by
  have hc : kCacheCapacity = 64 := rfl
  simp only [refill, Model.total, minNat]
  by_cases h : kCacheCapacity - m.cache ≤ m.backing <;> simp [h] <;> omega

theorem topped_total (m : Model) : (topped m).total = m.total := by
  simp only [topped]
  by_cases h : m.cache < kBulk
  · simp only [h, if_true]
    exact refill_total m
  · simp only [h, if_false]

theorem take_total (t : Model) : (take t).1.total = t.total := by
  have hb : kBulk = 32 := rfl
  simp only [take, minNat]
  by_cases h : t.cache = 0
  · simp only [h, if_true, Model.total]
  · simp only [h, if_false]
    simp only [Model.total]
    by_cases h2 : t.cache ≤ kBulk <;> simp [h2] <;> omega

theorem get_total (m : Model) : (get m).1.total = m.total := by
  simp only [get]
  rw [take_total, topped_total]

theorem put_total (m : Model) (n : Nat) (hn : n ≤ m.outstanding) (hn32 : n ≤ kBulk) :
    (put m n).total = m.total := by
  have hb : kBulk = 32 := rfl
  have hc : kCacheCapacity = 64 := rfl
  simp only [put, Model.total]
  by_cases h : kCacheCapacity - m.cache < n
  · simp only [h, if_true]
    simp only [flush, Model.total]
    omega
  · simp only [h, if_false]
    omega

/-! ### The cache watermark -/

/-- A refill the backing can satisfy fills the cache to `k_cache_capacity`. -/
theorem refill_to_capacity (m : Model) (hcap : m.cache ≤ kCacheCapacity)
    (h : kCacheCapacity - m.cache ≤ m.backing) : (refill m).cache = kCacheCapacity := by
  have hc : kCacheCapacity = 64 := rfl
  simp only [refill, minNat]
  by_cases h2 : kCacheCapacity - m.cache ≤ m.backing <;> simp [h2] <;> omega

theorem refill_cache_le (m : Model) (h : m.cache ≤ kCacheCapacity) :
    (refill m).cache ≤ kCacheCapacity := by
  have hc : kCacheCapacity = 64 := rfl
  simp only [refill, minNat]
  by_cases h2 : kCacheCapacity - m.cache ≤ m.backing <;> simp [h2] <;> omega

/-- A refill never takes more than the backing holds. -/
theorem refill_backing_le (m : Model) : (refill m).backing ≤ m.backing := by
  have hc : kCacheCapacity = 64 := rfl
  simp only [refill, minNat]
  by_cases h2 : kCacheCapacity - m.cache ≤ m.backing <;> simp [h2] <;> omega

/-- A refill over an empty backing moves nothing: there is nothing to pop. -/
theorem refill_cache_of_no_backing (m : Model) (hb : m.backing = 0) :
    (refill m).cache = m.cache := by
  have hc : kCacheCapacity = 64 := rfl
  unfold refill
  show m.cache + minNat (kCacheCapacity - m.cache) m.backing = m.cache
  unfold minNat
  by_cases h : kCacheCapacity - m.cache ≤ m.backing <;> simp [h] <;> omega

theorem topped_cache_le (m : Model) (h : m.cache ≤ kCacheCapacity) :
    (topped m).cache ≤ kCacheCapacity := by
  unfold topped
  by_cases h2 : m.cache < kBulk
  · simp only [h2, if_true]
    exact refill_cache_le m h
  · simp only [h2, if_false]
    exact h

/-- With a bulk already cached the watermark refills nothing. -/
theorem topped_of_bulk (m : Model) (h : kBulk ≤ m.cache) : topped m = m := by
  have hnot : ¬m.cache < kBulk := by omega
  unfold topped
  simp [hnot]

theorem topped_cache_of_no_backing (m : Model) (hb : m.backing = 0) :
    (topped m).cache = m.cache := by
  unfold topped
  by_cases h : m.cache < kBulk
  · simp only [h, if_true]
    exact refill_cache_of_no_backing m hb
  · simp only [h, if_false]

/-- `take` on an empty cache is `Exhausted` and changes nothing. -/
theorem take_of_empty (t : Model) (h : t.cache = 0) : take t = (t, none) := by
  unfold take
  simp [h]

/-- `take` on a cache holding a bulk hands out a bulk and leaves the backing alone. -/
theorem take_of_bulk (t : Model) (h : kBulk ≤ t.cache) :
    take t = ({ cache := t.cache - kBulk, backing := t.backing,
                outstanding := t.outstanding + kBulk }, some kBulk) := by
  have hb : kBulk = 32 := rfl
  have hne : t.cache ≠ 0 := by omega
  have hmin : minNat t.cache kBulk = kBulk := by
    unfold minNat
    by_cases h2 : t.cache ≤ kBulk
    · rw [if_pos h2]; omega
    · rw [if_neg h2]
  unfold take
  rw [if_neg hne, hmin]

/-- `get` is `Exhausted` exactly when the cache it would serve from is empty. -/
theorem take_result_none (t : Model) : (take t).2 = none ↔ t.cache = 0 := by
  unfold take
  by_cases h : t.cache = 0 <;> simp [h]

/-- `get` leaves the cache within capacity, which is the header's `@invariant`. -/
theorem get_keeps_capacity (m : Model) (h : m.cache ≤ kCacheCapacity) :
    (get m).1.cache ≤ kCacheCapacity := by
  have hb : kBulk = 32 := rfl
  have ht := topped_cache_le m h
  unfold get take
  by_cases h0 : (topped m).cache = 0
  · simp only [h0, if_true]
    exact Nat.zero_le _
  · simp only [h0, if_false]
    by_cases h2 : (topped m).cache ≤ kBulk <;> simp [h2] <;> omega

/-- `put` leaves the cache within capacity: this is what the flush is for. -/
theorem put_keeps_capacity (m : Model) (n : Nat) (hcap : m.cache ≤ kCacheCapacity)
    (hn : n ≤ kBulk) : (put m n).cache ≤ kCacheCapacity := by
  have hb : kBulk = 32 := rfl
  have hc : kCacheCapacity = 64 := rfl
  unfold put
  by_cases h : kCacheCapacity - m.cache < n
  · simp only [h, if_true]
    show m.cache - kBulk + n ≤ kCacheCapacity
    omega
  · simp only [h, if_false]
    omega

/-- With a bulk already cached, `get` is answered entirely out of the cache: the backing is not
touched at all. This is the "one refill in 32 bulks" claim. -/
theorem get_serves_from_cache (m : Model) (h : kBulk ≤ m.cache) :
    (get m).2 = some kBulk ∧ (get m).1.backing = m.backing := by
  unfold get
  rw [topped_of_bulk m h, take_of_bulk m h]
  exact ⟨rfl, rfl⟩

/-! ### Exhaustion -/

/-- `get` reports `Exhausted` exactly when the cache it would serve from is empty -- the cache
after the watermark, not the one handed in. Never with an object still cached, and never for a
short bulk: a cache holding five answers five and is empty *after* answering. -/
theorem get_exhausted_iff (m : Model) : (get m).2 = none ↔ (topped m).cache = 0 := by
  unfold get
  exact take_result_none (topped m)

/-- An empty cache over an empty backing is `Exhausted`: the pool never invents a bulk. -/
theorem get_exhausted_of_empty (m : Model) (hc : m.cache = 0) (hb : m.backing = 0) :
    (get m).2 = none := by
  rw [get_exhausted_iff, topped_cache_of_no_backing m hb, hc]

/-- A successful `get` returns between one and one bulk of objects. -/
theorem get_range (m : Model) (n : Nat) (h : (get m).2 = some n) : 1 ≤ n ∧ n ≤ kBulk := by
  have hb : kBulk = 32 := rfl
  unfold get take minNat at h
  by_cases h0 : (topped m).cache = 0
  · simp [h0] at h
  · simp only [h0, if_false] at h
    simp only [Option.some.injEq] at h
    subst h
    by_cases h2 : (topped m).cache ≤ kBulk <;> simp [h2] <;> omega

/-- A flush gives exactly one bulk back to the backing, so the free list sees 32-granular
traffic. -/
theorem flush_releases_bulk (m : Model) : (flush m).backing = m.backing + kBulk := rfl

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

/-- One script line: the model after the operation, and whether the C++ agreed. `none` means the
line is not a `mempool_*` line. The generator emits a script -- reset, then gets and puts with the
answers the real pool gave -- so the model is threaded through the file in order. -/
private def step (m : Model) (line : String) : Option (Model × Bool) :=
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | ["mempool_reset", n] =>
      match parseNat n with
      | some backing => some ({ cache := 0, backing := backing, outstanding := 0 }, true)
      | none => some (m, false)
  | ["mempool_get", answer, remaining] =>
      match parseNat remaining with
      | some left =>
          let (m', result) := get m
          let ok :=
            match answer.toNat?, result with
            | some count, some got => count == got
            | none, none => true
            | _, _ => false
          some (m', ok && m'.backing == left)
      | none => some (m, false)
  | ["mempool_put", count, remaining] =>
      match parseNat count, parseNat remaining with
      | some n, some left =>
          if n ≤ m.outstanding then some (put m n, (put m n).backing == left) else some (m, false)
      | _, _ => some (m, false)
  | _ => none

/-- Reads the vectors file named in `args`, checks every `mempool_*` line, prints
`checked <n> lines`, and returns nonzero on the first mismatch. -/
def main (args : List String) : IO UInt32 := do
  match args with
  | [path] =>
      let contents ← IO.FS.readFile path
      let mut model : Model := { cache := 0, backing := 0, outstanding := 0 }
      let mut checked := 0
      let mut failed := false
      for line in contents.splitOn "\n" do
        match step model line with
        | none => pure ()
        | some (next, ok) =>
            model := next
            checked := checked + 1
            if !ok && !failed then
              IO.eprintln s!"Mempool: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: Mempool.lean <vectors-file>"
      return 2

end Mempool

/-- Root entry point: `lean --run Mempool.lean <vectors>`. -/
def main (args : List String) : IO UInt32 := Mempool.main args
