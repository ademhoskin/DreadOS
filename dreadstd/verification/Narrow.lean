import Std.Tactic.BVDecide

/-!
# verification/Narrow.lean

A model of `include/dreadstd/narrow.hpp`, the claims the header makes about it, and
a differential checker against vectors generated from the real C++ header.

`narrowBranches` transcribes the three branch shapes of `narrow<To>`: unsigned
destination from signed source, unsigned from unsigned, signed from unsigned,
signed from signed, with the same 64-bit comparisons the header uses. The
theorem `narrow_eq_range` proves those branches are exactly "is the value
representable in `To`", and `narrow_some_iff`/`narrow_none_iff` read that as
"success iff representable". `castTo` is `narrow_cast`'s `static_cast`: the
two's-complement residue, whose range and congruence are `cast_unsigned`,
`cast_signed` and `cast_mod` -- the modular projection the header's `@return`
describes.

The checker reads the vectors file named in the first argument, consumes
`narrow` and `narrow_cast`, prints `checked <n> lines`, and returns a nonzero
status on the first mismatch. Lines belonging to other modules are skipped.
-/

namespace Dreadstd.Narrow

/-- Two's-complement truncation of `x` to the type with modulus `m`, interpreting
the result as signed when `signed` is true. -/
def wrap (m : Int) (signed : Bool) (x : Int) : Int :=
  let r := x % m
  if signed then (if 2 * r ≥ m then r - m else r) else r

/-- Whether `x` is representable in the type with modulus `m`. -/
def inRange (m : Int) (signed : Bool) (x : Int) : Bool :=
  if signed then (-(m / 2) ≤ x && x < m / 2) else (0 ≤ x && x < m)

/-- `include/dreadstd/narrow.hpp`: the branch structure of `narrow<To>`.

The four combinations of source and destination signedness are the header's
`if constexpr` tree, including its 64-bit widening comparisons: an unsigned
destination rejects a negative signed source before the range test, and a
signed destination compares against the signed bounds only when the source is
signed. -/
def narrowBranches (toSigned : Bool) (toM : Int) (fromSigned : Bool) (v : Int) : Option Int :=
  if toSigned then
    if fromSigned then
      (if v < -(toM / 2) || toM / 2 ≤ v then none else some v)
    else
      (if toM / 2 ≤ v then none else some v)
  else
    (if fromSigned && v < 0 then none else
     if toM ≤ v then none else some v)

/-- `include/dreadstd/narrow.hpp`: `narrow_cast<To>`, the `static_cast`: the
two's-complement projection onto `To`'s modulus. -/
def castTo (m : Int) (signed : Bool) (v : Int) : Int := wrap m signed v

/-- `include/dreadstd/narrow.hpp`: `narrow<To>` succeeds exactly when `v` is
representable in `To`, given that `v` is already a value of the source type. -/
theorem narrow_eq_range (toSigned fromSigned : Bool) (toM fromM v : Int)
    (hm : 0 < toM) (he : toM = 2 * (toM / 2))
    (hfrom : inRange fromM fromSigned v = true) :
    narrowBranches toSigned toM fromSigned v
      = if inRange toM toSigned v then some v else none := by
  unfold narrowBranches
  unfold inRange at hfrom
  cases toSigned <;> cases fromSigned <;>
    simp only [Bool.and_eq_true, Bool.false_eq_true, false_and, true_and, ite_true, ite_false] at hfrom ⊢ <;>
    (repeat' split) <;>
      simp only [inRange, reduceIte, Bool.false_eq_true, Bool.true_eq_false, decide_eq_true_eq,
        decide_eq_false_iff_not, Bool.and_eq_true, Bool.or_eq_true, Bool.true_and,
        Bool.false_and, Bool.not_eq_true] at * <;>
      try omega

/-- `include/dreadstd/narrow.hpp`: `narrow<To>` returns `some v` exactly when `v` is
representable in `To`. -/
theorem narrow_some_iff (toSigned fromSigned : Bool) (toM fromM v : Int)
    (hm : 0 < toM) (he : toM = 2 * (toM / 2))
    (hfrom : inRange fromM fromSigned v = true) :
    narrowBranches toSigned toM fromSigned v = some v ↔ inRange toM toSigned v = true := by
  rw [narrow_eq_range toSigned fromSigned toM fromM v hm he hfrom]
  by_cases h : inRange toM toSigned v = true
  · simp [h]
  · have hf : inRange toM toSigned v = false := by
      cases hb : inRange toM toSigned v with
      | true => exact (h hb).elim
      | false => rfl
    simp [hf]

/-- `include/dreadstd/narrow.hpp`: `narrow<To>` fails exactly when `v` is not
representable in `To`. -/
theorem narrow_none_iff (toSigned fromSigned : Bool) (toM fromM v : Int)
    (hm : 0 < toM) (he : toM = 2 * (toM / 2))
    (hfrom : inRange fromM fromSigned v = true) :
    narrowBranches toSigned toM fromSigned v = none ↔ inRange toM toSigned v = false := by
  rw [narrow_eq_range toSigned fromSigned toM fromM v hm he hfrom]
  by_cases h : inRange toM toSigned v = true
  · simp [h]
  · have hf : inRange toM toSigned v = false := by
      cases hb : inRange toM toSigned v with
      | true => exact (h hb).elim
      | false => rfl
    simp [hf]

/-- `include/dreadstd/narrow.hpp`: `narrow_cast<To>` is the modular projection: the
result is congruent to `v` modulo `To`'s width. -/
theorem cast_mod (m : Int) (signed : Bool) (v : Int) : castTo m signed v % m = v % m := by
  unfold castTo wrap
  dsimp only
  cases signed
  · simp
  · by_cases h : 2 * (v % m) ≥ m
    · simp [h]
    · simp [h]

/-- `include/dreadstd/narrow.hpp`: an unsigned `narrow_cast` lands in
`[0, 2^w)`. -/
theorem cast_unsigned (m : Int) (v : Int) (hm : 0 < m) :
    0 ≤ castTo m false v ∧ castTo m false v < m := by
  have hnon := Int.emod_nonneg v (show m ≠ 0 by omega)
  have hlt := Int.emod_lt_of_pos v hm
  unfold castTo wrap
  dsimp only
  exact ⟨by simp [hnon], by simp [hlt]⟩

/-- `include/dreadstd/narrow.hpp`: a signed `narrow_cast` lands in
`[-2^(w-1), 2^(w-1))`. -/
theorem cast_signed (m : Int) (v : Int) (hm : 0 < m) (he : m = 2 * (m / 2)) :
    -(m / 2) ≤ castTo m true v ∧ castTo m true v < m / 2 := by
  have hnon := Int.emod_nonneg v (show m ≠ 0 by omega)
  have hlt := Int.emod_lt_of_pos v hm
  unfold castTo wrap
  dsimp only
  by_cases h : 2 * (v % m) ≥ m
  · simp [h]; omega
  · simp [h]; omega

/-- `include/dreadstd/narrow.hpp`: `narrow<i8>(u16 200)` reports `OutOfRange`,
because 200 is not representable in `i8`. -/
theorem narrow_i8_u16_200 : narrowBranches true ((2 : Int) ^ 8) false 200 = none := by
  decide

/-- `include/dreadstd/narrow.hpp`: `narrow_cast<i8>(u16 200)` is `-56`, the
two's-complement projection of 200 modulo 256. -/
theorem narrow_cast_i8_u16_200 : castTo ((2 : Int) ^ 8) true 200 = -56 := by
  decide

end Dreadstd.Narrow

open Dreadstd.Narrow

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

private def checkLine (line : String) : Option Bool :=
  match tokens line with
  | ["narrow", dst, src, v, "ok", e] =>
      match typeInfo dst, typeInfo src, v.toInt?, e.toInt? with
      | some (toBits, toSigned), some (_, fromSigned), some v, some e =>
          some (narrowBranches toSigned (mOf toBits) fromSigned v == some e)
      | _, _, _, _ => some false
  | ["narrow", dst, src, v, "err"] =>
      match typeInfo dst, typeInfo src, v.toInt? with
      | some (toBits, toSigned), some (_, fromSigned), some v =>
          some (narrowBranches toSigned (mOf toBits) fromSigned v == none)
      | _, _, _ => some false
  | ["narrow_cast", dst, src, v, e] =>
      match typeInfo dst, typeInfo src, v.toInt?, e.toInt? with
      | some (toBits, toSigned), some _, some v, some e =>
          some (castTo (mOf toBits) toSigned v == e)
      | _, _, _, _ => some false
  | "narrow" :: _ => some false
  | "narrow_cast" :: _ => some false
  | _ => none

/-- Reads the vectors file named in `args`, checks this module's ops, and
returns a nonzero status when any line mismatches. -/
def main (args : List String) : IO UInt32 := do
  let path ←
    match args with
    | p :: _ => pure p
    | [] =>
        IO.eprintln "usage: lean --run verification/Narrow.lean <vectors-file>"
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
