// SPDX-License-Identifier: GPL-2.0-or-later
// deception: SMAA 1x over the game's picture at its own size (key anti_aliasing=smaa), before the
// post process pass scales it to the window, as FxaaPass: edge detection, blending weights and
// neighbourhood blending (host_shaders/smaa.frag), the last into a float image this pass owns, in
// linear light (PQ with HDR), which the post process pass then reads in place of the game's image.
#pragma once

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace Vulkan {
class Scheduler;
} // namespace Vulkan

namespace Vulkan::HostPasses {

class SmaaPass {
public:
    ~SmaaPass();

    void Create(vk::Device device, VmaAllocator allocator);

    /// Anti-aliases `input` (in ShaderReadOnlyOptimal, of `input_size`) and returns the view of
    /// this pass's output, in ShaderReadOnlyOptimal with its writes visible to fragment reads,
    /// holding linear values (no sRGB decoding left to do).
    vk::ImageView Render(vk::CommandBuffer cmdbuf, Scheduler& scheduler, vk::ImageView input,
                         vk::Extent2D input_size, bool hdr, bool srgb_input);

private:
    struct Target {
        vk::Image image{};
        vk::ImageView view{};
        VmaAllocation allocation{};
    };
    Target MakeImage(vk::Format format, vk::Extent2D extent, vk::ImageUsageFlags usage, const char* name);
    void Destroy(Target& target);
    void UploadLookupTextures(vk::CommandBuffer cmdbuf, Scheduler& scheduler);
    void Draw(vk::CommandBuffer cmdbuf, int pass, const Target& target, bool clear,
              const std::array<vk::DescriptorImageInfo, 3>& images, const void* push);

    static constexpr vk::Format kEdgesFormat = vk::Format::eR8G8Unorm;
    static constexpr vk::Format kWeightsFormat = vk::Format::eR8G8B8A8Unorm;
    static constexpr vk::Format kOutputFormat = vk::Format::eR16G16B16A16Sfloat;

    vk::Device device{};
    VmaAllocator allocator{};
    std::array<vk::UniquePipeline, 3> pipelines{};
    vk::UniquePipelineLayout pipeline_layout{};
    vk::UniqueDescriptorSetLayout desc_set_layout{};
    vk::UniqueSampler linear_sampler{};
    vk::UniqueSampler point_sampler{};
    Target area{}, search{};
    bool lookup_uploaded = false;
    Target edges{}, weights{}, output{};
    vk::Extent2D size{};
};

} // namespace Vulkan::HostPasses
