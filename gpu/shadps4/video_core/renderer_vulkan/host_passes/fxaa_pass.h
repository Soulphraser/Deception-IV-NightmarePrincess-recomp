// SPDX-License-Identifier: GPL-2.0-or-later
// deception: FXAA over the game's picture at its own size (key anti_aliasing), before the post
// process pass scales it to the window. Draws into a float image this pass owns, in linear light
// (PQ with HDR), which the post process pass then reads in place of the game's image.
#pragma once

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace Vulkan {
class Scheduler;
} // namespace Vulkan

namespace Vulkan::HostPasses {

class FxaaPass {
public:
    ~FxaaPass();

    void Create(vk::Device device, VmaAllocator allocator);

    /// Anti-aliases `input` (in ShaderReadOnlyOptimal, of `input_size`) into this pass's image and
    /// returns that image's view, in ShaderReadOnlyOptimal with its writes visible to fragment
    /// reads. The view holds linear values (no sRGB decoding left to do).
    vk::ImageView Render(vk::CommandBuffer cmdbuf, Scheduler& scheduler, vk::ImageView input,
                         vk::Extent2D input_size, bool hdr, bool srgb_input);

private:
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;

    vk::Device device{};
    VmaAllocator allocator{};
    vk::UniquePipeline pipeline{};
    vk::UniquePipelineLayout pipeline_layout{};
    vk::UniqueDescriptorSetLayout desc_set_layout{};
    vk::UniqueSampler sampler{};
    vk::Image image{};
    vk::ImageView image_view{};
    VmaAllocation allocation{};
    vk::Extent2D size{};
};

} // namespace Vulkan::HostPasses
