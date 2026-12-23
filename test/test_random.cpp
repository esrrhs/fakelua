#include "fakelua.h"
#include "test_jit.h"
#include "gtest/gtest.h"

using namespace fakelua;

TEST(test_random, basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_basic", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, dice) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_dice.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_dice", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, chance) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_chance.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_chance", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, weighted) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_weighted.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_weighted", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, deterministic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_deterministic.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_deterministic", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, save_restore) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_save_restore.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_save_restore", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, independent) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_independent.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_independent", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, destroy) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./random/test_random_destroy.lua", config);
    int64_t ret = 0;
    CallAll(s, "RandomTest.test_random_destroy", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_random, full_signed_range_state_spelling_and_overflow_validation) {
    FakeluaStateGuard state;
    CompileConfig config;
    CompileFile(state.GetState(), "./random/test_random_additional_contracts.lua", config);
    int64_t result = 0;
    CallAll(state.GetState(), "test_random_contracts", result);
    EXPECT_EQ(result, 1);
}

TEST(test_random, weighted_rejects_non_finite_and_non_positive_totals) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_weighted_validation()
            local rng = random.new(123)
            if not pcall(function() return rng:weighted({1, 2}) end) then return -1 end
            if pcall(function() return rng:weighted({1, 0/0}) end) then return -2 end
            if pcall(function() return rng:weighted({math.huge, 1}) end) then return -3 end
            if pcall(function() return rng:weighted({0, 0, -1}) end) then return -4 end
            if pcall(function() return rng:weighted({1e308, 1e308, 1e308}) end) then return -5 end
            if rng:weighted({0, 5, 0}) ~= 2 then return -6 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_weighted_validation", result);
    EXPECT_EQ(result, 1);
}

TEST(test_random, explicit_close_releases_rng_instance) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_random_explicit_close()

            local rng = random.new(7)
            if rng:int(1, 3) < 1 then return -1 end
            rng:close()

            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_random_explicit_close", result);
    EXPECT_EQ(result, 1);
}
