/-
  Field.lean -- a model of `dreadstd::Field<Offset, Width>` from `include/dreadstd/reg.hpp`.

  The model carries the same guards the header carries. `mask` reproduces the
  `if constexpr (Width == bits)` branch so that no `1 << Width` is formed when
  `Width` is the whole word; `encode` returns `none` exactly where the header
  reaches `contract_violation()`. The precondition `Offset + Width <= bits`
  mirrors the `static_assert` in every operation, and `Width >= 1` mirrors the
  class-scope one. The closed form `2 ^ (off + width) - 2 ^ off` is *proved*
  equal to the guarded definition (`mask_eq`), so the branch is shown total
  rather than assumed.

  `main` is the differential checker: it reads the `structural.vectors` file
  produced by `verification/structural_vectors.cpp`, which calls the real
  `Field<Offset, Width>::mask/extract/encode` and records the answers. The
  model here recomputes each line and compares.
-/
import Std.Tactic.BVDecide

namespace Field

/-- The header's `Field<Offset, Width>::mask<Word>()`, as a `Nat`.

`bits` is `sizeof(Word) * 8`. The `if` is the header's `if constexpr
(Width == bits)`: the word is all ones, and the shifting branch is not formed. -/
def mask (bits off width : Nat) : Nat :=
  if width = bits then 2 ^ bits - 1 else (2 ^ width - 1) <<< off

/-- The header's private `max_value<Word>()`: the field's mask, right-aligned. -/
def maxValue (bits off width : Nat) : Nat := mask bits off width >>> off

/-- The header's `Field::extract`: the field's bits, right-aligned. -/
def extract (bits off width word : Nat) : Nat :=
  (word &&& mask bits off width) >>> off

/-- The body of the header's `Field::encode`: `value` shifted into place and
masked to the field. The caller-facing `encode` adds the range guard. -/
def encodeD (bits off width value : Nat) : Nat :=
  (value <<< off) &&& mask bits off width

/-- The header's `Field::encode`, including its trap.

`none` is `contract_violation()`: the header traps when `value >
max_value<Word>()`, because a wider value has no representation in the field. -/
def encode (bits off width value : Nat) : Option Nat :=
  if value > maxValue bits off width then none else some (encodeD bits off width value)

/-- The header's complement of a field mask inside a word: `~mask` on an
unsigned word of `bits` bits. -/
def wordNot (bits m : Nat) : Nat := (2 ^ bits - 1) ^^^ m

/-- The header's `Register::modify` word rewrite: clear the field, then OR in
the encoded value. -/
def modify (bits off width word value : Nat) : Nat :=
  (word &&& wordNot bits (mask bits off width)) ||| encodeD bits off width value

/-! ### The mask is the guarded closed form -/

/-- The header's `Field::mask<Word>()` equals `(2 ^ width - 1) <<< offset`
whenever the field fits the word. This is what makes the `Width == bits`
branch equal to the shifting branch at full width, where the C++ guard avoids
forming `1 << Width`. -/
theorem mask_eq (h : off + width ≤ bits) (_hw : 1 ≤ width) :
    mask bits off width = (2 ^ width - 1) <<< off := by
  unfold mask
  split
  · rename_i hb
    have hoff : off = 0 := by omega
    subst hoff
    rw [hb]
    simp
  · rfl

/-- Bit `i` of the field's mask: exactly the bits the field occupies. -/
theorem mask_testBit (h : off + width ≤ bits) (hw : 1 ≤ width) (i : Nat) :
    (mask bits off width).testBit i = decide (off ≤ i ∧ i < off + width) := by
  rw [mask_eq h hw, Nat.shiftLeft_eq, Nat.mul_comm (2 ^ width - 1),
    Nat.testBit_two_pow_mul, Nat.testBit_two_pow_sub_one]
  by_cases h1 : off ≤ i
  · by_cases h2 : i - off < width
    · simp [h1, h2]
      omega
    · simp [h1, h2]
      omega
  · simp [h1]

/-- Every mask is inside the word: the header never produces bits above
`bits`. -/
theorem mask_le_full (h : off + width ≤ bits) (hw : 1 ≤ width) :
    mask bits off width ≤ 2 ^ bits - 1 := by
  have hand : mask bits off width &&& (2 ^ bits - 1) = mask bits off width := by
    apply Nat.eq_of_testBit_eq
    intro i
    rw [Nat.testBit_and, Nat.testBit_two_pow_sub_one, mask_testBit h hw]
    by_cases hi : i < bits
    · by_cases hr : off ≤ i ∧ i < off + width <;> simp [hi, hr]
    · have : ¬(off ≤ i ∧ i < off + width) := by omega
      simp [hi, this]
  calc
    mask bits off width = mask bits off width &&& (2 ^ bits - 1) := hand.symm
    _ ≤ 2 ^ bits - 1 := Nat.and_le_right

/-- The header's private `max_value<Word>()` is `2 ^ width - 1`, the largest
value the field can hold. -/
theorem maxValue_eq (h : off + width ≤ bits) (hw : 1 ≤ width) :
    maxValue bits off width = 2 ^ width - 1 := by
  unfold maxValue
  rw [mask_eq h hw, Nat.shiftLeft_eq, Nat.shiftRight_eq_div_pow,
    Nat.mul_comm (2 ^ width - 1), Nat.mul_div_right _ (Nat.two_pow_pos off)]

/-! ### Shifting a mask and a value together -/

/-- `(x &&& (m <<< off)) >>> off = (x >>> off) &&& m`: stripping a shifted
field and shifting back down commute. -/
theorem and_shift (x m off : Nat) :
    (x &&& (m <<< off)) >>> off = (x >>> off) &&& m := by
  apply Nat.eq_of_testBit_eq
  intro i
  rw [Nat.testBit_shiftRight, Nat.testBit_and, Nat.testBit_and,
    Nat.testBit_shiftRight, Nat.testBit_shiftLeft]
  by_cases h : off ≤ i
  · have hoff : off + (i - off) = i := by omega
    simp
  · have hlt : i - off = 0 := by omega
    simp

/-- `((x >>> off) &&& m) <<< off = x &&& (m <<< off)`: placing a shifted-down
field back into position. -/
theorem and_shift_left (x m off : Nat) :
    ((x >>> off) &&& m) <<< off = x &&& (m <<< off) := by
  apply Nat.eq_of_testBit_eq
  intro i
  rw [Nat.testBit_shiftLeft, Nat.testBit_and, Nat.testBit_and,
    Nat.testBit_shiftRight, Nat.testBit_shiftLeft]
  by_cases h : off ≤ i
  · have hoff : off + (i - off) = i := by omega
    simp [h, hoff]
  · have hlt : i - off = 0 := by omega
    simp [h, hlt]

/-- Two values shifted into the same field mask together: `(a <<< off) &&&
(b <<< off) = (a &&& b) <<< off`. -/
theorem and_shift_both (a b off : Nat) :
    (a <<< off) &&& (b <<< off) = (a &&& b) <<< off := by
  apply Nat.eq_of_testBit_eq
  intro i
  rw [Nat.testBit_and, Nat.testBit_shiftLeft, Nat.testBit_shiftLeft,
    Nat.testBit_shiftLeft, Nat.testBit_and]
  by_cases h : off ≤ i
  · have hoff : off + (i - off) = i := by omega
    simp [h]
  · have hlt : i - off = 0 := by omega
    simp [h, hlt]

/-- `(x <<< off) >>> off = x`: a shift out and back is the identity. -/
theorem shift_shift (x off : Nat) : (x <<< off) >>> off = x := by
  rw [Nat.shiftLeft_eq, Nat.shiftRight_eq_div_pow, Nat.mul_comm,
    Nat.mul_div_right _ (Nat.two_pow_pos off)]

/-- A value below the field width survives the low mask. -/
theorem and_low_mask (v width : Nat) (hv : v < 2 ^ width) :
    v &&& (2 ^ width - 1) = v := by
  rw [Nat.and_two_pow_sub_one_eq_mod, Nat.mod_eq_of_lt hv]

/-! ### The claims -/

/-- `Field::extract` after `Field::encode` is the identity on values the field
can hold: `extract (encode v) = v` for `v < 2 ^ Width`. -/
theorem extract_encode (h : off + width ≤ bits) (hw : 1 ≤ width)
    (v : Nat) (hv : v < 2 ^ width) :
    extract bits off width (encodeD bits off width v) = v := by
  unfold extract encodeD
  rw [mask_eq h hw, Nat.and_assoc, Nat.and_self]
  change ((v <<< off) &&& ((2 ^ width - 1) <<< off)) >>> off = v
  rw [and_shift_both, and_low_mask v width hv, shift_shift]

/-- `Field::encode` after `Field::extract` clears everything outside the
field: `encode (extract word) = word &&& mask`. -/
theorem encode_extract (h : off + width ≤ bits) (hw : 1 ≤ width) (word : Nat) :
    encodeD bits off width (extract bits off width word)
      = word &&& mask bits off width := by
  unfold extract encodeD
  rw [mask_eq h hw, and_shift, and_shift_left, Nat.and_assoc, Nat.and_self]

/-- `Field::encode` traps exactly when the value is wider than the field:
`encode v = none` iff `v > max_value`. -/
theorem encode_traps_iff (bits off width v : Nat) :
    encode bits off width v = none ↔ v > maxValue bits off width := by
  unfold encode
  split <;> simp_all

/-- The value `encode` accepts is the one it places in the field. -/
theorem encode_is_some_iff (bits off width v : Nat) :
    (∃ w, encode bits off width v = some w) ↔ v ≤ maxValue bits off width := by
  unfold encode
  split <;> simp_all

/-- `Width == bits` is total: the guard branch is the all-ones mask, so a
full-width field needs no shift and cannot form `1 << Width`. -/
theorem mask_full_width (bits : Nat) (hb : 1 ≤ bits) :
    mask bits 0 bits = 2 ^ bits - 1 := by
  rw [mask_eq (by omega) hb]
  simp

/-- A full-width field extracts the whole word, modulo the word's width. -/
theorem extract_full_width (bits word : Nat) (hb : 1 ≤ bits) :
    extract bits 0 bits word = word % 2 ^ bits := by
  unfold extract
  rw [mask_full_width bits hb, Nat.and_two_pow_sub_one_eq_mod]
  simp

/-- A full-width field places every in-range value unchanged. -/
theorem encode_full_width (bits v : Nat) (hb : 1 ≤ bits) (hv : v < 2 ^ bits) :
    encodeD bits 0 bits v = v := by
  unfold encodeD
  rw [mask_full_width bits hb]
  simpa using and_low_mask v bits hv

/-- Two fields that do not overlap have disjoint masks. -/
theorem disjoint_masks (h1 : off1 + width1 ≤ bits) (hw1 : 1 ≤ width1)
    (h2 : off2 + width2 ≤ bits) (hw2 : 1 ≤ width2)
    (hdisj : off1 + width1 ≤ off2 ∨ off2 + width2 ≤ off1) :
    mask bits off1 width1 &&& mask bits off2 width2 = 0 := by
  apply Nat.eq_of_testBit_eq
  intro i
  rw [Nat.testBit_and, Nat.zero_testBit, mask_testBit h1 hw1, mask_testBit h2 hw2]
  rcases hdisj with h | h
  · by_cases ha : off1 ≤ i ∧ i < off1 + width1
    · have hb : ¬(off2 ≤ i ∧ i < off2 + width2) := by omega
      simp [ha, hb]
    · simp [ha]
  · by_cases ha : off2 ≤ i ∧ i < off2 + width2
    · have hb : ¬(off1 ≤ i ∧ i < off1 + width1) := by omega
      simp [ha, hb]
    · simp [ha]

/-- Writing one field leaves another, disjoint field's bits unchanged:
`extract2 (modify word v) = extract2 word`. -/
theorem modify_other_field (h1 : off1 + width1 ≤ bits) (hw1 : 1 ≤ width1)
    (h2 : off2 + width2 ≤ bits) (hw2 : 1 ≤ width2)
    (hdisj : off1 + width1 ≤ off2 ∨ off2 + width2 ≤ off1)
    (word v : Nat) :
    extract bits off2 width2 (modify bits off1 width1 word v)
      = extract bits off2 width2 word := by
  have hmask_disj := disjoint_masks h1 hw1 h2 hw2 hdisj
  have hlow : word &&& wordNot bits (mask bits off1 width1) &&& mask bits off2 width2
      = word &&& mask bits off2 width2 := by
    apply Nat.eq_of_testBit_eq
    intro i
    unfold wordNot
    rw [Nat.testBit_and, Nat.testBit_and, Nat.testBit_and, Nat.testBit_xor,
      Nat.testBit_two_pow_sub_one, mask_testBit h1 hw1, mask_testBit h2 hw2]
    -- When bit i is outside field 2 both sides are false; when it is inside,
    -- field 1 does not cover it, so the complement leaves it set.
    by_cases h2i : off2 ≤ i ∧ i < off2 + width2
    · have hnot1 : ¬(off1 ≤ i ∧ i < off1 + width1) := by
        rcases hdisj with h | h <;> omega
      have hlt : i < bits := by omega
      simp [h2i, hnot1, hlt]
    · have hm2 : (decide (off2 ≤ i ∧ i < off2 + width2) : Bool) = false := by
        simp [h2i]
      simp [h2i]
  have hzero : encodeD bits off1 width1 v &&& mask bits off2 width2 = 0 := by
    apply Nat.eq_of_testBit_eq
    intro i
    unfold encodeD
    rw [Nat.testBit_and, Nat.testBit_and, Nat.zero_testBit,
      mask_testBit h1 hw1, mask_testBit h2 hw2]
    by_cases h1i : off1 ≤ i ∧ i < off1 + width1
    · have hnot2 : ¬(off2 ≤ i ∧ i < off2 + width2) := by
        rcases hdisj with h | h <;> omega
      simp [h1i, hnot2]
    · simp [h1i]
  unfold extract modify
  rw [Nat.and_or_distrib_right, hlow, hzero]
  simp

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
  | "field_mask" :: rest =>
      match parseNats rest with
      | some [bits, off, width, expected] =>
          return some (mask bits off width == expected)
      | _ => return some false
  | "field_extract" :: rest =>
      match parseNats rest with
      | some [bits, off, width, word, expected] =>
          return some (extract bits off width word == expected)
      | _ => return some false
  | "field_encode" :: rest =>
      match rest with
      | ["trap_expected"] => return some false
      | _ =>
          match parseNats rest with
          | some [bits, off, width, value, expected] =>
              return some (encode bits off width value == some expected)
          | _ =>
              match parts with
              | ["field_encode", bits, off, width, value, "trap"] =>
                  match parseNats [bits, off, width, value] with
                  | some [b, o, w, v] => return some (encode b o w v == none)
                  | _ => return some false
              | _ => return some false
  | _ => return none

/-- Reads the vectors file named in `args`, checks every `field_*` line,
prints `checked <n> lines`, and returns nonzero on the first mismatch. -/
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
              IO.eprintln s!"Field: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: Field.lean <vectors-file>"
      return 2

end Field

/-- Root entry point: . -/
def main (args : List String) : IO UInt32 := Field.main args
