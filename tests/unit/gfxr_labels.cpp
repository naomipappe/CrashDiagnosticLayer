// SPDX-License-Identifier: Apache-2.0
#include "test_fixtures.h"
#include "dump_file.h"
#include "../../src/gfxr_block_label.h"
#include <limits>
#include <yaml-cpp/yaml.h>
#include <functional>

TEST(GfxrLabels, ExactUnsignedDecimal) {
    using crash_diagnostic_layer::ParseGfxrBlockLabel;
    EXPECT_EQ(ParseGfxrBlockLabel("GFXR:block_index=0"), 0u);
    EXPECT_EQ(ParseGfxrBlockLabel("GFXR:block_index=18446744073709551615"), std::numeric_limits<uint64_t>::max());
    for (auto name : {static_cast<const char*>(nullptr), "", "application label",
                      "GFXR:block_index=", "GFXR:block_index=-1", "GFXR:block_index=+1", "GFXR:block_index= 1",
                      "GFXR:block_index=1x", "GFXR:block_index=18446744073709551616"}) {
        EXPECT_FALSE(ParseGfxrBlockLabel(name));
    }
}

class GfxrReport : public CDLTestBase, public testing::WithParamInterface<bool> {};
TEST_P(GfxrReport, PersistentIndicesAndNumbering) {
    if (no_mock_icd_) GTEST_SKIP() << "Requires deterministic mock fault";
    layer_settings_.SetDumpCommands(GetParam() ? "pending" : "all");
    layer_settings_.SetDumpCommandBuffers("all");
    layer_settings_.SetDumpQueueSubmits("all");
    layer_settings_.instrument_all_commands = true;
    InitInstance();
    InitDevice();
    auto label = [](auto& object, const char* name) { object.insertDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT(name)); };
    auto queue_label = [&](const char* name) { queue_.insertDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT(name)); };

    // Metadata left at the end of a recording must not reach a new recording.
    cmd_buff_.begin({});
    label(cmd_buff_, "GFXR:block_index=999");
    cmd_buff_.end();
    cmd_buff_.reset({});
    cmd_buff_.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eSimultaneousUse));
    label(cmd_buff_, "ordinary");
    label(cmd_buff_, "GFXR:block_index=18446744073709551615");
    cmd_buff_.setLineWidth(1.0f);
    label(cmd_buff_, "GFXR:block_index=bad");
    cmd_buff_.end();
    queue_label("GFXR:block_index=100");
    queue_.submit(vk::SubmitInfo({}, {}, *cmd_buff_, {}));
    queue_label("GFXR:block_index=101");
    queue_.submit(vk::SubmitInfo({}, {}, *cmd_buff_, {}));
    queue_.waitIdle();

    // Trigger a later fault in a secondary buffer to exercise durable metadata.
    auto secondary = device_.allocateCommandBuffers(
        vk::CommandBufferAllocateInfo(*cmd_pool_, vk::CommandBufferLevel::eSecondary, 1));
    vk::CommandBufferInheritanceInfo inheritance;
    secondary[0].begin(vk::CommandBufferBeginInfo({}, &inheritance));
    vk::DeviceFaultCountsEXT counts;
    secondary[0].beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT("hang-expected", {}, &counts));
    label(secondary[0], "GFXR:block_index=200");
    secondary[0].setLineWidth(1.0f);
    secondary[0].endDebugUtilsLabelEXT();
    secondary[0].end();
    auto primary =
        device_.allocateCommandBuffers(vk::CommandBufferAllocateInfo(*cmd_pool_, vk::CommandBufferLevel::ePrimary, 1));
    primary[0].begin({});
    label(primary[0], "GFXR:block_index=201");
    primary[0].executeCommands(*secondary[0]);
    primary[0].end();
    monitor_.SetDesiredError("Device error encountered and log being recorded");
    try {
        queue_label("GFXR:block_index=202");
        queue_.submit(vk::SubmitInfo({}, {}, *primary[0], {}));
        queue_.waitIdle();
    } catch (vk::SystemError&) {
    }
    monitor_.VerifyFound();
    dump::File report;
    dump::Parse(report, output_path_);
    ASSERT_EQ(report.devices.size(), 1u);
    bool command_found = false, secondary_found = false, execute_found = false;
    for (const auto& cb : report.devices[0].command_buffers) {
        for (const auto& cmd : cb.commands) {
            if (cmd.gfxrBlockIndex == std::numeric_limits<uint64_t>::max()) {
                command_found = true;
                EXPECT_EQ(cmd.name, "vkCmdSetLineWidth");
                EXPECT_EQ(cmd.id, 3u);              // begin, ordinary label, line width
                EXPECT_EQ(cb.commands.size(), 5u);  // begin, ordinary, width, malformed, end
            }
            secondary_found |= cmd.gfxrBlockIndex == 200u;
            execute_found |= cmd.gfxrBlockIndex == 201u;
            EXPECT_NE(cmd.gfxrBlockIndex, 999u);
        }
    }
    EXPECT_EQ(command_found, !GetParam());
    // Secondary buffers are nested in vkCmdExecuteCommands parameters.
    std::function<void(const YAML::Node&)> visit = [&](const YAML::Node& node) {
        if (node.IsMap()) {
            if (node["gfxrBlockIndex"] && node["gfxrBlockIndex"].as<uint64_t>() == 200) secondary_found = true;
            for (const auto& entry : node) { visit(entry.first); visit(entry.second); }
        } else if (node.IsSequence()) {
            for (const auto& entry : node) visit(entry);
        }
    };
    visit(YAML::LoadFile(report.full_path.string()));
    EXPECT_TRUE(secondary_found);
    EXPECT_TRUE(execute_found);
    std::vector<uint64_t> indices;
    for (const auto& q : report.devices[0].queues)
        for (const auto& submit : q.submits)
            if (submit.gfxrBlockIndex) indices.push_back(*submit.gfxrBlockIndex);
    EXPECT_EQ(indices, (std::vector<uint64_t>{202}));
}

INSTANTIATE_TEST_SUITE_P(Filters, GfxrReport, testing::Values(false, true));
