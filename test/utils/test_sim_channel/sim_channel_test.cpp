/**
 * @file sim_channel_test.cpp
 * @brief Tests of the physical channel model and the radio accounting of the
 * virtual network
 */
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <sstream>
#include <vector>

#include "../test/utils/network_testing_impl.hpp"

namespace loramesher {
namespace test {
namespace {

using radio::RadioState;
using sim::LossCause;

constexpr uint8_t kDataType = 0x11;
constexpr uint8_t kAckType = 0x21;
constexpr int8_t kTxPowerDbm = 17;
constexpr float kFrequencyMhz = 869.9f;
constexpr size_t kFrameSize = 20;

/**
 * @brief Receiver whose radio state the test sets and reports
 */
class ScriptedRadio : public IRadioReceiver {
   public:
    struct Frame {
        std::vector<uint8_t> data;
        float rssi;
        float snr;
    };

    ScriptedRadio(VirtualNetwork& network, uint32_t address)
        : network_(network), address_(address) {}

    void Enter(RadioState state) {
        state_ = state;
        network_.NotifyRadioState(address_, state);
    }

    void ReceiveMessage(const std::vector<uint8_t>& data, float rssi,
                        float snr) override {
        frames.push_back({data, rssi, snr});
    }

    bool CanReceive() const override {
        return state_ == RadioState::kReceive && !busy;
    }

    RadioState GetRadioState() const override { return state_; }

    /// Tags (byte 6) of the received frames
    std::vector<uint8_t> Tags() const {
        std::vector<uint8_t> tags;
        for (const auto& frame : frames) {
            tags.push_back(frame.data[6]);
        }
        return tags;
    }

    std::vector<Frame> frames;
    bool busy = false;

   private:
    VirtualNetwork& network_;
    uint32_t address_;
    RadioState state_ = RadioState::kReceive;
};

/**
 * @brief A virtual network of scripted radios on the internal clock
 */
struct Bench {
    explicit Bench(
        const sim::ChannelModel& model = sim::ChannelModel::Physical()) {
        network.SetChannelModel(model);
    }

    ScriptedRadio& Add(uint32_t address, uint8_t spreading_factor = 7,
                       float frequency_mhz = kFrequencyMhz) {
        radios.push_back(std::make_unique<ScriptedRadio>(network, address));
        RadioConfig config(RadioType::kSx1276, frequency_mhz, spreading_factor,
                           125.0f, 5, kTxPowerDbm);
        network.RegisterNode(address, radios.back().get(), config);
        return *radios.back();
    }

    void Send(uint32_t from, uint8_t tag, uint8_t type = kDataType,
              size_t size = kFrameSize) {
        std::vector<uint8_t> frame(size, 0);
        frame[0] = 0xFF;
        frame[1] = 0xFF;
        frame[2] = static_cast<uint8_t>(from >> 8);
        frame[3] = static_cast<uint8_t>(from);
        frame[4] = type;
        frame[5] = static_cast<uint8_t>(size - 6);
        frame[6] = tag;
        network.TransmitMessage(from, frame);
    }

    VirtualNetwork network;
    std::vector<std::unique_ptr<ScriptedRadio>> radios;
};

double NoiseDbm() {
    return sim::NoiseFloorDbm(125000, 6.0);
}

/// Path loss that gives a 17 dBm frame this SNR at a 125 kHz receiver
double LossForSnr(double snr_db) {
    return kTxPowerDbm - (NoiseDbm() + snr_db);
}

// -- Time on air --------------------------------------------------------------

TEST(SimTimeOnAirTest, MatchesLeanReferenceInMicroseconds) {
    struct Case {
        uint8_t sf;
        uint64_t toa_us;
    };

    // LoRaSpec/Airtime.lean: 125 kHz, CR 4/5, preamble 8, explicit header,
    // CRC on, LDRO on from SF11
    for (const Case& c : {Case{7, 56576}, Case{9, 185344}, Case{11, 741376},
                          Case{12, 1318912}}) {
        const bool ldro = sim::LdroRequired(c.sf, 125000);
        EXPECT_EQ(ldro, c.sf >= 11) << "SF" << int{c.sf};
        EXPECT_EQ(sim::TimeOnAirUs(20, c.sf, 125000, 5, 8, true, true, ldro),
                  c.toa_us)
            << "SF" << int{c.sf};
    }
}

TEST(SimTimeOnAirTest, LegacyMillisecondFunctionRoundsTheReferenceUp) {
    EXPECT_EQ(CalculateLoRaTimeOnAir(20, 7), 57u);
    EXPECT_EQ(CalculateLoRaTimeOnAir(20, 9), 186u);
    EXPECT_EQ(CalculateLoRaTimeOnAir(20, 11), 742u);
    EXPECT_EQ(CalculateLoRaTimeOnAir(20, 12), 1319u);
}

TEST(SimTimeOnAirTest, PhysicalFrameEndsAfterItsTimeOnAir) {
    Bench bench;
    bench.Add(1, 12);
    ScriptedRadio& receiver = bench.Add(2, 12);
    bench.network.SetPathLoss(1, 2, LossForSnr(0.0));

    bench.Send(1, 7);
    bench.network.AdvanceTime(1318);
    EXPECT_TRUE(receiver.frames.empty());
    EXPECT_EQ(bench.network.NextDeliveryTime(), std::optional<uint32_t>(1319));
    bench.network.AdvanceTime(1);
    EXPECT_EQ(receiver.frames.size(), 1u);
}

// -- Link budget ----------------------------------------------------------------

TEST(SimChannelTest, NoiseFloorAndThresholds) {
    EXPECT_NEAR(NoiseDbm(), -117.03, 0.01);
    const double thresholds[] = {-7.5, -10.0, -12.5, -15.0, -17.5, -20.0};
    const double tolerances[] = {8.0, 11.0, 13.0, 17.0, 20.0, 23.0};
    for (uint8_t sf = 7; sf <= 12; ++sf) {
        EXPECT_DOUBLE_EQ(sim::SnrThresholdDb(sf), thresholds[sf - 7]);
        EXPECT_DOUBLE_EQ(sim::InterSfToleranceDb(sf), tolerances[sf - 7]);
    }
}

TEST(SimChannelTest, SnrThresholdPerSpreadingFactor) {
    for (uint8_t sf = 7; sf <= 12; ++sf) {
        const double threshold = sim::SnrThresholdDb(sf);
        for (double margin : {0.5, -0.5}) {
            Bench bench;
            bench.Add(1, sf);
            ScriptedRadio& receiver = bench.Add(2, sf);
            const double loss = LossForSnr(threshold + margin);
            bench.network.SetPathLoss(1, 2, loss);

            bench.Send(1, 1);
            bench.network.AdvanceTime(5000);

            const sim::LossCounters counters = bench.network.GetLossCounters(2);
            if (margin > 0) {
                ASSERT_EQ(receiver.frames.size(), 1u) << "SF" << int{sf};
                EXPECT_NEAR(receiver.frames[0].snr, threshold + margin, 1e-3);
                EXPECT_NEAR(receiver.frames[0].rssi, kTxPowerDbm - loss, 1e-3);
                EXPECT_EQ(counters.delivered, 1u);
            } else {
                EXPECT_TRUE(receiver.frames.empty()) << "SF" << int{sf};
                EXPECT_EQ(counters.Get(LossCause::kBelowSensitivity), 1u);
            }
        }
    }
}

TEST(SimChannelTest, NodesWithoutPathLossDoNotHearEachOther) {
    Bench bench;
    bench.Add(1);
    ScriptedRadio& receiver = bench.Add(2);
    bench.Send(1, 1);
    bench.network.AdvanceTime(1000);
    EXPECT_TRUE(receiver.frames.empty());
    EXPECT_EQ(
        bench.network.GetLossCounters(2).Get(LossCause::kBelowSensitivity), 0u);
}

TEST(SimChannelTest, InactiveLinkBlocksThePath) {
    Bench bench;
    bench.Add(1);
    ScriptedRadio& receiver = bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));
    bench.network.SetLinkStatus(1, 2, false);
    bench.Send(1, 1);
    bench.network.AdvanceTime(1000);
    EXPECT_TRUE(receiver.frames.empty());
}

TEST(SimChannelTest, PathLossFromCsvMatrix) {
    VirtualNetwork network;
    std::istringstream csv(
        "src,dst,path_loss_db\n"
        "# comment\n"
        "0x1000,0x1001,120.5\r\n"
        "4097,4096,121\n");
    ASSERT_TRUE(network.LoadPathLossCsv(csv));
    EXPECT_EQ(network.GetPathLossDb(0x1000, 0x1001),
              std::optional<double>(120.5));
    EXPECT_EQ(network.GetPathLossDb(0x1001, 0x1000),
              std::optional<double>(121.0));
    EXPECT_EQ(network.GetPathLossDb(0x1000, 0x1002), std::nullopt);

    std::istringstream bad("1,2,120\n1,x,3\n");
    EXPECT_FALSE(network.LoadPathLossCsv(bad));
}

TEST(SimChannelTest, LogDistancePathLossFromPositions) {
    sim::ChannelModel model = sim::ChannelModel::Physical();
    model.log_distance.reference_loss_db = 40.0;
    model.log_distance.exponent = 3.0;
    VirtualNetwork network;
    network.SetChannelModel(model);
    network.SetNodePosition(1, {0.0, 0.0, 0.0});
    network.SetNodePosition(2, {100.0, 0.0, 0.0});
    network.SetNodePosition(3, {0.0, 0.5, 0.0});
    EXPECT_NEAR(*network.GetPathLossDb(1, 2), 40.0 + 30.0 * 2.0, 1e-9);
    EXPECT_NEAR(*network.GetPathLossDb(2, 1), 100.0, 1e-9);
    // Closer than the reference distance
    EXPECT_NEAR(*network.GetPathLossDb(1, 3), 40.0, 1e-9);
    network.SetPathLoss(1, 2, 90.0);
    EXPECT_NEAR(*network.GetPathLossDb(1, 2), 90.0, 1e-9);
}

TEST(SimChannelTest, ShadowingIsDeterministicForASeed) {
    EXPECT_EQ(sim::ShadowingDb(7, 1, 2, 4.0), sim::ShadowingDb(7, 1, 2, 4.0));
    EXPECT_EQ(sim::ShadowingDb(7, 1, 2, 4.0), sim::ShadowingDb(7, 2, 1, 4.0));
    EXPECT_NE(sim::ShadowingDb(7, 1, 2, 4.0), sim::ShadowingDb(8, 1, 2, 4.0));
    EXPECT_EQ(sim::ShadowingDb(7, 1, 2, 0.0), 0.0);

    double sum = 0.0;
    double sum_sq = 0.0;
    const int kPairs = 4000;
    for (int i = 0; i < kPairs; ++i) {
        const double x = sim::ShadowingDb(3, 0x1000, 0x2000 + i, 4.0);
        sum += x;
        sum_sq += x * x;
    }
    const double mean = sum / kPairs;
    const double sigma = std::sqrt(sum_sq / kPairs - mean * mean);
    EXPECT_NEAR(mean, 0.0, 0.3);
    EXPECT_NEAR(sigma, 4.0, 0.3);

    auto losses = [](uint32_t seed) {
        sim::ChannelModel model = sim::ChannelModel::Physical();
        model.log_distance.shadowing_sigma_db = 6.0;
        model.log_distance.shadowing_seed = seed;
        VirtualNetwork network;
        network.SetChannelModel(model);
        std::vector<double> result;
        for (uint32_t node = 1; node <= 5; ++node) {
            network.SetNodePosition(node, {node * 150.0, node * 20.0, 0.0});
        }
        for (uint32_t a = 1; a <= 5; ++a) {
            for (uint32_t b = 1; b <= 5; ++b) {
                if (a != b) {
                    result.push_back(*network.GetPathLossDb(a, b));
                }
            }
        }
        return result;
    };
    EXPECT_EQ(losses(11), losses(11));
    EXPECT_NE(losses(11), losses(12));
}

// -- Interference ---------------------------------------------------------------

/**
 * @brief Receiver 1, a strong sender 2 (SNR 10 dB) and a weak sender 3 (SNR
 * 0 dB, 10 dB weaker); the weak one sends first, the strong one @p delay_ms
 * later
 */
struct CaptureCase {
    explicit CaptureCase(
        double strong_snr_db = 10.0,
        const sim::ChannelModel& model = sim::ChannelModel::Physical())
        : bench(model),
          receiver(bench.Add(1)),
          strong(bench.Add(2)),
          weak(bench.Add(3)) {
        bench.network.SetDirectionalPathLoss(2, 1, LossForSnr(strong_snr_db));
        bench.network.SetDirectionalPathLoss(3, 1, LossForSnr(0.0));
    }

    void Run(uint32_t first, uint32_t second, uint32_t delay_ms) {
        bench.Send(first, static_cast<uint8_t>(first));
        bench.network.AdvanceTime(delay_ms);
        bench.Send(second, static_cast<uint8_t>(second));
        bench.network.AdvanceTime(1000);
        counters = bench.network.GetLossCounters(1);
    }

    Bench bench;
    ScriptedRadio& receiver;
    ScriptedRadio& strong;
    ScriptedRadio& weak;
    sim::LossCounters counters;
};

TEST(SimInterferenceTest, StrongerLaterFrameWithinLockWindowIsCaptured) {
    // 2 ms after the weak frame: within 3 SF7 symbols (3.072 ms)
    CaptureCase c;
    c.Run(3, 2, 2);
    EXPECT_EQ(c.receiver.Tags(), std::vector<uint8_t>{2});
    EXPECT_EQ(c.counters.Get(LossCause::kCollision), 1u);
    EXPECT_EQ(c.counters.Get(LossCause::kCaptureLost), 0u);
}

TEST(SimInterferenceTest, StrongerLaterFrameAfterLockWindowIsLost) {
    CaptureCase c;
    c.Run(3, 2, 4);
    EXPECT_TRUE(c.receiver.frames.empty());
    EXPECT_EQ(c.counters.Get(LossCause::kCaptureLost), 1u);
    EXPECT_EQ(c.counters.Get(LossCause::kCollision), 1u);
}

TEST(SimInterferenceTest, StrongerFirstFrameSurvivesLaterWeakOne) {
    CaptureCase c;
    c.Run(2, 3, 20);
    EXPECT_EQ(c.receiver.Tags(), std::vector<uint8_t>{2});
    EXPECT_EQ(c.counters.Get(LossCause::kCollision), 1u);
}

TEST(SimInterferenceTest, CaptureThresholdIsConfigurable) {
    sim::ChannelModel optimistic = sim::ChannelModel::Physical();
    optimistic.capture_threshold_db = 1.0;
    CaptureCase with_one_db(3.0, optimistic);
    with_one_db.Run(3, 2, 0);
    EXPECT_EQ(with_one_db.receiver.Tags(), std::vector<uint8_t>{2});

    CaptureCase with_six_db(3.0);
    with_six_db.Run(3, 2, 0);
    EXPECT_TRUE(with_six_db.receiver.frames.empty());
    EXPECT_EQ(with_six_db.counters.Get(LossCause::kCollision), 2u);
}

TEST(SimInterferenceTest, EqualPowerCollisionLosesBoth) {
    Bench bench;
    ScriptedRadio& receiver = bench.Add(1);
    bench.Add(2);
    bench.Add(3);
    bench.network.SetDirectionalPathLoss(2, 1, LossForSnr(5.0));
    bench.network.SetDirectionalPathLoss(3, 1, LossForSnr(5.0));
    bench.Send(2, 2);
    bench.network.AdvanceTime(10);
    bench.Send(3, 3);
    bench.network.AdvanceTime(1000);
    EXPECT_TRUE(receiver.frames.empty());
    EXPECT_EQ(bench.network.GetLossCounters(1).Get(LossCause::kCollision), 2u);
    EXPECT_EQ(bench.network.GetCollisionCount(1), 2u);
}

TEST(SimInterferenceTest, InterferenceBelowSensitivityStillCounts) {
    Bench bench;
    ScriptedRadio& receiver = bench.Add(1);
    bench.Add(2);
    bench.Add(3);
    bench.Add(4);
    // Wanted at -7 dB SNR (decodable at SF7), two interferers at -9 dB SNR
    // (below sensitivity) sum to -6 dB: 1 dB above the wanted frame
    bench.network.SetDirectionalPathLoss(2, 1, LossForSnr(-7.0));
    bench.network.SetDirectionalPathLoss(3, 1, LossForSnr(-9.0));
    bench.network.SetDirectionalPathLoss(4, 1, LossForSnr(-9.0));
    bench.Send(2, 2);
    bench.Send(3, 3);
    bench.Send(4, 4);
    bench.network.AdvanceTime(1000);
    const sim::LossCounters counters = bench.network.GetLossCounters(1);
    EXPECT_TRUE(receiver.frames.empty());
    EXPECT_EQ(counters.Get(LossCause::kBelowSensitivity), 2u);
    EXPECT_EQ(counters.Get(LossCause::kCollision), 1u);
}

/**
 * @brief Wanted SF @p sf frame at 0 dB SNR and an interferer with SF
 * @p interferer_sf, @p excess_db stronger, on @p interferer_mhz
 */
sim::LossCounters RunInterSf(uint8_t sf, uint8_t interferer_sf,
                             double excess_db,
                             float interferer_mhz = kFrequencyMhz) {
    Bench bench;
    bench.Add(1, sf);
    bench.Add(2, sf);
    bench.Add(3, interferer_sf, interferer_mhz);
    bench.network.SetDirectionalPathLoss(2, 1, LossForSnr(0.0));
    bench.network.SetDirectionalPathLoss(3, 1, LossForSnr(excess_db));
    bench.Send(3, 3);
    bench.Send(2, 2);
    bench.network.AdvanceTime(5000);
    return bench.network.GetLossCounters(1);
}

TEST(SimInterferenceTest, InterSfInterfererWithinToleranceIsRejected) {
    sim::LossCounters counters = RunInterSf(7, 9, 7.5);
    EXPECT_EQ(counters.delivered, 1u);
    EXPECT_EQ(counters.Get(LossCause::kInterSf), 0u);

    counters = RunInterSf(12, 7, 22.5);
    EXPECT_EQ(counters.delivered, 1u);
}

TEST(SimInterferenceTest, InterSfInterfererBeyondToleranceDestroysFrame) {
    sim::LossCounters counters = RunInterSf(7, 9, 8.5);
    EXPECT_EQ(counters.delivered, 0u);
    EXPECT_EQ(counters.Get(LossCause::kInterSf), 1u);

    counters = RunInterSf(12, 7, 23.5);
    EXPECT_EQ(counters.Get(LossCause::kInterSf), 1u);
}

TEST(SimInterferenceTest, OtherFrequencyChannelDoesNotInterfere) {
    sim::LossCounters counters = RunInterSf(7, 7, 20.0, 868.1f);
    EXPECT_EQ(counters.delivered, 1u);
    EXPECT_EQ(counters.Get(LossCause::kCollision), 0u);
}

// -- Receiver state -----------------------------------------------------------

TEST(SimReceiverStateTest, HalfDuplexReceiverLosesFrame) {
    Bench bench;
    ScriptedRadio& a = bench.Add(1);
    ScriptedRadio& b = bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));

    bench.Send(2, 2);  // b on air for 56.576 ms
    bench.network.AdvanceTime(10);
    bench.Send(1, 1);
    bench.network.AdvanceTime(1000);
    EXPECT_TRUE(b.frames.empty());
    EXPECT_EQ(bench.network.GetLossCounters(2).Get(LossCause::kHalfDuplex), 1u);
    // a started transmitting during b's frame, so it lost that one too
    EXPECT_TRUE(a.frames.empty());
    EXPECT_EQ(bench.network.GetLossCounters(1).Get(LossCause::kHalfDuplex), 1u);

    // After its own frame ended the node listens again
    bench.Send(1, 3);
    bench.network.AdvanceTime(1000);
    EXPECT_EQ(b.Tags(), std::vector<uint8_t>{3});
}

TEST(SimReceiverStateTest, ReceiverMustListenFromPreambleToFrameEnd) {
    Bench bench;
    bench.Add(1);
    ScriptedRadio& receiver = bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));

    // Enters RX 1 ms after the preamble started
    receiver.Enter(RadioState::kSleep);
    bench.Send(1, 1);
    bench.network.AdvanceTime(1);
    receiver.Enter(RadioState::kReceive);
    bench.network.AdvanceTime(1000);

    // Leaves RX for 10 ms in the middle of the frame
    bench.Send(1, 2);
    bench.network.AdvanceTime(20);
    receiver.Enter(RadioState::kIdle);
    bench.network.AdvanceTime(10);
    receiver.Enter(RadioState::kReceive);
    bench.network.AdvanceTime(1000);

    // Listens the whole time
    bench.Send(1, 3);
    bench.network.AdvanceTime(1000);

    EXPECT_EQ(receiver.Tags(), std::vector<uint8_t>{3});
    EXPECT_EQ(bench.network.GetLossCounters(2).Get(LossCause::kNotInRx), 2u);
}

TEST(SimReceiverStateTest, BusyReceiverLosesFrame) {
    Bench bench;
    bench.Add(1);
    ScriptedRadio& receiver = bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));
    receiver.busy = true;
    bench.Send(1, 1);
    bench.network.AdvanceTime(1000);
    EXPECT_TRUE(receiver.frames.empty());
    EXPECT_EQ(bench.network.GetLossCounters(2).Get(LossCause::kReceiverBusy),
              1u);
}

TEST(SimReceiverStateTest, RandomLinkLossIsCounted) {
    Bench bench;
    bench.Add(1);
    ScriptedRadio& receiver = bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));
    bench.network.SetDirectionalLinkLoss(1, 2, 1.0f);
    bench.Send(1, 1);
    bench.network.AdvanceTime(1000);
    EXPECT_TRUE(receiver.frames.empty());
    EXPECT_EQ(bench.network.GetLossCounters(2).Get(LossCause::kRandomLoss), 1u);
}

TEST(SimReceiverStateTest, FrameSentDuringOwnTransmissionWaitsForIt) {
    Bench bench;
    bench.Add(1);
    ScriptedRadio& receiver = bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));
    bench.Send(1, 1);
    bench.Send(1, 2);
    EXPECT_EQ(bench.network.NextDeliveryTime(), std::optional<uint32_t>(57));
    bench.network.AdvanceTime(57);
    EXPECT_EQ(receiver.Tags(), std::vector<uint8_t>{1});
    bench.network.AdvanceTime(57);  // second frame ends at 113.152 ms
    EXPECT_EQ(receiver.Tags(), (std::vector<uint8_t>{1, 2}));
    EXPECT_EQ(bench.network.GetRadioStats(1).queued_transmissions, 1u);
}

// -- Accounting ---------------------------------------------------------------

TEST(SimAccountingTest, TwoNodeExchangeEnergyAndAirtime) {
    for (double mcu_ma : {0.0, 10.0}) {
        sim::ChannelModel model = sim::ChannelModel::Physical();
        model.energy.mcu_current_ma = mcu_ma;
        Bench bench(model);
        ScriptedRadio& a = bench.Add(1);
        ScriptedRadio& b = bench.Add(2);
        bench.network.SetPathLoss(1, 2, LossForSnr(10.0));

        bench.network.AdvanceTime(10);
        bench.Send(1, 1, kDataType);  // [10, 66.576) ms
        bench.network.AdvanceTime(990);
        bench.Send(2, 2, kAckType);  // [1000, 1056.576) ms
        bench.network.AdvanceTime(1000);
        a.Enter(RadioState::kSleep);
        b.Enter(RadioState::kSleep);
        bench.network.AdvanceTime(1000);

        ASSERT_EQ(a.frames.size(), 1u);
        ASSERT_EQ(b.frames.size(), 1u);
        for (uint32_t node : {1u, 2u}) {
            const sim::RadioStats stats = bench.network.GetRadioStats(node);
            EXPECT_EQ(stats.observed_us, 3'000'000u);
            EXPECT_EQ(stats.TimeIn(RadioState::kTransmit), 56'576u);
            EXPECT_EQ(stats.TimeIn(RadioState::kReceive), 1'943'424u);
            EXPECT_EQ(stats.TimeIn(RadioState::kSleep), 1'000'000u);
            EXPECT_EQ(stats.TimeIn(RadioState::kIdle), 0u);
            EXPECT_EQ(stats.airtime_us, 56'576u);
            const double expected_mah =
                (56'576.0 * 45.0 + 1'943'424.0 * 4.6 + 1'000'000.0 * 0.0012 +
                 3'000'000.0 * mcu_ma) /
                3.6e9;
            EXPECT_NEAR(stats.energy_mah, expected_mah, 1e-12);
            EXPECT_NEAR(stats.EnergyMahPerDay(), expected_mah * 28'800.0, 1e-6);
        }
        const sim::RadioStats a_stats = bench.network.GetRadioStats(1);
        EXPECT_EQ(a_stats.Tx(true).frames, 1u);
        EXPECT_EQ(a_stats.Tx(true).bytes, kFrameSize);
        EXPECT_EQ(a_stats.Tx(false).frames, 0u);
        EXPECT_EQ(a_stats.Rx(false).frames, 1u);
        EXPECT_EQ(a_stats.rx_by_type.at(kAckType).bytes, kFrameSize);
        const sim::RadioStats b_stats = bench.network.GetRadioStats(2);
        EXPECT_EQ(b_stats.tx_by_type.at(kAckType).frames, 1u);
        EXPECT_EQ(b_stats.Rx(true).frames, 1u);
    }
}

TEST(SimAccountingTest, ResetRestartsCounters) {
    Bench bench;
    bench.Add(1);
    bench.Add(2);
    bench.network.SetPathLoss(1, 2, LossForSnr(10.0));
    bench.Send(1, 1);
    bench.network.AdvanceTime(100);
    bench.network.ResetRadioAccounting();
    bench.network.AdvanceTime(400);
    const sim::RadioStats stats = bench.network.GetRadioStats(1);
    EXPECT_EQ(stats.observed_us, 400'000u);
    EXPECT_EQ(stats.TimeIn(RadioState::kReceive), 400'000u);
    EXPECT_EQ(stats.airtime_us, 0u);
    EXPECT_TRUE(stats.tx_by_type.empty());
}

TEST(SimAccountingTest, SlidingAndFixedDutyCycleWindows) {
    sim::ChannelModel model = sim::ChannelModel::Physical();
    model.duty_cycle_window_us = 9'000'000;
    model.duty_cycle_budget = 0.3;  // 2.7 s per 9 s
    Bench bench(model);
    bench.Add(1, 12);

    // SF12 frames of 1.318912 s starting at 0, 4 and 8 s
    for (int i = 0; i < 3; ++i) {
        bench.Send(1, static_cast<uint8_t>(i));
        bench.network.AdvanceTime(4000);
    }
    bench.network.AdvanceTime(8000);
    const sim::RadioStats stats = bench.network.GetRadioStats(1);
    EXPECT_EQ(stats.airtime_us, 3u * 1'318'912u);
    // Window (0.318912, 9.318912] s: 1 s of the first frame and two others
    EXPECT_EQ(stats.max_sliding_window_airtime_us, 3'637'824u);
    EXPECT_EQ(stats.sliding_window_violations, 1u);
    // Window [0, 9) s holds the same, [9, 18) s the last 0.318912 s
    EXPECT_EQ(stats.max_fixed_window_airtime_us, 3'637'824u);
    EXPECT_EQ(stats.fixed_window_violations, 1u);
}

TEST(SimAccountingTest, DefaultBudgetIsOnePercentOfAnHour) {
    EXPECT_EQ(sim::ChannelModel{}.DutyCycleBudgetUs(), 36'000'000u);

    Bench bench;
    bench.Add(1, 12);
    // 28 back-to-back SF12 frames: 36.929536 s on air, 27 of them queued
    for (int i = 0; i < 28; ++i) {
        bench.Send(1, static_cast<uint8_t>(i));
    }
    bench.network.AdvanceTime(60'000);
    const sim::RadioStats stats = bench.network.GetRadioStats(1);
    EXPECT_EQ(stats.queued_transmissions, 27u);
    EXPECT_EQ(stats.TimeIn(RadioState::kTransmit), 28u * 1'318'912u);
    EXPECT_EQ(stats.max_sliding_window_airtime_us, 28u * 1'318'912u);
    EXPECT_EQ(stats.sliding_window_violations, 1u);
    EXPECT_EQ(stats.fixed_window_violations, 1u);
}

// -- Modes and determinism ------------------------------------------------------

TEST(SimChannelModeTest, LegacyChannelIsTheDefault) {
    Bench legacy(sim::ChannelModel{});
    legacy.Add(1);
    ScriptedRadio& receiver = legacy.Add(2);
    legacy.network.SetLinkStatus(1, 2, true);
    legacy.Send(1, 1);
    legacy.network.AdvanceTime(1000);
    ASSERT_EQ(receiver.frames.size(), 1u);
    EXPECT_EQ(receiver.frames[0].rssi, -65.0f);
    EXPECT_EQ(receiver.frames[0].snr, 8.0f);
    EXPECT_EQ(legacy.network.GetSentMessageCount(1), 1u);
    EXPECT_EQ(legacy.network.GetLossCounters(2).delivered, 1u);
    EXPECT_EQ(legacy.network.GetRadioStats(1).airtime_us, 57'000u);

    Bench physical;
    physical.Add(1);
    physical.Add(2);
    physical.network.SetLinkStatus(1, 2, true);
    physical.Send(1, 1);
    EXPECT_EQ(physical.network.GetSentMessageCount(1), 0u);
}

/**
 * @brief Overlapping traffic between five nodes placed with shadowing
 */
std::vector<std::vector<uint8_t>> RunShadowedNetwork(uint32_t seed) {
    sim::ChannelModel model = sim::ChannelModel::Physical();
    model.log_distance.exponent = 3.0;
    model.log_distance.shadowing_sigma_db = 6.0;
    model.log_distance.shadowing_seed = seed;
    Bench bench(model);
    for (uint32_t node = 1; node <= 5; ++node) {
        bench.Add(node);
        bench.network.SetNodePosition(node, {node * 300.0, 0.0, 0.0});
    }
    for (int round = 0; round < 20; ++round) {
        for (uint32_t node = 1; node <= 5; ++node) {
            bench.Send(node, static_cast<uint8_t>(round * 5 + node));
            bench.network.AdvanceTime(13 * node);
        }
    }
    bench.network.AdvanceTime(1000);
    std::vector<std::vector<uint8_t>> received;
    for (const auto& radio : bench.radios) {
        received.push_back(radio->Tags());
    }
    return received;
}

TEST(SimChannelModeTest, PhysicalRunIsDeterministic) {
    EXPECT_EQ(RunShadowedNetwork(5), RunShadowedNetwork(5));
}

}  // namespace
}  // namespace test
}  // namespace loramesher
