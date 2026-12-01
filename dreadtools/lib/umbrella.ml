(* Umbrella: the deterministic generator for the tidy umbrella translation
   units. One command, two emitters, one committed body.

   clang-tidy only checks the code a translation unit actually instantiates, so
   header-only dreadstd templates (Array, Span, containers, Tamed and friends)
   went unchecked whenever no TU happened to instantiate them. The umbrella TU
   includes every public dreadstd header and instantiates the main templates
   with representative types, and each build preset compiles its own copy: the
   host preset lints it with the host flags, the kernel preset with the kernel
   flag set, so the same header code is checked twice.

   Determinism contract: for a fixed table the rendered bytes never change. No
   timestamps, no absolute paths, no environment input, LF line endings and
   exactly one trailing newline. The committed files are the artifact and
   [--check] is the gate, in the same spirit as bootgen. *)

(* The committed body. The banner is prepended per emitter; this text is a
   clang-format fixed point at ColumnLimit 80 (verified by the fmt gate, which
   does not exclude these files, unlike the bootgen gen/ directory). *)
let body =
  {|#include <dreadstd/chrono/time.hpp>
#include <dreadstd/core/algo.hpp>
#include <dreadstd/core/align.hpp>
#include <dreadstd/core/array.hpp>
#include <dreadstd/core/batch.hpp>
#include <dreadstd/core/bit.hpp>
#include <dreadstd/core/bitmap.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/defer.hpp>
#include <dreadstd/core/detail/limits.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/endian.hpp>
#include <dreadstd/core/flags.hpp>
#include <dreadstd/core/handle.hpp>
#include <dreadstd/core/hash.hpp>
#include <dreadstd/core/layout.hpp>
#include <dreadstd/core/math.hpp>
#include <dreadstd/core/narrow.hpp>
#include <dreadstd/core/nonnull.hpp>
#include <dreadstd/core/nonzero.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/panic.hpp>
#include <dreadstd/core/platform.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/stat_vector.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/io/mmio.hpp>
#include <dreadstd/io/reg.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/arena.hpp>
#include <dreadstd/mm/cache.hpp>
#include <dreadstd/mm/large_pages.hpp>
#include <dreadstd/mm/mem.hpp>
#include <dreadstd/mm/mempool.hpp>
#include <dreadstd/mm/pages.hpp>
#include <dreadstd/mm/pool.hpp>
#include <dreadstd/net/credits.hpp>
#include <dreadstd/net/descriptor.hpp>
#include <dreadstd/net/endpoint.hpp>
#include <dreadstd/net/mbuf.hpp>
#include <dreadstd/net/wire.hpp>
#include <dreadstd/sync/atomic.hpp>
#include <dreadstd/sync/irq.hpp>
#include <dreadstd/sync/locked.hpp>
#include <dreadstd/sync/once.hpp>
#include <dreadstd/sync/seqlock.hpp>
#include <dreadstd/sync/spinlock.hpp>
#include <dreadstd/txt/format.hpp>

// No public dreadstd header is arch-dependent: every hook that touches the
// machine (interrupt state, MMIO) is parameterized by an
// architecture trait the caller supplies, so one umbrella TU compiles under
// both the host flags and the kernel flag set. The fakes below satisfy those
// traits without touching hardware.

namespace
{
namespace dreadstd
{
namespace core = ::dreadstd::core;
namespace io = ::dreadstd::io;
namespace mm = ::dreadstd::mm;
namespace net = ::dreadstd::net;
namespace sync = ::dreadstd::sync;
namespace txt = ::dreadstd::txt;

namespace dreadstd_umbrella
{
struct FakeIrqArch
{
    static auto disable() noexcept -> core::u64
    {
        return core::u64{0};
    }

    static auto restore([[maybe_unused]] core::u64 state) noexcept -> core::Unit
    {
        return core::Unit{};
    }
};

struct FakeMempoolItem
{
    core::u64 payload{0};
};

struct FakeBacking
{
    static inline FakeMempoolItem storage{};

    static auto try_acquire() noexcept -> FakeMempoolItem*
    {
        return &storage;
    }

    static auto release([[maybe_unused]] FakeMempoolItem* item) noexcept
        -> core::Unit
    {
        return core::Unit{};
    }
};

struct FakeDescriptor
{
    core::u32 word{0};
};

enum class DemoFlag : core::u8
{
    Read = 1U,
    Write = 2U,
};

auto noop() noexcept -> core::Unit
{
    return core::Unit{};
}

[[maybe_unused]] auto instantiate() -> void
{
    using core::Array;
    using core::Result;
    using core::Span;
    using core::StrView;
    using core::u32;
    using core::u64;
    using core::u8;
    using core::Unit;
    using core::usize;

    Array<u8, 64> bytes{};
    Span<u8> const byte_span{bytes.data(), bytes.size()};

    Array<int, 8> array{};
    Span<int> const span{array.data(), array.size()};
    core::sort(span);
    core::Bitmap<64> bitmap{};
    bitmap.set(usize{3});
    [[maybe_unused]] auto const bits{core::popcount(u64{1})};
    core::RingBuffer ring{byte_span};
    core::Batch<8> const batch{ring};
    core::Result<u32, u8> const result{Result<u32, u8>::ok(u32{1})};
    if (result.has_value())
    {
        u32 const value{result.value()};
        array[0] = static_cast<int>(value);
    }
    StrView text{"dreadstd", usize{8}};
    core::StatVector<u64, 4> const stat_vector{};
    core::NonNull<int> const nonnull{array.data()};
    core::NonZero<u32> const nonzero{u32{1}};
    sync::Atomic<u64> const atomic{u64{0}};
    [[maybe_unused]] u64 loaded{atomic.load(sync::Order::Acquire)};
    sync::Spinlock const spinlock{};
    sync::Locked<int> const locked{0};
    sync::Seqlock const seqlock{};
    sync::IrqGuard<FakeIrqArch> const irq_guard{};
    io::Mmio<u32> const mmio{nullptr};
    io::Register<u32> const reg{mmio};
    io::Field<0, 8> const field{};
    mm::PhysAddr const phys{mm::PhysAddr::from_u64(u64{0})};
    mm::VirtAddr const virt{mm::VirtAddr::from_u64(u64{0})};
    mm::ByteOffset const offset{mm::ByteOffset::from_u64(u64{0})};
    mm::Arena const arena{core::Span<u8>{}};
    Span<u8> const dst{};
    Span<u8 const> const src{};
    [[maybe_unused]] auto copied{mm::copy(dst, src)};
    mm::Pool<int, 4> const pool{};
    FakeBacking backing{};
    mm::Mempool<FakeMempoolItem, FakeBacking> const mempool{backing};
    net::Credits<8> const credits{};
    Array<FakeDescriptor, 4> descriptors{};
    net::DescriptorRing<FakeDescriptor> const descriptor_ring{
        Span<FakeDescriptor>{descriptors.data(), descriptors.size()}};
    net::WireWriter const writer{byte_span};
    net::WireReader const reader{byte_span};
    txt::NullSink sink{};
    txt::format_to(sink, text, usize{1});
    sync::Once once{};
    once.call_once(noop);
    [[maybe_unused]] bool const same{phys.to_u64() == virt.to_u64()};
    static_cast<void>(offset);
    static_cast<void>(field);
    static_cast<void>(nonzero);
    static_cast<void>(nonnull);
    static_cast<void>(stat_vector);
    static_cast<void>(seqlock);
    static_cast<void>(spinlock);
    static_cast<void>(locked);
    static_cast<void>(arena);
    static_cast<void>(credits);
    static_cast<void>(pool);
    static_cast<void>(reg);
    static_cast<void>(writer);
    static_cast<void>(reader);
    static_cast<void>(same);
    static_cast<void>(once);
}
} // namespace dreadstd_umbrella
} // namespace dreadstd
} // namespace
|}

(* clang-format (ColumnLimit 80) reflows the long one-line form, so the
   committed banner is the formatter's own two-line rendering of it. The
   emitter must emit the fixed point, or the fmt gate goes red. *)
let banner relative =
  "/* generated by 'dread tidy-umbrella --write'; do not edit, the table owns \
   this\n\
  \ * file (" ^ relative ^ ") */\n"

let finalize text =
  if text = "" || text.[String.length text - 1] <> '\n' then text ^ "\n"
  else text

let render relative = finalize (banner relative ^ body)

type emitter = {
  name : string;  (** The emitter name used in reports. *)
  relative_path : string;  (** The committed output path. *)
  render : unit -> string;  (** The deterministic renderer. *)
}

let emitters =
  [
    {
      name = "umbrella_host.cpp";
      relative_path = "dreados/tests/umbrella/umbrella_host.cpp";
      render = (fun () -> render "dreados/tests/umbrella/umbrella_host.cpp");
    };
    {
      name = "umbrella_kernel.cpp";
      relative_path = "dreados/tests/umbrella/umbrella_kernel.cpp";
      render = (fun () -> render "dreados/tests/umbrella/umbrella_kernel.cpp");
    };
  ]

let rec mkdir_p path =
  if path = Filename.dirname path || Sys.file_exists path then ()
  else begin
    mkdir_p (Filename.dirname path);
    try Unix.mkdir path 0o755 with Unix.Unix_error (Unix.EEXIST, _, _) -> ()
  end

let root () =
  match Sys.getenv_opt "DREAD_ROOT" with
  | Some root when root <> "" -> root
  | _ -> Sys.getcwd ()

let path relative = Filename.concat (root ()) relative

let write () =
  List.iter
    (fun emitter ->
      let target = path emitter.relative_path in
      let directory = Filename.dirname target in
      (try if not (Sys.file_exists directory) then mkdir_p directory
       with Unix.Unix_error _ -> ());
      try
        let contents = emitter.render () in
        Out_channel.with_open_bin target (fun channel ->
            Out_channel.output_string channel contents)
      with Sys_error message ->
        raise (Error.fail ("cannot write " ^ target ^ ": " ^ message)))
    emitters

let stale () =
  List.filter_map
    (fun emitter ->
      let target = path emitter.relative_path in
      let expected = emitter.render () in
      let differs =
        match Text.read_file target with
        | actual -> actual <> expected
        | exception Sys_error _ -> true
      in
      if differs then Some emitter.relative_path else None)
    emitters

let command argv =
  let parsed =
    Parsed.parse argv { Parsed.booleans = [ "write"; "check" ]; valued = [] }
  in
  if Parsed.has parsed "write" && Parsed.has parsed "check" then
    raise (Error.usage "--write and --check are mutually exclusive");
  let write_mode = Parsed.has parsed "write" in
  if write_mode then begin
    write ();
    Printf.printf "PASS  tidy-umbrella: %d file(s) written\n"
      (List.length emitters)
  end
  else begin
    let stale = stale () in
    if stale <> [] then begin
      List.iter
        (fun relative -> Printf.eprintf "tidy-umbrella: stale: %s\n" relative)
        stale;
      raise
        (Error.fail
           (Printf.sprintf
              "%d generated file(s) are stale, run 'dread tidy-umbrella \
               --write'"
              (List.length stale)))
    end;
    Printf.printf "PASS  tidy-umbrella: %d file(s) current\n"
      (List.length emitters)
  end;
  Error.to_int Error.Pass
