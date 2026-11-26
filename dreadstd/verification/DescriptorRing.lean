/-
  DescriptorRing.lean -- a model of `dreadstd::descriptor_ring<D>` from
  `include/dreadstd/descriptor.hpp`.

  The ring is three free-running counters over a fixed extent: `head` (published), `tail`
  (consumed) and `staged` (acquired but not yet published). The model keeps the header's
  `@invariant` in the structure -- `tail ≤ head` and `head - tail + staged ≤ cap` -- so every
  operation either returns the next state with the invariant already proved or returns `none`.
  `none` stands for both of the header's failure answers: `nullptr` from `acquire`/`ready` and
  the `contract_violation` trap from `publish`/`consume`. They are distinguished by which
  operation returned `none`, exactly as in the C++.

  A slot is `(index % cap)`, the header's `index & (cap - 1)`, so the model reports the same
  slot number the generator reads off a pointer difference.

  Theorems: the counters account for every slot (`filled + vacant + staged = cap`); `acquire`
  reserves the slot it hands out, so a burst cannot be handed the same descriptor twice
  (`acquire_slots_distinct`, the claim that staging exists for); `publish` moves exactly the
  acquired count from staged to filled and leaves the free side alone; `consume` returns exactly
  the count it is given to the free side; and each operation's `none` is exactly the header's
  guard -- `vacant = 0` for `acquire`, `n > staged` for `publish`, `filled = 0` for `ready`,
  `n > filled` for `consume` -- never an off-by-one and never a wrapped counter.

  What is not modelled: the prefetch (a hint the header says may be dropped), the ordering to
  the device through `cache_maintenance` and `mmio` (the caller's, and stated as such), and the
  trap-vs-nullptr distinction as anything other than which function returned `none`.

  `main` is the differential checker over the `desc_*` lines written by
  `verification/structural_vectors.cpp`. Those lines are a script -- reset, then operations with
  the C++'s own answers -- replayed over the model in file order.
-/
import Std

namespace DescriptorRing

/-- The ring's counters plus the header's `@invariant`. `cap` is a runtime value there and a
parameter here, with `cap` nonzero as the header's trapping constructor requires. -/
structure Model where
  /-- the extent, a nonzero power of two in the header -/
  cap : Nat
  /-- `cap` is nonzero: the constructor's power-of-two check rejects zero -/
  hpos : 0 < cap
  /-- descriptors published, monotonic; producer-owned -/
  head : Nat
  /-- descriptors consumed, monotonic; consumer-owned -/
  tail : Nat
  /-- acquired but not yet published; producer-owned -/
  staged : Nat
  /-- the header's `m_tail <= m_head` -/
  horder : tail ≤ head
  /-- the header's `m_head - m_tail + m_staged <= m_capacity` -/
  hbound : head - tail + staged ≤ cap

/-- The header's `filled()`: published and not yet taken. -/
def filled (m : Model) : Nat := m.head - m.tail

/-- The header's `vacant()`: free slots, with staged ones spent. -/
def vacant (m : Model) : Nat := m.cap - (m.head - m.tail) - m.staged

/-- The header's `empty()`: nothing published. -/
def empty (m : Model) : Bool := m.head == m.tail

/-- The header's `full()`: nothing can be acquired. -/
def full (m : Model) : Bool := vacant m == 0

/-- The slot an index lands in: the header's `index & (cap - 1)`, which for a power-of-two extent
is `index % cap`. -/
def slot (m : Model) (index : Nat) : Nat := index % m.cap

/-- The header's `acquire()`: reserve the next free slot, or `nullptr` when `full()`. -/
def acquire (m : Model) : Option (Nat × Model) :=
  if h : vacant m = 0 then
    none
  else
    some (slot m (m.head + m.staged),
          { cap := m.cap, hpos := m.hpos, head := m.head, tail := m.tail,
            staged := m.staged + 1, horder := m.horder, hbound := by
              simp only [vacant] at h
              have := m.hbound
              omega })

/-- The header's `publish(count)`: the staged descriptors become the device's. -/
def publish (m : Model) (count : Nat) : Option Model :=
  if h : count > m.staged then
    none
  else
    some { cap := m.cap, hpos := m.hpos, head := m.head + count, tail := m.tail,
           staged := m.staged - count, horder := by
             have ho := m.horder
             omega,
           hbound := by
             have ho := m.horder
             have hb := m.hbound
             omega }

/-- The header's `ready()`: the next descriptor the device filled, or `nullptr` when `empty()`. -/
def ready (m : Model) : Option Nat :=
  if m.head = m.tail then none else some (slot m m.tail)

/-- The header's `consume(count)`: return `count` published descriptors to the free side. -/
def consume (m : Model) (count : Nat) : Option Model :=
  if h : count > filled m then
    none
  else
    some { cap := m.cap, hpos := m.hpos, head := m.head, tail := m.tail + count,
           staged := m.staged, horder := by
             simp only [filled] at h
             have ho := m.horder
             omega,
           hbound := by
             simp only [filled] at h
             have ho := m.horder
             have hb := m.hbound
             omega }

/-- `a - (b - c) = a - b + c` when neither subtraction truncates: the identity the `vacant`
accounting of `consume` needs, and the reason it is stated with both bounds. -/
theorem sub_sub_of_le {a b c : Nat} (hba : b ≤ a) (hc : c ≤ b) : a - (b - c) = a - b + c := by
  have hle : b - c ≤ b := Nat.sub_le _ _
  calc a - (b - c) = ((a - b) + b) - (b - c) := by rw [Nat.sub_add_cancel hba]
    _ = (a - b) + (b - (b - c)) := Nat.add_sub_assoc hle _
    _ = (a - b) + c := by rw [Nat.sub_sub_self hc]

/-! ### The counters -/

/-- Every slot is filled, vacant or staged: the three counters partition the extent. -/
theorem accounting (m : Model) : filled m + vacant m + m.staged = m.cap := by
  simp only [filled, vacant]
  have := m.hbound
  omega

/-- `acquire` reports `nullptr` exactly at `vacant() == 0`. -/
theorem acquire_none_iff (m : Model) : acquire m = none ↔ vacant m = 0 := by
  unfold acquire
  by_cases h : vacant m = 0 <;> simp [h]

/-- The state `acquire` returns differs from the one it was given only in `staged`. -/
theorem acquire_state (m : Model) (s : Nat) (m' : Model) (h : acquire m = some (s, m')) :
    m'.head = m.head ∧ m'.tail = m.tail ∧ m'.cap = m.cap ∧ m'.staged = m.staged + 1 := by
  unfold acquire at h
  split at h
  · simp at h
  · simp only [Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨_, rfl⟩ := h
    exact ⟨rfl, rfl, rfl, rfl⟩

/-- The slot `acquire` hands out is the one just past the staged ones. -/
theorem acquire_slot (m : Model) (s : Nat) (m' : Model) (h : acquire m = some (s, m')) :
    s = slot m (m.head + m.staged) := by
  unfold acquire at h
  split at h
  · simp at h
  · simp only [Option.some.injEq, Prod.mk.injEq] at h
    exact h.1.symm

/-- A successful `acquire` spends one free slot, publishes nothing, and stages one. -/
theorem acquire_step (m : Model) (s : Nat) (m' : Model) (h : acquire m = some (s, m')) :
    vacant m' + 1 = vacant m ∧ filled m' = filled m ∧ m'.staged = m.staged + 1 := by
  obtain ⟨hhead, htail, hcap, hstaged⟩ := acquire_state m s m' h
  have hne : vacant m ≠ 0 := by
    intro hv
    have hnone : acquire m = none := (acquire_none_iff m).2 hv
    rw [hnone] at h
    simp at h
  have hlt : m.head - m.tail + m.staged < m.cap := by
    simp only [vacant] at hne
    have := m.hbound
    omega
  refine ⟨?_, ?_, hstaged⟩
  · simp only [vacant, hhead, htail, hcap, hstaged]
    omega
  · simp only [filled, hhead, htail]

/-- `publish` traps exactly when it is asked for more than was staged. -/
theorem publish_none_iff (m : Model) (count : Nat) :
    publish m count = none ↔ count > m.staged := by
  unfold publish
  by_cases h : count > m.staged <;> simp [h]

/-- The state `publish` returns moves only `head` and `staged`. -/
theorem publish_state (m : Model) (count : Nat) (m' : Model)
    (h : publish m count = some m') (hc : count ≤ m.staged) :
    m'.cap = m.cap ∧ m'.head = m.head + count ∧ m'.tail = m.tail ∧
      m'.staged = m.staged - count := by
  unfold publish at h
  rw [dif_neg (by omega)] at h
  simp only [Option.some.injEq] at h
  subst h
  exact ⟨rfl, rfl, rfl, rfl⟩

/-- `publish` moves exactly `count` descriptors from staged to published and touches nothing on
the free side: the burst boundary is one counter move per descriptor. -/
theorem publish_step (m : Model) (count : Nat) (m' : Model) (h : publish m count = some m')
    (hc : count ≤ m.staged) :
    m'.head = m.head + count ∧ m'.staged = m.staged - count ∧ m'.tail = m.tail ∧
      vacant m' = vacant m ∧ filled m' = filled m + count := by
  obtain ⟨hcap, hhead, htail, hstaged⟩ := publish_state m count m' h hc
  refine ⟨hhead, hstaged, htail, ?_, ?_⟩
  · simp only [vacant, hcap, hhead, htail, hstaged]
    have ho := m.horder
    have e2 : (m.head + count) - m.tail = (m.head - m.tail) + count := by omega
    have e3 : ((m.head - m.tail) + count) + (m.staged - count)
        = (m.head - m.tail) + m.staged := by omega
    rw [Nat.sub_sub, e2, e3, Nat.sub_sub]
  · simp only [filled, hhead, htail]
    have ho := m.horder
    omega

/-- `ready` reports `nullptr` exactly when nothing is published. -/
theorem ready_none_iff (m : Model) : ready m = none ↔ filled m = 0 := by
  unfold ready filled
  by_cases h : m.head = m.tail
  · simp [h]
  · have hne : m.head - m.tail ≠ 0 := by
      have ho := m.horder
      omega
    simp [h, hne]

/-- `ready` hands out the slot at the tail. -/
theorem ready_slot (m : Model) (s : Nat) (h : ready m = some s) :
    s = slot m m.tail ∧ filled m ≠ 0 := by
  unfold ready at h
  by_cases he : m.head = m.tail
  · simp [he] at h
  · simp only [he, if_false, Option.some.injEq] at h
    subst h
    refine ⟨rfl, ?_⟩
    simp only [filled]
    have ho := m.horder
    omega

/-- `consume` traps exactly when it is asked for more than is published. -/
theorem consume_none_iff (m : Model) (count : Nat) :
    consume m count = none ↔ count > filled m := by
  unfold consume
  by_cases h : count > filled m <;> simp [h]

/-- The state `consume` returns moves only `tail`. -/
theorem consume_state (m : Model) (count : Nat) (m' : Model)
    (h : consume m count = some m') (hc : count ≤ filled m) :
    m'.cap = m.cap ∧ m'.head = m.head ∧ m'.tail = m.tail + count ∧ m'.staged = m.staged := by
  unfold consume at h
  rw [dif_neg (by omega)] at h
  simp only [Option.some.injEq] at h
  subst h
  exact ⟨rfl, rfl, rfl, rfl⟩

/-- `consume` returns exactly `count` slots to the free side. -/
theorem consume_step (m : Model) (count : Nat) (m' : Model) (h : consume m count = some m')
    (hc : count ≤ filled m) :
    m'.tail = m.tail + count ∧ m'.head = m.head ∧ m'.staged = m.staged ∧
      filled m' = filled m - count ∧ vacant m' = vacant m + count := by
  obtain ⟨hcap, hhead, htail, hstaged⟩ := consume_state m count m' h hc
  simp only [filled] at hc
  refine ⟨htail, hhead, hstaged, ?_, ?_⟩
  · simp only [filled, hhead, htail]
    have ho := m.horder
    omega
  · simp only [vacant, hcap, hhead, htail, hstaged]
    have ho := m.horder
    have hb := m.hbound
    have e1 : m.head - (m.tail + count) = (m.head - m.tail) - count := by omega
    have e3 : ((m.head - m.tail) - count) + m.staged = (m.head - m.tail) + m.staged - count := by
      omega
    have hsmall : count ≤ (m.head - m.tail) + m.staged := by omega
    rw [Nat.sub_sub, e1, e3]
    rw [sub_sub_of_le (a := m.cap) (b := (m.head - m.tail) + m.staged) (c := count) hb hsmall]
    rw [Nat.sub_sub]

/-! ### Staging: two acquires cannot name one slot -/

/-- Masking by a power-of-two extent is injective over any window shorter than the extent: this is
the arithmetic under `index & (cap - 1)`. -/
theorem slot_add_ne {k p d : Nat} (hcap : 1 < 2 ^ k) (hd : 0 < d) (hlt : d < 2 ^ k) :
    (p + d) % 2 ^ k ≠ p % 2 ^ k := by
  intro heq
  have hpos : 0 < 2 ^ k := by omega
  have hp : p % 2 ^ k < 2 ^ k := Nat.mod_lt _ hpos
  have hstep : (p + d) % 2 ^ k = (p % 2 ^ k + d) % 2 ^ k := by
    have h1 : (p + d) % 2 ^ k = (p % 2 ^ k + d % 2 ^ k) % 2 ^ k := Nat.add_mod p d (2 ^ k)
    rw [Nat.mod_eq_of_lt hlt] at h1
    exact h1
  rw [hstep] at heq
  by_cases hge : 2 ^ k ≤ p % 2 ^ k + d
  · have hsub : (p % 2 ^ k + d) % 2 ^ k = (p % 2 ^ k + d - 2 ^ k) % 2 ^ k :=
      Nat.mod_eq_sub_mod hge
    have hsmall : p % 2 ^ k + d - 2 ^ k < 2 ^ k := by omega
    rw [hsub, Nat.mod_eq_of_lt hsmall] at heq
    omega
  · rw [Nat.mod_eq_of_lt (by omega)] at heq
    omega

/-- Staging reserves a slot: the descriptor a second `acquire` from the returned state hands out
is a different one. This is the property `m_staged` exists for -- a burst of acquires cannot be
handed the same descriptor twice, so publishing the burst publishes distinct descriptors. -/
theorem acquire_slots_distinct {k : Nat} (hk : 1 < 2 ^ k) (m : Model) (hcap : m.cap = 2 ^ k)
    (s : Nat) (m' : Model) (h : acquire m = some (s, m')) (s' : Nat) (m'' : Model)
    (h' : acquire m' = some (s', m'')) : s' ≠ s := by
  have hs : s = slot m (m.head + m.staged) := acquire_slot m s m' h
  have hs' : s' = slot m' (m'.head + m'.staged) := acquire_slot m' s' m'' h'
  obtain ⟨hhead, _, hcap', hstaged⟩ := acquire_state m s m' h
  simp only [slot] at hs hs'
  rw [hs, hs', hhead, hstaged, hcap', hcap]
  have hsum : m.head + (m.staged + 1) = (m.head + m.staged) + 1 := by omega
  rw [hsum]
  exact slot_add_ne (k := k) (p := m.head + m.staged) (d := 1) hk (by omega) (by omega)

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

/-- One script line: the model after the operation, and whether the C++ agreed. `none` means the
line is not a `desc_*` line. The generator emits a script -- reset, then acquires, publishes,
readies and consumes with the real ring's answers, and the counters after each burst -- so the
model is threaded through the file in order. -/
private def step (m : Model) (line : String) : Option (Model × Bool) :=
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | ["desc_reset", cap] =>
      match parseNat cap with
      | some c =>
          if h : 0 < c then
            some ({ cap := c, hpos := h, head := 0, tail := 0, staged := 0,
                    horder := Nat.le_refl 0, hbound := by simp }, true)
          else some (m, false)
      | none => some (m, false)
  | ["desc_acquire", answer] =>
      let ok :=
        match answer.toNat?, acquire m with
        | some slot, some (s, _) => slot == s
        | none, none => true
        | _, _ => false
      some (match acquire m with | some (_, m') => m' | none => m, ok)
  | ["desc_publish", count] =>
      match parseNat count with
      | some n => some (match publish m n with | some m' => (m', true) | none => (m, false))
      | none => some (m, false)
  | ["desc_ready", answer] =>
      let ok :=
        match answer.toNat?, ready m with
        | some slot, some s => slot == s
        | none, none => true
        | _, _ => false
      some (m, ok)
  | ["desc_consume", count] =>
      match parseNat count with
      | some n => some (match consume m n with | some m' => (m', true) | none => (m, false))
      | none => some (m, false)
  | ["desc_state", f, v, e, fl] =>
      match parseNat f, parseNat v, parseNat e, parseNat fl with
      | some gotFilled, some gotVacant, some isEmpty, some isFull =>
          some (m, gotFilled == filled m && gotVacant == vacant m && (isEmpty == 1) == (empty m)
                  && (isFull == 1) == (full m))
      | _, _, _, _ => some (m, false)
  | _ => none

/-- Reads the vectors file named in `args`, checks every `desc_*` line, prints `checked <n> lines`,
and returns nonzero on the first mismatch. -/
def main (args : List String) : IO UInt32 := do
  match args with
  | [path] =>
      let contents ← IO.FS.readFile path
      let mut model : Model := { cap := 1, hpos := by omega, head := 0, tail := 0, staged := 0,
                                 horder := Nat.le_refl 0, hbound := by simp }
      let mut checked := 0
      let mut failed := false
      for line in contents.splitOn "\n" do
        match step model line with
        | none => pure ()
        | some (next, ok) =>
            model := next
            checked := checked + 1
            if !ok && !failed then
              IO.eprintln s!"DescriptorRing: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: DescriptorRing.lean <vectors-file>"
      return 2

end DescriptorRing

/-- Root entry point: `lean --run DescriptorRing.lean <vectors>`. -/
def main (args : List String) : IO UInt32 := DescriptorRing.main args
