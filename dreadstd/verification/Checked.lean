import Std.Tactic.BVDecide

/-!
# verification/Checked.lean

A model of the checked and wrapping arithmetic in `include/dreadstd/nums.hpp`,
the claims the header makes about it, and a differential checker against
vectors generated from the real C++ header.

The model writes a type as `m = 2^w` (its modulus) plus a `signed` flag, and a
value as an `Int` in that type's range. `wrap` is two's-complement
truncation: take the residue modulo `m`, then map the upper half down by `m`.
That is what `__builtin_*_overflow` leaves in its out-parameter and therefore
what `wrapping_*` returns. `inRange` is representability, and `checked_*`
returns the mathematical result exactly when `inRange` holds -- the claim
`checked_eq_some_iff` and its per-operation corollaries.

The checker reads the vectors file named in the first argument, consumes
`checked_add`, `checked_sub`, `checked_mul`, `wrapping_add`, `wrapping_sub` and
`wrapping_mul`, prints `checked <n> lines`, and returns a nonzero status on the
first mismatch. Lines belonging to other modules are skipped.
-/

namespace Dreadstd.Checked

/-- Two's-complement truncation of `x` to the type with modulus `m`, interpreting
the result as signed when `signed` is true. -/
def wrap (m : Int) (signed : Bool) (x : Int) : Int :=
  let r := x % m
  if signed then (if 2 * r ≥ m then r - m else r) else r

/-- Whether `x` is representable in the type with modulus `m`. -/
def inRange (m : Int) (signed : Bool) (x : Int) : Bool :=
  if signed then (-(m / 2) ≤ x && x < m / 2) else (0 ≤ x && x < m)

/-- `include/dreadstd/nums.hpp`: `checked_*`, given the mathematical result. -/
def checked (m : Int) (signed : Bool) (x : Int) : Option Int :=
  if inRange m signed x then some x else none

/-- `include/dreadstd/nums.hpp`: `wrapping_*`, given the mathematical result. -/
def wrapping (m : Int) (signed : Bool) (x : Int) : Int := wrap m signed x

/-- `include/dreadstd/nums.hpp`: `checked_add`. -/
def checkedAdd (m : Int) (signed : Bool) (a b : Int) : Option Int := checked m signed (a + b)

/-- `include/dreadstd/nums.hpp`: `checked_sub`. -/
def checkedSub (m : Int) (signed : Bool) (a b : Int) : Option Int := checked m signed (a - b)

/-- `include/dreadstd/nums.hpp`: `checked_mul`. -/
def checkedMul (m : Int) (signed : Bool) (a b : Int) : Option Int := checked m signed (a * b)

/-- `include/dreadstd/nums.hpp`: `wrapping_add`. -/
def wrappingAdd (m : Int) (signed : Bool) (a b : Int) : Int := wrap m signed (a + b)

/-- `include/dreadstd/nums.hpp`: `wrapping_sub`. -/
def wrappingSub (m : Int) (signed : Bool) (a b : Int) : Int := wrap m signed (a - b)

/-- `include/dreadstd/nums.hpp`: `wrapping_mul`. -/
def wrappingMul (m : Int) (signed : Bool) (a b : Int) : Int := wrap m signed (a * b)

/-- `include/dreadstd/nums.hpp`: `wrapping_*` is the two's-complement residue: the
result is congruent to the mathematical result modulo `2^w`. -/
theorem wrap_mod (x m : Int) (signed : Bool) : wrap m signed x % m = x % m := by
  unfold wrap
  dsimp only
  cases signed
  · simp
  · by_cases h : 2 * (x % m) ≥ m
    · simp [h]
    · simp [h]

/-- `include/dreadstd/nums.hpp`: a wrapped result is representable in its type. -/
theorem wrap_inRange (x m : Int) (hm : 0 < m) (he : m = 2 * (m / 2)) (signed : Bool) :
    inRange m signed (wrap m signed x) = true := by
  have hnon := Int.emod_nonneg x (show m ≠ 0 by omega)
  have hlt := Int.emod_lt_of_pos x hm
  unfold wrap inRange
  dsimp only
  cases signed
  · simp [hnon, hlt]
  · by_cases h : 2 * (x % m) ≥ m
    · simp [h]; omega
    · simp [h, hnon, hlt]; omega

/-- Shifting by the modulus leaves the residue alone; this is what lets a
negative value in range be handled by the non-negative residue lemma. -/
theorem shift_emod (x m : Int) : x % m = (x + m) % m := by
  rw [Int.add_emod, Int.emod_self, Int.add_zero]
  exact (Int.emod_emod x m).symm

/-- `include/dreadstd/nums.hpp`: when the mathematical result is representable,
`wrapping_*` returns it unchanged. -/
theorem wrap_id (x m : Int) (hm : 0 < m) (signed : Bool)
    (h : inRange m signed x = true) : wrap m signed x = x := by
  unfold inRange at h
  unfold wrap
  dsimp only
  cases signed
  · simp at h ⊢
    exact Int.emod_eq_of_lt h.1 h.2
  · simp at h ⊢
    by_cases hx : 0 ≤ x
    · have hlt : x < m := by omega
      rw [Int.emod_eq_of_lt hx hlt]
      have hc : ¬ (2 * x ≥ m) := by omega
      simp [hc]
    · have hx1 : 0 ≤ x + m := by omega
      have hx2 : x + m < m := by omega
      rw [shift_emod x m, Int.emod_eq_of_lt hx1 hx2]
      have hc : 2 * (x + m) ≥ m := by omega
      simp [hc]

/-- `include/dreadstd/nums.hpp`: `checked_*` returns `some r` exactly when `r` is
the mathematical result and it is representable. -/
theorem checked_eq_some_iff (m : Int) (signed : Bool) (x r : Int) :
    checked m signed x = some r ↔ r = x ∧ inRange m signed x = true := by
  unfold checked
  split
  · constructor
    · intro h
      simp only [Option.some.injEq] at h
      exact ⟨h.symm, by assumption⟩
    · intro h
      simp [h.1.symm]
  · rename_i h
    have hf : inRange m signed x = false := by
      cases hin : inRange m signed x <;> simp_all
    simp [hf]

/-- `include/dreadstd/nums.hpp`: `checked_*` returns `none` exactly when the
mathematical result is not representable. -/
theorem checked_eq_none_iff (m : Int) (signed : Bool) (x : Int) :
    checked m signed x = none ↔ inRange m signed x = false := by
  unfold checked
  split <;> simp_all

/-- `include/dreadstd/nums.hpp`: representable results are returned unchanged by
`wrapping_*`, so `checked_*` and `wrapping_*` agree there. -/
theorem wrapping_eq_math (m : Int) (signed : Bool) (x : Int) (hm : 0 < m)
    (h : inRange m signed x = true) : wrapping m signed x = x :=
  wrap_id x m hm signed h

theorem checked_add_iff (m : Int) (signed : Bool) (a b r : Int) :
    checkedAdd m signed a b = some r ↔ r = a + b ∧ inRange m signed (a + b) = true :=
  checked_eq_some_iff m signed (a + b) r

theorem checked_sub_iff (m : Int) (signed : Bool) (a b r : Int) :
    checkedSub m signed a b = some r ↔ r = a - b ∧ inRange m signed (a - b) = true :=
  checked_eq_some_iff m signed (a - b) r

theorem checked_mul_iff (m : Int) (signed : Bool) (a b r : Int) :
    checkedMul m signed a b = some r ↔ r = a * b ∧ inRange m signed (a * b) = true :=
  checked_eq_some_iff m signed (a * b) r

theorem wrapping_add_modular (m : Int) (signed : Bool) (a b : Int) :
    wrappingAdd m signed a b % m = (a + b) % m :=
  wrap_mod (a + b) m signed

theorem wrapping_sub_modular (m : Int) (signed : Bool) (a b : Int) :
    wrappingSub m signed a b % m = (a - b) % m :=
  wrap_mod (a - b) m signed

theorem wrapping_mul_modular (m : Int) (signed : Bool) (a b : Int) :
    wrappingMul m signed a b % m = (a * b) % m :=
  wrap_mod (a * b) m signed

/-- `include/dreadstd/nums.hpp`: `wrapping_mul` of `INT64_MIN` and `-1` is
`INT64_MIN`, the case where the mathematical product leaves the range. -/
theorem wrapping_mul_intMin_negOne :
    wrappingMul ((2 : Int) ^ 64) true (-(2 : Int) ^ 63) (-1) = -((2 : Int) ^ 63) := by
  decide

/-- `include/dreadstd/nums.hpp`: `checked_mul` reports overflow for `INT64_MIN *
-1`, because the mathematical product `2^63` is not representable in `i64`. -/
theorem checked_mul_intMin_negOne :
    checkedMul ((2 : Int) ^ 64) true (-(2 : Int) ^ 63) (-1) = none := by
  decide

/-- `include/dreadstd/nums.hpp`: `checked_sub` reports overflow for `INT64_MIN -
1`. -/
theorem checked_sub_intMin_one :
    checkedSub ((2 : Int) ^ 64) true (-(2 : Int) ^ 63) 1 = none := by
  decide

end Dreadstd.Checked

open Dreadstd.Checked

/-! ## Differential checker -/

private def typeInfo (name : String) : Option (Nat × Bool) :=
  match name with
  | "u8" => some (8, false)
  | "u16" => some (16, false)
  | "u32" => some (32, false)
  | "u64" => some (64, false)
  | "i8" => some (8, true)
  | "i16" => some (16, true)
  | "i32" => some (32, true)
  | "i64" => some (64, true)
  | _ => none

private def tokens (line : String) : List String :=
  (line.splitOn " ").filter (fun s => s != "")

private def mOf (bits : Nat) : Int := (2 : Int) ^ bits

private def checkBinary (f : Int → Bool → Int → Int → Option Int)
    (x y : String) (expected : List String) (bits : Nat) (signed : Bool) : Bool :=
  match x.toInt?, y.toInt?, expected with
  | some x, some y, ["ok", v] =>
      match v.toInt? with
      | some v => f (mOf bits) signed x y == some v
      | none => false
  | some x, some y, ["err"] => f (mOf bits) signed x y == none
  | _, _, _ => false

private def checkWrapping (f : Int → Bool → Int → Int → Int)
    (x y expected : String) (bits : Nat) (signed : Bool) : Bool :=
  match x.toInt?, y.toInt?, expected.toInt? with
  | some x, some y, some e => f (mOf bits) signed x y == e
  | _, _, _ => false

private def checkLine (line : String) : Option Bool :=
  let parts := tokens line
  match parts with
  | op :: t :: rest =>
      match typeInfo t with
      | none => none
      | some (bits, signed) =>
          match op, rest with
          | "checked_add", a :: b :: tail => some (checkBinary checkedAdd a b tail bits signed)
          | "checked_sub", a :: b :: tail => some (checkBinary checkedSub a b tail bits signed)
          | "checked_mul", a :: b :: tail => some (checkBinary checkedMul a b tail bits signed)
          | "wrapping_add", [x, y, e] => some (checkWrapping wrappingAdd x y e bits signed)
          | "wrapping_sub", [x, y, e] => some (checkWrapping wrappingSub x y e bits signed)
          | "wrapping_mul", [x, y, e] => some (checkWrapping wrappingMul x y e bits signed)
          | _, _ => none
  | _ => none

/-- Reads the vectors file named in `args`, checks this module's ops, and
returns a nonzero status when any line mismatches. -/
def main (args : List String) : IO UInt32 := do
  let path ←
    match args with
    | p :: _ => pure p
    | [] =>
        IO.eprintln "usage: lean --run verification/Checked.lean <vectors-file>"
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
