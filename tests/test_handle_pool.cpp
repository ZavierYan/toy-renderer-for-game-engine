#include <doctest/doctest.h>

#include <renderer/rhi/handle.hpp>
#include <renderer/rhi/handle_pool.hpp>

#include <string>
#include <type_traits>
#include <unordered_set>
#include <vector>

using namespace renderer::rhi;

TEST_CASE("ResourceHandle is strongly typed and invalid by default") {
    BufferHandle defaultBuffer{};
    CHECK_FALSE(defaultBuffer.IsValid());
    CHECK_FALSE(static_cast<bool>(defaultBuffer));
    CHECK(defaultBuffer.generation == 0u);

    static_assert(!std::is_same_v<BufferHandle, TextureHandle>);
    static_assert(!std::is_convertible_v<BufferHandle, TextureHandle>);
    static_assert(!std::is_convertible_v<TextureHandle, BufferHandle>);

    std::unordered_set<BufferHandle> handleSet;
    BufferHandle a{0u, 1u};
    BufferHandle b{0u, 2u};
    handleSet.insert(a);
    handleSet.insert(b);
    CHECK(handleSet.size() == 2u);
}

TEST_CASE("HandlePool allocates, retrieves, and releases entries") {
    HandlePool<BufferHandle, std::string> pool;
    CHECK(pool.LiveCount() == 0u);

    BufferHandle h1 = pool.Allocate("vertex_buffer");
    BufferHandle h2 = pool.Allocate("index_buffer");

    CHECK(h1.IsValid());
    CHECK(h2.IsValid());
    CHECK(h1 != h2);
    CHECK(pool.LiveCount() == 2u);
    CHECK(pool.IsAlive(h1));
    CHECK(pool.IsAlive(h2));

    REQUIRE(pool.Get(h1) != nullptr);
    CHECK(*pool.Get(h1) == "vertex_buffer");
    REQUIRE(pool.Get(h2) != nullptr);
    CHECK(*pool.Get(h2) == "index_buffer");

    std::string released;
    CHECK(pool.Release(h1, &released));
    CHECK(released == "vertex_buffer");
    CHECK(pool.LiveCount() == 1u);
    CHECK_FALSE(pool.IsAlive(h1));
    CHECK(pool.Get(h1) == nullptr);

    // Double release is safely rejected.
    CHECK_FALSE(pool.Release(h1));
    CHECK(pool.LiveCount() == 1u);
}

TEST_CASE("HandlePool reuses slots with incremented generation and rejects stale handles") {
    HandlePool<TextureHandle, int> pool;

    TextureHandle first = pool.Allocate(100);
    const uint32_t originalIndex = first.index;
    const uint32_t originalGen = first.generation;
    REQUIRE(pool.Release(first));

    TextureHandle second = pool.Allocate(200);
    CHECK(second.index == originalIndex);
    CHECK(second.generation > originalGen);
    CHECK(second != first);

    // Stale handle must be rejected even though the slot is alive again.
    CHECK_FALSE(pool.IsAlive(first));
    CHECK(pool.Get(first) == nullptr);
    CHECK_FALSE(pool.Release(first));

    // New handle must remain intact and unaffected by stale release attempt.
    CHECK(pool.IsAlive(second));
    REQUIRE(pool.Get(second) != nullptr);
    CHECK(*pool.Get(second) == 200);
    CHECK(pool.LiveCount() == 1u);
}

TEST_CASE("HandlePool detects unreleased live handles on inspection") {
    HandlePool<BufferHandle, std::string> pool;

    BufferHandle leakedA = pool.Allocate("leaked_A");
    BufferHandle tempB = pool.Allocate("temp_B");
    BufferHandle leakedC = pool.Allocate("leaked_C");
    CHECK(pool.Release(tempB));

    CHECK(pool.LiveCount() == 2u);

    std::vector<std::string> leakedNames;
    pool.ForEachLive([&](BufferHandle handle, const std::string& name) {
        CHECK((handle == leakedA || handle == leakedC));
        leakedNames.push_back(name);
    });

    REQUIRE(leakedNames.size() == 2u);
    CHECK(leakedNames[0] == "leaked_A");
    CHECK(leakedNames[1] == "leaked_C");
}
