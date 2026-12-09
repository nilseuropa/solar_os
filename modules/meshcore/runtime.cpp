#include <cstddef>
#include <cstdlib>

/* The vendored classes emit deleting destructors even though the radio
 * contexts use placement construction. Keep their allocator in the host. */
void operator delete(void *ptr, std::size_t) noexcept
{
    std::free(ptr);
}
