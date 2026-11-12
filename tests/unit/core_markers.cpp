// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "layer_settings.h"
#include "../../src/marker_scope.h"

TEST(CoreMarkers, ScopeTransitions) {
    crash_diagnostic_layer::CoreMarkerScope scope;
    EXPECT_TRUE(scope.CanWrite());
    scope.Begin();
    EXPECT_FALSE(scope.CanWrite());
    scope.End();
    EXPECT_TRUE(scope.CanWrite());
    scope.Begin(VK_RENDERING_SUSPENDING_BIT);
    scope.End();
    EXPECT_FALSE(scope.CanWrite());
    scope.Begin(VK_RENDERING_RESUMING_BIT | VK_RENDERING_SUSPENDING_BIT);
    scope.End();
    EXPECT_FALSE(scope.CanWrite());
    scope.Begin(VK_RENDERING_RESUMING_BIT);
    EXPECT_FALSE(scope.CanWrite());
    scope.End();
    EXPECT_TRUE(scope.CanWrite());
    scope.Reset(true);
    EXPECT_FALSE(scope.CanWrite());
    scope.Begin();
    scope.End();
    EXPECT_FALSE(scope.CanWrite());
    scope.Reset();
    EXPECT_TRUE(scope.CanWrite());
}

class CoreMarkerRendering : public testing::TestWithParam<bool> {};

// Run with --no-mock on a driver without vendor markers (e.g. lavapipe).
// Validation is below CDL so it sees the commands inserted by the layer.
TEST_P(CoreMarkerRendering, LegalRenderingScopes) {
    vk::raii::Context context;
    bool has_validation = false;
    for (const auto& layer : context.enumerateInstanceLayerProperties()) {
        has_validation |= std::string_view(layer.layerName) == "VK_LAYER_KHRONOS_validation";
    }
    if (!has_validation) GTEST_SKIP() << "Requires validation layer";

    std::vector<std::string> errors;
    auto callback = [](vk::DebugUtilsMessageSeverityFlagBitsEXT severity, vk::DebugUtilsMessageTypeFlagsEXT,
                       const vk::DebugUtilsMessengerCallbackDataEXT* data, void* user) -> vk::Bool32 {
        if (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
            static_cast<std::vector<std::string>*>(user)->emplace_back(data->pMessage);
        }
        return VK_FALSE;
    };
    vk::DebugUtilsMessengerCreateInfoEXT debug_info(
        {}, vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
        vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation | vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral, callback,
        &errors);
    LayerSettings settings;
    settings.SetOutputPath("./cdl_output/core_markers");
    settings.SetLogFile("none");
    settings.instrument_all_commands = VK_TRUE;
    settings.sync_after_commands = GetParam();
    auto layer_info = settings.GetCreateInfo();
    debug_info.pNext = layer_info;
    vk::ApplicationInfo app("CoreMarkerRendering", 1, nullptr, 0, VK_API_VERSION_1_3);
    std::vector<const char*> layers{"VK_LAYER_LUNARG_crash_diagnostic", "VK_LAYER_KHRONOS_validation"};
    std::vector<const char*> extensions{VK_EXT_DEBUG_UTILS_EXTENSION_NAME, VK_EXT_LAYER_SETTINGS_EXTENSION_NAME};
    vk::raii::Instance instance(context, vk::InstanceCreateInfo({}, &app, layers, extensions, &debug_info));
    vk::raii::DebugUtilsMessengerEXT messenger(
        instance, vk::DebugUtilsMessengerCreateInfoEXT({}, debug_info.messageSeverity, debug_info.messageType, callback,
                                                       &errors));
    auto physical = vk::raii::PhysicalDevices(instance).front();
    for (const auto& ext : physical.enumerateDeviceExtensionProperties()) {
        if (std::string_view(ext.extensionName) == VK_AMD_BUFFER_MARKER_EXTENSION_NAME ||
            std::string_view(ext.extensionName) == VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME) {
            GTEST_SKIP() << "Requires a driver without vendor markers";
        }
    }
    uint32_t family = 0;
    const auto families = physical.getQueueFamilyProperties();
    while (family < families.size() && !(families[family].queueFlags & vk::QueueFlagBits::eGraphics)) ++family;
    ASSERT_LT(family, families.size());
    float priority = 1.0f;
    vk::DeviceQueueCreateInfo queue_info({}, family, 1, &priority);
    vk::PhysicalDeviceDynamicRenderingFeatures dynamic(true);
    vk::raii::Device device(physical, vk::DeviceCreateInfo({}, queue_info, {}, {}, nullptr, &dynamic));
    auto queue = device.getQueue(family, 0);
    vk::raii::CommandPool pool(device,
                               vk::CommandPoolCreateInfo(vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family));
    auto primary =
        device.allocateCommandBuffers(vk::CommandBufferAllocateInfo(*pool, vk::CommandBufferLevel::ePrimary, 3));
    auto secondary =
        device.allocateCommandBuffers(vk::CommandBufferAllocateInfo(*pool, vk::CommandBufferLevel::eSecondary, 2));

    vk::RenderPassCreateInfo render_pass_info;
    vk::SubpassDescription subpass({}, vk::PipelineBindPoint::eGraphics);
    render_pass_info.setSubpasses(subpass);
    vk::raii::RenderPass render_pass(device, render_pass_info);
    vk::raii::Framebuffer framebuffer(device, vk::FramebufferCreateInfo({}, *render_pass, {}, 1, 1, 1));
    vk::CommandBufferInheritanceInfo inheritance(*render_pass, 0, *framebuffer);
    secondary[0].begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eRenderPassContinue, &inheritance));
    secondary[0].end();
    primary[0].begin({});
    primary[0].beginRenderPass(vk::RenderPassBeginInfo(*render_pass, *framebuffer, {{0, 0}, {1, 1}}),
                               vk::SubpassContents::eSecondaryCommandBuffers);
    primary[0].executeCommands(*secondary[0]);
    primary[0].endRenderPass();
    vk::RenderingInfo rendering({}, {{0, 0}, {1, 1}}, 1);
    primary[0].beginRendering(rendering);
    primary[0].setViewport(0, vk::Viewport(0, 0, 1, 1, 0, 1));
    primary[0].endRendering();
    vk::CommandBufferInheritanceRenderingInfo inherited_rendering;
    inheritance = vk::CommandBufferInheritanceInfo();
    inheritance.pNext = &inherited_rendering;
    secondary[1].begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eRenderPassContinue, &inheritance));
    secondary[1].end();
    rendering.flags = vk::RenderingFlagBits::eContentsSecondaryCommandBuffers;
    primary[0].beginRendering(rendering);
    primary[0].executeCommands(*secondary[1]);
    primary[0].endRendering();
    rendering.flags = vk::RenderingFlagBits::eSuspending;
    primary[0].beginRendering(rendering);
    primary[0].endRendering();
    primary[0].setViewport(0, vk::Viewport(0, 0, 1, 1, 0, 1));
    rendering.flags = vk::RenderingFlagBits::eResuming;
    primary[0].beginRendering(rendering);
    primary[0].endRendering();
    primary[0].end();

    // Check cross-buffer recording legality too. CDL currently splits queue
    // submissions per command buffer, so this pair is not submitted here.
    rendering.flags = vk::RenderingFlagBits::eSuspending;
    primary[1].begin({});
    primary[1].beginRendering(rendering);
    primary[1].endRendering();
    primary[1].end();
    rendering.flags = vk::RenderingFlagBits::eResuming;
    primary[2].begin({});
    primary[2].setViewport(0, vk::Viewport(0, 0, 1, 1, 0, 1));
    primary[2].beginRendering(rendering);
    primary[2].endRendering();
    primary[2].end();
    queue.submit(vk::SubmitInfo({}, {}, *primary[0]));
    queue.waitIdle();
    for (const auto& error : errors) ADD_FAILURE() << error;
}

INSTANTIATE_TEST_SUITE_P(SyncAfterCommands, CoreMarkerRendering, testing::Values(false, true));
