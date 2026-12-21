// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cstdio>
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/texture_cache/sampler.h"

#include "deception_settings.h"

namespace VideoCore {

Sampler::Sampler(const Vulkan::Instance& instance, const AmdGpu::Sampler& sampler,
                 const AmdGpu::BorderColorBuffer border_color_base, const bool is_depth, float extra_lod_bias) {
    using namespace Vulkan;
    // deception: anisotropic_filtering (settings.ini, read at start) raises mipmapped, filtered
    // non-depth samplers to at least that ratio; depth compares and unfiltered or mip-less reads
    // (render targets, look-up tables) keep the game's own.
    const int forced_aniso = DeceptionSettings::Get().startup_anisotropy;
    const bool force_aniso = forced_aniso > 1 && !is_depth &&
                             sampler.mip_filter.Value() != AmdGpu::MipFilter::None &&
                             (sampler.xy_min_filter.Value() == AmdGpu::Filter::Bilinear ||
                              sampler.xy_min_filter.Value() == AmdGpu::Filter::AnisoLinear);
    const bool anisotropy_enable = instance.IsAnisotropicFilteringSupported() &&
                                   (force_aniso || AmdGpu::IsAnisoFilter(sampler.xy_mag_filter) ||
                                    AmdGpu::IsAnisoFilter(sampler.xy_min_filter));
    const float wanted_aniso =
        force_aniso ? std::max(sampler.MaxAniso(), float(forced_aniso)) : sampler.MaxAniso();
    const float max_anisotropy =
        anisotropy_enable ? std::clamp(wanted_aniso, 1.0f, instance.MaxSamplerAnisotropy()) : 1.0f;
    // deception: the first samplers in the log, to see what the setting changes (the game's own
    // filters and ratio, and what is used).
    if (forced_aniso > 1) {
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 24)
            std::printf("Renderer: sampler min %d mag %d mip %d depth %d, game's anisotropy %.0fx -> %.0fx%s\n",
                        int(sampler.xy_min_filter.Value()), int(sampler.xy_mag_filter.Value()),
                        int(sampler.mip_filter.Value()), int(is_depth), sampler.MaxAniso(), max_anisotropy,
                        force_aniso ? " (forced)" : "");
    }
    auto border_color = LiverpoolToVK::BorderColor(sampler.border_color_type);
    if (border_color == vk::BorderColor::eFloatCustomEXT &&
        !instance.IsCustomBorderColorSupported()) {
        LOG_WARNING(Render_Vulkan, "Custom border color is not supported, falling back to black");
        border_color = vk::BorderColor::eFloatOpaqueBlack;
    }

    const auto custom_color = [&]() -> std::optional<vk::SamplerCustomBorderColorCreateInfoEXT> {
        if (border_color == vk::BorderColor::eFloatCustomEXT) {
            const auto border_color_index = sampler.border_color_ptr.Value();
            const auto border_color_buffer = border_color_base.Address<std::array<float, 4>*>();
            const auto custom_border_color_array = border_color_buffer[border_color_index];

            const vk::SamplerCustomBorderColorCreateInfoEXT ret{
                .customBorderColor =
                    vk::ClearColorValue{
                        .float32 = custom_border_color_array,
                    },
                .format = vk::Format::eR32G32B32A32Sfloat,
            };
            return ret;
        } else {
            return std::nullopt;
        }
    }();

    const vk::SamplerCreateInfo sampler_ci = {
        .pNext = custom_color ? &*custom_color : nullptr,
        .magFilter = LiverpoolToVK::Filter(sampler.xy_mag_filter),
        .minFilter = LiverpoolToVK::Filter(sampler.xy_min_filter),
        .mipmapMode = LiverpoolToVK::MipFilter(sampler.mip_filter),
        .addressModeU = LiverpoolToVK::ClampMode(sampler.clamp_x),
        .addressModeV = LiverpoolToVK::ClampMode(sampler.clamp_y),
        .addressModeW = LiverpoolToVK::ClampMode(sampler.clamp_z),
        .mipLodBias = std::clamp(sampler.LodBias() + extra_lod_bias, -instance.MaxSamplerLodBias(),
                                 instance.MaxSamplerLodBias()),
        .anisotropyEnable = anisotropy_enable,
        .maxAnisotropy = max_anisotropy,
        // GCN compares per instruction; a plain read of a compare sampler is undefined in Vulkan.
        .compareEnable = is_depth,
        .compareOp = LiverpoolToVK::DepthCompare(sampler.depth_compare_func),
        .minLod = sampler.MinLod(),
        .maxLod = sampler.MaxLod(),
        .borderColor = border_color,
        .unnormalizedCoordinates = false, // Handled in shader due to Vulkan limitations.
    };
    auto [sampler_result, smplr] = instance.GetDevice().createSamplerUnique(sampler_ci);
    ASSERT_MSG(sampler_result == vk::Result::eSuccess, "Failed to create sampler: {}",
               vk::to_string(sampler_result));
    handle = std::move(smplr);
}

Sampler::~Sampler() = default;

} // namespace VideoCore
