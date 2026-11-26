import Std.Tactic.BVDecide

/-!
# verification/Endian.lean

A model of `include/dreadstd/endian.hpp`, the claims the header makes about it, and
a differential checker against vectors generated from the real C++ header.

The model is the byte reversal itself, written on `BitVec` with the same shifts
and masks a byte reversal has: `byteswap16`, `byteswap32` and `byteswap64`
reverse the byte order, `byteswap8` is the identity. `toLe`/`fromLe`/`toBe`/
`fromBe` take the host-order flag and the reversal as parameters, so a theorem
about them is about both host orders at once; `cases host` covers the two.
Every headline theorem carries the involution `swap (swap x) = x`, which is the
claim "a byte reversal is its own inverse" that the header's `@note`s rest on.

The checker reads the vectors file named in the first argument, takes the host
order from its `host little` / `host big` line, consumes `byteswap`, `to_le`,
`from_le`, `to_be` and `from_be`, prints `checked <n> lines`, and returns a
nonzero status on the first mismatch. Lines belonging to other modules are
skipped.
-/

namespace Dreadstd.Endian

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` for 8-bit values, where it is
the identity. -/
def byteswap8 (x : BitVec 8) : BitVec 8 := x

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` for 16-bit values. -/
def byteswap16 (x : BitVec 16) : BitVec 16 :=
  ((x &&& 0xFF) <<< 8) ||| (x >>> 8)

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` for 32-bit values. -/
def byteswap32 (x : BitVec 32) : BitVec 32 :=
  ((x &&& 0xFF) <<< 24) ||| (((x >>> 8) &&& 0xFF) <<< 16) |||
    (((x >>> 16) &&& 0xFF) <<< 8) ||| (x >>> 24)

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` for 64-bit values. -/
def byteswap64 (x : BitVec 64) : BitVec 64 :=
  ((x &&& 0xFF) <<< 56) ||| (((x >>> 8) &&& 0xFF) <<< 48) |||
    (((x >>> 16) &&& 0xFF) <<< 40) ||| (((x >>> 24) &&& 0xFF) <<< 32) |||
    (((x >>> 32) &&& 0xFF) <<< 24) ||| (((x >>> 40) &&& 0xFF) <<< 16) |||
    (((x >>> 48) &&& 0xFF) <<< 8) ||| (x >>> 56)

/-- `include/dreadstd/endian.hpp`: `to_le`, with the host order and the byte
reversal explicit. -/
def toLe {α : Type} (hostLittle : Bool) (swap : α → α) (x : α) : α :=
  if hostLittle then x else swap x

/-- `include/dreadstd/endian.hpp`: `from_le`, with the host order and the byte
reversal explicit. -/
def fromLe {α : Type} (hostLittle : Bool) (swap : α → α) (x : α) : α :=
  if hostLittle then x else swap x

/-- `include/dreadstd/endian.hpp`: `to_be`, with the host order and the byte
reversal explicit. -/
def toBe {α : Type} (hostLittle : Bool) (swap : α → α) (x : α) : α :=
  if hostLittle then swap x else x

/-- `include/dreadstd/endian.hpp`: `from_be`, with the host order and the byte
reversal explicit. -/
def fromBe {α : Type} (hostLittle : Bool) (swap : α → α) (x : α) : α :=
  if hostLittle then swap x else x

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` is an involution for 8-bit
values. -/
theorem byteswap8_invol (x : BitVec 8) : byteswap8 (byteswap8 x) = x := rfl

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` is an involution for 16-bit
values. -/
theorem byteswap16_invol (x : BitVec 16) : byteswap16 (byteswap16 x) = x := by
  unfold byteswap16
  bv_decide

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` is an involution for 32-bit
values. -/
theorem byteswap32_invol (x : BitVec 32) : byteswap32 (byteswap32 x) = x := by
  unfold byteswap32
  bv_decide

/-- `include/dreadstd/endian.hpp`: `detail::byteswap` is an involution for 64-bit
values. -/
theorem byteswap64_invol (x : BitVec 64) : byteswap64 (byteswap64 x) = x := by
  unfold byteswap64
  bv_decide

/-- `include/dreadstd/endian.hpp`: `from_le (to_le x) = x`, for either host order,
given that the reversal is an involution. -/
theorem toLe_fromLe {α : Type} (hostLittle : Bool) (swap : α → α)
    (hinv : ∀ x, swap (swap x) = x) (x : α) : fromLe hostLittle swap (toLe hostLittle swap x) = x := by
  unfold toLe fromLe
  cases hostLittle <;> simp [hinv]

/-- `include/dreadstd/endian.hpp`: `from_be (to_be x) = x`, for either host order,
given that the reversal is an involution. -/
theorem toBe_fromBe {α : Type} (hostLittle : Bool) (swap : α → α)
    (hinv : ∀ x, swap (swap x) = x) (x : α) : fromBe hostLittle swap (toBe hostLittle swap x) = x := by
  unfold toBe fromBe
  cases hostLittle <;> simp [hinv]

/-- `include/dreadstd/endian.hpp`: the 16-bit `to_le`/`from_le` round trip, for
both host orders. -/
theorem toLe16_fromLe16 (hostLittle : Bool) (x : BitVec 16) :
    fromLe hostLittle byteswap16 (toLe hostLittle byteswap16 x) = x :=
  toLe_fromLe hostLittle byteswap16 byteswap16_invol x

/-- `include/dreadstd/endian.hpp`: the 32-bit `to_le`/`from_le` round trip, for
both host orders. -/
theorem toLe32_fromLe32 (hostLittle : Bool) (x : BitVec 32) :
    fromLe hostLittle byteswap32 (toLe hostLittle byteswap32 x) = x :=
  toLe_fromLe hostLittle byteswap32 byteswap32_invol x

/-- `include/dreadstd/endian.hpp`: the 64-bit `to_le`/`from_le` round trip, for
both host orders. -/
theorem toLe64_fromLe64 (hostLittle : Bool) (x : BitVec 64) :
    fromLe hostLittle byteswap64 (toLe hostLittle byteswap64 x) = x :=
  toLe_fromLe hostLittle byteswap64 byteswap64_invol x

/-- `include/dreadstd/endian.hpp`: the 16-bit `to_be`/`from_be` round trip, for
both host orders. -/
theorem toBe16_fromBe16 (hostLittle : Bool) (x : BitVec 16) :
    fromBe hostLittle byteswap16 (toBe hostLittle byteswap16 x) = x :=
  toBe_fromBe hostLittle byteswap16 byteswap16_invol x

/-- `include/dreadstd/endian.hpp`: the 32-bit `to_be`/`from_be` round trip, for
both host orders. -/
theorem toBe32_fromBe32 (hostLittle : Bool) (x : BitVec 32) :
    fromBe hostLittle byteswap32 (toBe hostLittle byteswap32 x) = x :=
  toBe_fromBe hostLittle byteswap32 byteswap32_invol x

/-- `include/dreadstd/endian.hpp`: the 64-bit `to_be`/`from_be` round trip, for
both host orders. -/
theorem toBe64_fromBe64 (hostLittle : Bool) (x : BitVec 64) :
    fromBe hostLittle byteswap64 (toBe hostLittle byteswap64 x) = x :=
  toBe_fromBe hostLittle byteswap64 byteswap64_invol x

end Dreadstd.Endian

open Dreadstd.Endian

/-! ## Differential checker -/

private def typeBits (name : String) : Option Nat :=
  match name with
  | "u8" => some 8
  | "u16" => some 16
  | "u32" => some 32
  | "u64" => some 64
  | _ => none

private def tokens (line : String) : List String :=
  (line.splitOn " ").filter (fun s => s != "")

/-- The Nat-side evaluation of `byteswap` for the four widths the header
accepts. -/
private def runSwap (bits x : Nat) : Option Nat :=
  match bits with
  | 8 => some (byteswap8 (BitVec.ofNat 8 x)).toNat
  | 16 => some (byteswap16 (BitVec.ofNat 16 x)).toNat
  | 32 => some (byteswap32 (BitVec.ofNat 32 x)).toNat
  | 64 => some (byteswap64 (BitVec.ofNat 64 x)).toNat
  | _ => none

/-- The Nat-side evaluation of the four conversion directions: a little-endian
target leaves the host value alone on a little-endian host and reverses it on a
big-endian host; a big-endian target does the opposite. -/
private def runConversion (hostLittle targetLittle : Bool) (bits x : Nat) : Option Nat :=
  if hostLittle == targetLittle then some x else runSwap bits x

private def checkLine (hostLittle : Bool) (line : String) : Option Bool :=
  match tokens line with
  | ["byteswap", t, x, e] =>
      match typeBits t, x.toNat?, e.toNat? with
      | some bits, some x, some e => some (runSwap bits x == some e)
      | _, _, _ => some false
  | [op, t, x, e] =>
      match op, typeBits t, x.toNat?, e.toNat? with
      | "to_le", some bits, some x, some e => some (runConversion hostLittle true bits x == some e)
      | "from_le", some bits, some x, some e => some (runConversion hostLittle true bits x == some e)
      | "to_be", some bits, some x, some e => some (runConversion hostLittle false bits x == some e)
      | "from_be", some bits, some x, some e => some (runConversion hostLittle false bits x == some e)
      | _, _, _, _ => none
  | "byteswap" :: _ => some false
  | "to_le" :: _ => some false
  | "from_le" :: _ => some false
  | "to_be" :: _ => some false
  | "from_be" :: _ => some false
  | _ => none

/-- Reads the vectors file named in `args`, checks this module's ops, and
returns a nonzero status when any line mismatches. -/
def main (args : List String) : IO UInt32 := do
  let path ←
    match args with
    | p :: _ => pure p
    | [] =>
        IO.eprintln "usage: lean --run verification/Endian.lean <vectors-file>"
        pure ""
  if path == "" then
    pure (2 : UInt32)
  else do
    let text ← IO.FS.readFile path
    let mut hostLittle : Bool := true
    let mut sawHost : Bool := false
    let mut checked : Nat := 0
    let mut failed : Nat := 0
    for line in text.splitOn "\n" do
      match tokens line with
      | [] => pure ()
      | ["host", "little"] =>
          hostLittle := true
          sawHost := true
      | ["host", "big"] =>
          hostLittle := false
          sawHost := true
      | _ =>
          match checkLine hostLittle line with
          | none => pure ()
          | some true => checked := checked + 1
          | some false =>
              failed := failed + 1
              IO.eprintln s!"FAIL {line}"
    if !sawHost then
      failed := failed + 1
      IO.eprintln "FAIL no host-order line"
    IO.println s!"checked {checked} lines"
    pure (if failed == 0 then (0 : UInt32) else 1)
