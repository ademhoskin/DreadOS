// Tests for the kernel's freestanding memory primitives.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include <dreadstd/core/widths.hpp>

using dreadstd::core::u8;
using dreadstd::core::usize;

extern "C"
{
    auto memset(void* destination, int value, usize count) noexcept -> void*;
    auto memcpy(void* destination, void const* source, usize count) noexcept
        -> void*;
    auto memmove(void* destination, void const* source, usize count) noexcept
        -> void*;
    auto memcmp(void const* left, void const* right, usize count) noexcept
        -> int;
}

namespace
{
auto const set_bytes{&memset};
auto const copy_bytes{&memcpy};
auto const move_bytes{&memmove};
auto const compare_bytes{&memcmp};
} // namespace

TEST_CASE("memset fills exactly count bytes")
{
    u8 buffer[6]{1, 2, 3, 4, 5, 6};

    CHECK(set_bytes(buffer, 0x5A, 4) == buffer);
    CHECK(buffer[0] == u8{0x5A});
    CHECK(buffer[3] == u8{0x5A});
    CHECK(buffer[4] == u8{5});
    CHECK(buffer[5] == u8{6});
}

TEST_CASE("memset with a zero count touches nothing")
{
    u8 buffer[2]{7, 8};

    CHECK(set_bytes(buffer, 0, 0) == buffer);
    CHECK(buffer[0] == u8{7});
    CHECK(buffer[1] == u8{8});
}

TEST_CASE("memcpy copies exactly count bytes")
{
    u8 source[4]{1, 2, 3, 4};
    u8 destination[6]{9, 9, 9, 9, 9, 9};

    CHECK(copy_bytes(destination, source, 3) == destination);
    CHECK(destination[0] == u8{1});
    CHECK(destination[1] == u8{2});
    CHECK(destination[2] == u8{3});
    CHECK(destination[3] == u8{9});
    CHECK(destination[4] == u8{9});
}

TEST_CASE("memcpy with a zero count touches nothing")
{
    u8 source[1]{1};
    u8 destination[1]{9};

    CHECK(copy_bytes(destination, source, 0) == destination);
    CHECK(destination[0] == u8{9});
}

TEST_CASE("memmove handles a destination before the source")
{
    u8 buffer[5]{1, 2, 3, 4, 5};

    CHECK(move_bytes(buffer + 1, buffer, 3) == buffer + 1);
    CHECK(buffer[0] == u8{1});
    CHECK(buffer[1] == u8{1});
    CHECK(buffer[2] == u8{2});
    CHECK(buffer[3] == u8{3});
    CHECK(buffer[4] == u8{5});
}

TEST_CASE("memmove handles a destination after the source")
{
    u8 buffer[5]{1, 2, 3, 4, 5};

    CHECK(move_bytes(buffer, buffer + 1, 3) == buffer);
    CHECK(buffer[0] == u8{2});
    CHECK(buffer[1] == u8{3});
    CHECK(buffer[2] == u8{4});
    CHECK(buffer[3] == u8{4});
    CHECK(buffer[4] == u8{5});
}

TEST_CASE("memcmp reports the first differing byte")
{
    u8 const first[4]{1, 2, 3, 4};
    u8 const second[4]{1, 2, 4, 3};
    u8 const equal[4]{1, 2, 3, 4};

    CHECK(compare_bytes(first, equal, 4) == 0);
    CHECK(compare_bytes(first, second, 2) == 0);
    CHECK(compare_bytes(first, second, 4) < 0);
    CHECK(compare_bytes(second, first, 4) > 0);
    CHECK(compare_bytes(first, second, 0) == 0);
}
