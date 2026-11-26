#include <dreadstd/contract.hpp>
#include <dreadstd/widths.hpp>

using dreadstd::u64;

extern "C"
{
    /// Named by -mstack-protector-guard=global; the kernel has no TLS, so the
    /// canary lives here rather than at %fs:0x28. A fixed non-zero seed until a
    /// per-boot source exists (M2); every boot sharing it is a known limitation.
    u64 __stack_chk_guard = 0x00c0ffee5a5a1234UL;

    [[noreturn]] void __stack_chk_fail()
    {
        using dreadstd::contract_violation;

        contract_violation();
    }
}
