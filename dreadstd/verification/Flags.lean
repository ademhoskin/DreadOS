/-
  Flags.lean -- a model of `dreadstd::Flags<E>` from `include/dreadstd/flags.hpp`.

  The header stores a set of enumerators as one unsigned word. Here the word is
  a `Nat` (`bits`) bounded by `2 ^ w`, and the enumerators are the bit positions
  `Fin w`. `toFun` reads the word as an indicator function -- the finite set of
  enumerators -- and `ofFun` writes a set back as a word. `toFun (ofFun f) = f`
  and `ofFun` injective are the isomorphism: one word per set of enumerators,
  and the set recovered exactly.

  The bit operations are the header's: `contains` is `(bits & flag) == flag`
  (all-of), `with` is `|`, `without` is `& ~flag` within the word, and the free
  operators `|`/`&` are union/intersection. The documented assumption the header
  cannot check -- every enumerator is a distinct single bit -- is the choice of
  `Fin w` as the enumerator set; a mis-numbered enumerator is outside the model,
  as it is outside the header.

  `main` is the differential checker over the vectors file written by
  `verification/structural_vectors.cpp`.
-/
import Std.Tactic.BVDecide

namespace Flags

variable {w : Nat}

/-- The word read as a finite set of enumerator bits: bit `i` set means
enumerator `i` is present. -/
def toFun (n : Nat) : Fin w → Bool := fun i => n.testBit i.val

/-- A finite set of enumerators written back as a word: the low bit `i` is
`f i`. -/
def ofFun (f : Fin w → Bool) : Nat :=
  (BitVec.ofBoolListLE (List.ofFn f)).toNat

/-- Every written word is inside the enumeration's width. -/
theorem ofFun_lt (f : Fin w → Bool) : ofFun f < 2 ^ w := by
  unfold ofFun
  have h := BitVec.isLt (BitVec.ofBoolListLE (List.ofFn f))
  simpa [List.length_ofFn] using h

/-- Reading back one bit of a written word returns the set's answer. -/
theorem ofFun_testBit (f : Fin w → Bool) (i : Fin w) :
    (ofFun f).testBit i.val = f i := by
  unfold ofFun
  change (BitVec.ofBoolListLE (List.ofFn f)).getLsbD i.val = f i
  rw [BitVec.getLsbD_ofBoolListLE]
  simp [List.getD, i.isLt]

/-- Reading a written set gives the set back: `toFun (ofFun f) = f`. -/
theorem toFun_ofFun (f : Fin w → Bool) : toFun (ofFun f) = f := by
  funext i
  exact ofFun_testBit f i

/-- Reading a word and writing it back is the identity below `2 ^ w`: every
bounded word is the word of its own finite set of bits. With `toFun_ofFun` and
`ofFun_injective` this is the bitmask/finite-set isomorphism in both
directions. -/
theorem ofFun_toFun (n : Nat) (hn : n < 2 ^ w) :
    ofFun (toFun (w := w) n) = n := by
  apply Nat.eq_of_testBit_eq
  intro i
  by_cases hi : i < w
  · have hbit := ofFun_testBit (toFun (w := w) n) ⟨i, hi⟩
    simpa [toFun] using hbit
  · have hle : 2 ^ w ≤ 2 ^ i := Nat.pow_le_pow_right (by decide) (by omega)
    have hz1 : (ofFun (toFun (w := w) n)).testBit i = false := by
      apply Nat.testBit_lt_two_pow
      have hb := ofFun_lt (toFun (w := w) n)
      omega
    have hz2 : n.testBit i = false := by
      apply Nat.testBit_lt_two_pow
      omega
    rw [hz1, hz2]

/-- Distinct sets of enumerators give distinct words: `ofFun` is injective.
Together with `toFun_ofFun`, this is the bitmask/finite-set isomorphism. -/
theorem ofFun_injective : Function.Injective (ofFun (w := w)) := by
  intro f g h
  have := congrArg (toFun (w := w)) h
  simpa [toFun_ofFun] using this

/-- The header's `Flags::contains`: every bit of `flag` is set in `bits`. -/
def contains (bits flag : Nat) : Bool := bits &&& flag == flag

/-- The header's `Flags::with`: add a flag's bits. -/
def withFlag (bits flag : Nat) : Nat := bits ||| flag

/-- The header's `Flags::without`: clear a flag's bits within the word. -/
def withoutFlag (w bits flag : Nat) : Nat := bits &&& (2 ^ w - 1 ^^^ flag)

/-- The free `operator|`: union. -/
def union (a b : Nat) : Nat := a ||| b

/-- The free `operator&`: intersection. -/
def inter (a b : Nat) : Nat := a &&& b

/-- The finite-set reading of "every bit of `t` is set in `s`". -/
def subset (s t : Fin w → Bool) : Prop := ∀ i, t i = true → s i = true

/-- Pointwise union of two sets of enumerators. -/
def setUnion (s t : Fin w → Bool) : Fin w → Bool := fun i => s i || t i

/-- Pointwise intersection of two sets of enumerators. -/
def setInter (s t : Fin w → Bool) : Fin w → Bool := fun i => s i && t i

/-- Pointwise erase: `t`'s members removed from `s`. -/
def setErase (s t : Fin w → Bool) : Fin w → Bool := fun i => s i && !t i

/-- A word is its own subset: `x & y = y` iff every bit of `y` is set in
`x`. -/
theorem nat_and_eq_iff (x y : Nat) :
    x &&& y = y ↔ ∀ i, y.testBit i = true → x.testBit i = true := by
  constructor
  · intro h i hi
    have hx : (x &&& y).testBit i = true := by rw [h, hi]
    simpa [Nat.testBit_and, hi] using hx
  · intro h
    apply Nat.eq_of_testBit_eq
    intro i
    rw [Nat.testBit_and]
    cases hb : y.testBit i
    · simp
    · simp [h i hb]

/-- `Flags::contains` is the subset relation on the finite set of
enumerators. -/
theorem contains_iff_subset (s t : Fin w → Bool) :
    contains (ofFun s) (ofFun t) = true ↔ subset s t := by
  unfold contains subset
  rw [beq_iff_eq, nat_and_eq_iff]
  constructor
  · intro h i hi
    have hi' : (ofFun t).testBit i.val = true := by
      rw [ofFun_testBit]
      exact hi
    have hs := h i.val hi'
    rwa [ofFun_testBit] at hs
  · intro h i hi
    by_cases hiw : i < w
    · have ht : t ⟨i, hiw⟩ = true := by
        have hb := ofFun_testBit t ⟨i, hiw⟩
        rw [hb] at hi
        exact hi
      have hs := h ⟨i, hiw⟩ ht
      have hb := ofFun_testBit s ⟨i, hiw⟩
      rwa [hb]
    · have hz : (ofFun t).testBit i = false := by
        apply Nat.testBit_lt_two_pow
        have hle : 2 ^ w ≤ 2 ^ i := Nat.pow_le_pow_right (by decide) (by omega)
        have hb := ofFun_lt t
        omega
      rw [hz] at hi
      simp at hi

/-- `Flags::with` is insertion into the set of enumerators. -/
theorem with_is_insert (s t : Fin w → Bool) :
    toFun (withFlag (ofFun s) (ofFun t)) = setUnion s t := by
  funext i
  unfold toFun withFlag setUnion
  rw [Nat.testBit_or, ofFun_testBit, ofFun_testBit]

/-- `Flags::without` is erasure from the set of enumerators. -/
theorem without_is_erase (s t : Fin w → Bool) :
    toFun (withoutFlag w (ofFun s) (ofFun t)) = setErase s t := by
  funext i
  unfold toFun withoutFlag setErase
  rw [Nat.testBit_and, Nat.testBit_xor, Nat.testBit_two_pow_sub_one,
    ofFun_testBit, ofFun_testBit]
  simp [i.isLt]

/-- The free `operator|` is union. -/
theorem or_is_union (a b : Nat) :
    toFun (w := w) (union a b) = setUnion (toFun (w := w) a) (toFun (w := w) b) := by
  funext i
  unfold toFun union setUnion
  rw [Nat.testBit_or]

/-- The free `operator&` is intersection. -/
theorem and_is_intersection (a b : Nat) :
    toFun (w := w) (inter a b) = setInter (toFun (w := w) a) (toFun (w := w) b) := by
  funext i
  unfold toFun inter setInter
  rw [Nat.testBit_and]

/-- `Flags::contains` of a combination is all-of: it asks for every bit of
both operands. -/
theorem contains_combination_all_of (b a c : Nat) :
    contains b (union a c) = true ↔ contains b a = true ∧ contains b c = true := by
  unfold contains union
  rw [beq_iff_eq, beq_iff_eq, beq_iff_eq, nat_and_eq_iff, nat_and_eq_iff,
    nat_and_eq_iff]
  constructor
  · intro h
    constructor
    · intro i hi
      exact h i (by rw [Nat.testBit_or]; simp [hi])
    · intro i hi
      exact h i (by rw [Nat.testBit_or]; simp [hi])
  · intro ⟨ha, hc⟩ i hi
    rw [Nat.testBit_or] at hi
    cases hb : a.testBit i <;> cases hd : c.testBit i <;> simp_all

/-- A set contains itself. -/
theorem contains_self (b : Nat) : contains b b = true := by
  unfold contains
  rw [beq_iff_eq, Nat.and_self]

/-- Adding a flag makes it contained. -/
theorem with_contains (b f : Nat) : contains (withFlag b f) f = true := by
  unfold contains withFlag
  rw [beq_iff_eq, nat_and_eq_iff]
  intro i hi
  rw [Nat.testBit_or]
  simp [hi]

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

private def parseNats : List String → Option (List Nat)
  | [] => some []
  | s :: rest => do
      let n ← parseNat s
      let ns ← parseNats rest
      return n :: ns

private def parseBool (s : String) : Option Bool :=
  match s with
  | "true" => some true
  | "false" => some false
  | _ => none

private def checkLine (line : String) : IO (Option Bool) := do
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | ["flags_contains", bits, flag, expected] =>
      match parseNats [bits, flag], parseBool expected with
      | some [b, f], some e => return some (contains b f == e)
      | _, _ => return some false
  | ["flags_with", bits, flag, expected] =>
      match parseNats [bits, flag, expected] with
      | some [b, f, e] => return some (withFlag b f == e)
      | _ => return some false
  | ["flags_without", width, bits, flag, expected] =>
      match parseNats [width, bits, flag, expected] with
      | some [w, b, f, e] => return some (withoutFlag w b f == e)
      | _ => return some false
  | ["flags_or", a, b, expected] =>
      match parseNats [a, b, expected] with
      | some [x, y, e] => return some (union x y == e)
      | _ => return some false
  | ["flags_and", a, b, expected] =>
      match parseNats [a, b, expected] with
      | some [x, y, e] => return some (inter x y == e)
      | _ => return some false
  | _ => return none

/-- Reads the vectors file named in `args`, checks every `flags_*` line,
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
              IO.eprintln s!"Flags: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: Flags.lean <vectors-file>"
      return 2

end Flags

/-- Root entry point: . -/
def main (args : List String) : IO UInt32 := Flags.main args
