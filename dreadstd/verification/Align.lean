import Std.Tactic.BVDecide

/-!
# verification/Align.lean

A model of `include/dreadstd/align.hpp`, the claims the header makes about it, and a
differential checker that replays vectors generated from the real C++ header.

The model is the arithmetic content of the bit tricks. `align_up<A>` computes
`(value + (A - 1)) & ~(A - 1)`; for `A = 2^k` that is `value + (A - 1)` with its
low `k` bits cleared, which is `n - n % A` for `n = value + (A - 1)`, and the
model says exactly that in `Nat`. The power-of-two requirement is part of the
model: every headline theorem carries `IsPow2 a`, and `isPowerOfTwo` mirrors
`detail::is_pow2` for the checker.

The checker reads the vectors file named in the first argument, consumes the
`align_up`, `align_down`, `checked_align_up`, `is_aligned` and
`is_power_of_two` lines, prints `checked <n> lines`, and returns a nonzero
status on the first mismatch. Lines belonging to other modules are skipped.
-/

namespace Dreadstd.Align

/-- `include/dreadstd/align.hpp`: `detail::is_pow2`, transcribed. -/
def isPowerOfTwo (a : Nat) : Bool := a != 0 && (a &&& (a - 1)) == 0

/-- The guard `align_up<A>` states as `static_assert(detail::is_pow2(A))`. -/
def IsPow2 (a : Nat) : Prop := ∃ k, 0 < k ∧ a = 2 ^ k

/-- `include/dreadstd/align.hpp`: `align_up<A>`, with `A` and `value` as `Nat`.

The `Nat` subtraction cannot underflow: `n % a ≤ n`. -/
def alignUp (a x : Nat) : Nat := (x + (a - 1)) - (x + (a - 1)) % a

/-- `include/dreadstd/align.hpp`: `align_down<A>`. -/
def alignDown (a x : Nat) : Nat := x - x % a

/-- `include/dreadstd/align.hpp`: `checked_align_up<A>`.

The guard is the header's: the unchecked form requires
`value <= max(T) - (A - 1)`, and the checked form reports `Overflow` beyond it.
`2 ^ w` is `max(T) + 1`. -/
def checkedAlignUp (w a x : Nat) : Option Nat :=
  if x + (a - 1) < 2 ^ w then some (alignUp a x) else none

theorem IsPow2.pos {a : Nat} (h : IsPow2 a) : 0 < a := by
  rcases h with ⟨k, _hk, rfl⟩
  exact Nat.pow_pos (by omega)

/-- `n - n % a = a * (n / a)`, the bridge between the model and the
division-based reference. -/
theorem sub_mod_eq_mul_div (n a : Nat) : n - n % a = a * (n / a) := by
  calc n - n % a = (a * (n / a) + n % a) - n % a := by rw [Nat.div_add_mod n a]
    _ = a * (n / a) := Nat.add_sub_cancel ..

theorem mod_zero_eq_mul_div (y a : Nat) (h : y % a = 0) : y = a * (y / a) := by
  have hd := Nat.div_add_mod y a
  rw [h, Nat.add_zero] at hd
  exact hd.symm

/-- `include/dreadstd/align.hpp`: `align_up<A>(x)` is a multiple of `A`. -/
theorem alignUp_multiple (a x : Nat) (_ha : IsPow2 a) : alignUp a x % a = 0 := by
  rw [alignUp, sub_mod_eq_mul_div]
  exact Nat.mul_mod_right ..

/-- `include/dreadstd/align.hpp`: `align_up<A>(x) >= x`. -/
theorem alignUp_ge (a x : Nat) (ha : IsPow2 a) : x ≤ alignUp a x := by
  have ha0 : 0 < a := ha.pos
  rw [alignUp, sub_mod_eq_mul_div]
  rw [← sub_mod_eq_mul_div]
  have hmod : (x + (a - 1)) % a ≤ a - 1 := by
    have := Nat.mod_lt (x + (a - 1)) ha0
    omega
  omega

/-- `include/dreadstd/align.hpp`: `align_up<A>(x) < x + A`, the upper half of
"least multiple not less than `x`". -/
theorem alignUp_lt (a x : Nat) (ha : IsPow2 a) : alignUp a x < x + a := by
  have ha0 : 0 < a := ha.pos
  rw [alignUp, sub_mod_eq_mul_div]
  have hle : a * ((x + (a - 1)) / a) ≤ x + (a - 1) := Nat.mul_div_le (x + (a - 1)) a
  have hda : a - 1 + 1 = a := Nat.sub_add_cancel ha0
  have hstep : x + (a - 1) < x + a := by omega
  exact Nat.lt_of_le_of_lt hle hstep

/-- Division-based upper bound used by `alignUp_least`. -/
theorem div_le_of_le_mul (a x k : Nat) (ha : 0 < a) (hx : x ≤ k * a) :
    (x + (a - 1)) / a ≤ k := by
  have h1 : x + (a - 1) ≤ k * a + (a - 1) := by omega
  have h2 : (x + (a - 1)) / a ≤ (k * a + (a - 1)) / a := Nat.div_le_div_right h1
  have h3 : (k * a + (a - 1)) / a = k := by
    rw [Nat.mul_comm k a, Nat.mul_add_div ha]
    exact Nat.add_eq_left.mpr (Nat.div_eq_of_lt (by omega))
  omega

/-- `include/dreadstd/align.hpp`: `align_up<A>(x)` is the least multiple of `A`
that is not less than `x`. -/
theorem alignUp_least (a x y : Nat) (ha : IsPow2 a) (hxy : x ≤ y) (hy : y % a = 0) :
    alignUp a x ≤ y := by
  have ha0 : 0 < a := ha.pos
  have hyeq : y = a * (y / a) := mod_zero_eq_mul_div y a hy
  rw [alignUp, sub_mod_eq_mul_div, hyeq]
  exact Nat.mul_le_mul_left a (div_le_of_le_mul a x (y / a) ha0 (by rw [hyeq, Nat.mul_comm] at hxy; exact hxy))

/-- `include/dreadstd/align.hpp`: `align_up<A>(x)` agrees with the division-based
reference `((x + A - 1) / A) * A`. -/
theorem alignUp_eq_div (a x : Nat) (_ha : IsPow2 a) :
    alignUp a x = (x + (a - 1)) / a * a := by
  rw [alignUp, sub_mod_eq_mul_div, Nat.mul_comm]

/-- `include/dreadstd/align.hpp`: `align_down<A>(x) <= x`. -/
theorem alignDown_le (a x : Nat) (_ha : IsPow2 a) : alignDown a x ≤ x :=
  Nat.sub_le _ _

/-- `include/dreadstd/align.hpp`: `align_down<A>(x)` is a multiple of `A`. -/
theorem alignDown_multiple (a x : Nat) (_ha : IsPow2 a) : alignDown a x % a = 0 := by
  rw [alignDown, sub_mod_eq_mul_div]
  exact Nat.mul_mod_right ..

/-- `include/dreadstd/align.hpp`: `align_down<A>(x)` is the greatest multiple of
`A` that is not greater than `x`. -/
theorem alignDown_greatest (a x y : Nat) (ha : IsPow2 a) (hyx : y ≤ x) (hy : y % a = 0) :
    y ≤ alignDown a x := by
  have ha0 : 0 < a := ha.pos
  have hyeq : y = a * (y / a) := mod_zero_eq_mul_div y a hy
  rw [alignDown, sub_mod_eq_mul_div, hyeq]
  exact Nat.mul_le_mul_left a ((Nat.le_div_iff_mul_le ha0).mpr (by
    rw [hyeq] at hyx
    rw [Nat.mul_comm]
    exact hyx))

/-- `include/dreadstd/align.hpp`: `align_down<A>(x)` agrees with the
division-based reference `(x / A) * A`. -/
theorem alignDown_eq_div (a x : Nat) (_ha : IsPow2 a) : alignDown a x = x / a * a := by
  rw [alignDown, sub_mod_eq_mul_div, Nat.mul_comm]

/-- `include/dreadstd/align.hpp`: `checked_align_up<A>` returns the rounded value
exactly when it fits in `T` (`2^w` is the width's `max + 1`). -/
theorem checkedAlignUp_spec (w a x : Nat) (_ha : IsPow2 a) :
    checkedAlignUp w a x = some (alignUp a x) ↔ x + (a - 1) < 2 ^ w := by
  unfold checkedAlignUp
  constructor
  · intro h
    split at h
    · assumption
    · simp at h
  · intro h
    simp [h]

/-- `include/dreadstd/align.hpp`: `checked_align_up<A>` reports `Overflow` exactly
when the rounded value does not fit in `T`. -/
theorem checkedAlignUp_none (w a x : Nat) (_ha : IsPow2 a) :
    checkedAlignUp w a x = none ↔ 2 ^ w ≤ x + (a - 1) := by
  unfold checkedAlignUp
  by_cases h : x + (a - 1) < 2 ^ w
  · simp [h]
  · simp [h]; omega

/-! ## Differential checker -/

private def typeWidth (name : String) : Option Nat :=
  match name with
  | "u8" | "i8" => some 8
  | "u16" | "i16" => some 16
  | "u32" | "i32" => some 32
  | "u64" | "i64" => some 64
  | _ => none

private def parseBool? (s : String) : Option Bool :=
  if s == "true" then some true else if s == "false" then some false else none

private def tokens (line : String) : List String :=
  (line.splitOn " ").filter (fun s => s != "")

private def checkLine (line : String) : Option Bool :=
  match tokens line with
  | ["align_up", t, a, x, e] =>
      match typeWidth t, a.toNat?, x.toNat?, e.toNat? with
      | some _, some a, some x, some e => some (alignUp a x == e)
      | _, _, _, _ => some false
  | ["align_down", t, a, x, e] =>
      match typeWidth t, a.toNat?, x.toNat?, e.toNat? with
      | some _, some a, some x, some e => some (alignDown a x == e)
      | _, _, _, _ => some false
  | ["checked_align_up", t, a, x, "ok", v] =>
      match typeWidth t, a.toNat?, x.toNat?, v.toNat? with
      | some w, some a, some x, some v => some (checkedAlignUp w a x == some v)
      | _, _, _, _ => some false
  | ["checked_align_up", t, a, x, "err"] =>
      match typeWidth t, a.toNat?, x.toNat? with
      | some w, some a, some x => some (checkedAlignUp w a x == none)
      | _, _, _ => some false
  | ["is_aligned", t, a, x, b] =>
      match typeWidth t, a.toNat?, x.toNat?, parseBool? b with
      | some _, some a, some x, some b => some ((x % a == 0) == b)
      | _, _, _, _ => some false
  | ["is_power_of_two", t, v, b] =>
      match typeWidth t, v.toNat?, parseBool? b with
      | some _, some v, some b => some (isPowerOfTwo v == b)
      | _, _, _ => some false
  | "align_up" :: _ => some false
  | "align_down" :: _ => some false
  | "checked_align_up" :: _ => some false
  | "is_aligned" :: _ => some false
  | "is_power_of_two" :: _ => some false
  | _ => none

end Dreadstd.Align

open Dreadstd.Align

/-- Reads the vectors file named in `args`, checks this module's ops, and
returns a nonzero status when any line mismatches. -/
def main (args : List String) : IO UInt32 := do
  let path ←
    match args with
    | p :: _ => pure p
    | [] =>
        IO.eprintln "usage: lean --run verification/Align.lean <vectors-file>"
        pure ""
  if path == "" then
    pure (2 : UInt32)
  else do
    let text ← IO.FS.readFile path
    let mut checked : Nat := 0
    let mut failed : Nat := 0
    for line in text.splitOn "\n" do
      match tokens line with
      | [] => pure ()
      | _ =>
          match checkLine line with
          | none => pure ()
          | some true => checked := checked + 1
          | some false =>
              failed := failed + 1
              IO.eprintln s!"FAIL {line}"
    IO.println s!"checked {checked} lines"
    pure (if failed == 0 then (0 : UInt32) else 1)
