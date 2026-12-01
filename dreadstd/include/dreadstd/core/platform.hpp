#pragma once

/// @file platform.hpp
/// @brief Operations the platform performs, declared by dreadstd and defined by
/// the kernel.
///
/// `halt` stops the machine for good. dreadstd cannot write it: stopping a CPU
/// is an instruction, a reset line or a hypervisor call, and which one is the
/// platform's decision. So this header declares it and the platform defines it,
/// exactly as the platform defines the `mem*` family. Every caller then has one
/// spelling and one `noexcept` signature, and a missing definition fails at
/// link, where the ownership is.
///
/// @unc Nothing here checks that the platform's definition actually stops the
/// machine. A definition that returns breaks the `[[noreturn]]` promise and is
/// undefined behaviour at every call site, and no gate can see the body a
/// consumer links. `halt` also says nothing about the other CPUs, about
/// flushing output, or about interrupting the caller: those are the platform's
/// panic path, not this declaration. A freestanding program that references
/// `halt` does not link until the platform provides it, the same cost as
/// `memcpy`.

#include <dreadstd/core/unit.hpp>

namespace dreadstd::core::platform
{
/// Stops the machine, and does not return.
///
/// Declared here and defined by the platform: the kernel's panic path supplies
/// the instruction, reset or hypervisor call that halts this CPU. It must not
/// allocate, lock, format a message or return; everything a diagnostic needs is
/// the hook's job, and this is the stop after it.
[[noreturn]] auto halt() noexcept -> Unit;
}  // namespace dreadstd::core::platform
