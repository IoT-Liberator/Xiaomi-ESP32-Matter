#include <cstdlib>
#include <new>

/* The C++ library's nothrow `new` calls the throwing one and catches its exception. This firmware
 * is built without exceptions (CONFIG_COMPILER_CXX_EXCEPTIONS off), so that throw aborts instead:
 * a `new (std::nothrow)` without the memory restarted the unit instead of giving nullptr to the
 * caller, which checks for it (the MIIO LAN server, the Cloud, the update jobs). These
 * replacements allocate directly and give nullptr; `delete` stays the library's, which frees.
 * Found on the old line on a unit (Dormitor); tests/nothrow_new_test.cpp. */
void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  return std::malloc(size ? size : 1);
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
  return std::malloc(size ? size : 1);
}
