#pragma once

/// @file prelude.hpp
/// @brief The one header that writes `using`: the curated dreadstd names at
/// global scope for every consumer TU.
///
/// CMake force-includes this header into every C++ target that consumes
/// dreadstd, through `-include` and a target precompiled header. No other
/// header includes it, and headers still spell names fully qualified. The
/// names are global so kernel and host code can write them unqualified; a
/// `.cpp` must not re-declare them with `using`.
///
/// Freestanding: no standard library, no globals, no objects.
///
/// @unc Adds no checks: a local declaration can shadow a prelude name, and
/// nothing here stops a `.cpp` from writing a qualified name or re-declaring
/// one with `using`. The style gate flags qualified `dreadstd::` use sites and
/// fully qualified `using` declarations of a prelude name (a leading `::` is
/// accepted); alias-qualified spellings are not resolved.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/array.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/layout.hpp>
#include <dreadstd/core/narrow.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/large_pages.hpp>
#include <dreadstd/mm/pages.hpp>
#include <dreadstd/sync/atomic.hpp>

using dreadstd::core::align_up;
using dreadstd::core::Array;
using dreadstd::sync::Atomic;
using dreadstd::core::bit_cast;
using dreadstd::mm::ByteOffset;
using dreadstd::core::CACHE_LINE;
using dreadstd::core::contract_violation;
using dreadstd::core::from_address;
using dreadstd::core::i16;
using dreadstd::core::i32;
using dreadstd::core::i64;
using dreadstd::core::i8;
using dreadstd::core::is_aligned;
using dreadstd::core::isize;
using dreadstd::core::narrow_cast;
using dreadstd::mm::NodeId;
using dreadstd::sync::Order;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSize;
using dreadstd::mm::PageSource;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;
using dreadstd::mm::VirtAddr;
