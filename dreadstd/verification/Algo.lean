/-
  Algo.lean -- a model of the three operations of `include/dreadstd/algo.hpp`: `sort`,
  `lower_bound` and `find`.

  `sort`'s contract is *relational*, not functional: the header is not stable, so two correct
  sorts of the same range may differ, and what it promises is that the result is a sorted
  rearrangement of the input. `SortedPerm` is that promise as a predicate, and the claims are
  that it is satisfiable (`exists_sorted_perm`, by an insertion sort the model builds) and that
  it pins the output up to rearrangement (`sorted_perm_agrees`) -- so the model says exactly what
  `sort` promises and no more.

  `lower_bound` is functional -- the answer is the first index whose element is not less than the
  value, or the length -- so the model is the header's loop written over a list, and the theorem
  is the header's `@return` line: every earlier element is less than the value, the answer is at
  most the length, and when the answer is inside the range its element is not less.

  `find` is functional too, and `Result<usize, SearchError>` is modelled as `Option Nat`: the
  index of the first match, or `none` for `NotFound`. The theorem is the header's "it finds the
  first element equal to the value": a returned index holds the value and no earlier element
  does, and `none` means no element matches.

  `main` is the differential checker over the `algo_*` lines written by
  `verification/structural_vectors.cpp`.
-/
import Std

namespace Algo

/-- A range ordered ascending: the precondition `lower_bound` states and the postcondition
`sort` promises. -/
abbrev Sorted (l : List Nat) : Prop := l.Pairwise (· ≤ ·)

/-- `sort`'s whole contract: `out` is a rearrangement of `xs` and is ordered. Deliberately not
"equals the model's sort": equal elements may come out either way, so no function of `xs` is the
answer. -/
abbrev SortedPerm (xs out : List Nat) : Prop := out.Perm xs ∧ Sorted out

/-! ### `sort` as a predicate -/

/-- Inserting `x` into an ordered list keeps it ordered and rearranges nothing else. -/
def insertSorted (x : Nat) : List Nat → List Nat
  | [] => [x]
  | y :: ys => if x ≤ y then x :: y :: ys else y :: insertSorted x ys

theorem insertSorted_perm (x : Nat) (l : List Nat) :
    (insertSorted x l).Perm (x :: l) := by
  induction l with
  | nil => exact List.Perm.refl _
  | cons y ys ih =>
      by_cases hxy : x ≤ y
      · simp only [insertSorted, hxy, ite_true]
        exact List.Perm.refl _
      · have him : insertSorted x (y :: ys) = y :: insertSorted x ys := by
          simp only [insertSorted, hxy, ite_false]
        rw [him]
        exact (List.Perm.cons y ih).trans (List.Perm.swap x y ys)

/-- `y` is below everything an insertion into a list of values above `y` produces. -/
theorem le_of_mem_insertSorted {x y : Nat} {l : List Nat} (hyx : y ≤ x)
    (h : ∀ b ∈ l, y ≤ b) : ∀ b ∈ insertSorted x l, y ≤ b := by
  induction l with
  | nil =>
      intro b hb
      have hnil : insertSorted x [] = [x] := by simp only [insertSorted]
      rw [hnil] at hb
      rcases List.mem_cons.mp hb with hbx | hb
      · rw [hbx]; exact hyx
      · simp at hb
  | cons z zs ih =>
      by_cases hxz : x ≤ z
      · have him : insertSorted x (z :: zs) = x :: z :: zs := by
          simp only [insertSorted, hxz, ite_true]
        intro b hb
        rw [him] at hb
        rcases List.mem_cons.mp hb with hbx | hb
        · rw [hbx]; exact hyx
        · rcases List.mem_cons.mp hb with hbz | hb
          · rw [hbz]; exact Nat.le_trans hyx hxz
          · exact h b (List.mem_cons_of_mem _ hb)
      · have him : insertSorted x (z :: zs) = z :: insertSorted x zs := by
          simp only [insertSorted, hxz, ite_false]
        intro b hb
        rw [him] at hb
        rcases List.mem_cons.mp hb with hbz | hb
        · rw [hbz]; exact h z List.mem_cons_self
        · exact ih (fun b' hb' => h b' (List.mem_cons_of_mem _ hb')) b hb

theorem insertSorted_sorted (x : Nat) {l : List Nat} (h : Sorted l) :
    Sorted (insertSorted x l) := by
  induction l with
  | nil =>
      show ([x] : List Nat).Pairwise (· ≤ ·)
      exact List.pairwise_cons.mpr ⟨by simp, List.Pairwise.nil⟩
  | cons y ys ih =>
      have hh : (y :: ys).Pairwise (· ≤ ·) := h
      rw [List.pairwise_cons] at hh
      obtain ⟨hhead, htail⟩ := hh
      by_cases hxy : x ≤ y
      · have him : insertSorted x (y :: ys) = x :: y :: ys := by
          simp only [insertSorted, hxy, ite_true]
        rw [him]
        show (x :: y :: ys).Pairwise (· ≤ ·)
        rw [List.pairwise_cons]
        refine ⟨?_, ?_⟩
        · intro b hb
          rcases List.mem_cons.mp hb with rfl | hb
          · exact hxy
          · exact Nat.le_trans hxy (hhead b hb)
        · rw [List.pairwise_cons]
          exact ⟨hhead, htail⟩
      · have him : insertSorted x (y :: ys) = y :: insertSorted x ys := by
          simp only [insertSorted, hxy, ite_false]
        rw [him]
        have hyx : y ≤ x := by omega
        show (y :: insertSorted x ys).Pairwise (· ≤ ·)
        rw [List.pairwise_cons]
        exact ⟨le_of_mem_insertSorted hyx hhead, ih htail⟩

/-- `sort`'s contract is satisfiable: every range has a sorted rearrangement. This is what turns
`SortedPerm` into a postcondition rather than a wish. -/
theorem exists_sorted_perm (l : List Nat) : ∃ out, SortedPerm l out := by
  induction l with
  | nil => exact ⟨[], List.Perm.refl _, List.Pairwise.nil⟩
  | cons x xs ih =>
      obtain ⟨out, hperm, hsorted⟩ := ih
      exact ⟨insertSorted x out,
             (insertSorted_perm x out).trans (List.Perm.cons x hperm),
             insertSorted_sorted x hsorted⟩

/-- `SortedPerm` pins the output up to rearrangement, which is why the differential checker can
ask only "sorted and same multiset" and still be checking the whole contract. -/
theorem sorted_perm_agrees {xs a b : List Nat} (ha : SortedPerm xs a) (hb : SortedPerm xs b) :
    a.Perm b :=
  ha.1.trans hb.1.symm

/-- `sort` cannot change the extent: the header moves elements in place. -/
theorem sorted_perm_length {xs out : List Nat} (h : SortedPerm xs out) : out.length = xs.length :=
  h.1.length_eq

/-! ### `lower_bound` -/

/-- The header's `lower_bound` loop over a list: skip while the element is less than the value,
then report the position reached. -/
def lowerBound : List Nat → Nat → Nat
  | [], _ => 0
  | x :: xs, v => if x < v then lowerBound xs v + 1 else 0

/-- `lower_bound` never reports a position past the end. -/
theorem lowerBound_le (l : List Nat) (v : Nat) : lowerBound l v ≤ l.length := by
  induction l with
  | nil => simp [lowerBound]
  | cons x xs ih =>
      have hstep : lowerBound (x :: xs) v = if x < v then lowerBound xs v + 1 else 0 := by
        simp only [lowerBound]
      rw [hstep]
      split
      · simp; omega
      · simp

/-- The header's `@return` for `lower_bound`, on an ordered range: every element before the
answer is less than the value, and the element at the answer -- when the answer is inside the
range -- is not. -/
theorem lowerBound_spec {xs : List Nat} {v : Nat} (hs : Sorted xs) :
    (∀ i, i < lowerBound xs v → ∀ x, xs[i]? = some x → x < v) ∧
    (∀ x, xs[lowerBound xs v]? = some x → ¬ x < v) := by
  induction xs with
  | nil =>
      refine ⟨by simp [lowerBound], ?_⟩
      intro x hx
      simp [lowerBound] at hx
  | cons y ys ih =>
      have hh : (y :: ys).Pairwise (· ≤ ·) := hs
      rw [List.pairwise_cons] at hh
      obtain ⟨hhead, htail⟩ := hh
      by_cases hy : y < v
      · have hstep : lowerBound (y :: ys) v = lowerBound ys v + 1 := by
          simp only [lowerBound, hy, ite_true]
        have := ih htail
        obtain ⟨ih1, ih2⟩ := this
        refine ⟨?_, ?_⟩
        · intro i hi x hx
          rw [hstep] at hi
          cases i with
          | zero =>
              have hyx : y = x := by simpa using hx
              omega
          | succ j =>
              exact ih1 j (by omega) x (by simpa using hx)
        · intro x hx
          rw [hstep] at hx
          exact ih2 x (by simpa using hx)
      · have hstep : lowerBound (y :: ys) v = 0 := by
          simp only [lowerBound, hy, ite_false]
        refine ⟨?_, ?_⟩
        · intro i hi x hx
          rw [hstep] at hi
          omega
        · intro x hx
          rw [hstep] at hx
          have hyx : y = x := by simpa using hx
          omega

/-! ### `find` -/

/-- The header's `find` loop over a list: the first index whose element equals the value, or
`none` for `SearchError::NotFound`. -/
def find (v : Nat) : List Nat → Option Nat
  | [] => none
  | x :: xs => if x = v then some 0 else (find v xs).map (· + 1)

/-- No element of the range equals the value. -/
def NoMatch (v : Nat) (l : List Nat) : Prop := ∀ x ∈ l, x ≠ v

/-- The header's `find` contract: a returned index holds the value and no earlier element does;
`none` means nothing matches. -/
theorem find_spec (v : Nat) (l : List Nat) :
    (∀ i, find v l = some i →
        (∀ j, j < i → ∀ x, l[j]? = some x → x ≠ v) ∧
        (∀ x, l[i]? = some x → x = v)) ∧
    (find v l = none → NoMatch v l) := by
  induction l with
  | nil =>
      refine ⟨?_, ?_⟩
      · intro i hi
        simp [find] at hi
      · intro _ x hx
        simp at hx
  | cons y ys ih =>
      obtain ⟨ihSome, ihNone⟩ := ih
      by_cases hy : y = v
      · have hfind : find v (y :: ys) = some 0 := by
          simp only [find, hy, ite_true]
        refine ⟨?_, ?_⟩
        · intro i hi
          rw [hfind] at hi
          have hi0 : i = 0 := by simpa using hi.symm
          subst hi0
          refine ⟨by omega, ?_⟩
          intro x hx
          have hyx : y = x := by simpa using hx
          omega
        · intro hnone
          rw [hfind] at hnone
          exact absurd hnone (by simp)
      · have hfind : find v (y :: ys) = (find v ys).map (· + 1) := by
          simp only [find, hy, ite_false]
        refine ⟨?_, ?_⟩
        · intro i hi
          rw [hfind] at hi
          cases hys : find v ys with
          | none =>
              rw [hys] at hi
              simp at hi
          | some j =>
              rw [hys] at hi
              simp only [Option.map_some, Option.some.injEq] at hi
              subst hi
              obtain ⟨hno, hyes⟩ := ihSome j hys
              refine ⟨?_, ?_⟩
              · intro k hk x hx
                cases k with
                | zero =>
                    intro hxv
                    have hyx : y = x := by simpa using hx
                    omega
                | succ k =>
                    exact hno k (by omega) x (by simpa using hx)
              · intro x hx
                exact hyes x (by simpa using hx)
        · intro hnone x hx
          rcases List.mem_cons.mp hx with rfl | hx
          · exact hy
          · have hys : find v ys = none := by
              cases hf : find v ys with
              | none => rfl
              | some j =>
                  rw [hfind, hf] at hnone
                  simp at hnone
            exact ihNone hys x hx

/-! ### Differential checker -/

private def parseNat (s : String) : Option Nat := s.toNat?

private def parseNats : List String → Option (List Nat)
  | [] => some []
  | s :: rest => do
      let n ← parseNat s
      let ns ← parseNats rest
      return n :: ns

/-- Checks one `algo_*` line against the models. `none` means "not an algo line". -/
private def checkLine (line : String) : Option Bool :=
  let parts := (line.splitOn " ").filter (· ≠ "")
  match parts with
  | "algo_lower_bound" :: len :: value :: rest =>
      match parseNat len, parseNat value with
      | some n, some v =>
          -- the generator emits the (ordered) range, then the index the header returned
          match parseNats (rest.take n), rest.drop n with
          | some elems, [answer] =>
              if elems.length = n then some (answer.toNat? == some (lowerBound elems v))
              else some false
          | _, _ => some false
      | _, _ => some false
  | "algo_find" :: len :: value :: rest =>
      match parseNat len, parseNat value with
      | some n, some v =>
          -- the last token is the C++'s answer: an index, or `none` for `SearchError::NotFound`
          match parseNats (rest.take n), rest.drop n with
          | some elems, [answer] =>
              if elems.length = n then
                match find v elems with
                | some i => some (answer.toNat? == some i)
                | none => some (answer == "none")
              else some false
          | _, _ => some false
      | _, _ => some false
  | "algo_sort" :: len :: rest =>
      match parseNat len, parseNats rest with
      | some n, some nums =>
          match nums.drop n with
          | [] => some false
          | outLen :: out =>
              let elems := nums.take n
              if out.length = outLen && elems.length = n then
                some (decide (SortedPerm elems out))
              else some false
      | _, _ => some false
  | _ => none

/-- Reads the vectors file named in `args`, checks every `algo_*` line, prints
`checked <n> lines`, and returns nonzero on the first mismatch. -/
def main (args : List String) : IO UInt32 := do
  match args with
  | [path] =>
      let contents ← IO.FS.readFile path
      let mut checked := 0
      let mut failed := false
      for line in contents.splitOn "\n" do
        match checkLine line with
        | none => pure ()
        | some ok =>
            checked := checked + 1
            if !ok && !failed then
              IO.eprintln s!"Algo: mismatch on line: {line}"
              failed := true
      IO.println s!"checked {checked} lines"
      return if failed then 1 else 0
  | _ =>
      IO.eprintln "usage: Algo.lean <vectors-file>"
      return 2

end Algo

/-- Root entry point: `lean --run Algo.lean <vectors>`. -/
def main (args : List String) : IO UInt32 := Algo.main args
