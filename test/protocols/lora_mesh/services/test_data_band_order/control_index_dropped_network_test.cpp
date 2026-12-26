/**
 * @file control_index_dropped_network_test.cpp
 * @brief A member that the manager stops hearing for longer than the node
 *        timeout, while the member keeps hearing the manager
 *
 * Three nodes in range of each other. Node 2 joins last and holds the
 * highest control slot index. For a while no node receives its frames, then
 * the links work again. The tests check that the manager lists node 2 again
 * and print one `[CTRL]` line.
 */

#include <gtest/gtest.h>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class ControlIndexDroppedNetwork : public DataBandBenchFixture {
   protected:
    static constexpr int kMember = 2;

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }

    void FormTriangle() {
        Build("triangle", 3, {{0, 1}, {0, 2}, {1, 2}});
        ASSERT_TRUE(FormInIndexOrder()) << "network did not form";
        ASSERT_EQ(Net(kMember)->GetMyControlSlotIndex(), kMember);
        ASSERT_EQ(Net(0)->GetAllocatedControlSlots(), 3);
    }

    /// No node receives a frame of the member. The member receives all.
    void MuteMember(bool muted) {
        if (!muted) {
            virtual_network_.SetDropFilter(nullptr);
            return;
        }
        virtual_network_.SetDropFilter(
            [this](uint32_t from, uint32_t, const std::vector<uint8_t>&) {
                return IndexOf(from) == kMember;
            });
    }

    bool ManagerListsMember() {
        return Net(0)->IsNodeInNetwork(net_[kMember]->address);
    }

    /// The manager lays out its slot table again, as it does when a node
    /// joins or the depth changes
    void ManagerRebuildsItsLayout() {
        WaitForSlot(0);
        ASSERT_TRUE(Net(0)->UpdateSlotTable());
    }

    /// Superframes that fit in @p ms
    uint32_t Superframes(uint32_t ms) { return ms / SuperframeMs() + 1; }

    void Report(const char* scenario, uint32_t removed_ms, uint32_t back_ms) {
        printf(
            "[CTRL] scenario=%s seed=%u superframe_ms=%u removed_after_s=%u "
            "listed_again_after_s=%u control_slots=%d member_index=%d "
            "member_rejoins=%u\n",
            scenario, GetParam().seed, SuperframeMs(), removed_ms / 1000,
            back_ms / 1000, Net(0)->GetAllocatedControlSlots(),
            Net(kMember)->GetMyControlSlotIndex(),
            Net(kMember)->GetControlSlotRejoins());
        fflush(stdout);
    }
};

// The links work again while the manager still holds the control slot: the
// member sends in it and the manager learns it again.
TEST_P(ControlIndexDroppedNetwork, MemberHeardAgainWithinTheHold) {
    FormTriangle();

    MuteMember(true);
    const uint32_t muted_at = Now();
    ASSERT_TRUE(RunUntil(Superframes(1800000), [this]() {
        return !ManagerListsMember();
    })) << "the manager never removed the member";
    const uint32_t removed_ms = Now() - muted_at;
    ManagerRebuildsItsLayout();
    RunSuperframes(3);
    EXPECT_EQ(Net(0)->GetAllocatedControlSlots(), 3);
    EXPECT_TRUE(InNetwork(kMember));

    MuteMember(false);
    const uint32_t healed_at = Now();
    const bool back = RunUntil(20, [this]() { return ManagerListsMember(); });
    Report("within-hold", removed_ms, Now() - healed_at);

    EXPECT_TRUE(back) << "the manager does not list the member again";
    EXPECT_EQ(Net(kMember)->GetMyControlSlotIndex(), kMember);
    EXPECT_EQ(Net(kMember)->GetControlSlotRejoins(), 0u);
    EXPECT_EQ(Net(0)->GetAllocatedControlSlots(), 3);
}

// The links work again after the manager freed the control slot: the member
// has no slot to send in and asks for an index.
TEST_P(ControlIndexDroppedNetwork, MemberHeardAgainAfterTheHold) {
    FormTriangle();

    MuteMember(true);
    const uint32_t muted_at = Now();
    ASSERT_TRUE(RunUntil(Superframes(1800000), [this]() {
        return !ManagerListsMember();
    })) << "the manager never removed the member";
    const uint32_t removed_ms = Now() - muted_at;
    // As long again as the removal took, and the hold is over
    RunSuperframes(Superframes(removed_ms + 120000));
    ManagerRebuildsItsLayout();
    RunSuperframes(4);
    ASSERT_EQ(Net(0)->GetAllocatedControlSlots(), 2);

    MuteMember(false);
    const uint32_t healed_at = Now();
    const bool back = RunUntil(
        60, [this]() { return ManagerListsMember() && InNetwork(kMember); });
    Report("after-hold", removed_ms, Now() - healed_at);
    // The manager applies the join at its next superframe start
    RunSuperframes(2);

    EXPECT_TRUE(back) << "the manager does not list the member again";
    EXPECT_TRUE(InNetwork(kMember));
    EXPECT_GE(Net(kMember)->GetControlSlotRejoins(), 1u);
    EXPECT_LT(Net(kMember)->GetMyControlSlotIndex(),
              Net(0)->GetAllocatedControlSlots());
    EXPECT_EQ(ManagerCount(), 1);
}

INSTANTIATE_TEST_SUITE_P(Seed42, ControlIndexDroppedNetwork,
                         ::testing::Values(BenchParam{{"off", false}, 42}),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
