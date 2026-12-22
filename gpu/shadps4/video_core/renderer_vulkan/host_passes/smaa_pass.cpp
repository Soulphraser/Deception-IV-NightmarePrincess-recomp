// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/host_passes/smaa_pass.h"

#include <cstring>

#include "common/assert.h"
#include "core/emulator_settings.h"
#include "video_core/host_shaders/fs_tri_vert.h"
#include "video_core/host_shaders/smaa_blend_frag.h"
#include "video_core/host_shaders/smaa_edges_frag.h"
#include "video_core/host_shaders/smaa_weights_frag.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

// SMAA's precomputed area and search textures (MIT, third_party/smaa).
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"

#include <vk_mem_alloc.h>

namespace Vulkan::HostPasses {

namespace {

constexpr vk::ImageSubresourceRange kColor = {
    .aspectMask = vk::ImageAspectFlagBits::eColor,
    .levelCount = 1,
    .layerCount = 1,
};

struct PushConstants {
    float rt_metrics[4];
    u32 hdr;
    u32 srgb_input;
};

} // namespace

SmaaPass::~SmaaPass() {
    for (Target* t : {&area, &search, &edges, &weights, &output}) {
        Destroy(*t);
    }
}

void SmaaPass::Destroy(Target& t) {
    if (t.view) {
        device.destroyImageView(t.view);
    }
    if (t.image) {
        vmaDestroyImage(allocator, t.image, t.allocation);
    }
    t = {};
}

SmaaPass::Target SmaaPass::MakeImage(vk::Format format, vk::Extent2D extent, vk::ImageUsageFlags usage,
                                     const char* name) {
    const VkImageCreateInfo image_ci = static_cast<VkImageCreateInfo>(vk::ImageCreateInfo{
        .imageType = vk::ImageType::e2D,
        .format = format,
        .extent = {extent.width, extent.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = usage,
    });
    const VmaAllocationCreateInfo alloc_ci{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    Target t{};
    VkImage image{};
    const VkResult result = vmaCreateImage(allocator, &image_ci, &alloc_ci, &image, &t.allocation, nullptr);
    ASSERT_MSG(result == VK_SUCCESS, "Failed allocating the SMAA image {}: {}", name,
               vk::to_string(vk::Result{result}));
    t.image = vk::Image{image};
    SetObjectName(device, t.image, name);
    t.view = Check<"create smaa view">(device.createImageView({
        .image = t.image,
        .viewType = vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange = kColor,
    }));
    return t;
}

// Three full-screen-triangle pipelines over one layout: three sampled images, pushed per draw.
void SmaaPass::Create(vk::Device device_, VmaAllocator allocator_) {
    device = device_;
    allocator = allocator_;
    std::array<vk::DescriptorSetLayoutBinding, 3> bindings{};
    for (u32 i = 0; i < bindings.size(); ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                       .descriptorCount = 1,
                       .stageFlags = vk::ShaderStageFlagBits::eFragment};
    }
    desc_set_layout = Check<"create smaa descriptor set layout">(device.createDescriptorSetLayoutUnique({
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    }));
    const vk::PushConstantRange push_constants{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    pipeline_layout = Check<"create smaa pipeline layout">(device.createPipelineLayoutUnique({
        .setLayoutCount = 1U,
        .pSetLayouts = &*desc_set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_constants,
    }));

    const auto vs_module = CompileSPV(FS_TRI_VERT, device);
    ASSERT(vs_module);
    const std::array<std::span<const u32>, 3> fragments{SMAA_EDGES_FRAG, SMAA_WEIGHTS_FRAG, SMAA_BLEND_FRAG};
    const std::array formats{kEdgesFormat, kWeightsFormat, kOutputFormat};
    for (size_t pass = 0; pass < pipelines.size(); ++pass) {
        const auto fs_module = CompileSPV(fragments[pass], device);
        ASSERT(fs_module);
        const std::array stages{
            vk::PipelineShaderStageCreateInfo{
                .stage = vk::ShaderStageFlagBits::eVertex, .module = vs_module, .pName = "main"},
            vk::PipelineShaderStageCreateInfo{
                .stage = vk::ShaderStageFlagBits::eFragment, .module = fs_module, .pName = "main"},
        };
        const vk::PipelineRenderingCreateInfo rendering_ci{
            .colorAttachmentCount = 1,
            .pColorAttachmentFormats = &formats[pass],
        };
        const vk::PipelineVertexInputStateCreateInfo vertex_input{};
        const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
            .topology = vk::PrimitiveTopology::eTriangleList,
        };
        const vk::PipelineViewportStateCreateInfo viewport_info{.viewportCount = 1, .scissorCount = 1};
        const vk::PipelineRasterizationStateCreateInfo raster{
            .polygonMode = vk::PolygonMode::eFill,
            .cullMode = vk::CullModeFlagBits::eBack,
            .frontFace = vk::FrontFace::eClockwise,
            .lineWidth = 1.0f,
        };
        const vk::PipelineMultisampleStateCreateInfo multisampling{
            .rasterizationSamples = vk::SampleCountFlagBits::e1,
        };
        const vk::PipelineColorBlendAttachmentState attachment{
            .blendEnable = false,
            .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                              vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
        };
        const vk::PipelineColorBlendStateCreateInfo blending{
            .attachmentCount = 1,
            .pAttachments = &attachment,
        };
        const std::array dynamic_states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        const vk::PipelineDynamicStateCreateInfo dynamic_info{
            .dynamicStateCount = dynamic_states.size(),
            .pDynamicStates = dynamic_states.data(),
        };
        pipelines[pass] = Check<"create smaa pipeline">(device.createGraphicsPipelineUnique(
            {}, vk::GraphicsPipelineCreateInfo{
                    .pNext = &rendering_ci,
                    .stageCount = stages.size(),
                    .pStages = stages.data(),
                    .pVertexInputState = &vertex_input,
                    .pInputAssemblyState = &input_assembly,
                    .pViewportState = &viewport_info,
                    .pRasterizationState = &raster,
                    .pMultisampleState = &multisampling,
                    .pColorBlendState = &blending,
                    .pDynamicState = &dynamic_info,
                    .layout = *pipeline_layout,
                }));
        device.destroyShaderModule(fs_module);
    }
    device.destroyShaderModule(vs_module);

    const vk::SamplerCreateInfo linear{
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        .maxLod = 0.0f,
    };
    linear_sampler = Check<"create smaa sampler">(device.createSamplerUnique(linear));
    vk::SamplerCreateInfo point = linear;
    point.magFilter = point.minFilter = vk::Filter::eNearest;
    point_sampler = Check<"create smaa point sampler">(device.createSamplerUnique(point));

    const auto lookup_usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    area = MakeImage(vk::Format::eR8G8Unorm, {AREATEX_WIDTH, AREATEX_HEIGHT}, lookup_usage, "SMAA area");
    search = MakeImage(vk::Format::eR8Unorm, {SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT}, lookup_usage, "SMAA search");
}

// The area and search textures, copied in once through a staging buffer freed after that frame.
void SmaaPass::UploadLookupTextures(vk::CommandBuffer cmdbuf, Scheduler& scheduler) {
    const size_t area_bytes = sizeof(areaTexBytes), search_bytes = sizeof(searchTexBytes);
    const VkBufferCreateInfo buffer_ci = static_cast<VkBufferCreateInfo>(vk::BufferCreateInfo{
        .size = area_bytes + search_bytes,
        .usage = vk::BufferUsageFlagBits::eTransferSrc,
    });
    const VmaAllocationCreateInfo alloc_ci{
        .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    VkBuffer buffer{};
    VmaAllocation allocation{};
    VmaAllocationInfo info{};
    const VkResult result = vmaCreateBuffer(allocator, &buffer_ci, &alloc_ci, &buffer, &allocation, &info);
    ASSERT_MSG(result == VK_SUCCESS, "Failed allocating the SMAA staging buffer: {}",
               vk::to_string(vk::Result{result}));
    std::memcpy(info.pMappedData, areaTexBytes, area_bytes);
    std::memcpy(static_cast<u8*>(info.pMappedData) + area_bytes, searchTexBytes, search_bytes);
    vmaFlushAllocation(allocator, allocation, 0, VK_WHOLE_SIZE);

    std::array<vk::ImageMemoryBarrier2, 2> to_copy{};
    for (int i = 0; i < 2; ++i) {
        to_copy[i] = {.srcStageMask = vk::PipelineStageFlagBits2::eNone,
                      .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                      .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                      .oldLayout = vk::ImageLayout::eUndefined,
                      .newLayout = vk::ImageLayout::eTransferDstOptimal,
                      .image = i ? search.image : area.image,
                      .subresourceRange = kColor};
    }
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 2, .pImageMemoryBarriers = to_copy.data()});
    const vk::ImageSubresourceLayers layers{.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1};
    cmdbuf.copyBufferToImage(vk::Buffer{buffer}, area.image, vk::ImageLayout::eTransferDstOptimal,
                             vk::BufferImageCopy{.bufferOffset = 0,
                                                 .imageSubresource = layers,
                                                 .imageExtent = {AREATEX_WIDTH, AREATEX_HEIGHT, 1}});
    cmdbuf.copyBufferToImage(vk::Buffer{buffer}, search.image, vk::ImageLayout::eTransferDstOptimal,
                             vk::BufferImageCopy{.bufferOffset = area_bytes,
                                                 .imageSubresource = layers,
                                                 .imageExtent = {SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1}});
    std::array<vk::ImageMemoryBarrier2, 2> to_read{};
    for (int i = 0; i < 2; ++i) {
        to_read[i] = {.srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
                      .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                      .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                      .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
                      .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                      .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                      .image = i ? search.image : area.image,
                      .subresourceRange = kColor};
    }
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 2, .pImageMemoryBarriers = to_read.data()});
    scheduler.DeferOperation([allocator = allocator, buffer, allocation] {
        vmaDestroyBuffer(allocator, buffer, allocation);
    });
    lookup_uploaded = true;
}

// One pass: `target` from Undefined (its last reader is done) to attachment, the draw, then to
// shader read for the next pass or the post process pass.
void SmaaPass::Draw(vk::CommandBuffer cmdbuf, int pass, const Target& target, bool clear,
                    const std::array<vk::DescriptorImageInfo, 3>& images, const void* push) {
    const vk::ImageMemoryBarrier2 pre_barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .srcAccessMask = vk::AccessFlagBits2::eNone,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = target.image,
        .subresourceRange = kColor,
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &pre_barrier});
    std::array<vk::WriteDescriptorSet, 3> writes{};
    for (u32 i = 0; i < writes.size(); ++i) {
        writes[i] = {.dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                     .pImageInfo = &images[i]};
    }
    const vk::RenderingAttachmentInfo attachment{
        .imageView = target.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearValue{vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 0.0f}}},
    };
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines[pass]);
    cmdbuf.setViewport(0, vk::Viewport{.width = float(size.width),
                                       .height = float(size.height),
                                       .minDepth = 0.0f,
                                       .maxDepth = 1.0f});
    cmdbuf.setScissor(0, vk::Rect2D{.extent = size});
    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, *pipeline_layout, 0, writes);
    cmdbuf.pushConstants(*pipeline_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(PushConstants), push);
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = {.extent = size},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    cmdbuf.draw(3, 1, 0, 0);
    cmdbuf.endRendering();
    const vk::ImageMemoryBarrier2 post_barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
        .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .image = target.image,
        .subresourceRange = kColor,
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &post_barrier});
}

vk::ImageView SmaaPass::Render(vk::CommandBuffer cmdbuf, Scheduler& scheduler, vk::ImageView input,
                               vk::Extent2D input_size, bool hdr, bool srgb_input) {
    if (!lookup_uploaded) {
        UploadLookupTextures(cmdbuf, scheduler);
    }
    if (!output.image || size != input_size) {
        if (output.image) { // the previous frame's passes may still read them
            scheduler.DeferOperation([device = device, allocator = allocator, old = std::array{edges, weights, output}] {
                for (const Target& t : old) {
                    device.destroyImageView(t.view);
                    vmaDestroyImage(allocator, t.image, t.allocation);
                }
            });
        }
        const auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
        edges = MakeImage(kEdgesFormat, input_size, usage, "SMAA edges");
        weights = MakeImage(kWeightsFormat, input_size, usage, "SMAA weights");
        output = MakeImage(kOutputFormat, input_size, usage, "SMAA output");
        size = input_size;
    }

    if (EmulatorSettings.IsVkHostMarkersEnabled()) {
        cmdbuf.beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{.pLabelName = "Host/SMAA"});
    }
    const PushConstants push{
        .rt_metrics = {1.0f / float(size.width), 1.0f / float(size.height), float(size.width), float(size.height)},
        .hdr = hdr ? 1u : 0u,
        .srgb_input = srgb_input ? 1u : 0u,
    };
    const auto read = vk::ImageLayout::eShaderReadOnlyOptimal;
    const vk::DescriptorImageInfo picture{.sampler = *linear_sampler, .imageView = input, .imageLayout = read};
    const vk::DescriptorImageInfo edges_info{.sampler = *linear_sampler, .imageView = edges.view, .imageLayout = read};
    const vk::DescriptorImageInfo area_info{.sampler = *linear_sampler, .imageView = area.view, .imageLayout = read};
    const vk::DescriptorImageInfo search_info{.sampler = *point_sampler, .imageView = search.view, .imageLayout = read};
    const vk::DescriptorImageInfo weights_info{.sampler = *linear_sampler, .imageView = weights.view, .imageLayout = read};
    Draw(cmdbuf, 0, edges, true, {picture, picture, picture}, &push);
    Draw(cmdbuf, 1, weights, true, {edges_info, area_info, search_info}, &push);
    Draw(cmdbuf, 2, output, false, {picture, weights_info, picture}, &push);
    if (EmulatorSettings.IsVkHostMarkersEnabled()) {
        cmdbuf.endDebugUtilsLabelEXT();
    }
    return output.view;
}

} // namespace Vulkan::HostPasses
