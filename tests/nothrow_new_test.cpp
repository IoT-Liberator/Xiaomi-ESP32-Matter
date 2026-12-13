/* main/nothrow_new.cpp: `new (std::nothrow)` never goes through the throwing `new`, whose throw
 * aborts in a firmware built without exceptions, and gives nullptr when the memory is not there. */
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>

static int throwing_calls;
/* The library's nothrow `new` would come here first; the firmware's never does. */
void *operator new(std::size_t size) {
  ++throwing_calls;
  void *p = std::malloc(size ? size : 1);
  if (!p)
    std::abort(); /* what a throw does in the firmware */
  return p;
}
void *operator new[](std::size_t size) { return operator new(size); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

struct Big {
  unsigned char bytes[64];
};

int main() {
  volatile std::size_t impossible = SIZE_MAX / 2; /* unknown to the compiler */
  char *none = new (std::nothrow) char[impossible];
  assert(none == nullptr);
  Big *one = new (std::nothrow) Big{};
  assert(one != nullptr);
  delete one;
  char *empty = new (std::nothrow) char[0];
  assert(empty != nullptr);
  delete[] empty;
  assert(throwing_calls == 0);
  std::puts("nothrow new: nullptr without memory, never the throwing new");
  return 0;
}
