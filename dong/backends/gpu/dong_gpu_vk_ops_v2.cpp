#include "dong_gpu_vk_ops_v2.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <unordered_map>

namespace dong::gpu_backend::v2 {

namespace {

constexpr size_t kMaxDrawBindingsV2 = 16u;

VkFormat toVkFormat(DongGpuTextureFormatV2 fmt) noexcept {
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  return VK_FORMAT_R8G8B8A8_UNORM;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case DongGpuTextureFormatV2::RG16_UINT:    return VK_FORMAT_R16G16_UINT;
        case DongGpuTextureFormatV2::R8_UNORM:     return VK_FORMAT_R8_UNORM;
        case DongGpuTextureFormatV2::RG8_UNORM:    return VK_FORMAT_R8G8_UNORM;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  return VK_FORMAT_B8G8R8A8_UNORM;
    }
    return VK_FORMAT_R8G8B8A8_UNORM;
}

size_t bytesPerPixel(DongGpuTextureFormatV2 fmt) noexcept {
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  return 4u;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: return 8u;
        case DongGpuTextureFormatV2::RG16_UINT:    return 4u;
        case DongGpuTextureFormatV2::R8_UNORM:     return 1u;
        case DongGpuTextureFormatV2::RG8_UNORM:    return 2u;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  return 4u;
    }
    return 4u;
}

VkDescriptorType toVkDescriptorType(DongGpuBindingKindV2 kind) noexcept {
    switch (kind) {
        case DONG_GPU_BINDING_KIND_CONSTANT_BUFFER: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case DONG_GPU_BINDING_KIND_BUFFER:          return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case DONG_GPU_BINDING_KIND_TEXTURE:         return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        case DONG_GPU_BINDING_KIND_SAMPLER:         return VK_DESCRIPTOR_TYPE_SAMPLER;
        default:                                    return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
}

VkShaderStageFlags toVkStageFlags(uint8_t mask) noexcept {
    VkShaderStageFlags flags = 0;
    if (mask & 0x01u) flags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (mask & 0x02u) flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (mask & 0x04u) flags |= VK_SHADER_STAGE_COMPUTE_BIT;
    return flags;
}

uint32_t findMemoryType(const VkPhysicalDeviceMemoryProperties& props,
                        uint32_t type_bits,
                        VkMemoryPropertyFlags required) noexcept {
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & required) == required) {
            return i;
        }
    }
    return UINT32_MAX;
}

void cmdTransitionImage(VkCommandBuffer cmd, VkImage image,
                        VkImageLayout old_layout, VkImageLayout new_layout,
                        VkAccessFlags src_access, VkAccessFlags dst_access,
                        VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage,
                        uint32_t base_mip = 0u, uint32_t mip_count = 1u) noexcept {
    if (old_layout == new_layout) return;
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = base_mip;
    barrier.subresourceRange.levelCount = mip_count;
    barrier.subresourceRange.layerCount = 1u;
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
}

void layoutAccessAndStage(VkImageLayout layout, VkAccessFlags& access, VkPipelineStageFlags& stage) noexcept {
    switch (layout) {
        case VK_IMAGE_LAYOUT_UNDEFINED:
            access = 0u;
            stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
            break;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            access = VK_ACCESS_TRANSFER_WRITE_BIT;
            stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            break;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            access = VK_ACCESS_TRANSFER_READ_BIT;
            stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            break;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            access = VK_ACCESS_SHADER_READ_BIT;
            stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
            break;
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            break;
        default:
            access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            break;
    }
}

void transitionTracked(VkCommandBuffer cmd, VkImage image, VkImageLayout& current, VkImageLayout next,
                       uint32_t base_mip = 0u, uint32_t mip_count = 1u) noexcept {
    if (current == next) return;
    VkAccessFlags sa = 0, da = 0;
    VkPipelineStageFlags ss = 0, ds = 0;
    layoutAccessAndStage(current, sa, ss);
    layoutAccessAndStage(next, da, ds);
    cmdTransitionImage(cmd, image, current, next, sa, da, ss, ds, base_mip, mip_count);
    current = next;
}

uint32_t computeMipLevels(uint32_t width, uint32_t height) noexcept {
    uint32_t dim = std::max(width, height);
    uint32_t levels = 1u;
    while (dim > 1u) {
        dim >>= 1u;
        ++levels;
    }
    return levels;
}

size_t alignUp(size_t value, size_t alignment) noexcept {
    if (alignment <= 1u) return value;
    return (value + alignment - 1u) & ~(alignment - 1u);
}

VkDeviceSize alignUpVk(VkDeviceSize value, VkDeviceSize alignment) noexcept {
    if (alignment <= 1u) return value;
    return (value + alignment - 1u) & ~(alignment - 1u);
}

bool hasExtension(const std::vector<VkExtensionProperties>& exts, const char* name) noexcept {
    if (!name) return false;
    for (const auto& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

int scorePhysicalDevice(VkPhysicalDeviceType type, bool prefer_software) noexcept {
    if (prefer_software) {
        switch (type) {
            case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 100;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 50;
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 40;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 30;
            default:                                     return 10;
        }
    }
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 100;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 80;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 60;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 40;
        default:                                     return 10;
    }
}

// ABI-identical local platform surface creation structs (zero X11/Wayland/Android/Win32 header deps).
#if defined(_WIN32)
constexpr VkStructureType kVkStructureTypeWin32SurfaceCreateInfoKHR =
    static_cast<VkStructureType>(1000009000);

struct DongVkWin32SurfaceCreateInfoKHR {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           hinstance;
    void*           hwnd;
};

using PFN_DongCreateWin32SurfaceKHR = VkResult(VKAPI_PTR*)(
    VkInstance, const DongVkWin32SurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
#elif !defined(__APPLE__)
constexpr VkStructureType kVkStructureTypeXlibSurfaceCreateInfoKHR =
    static_cast<VkStructureType>(1000004000);
constexpr VkStructureType kVkStructureTypeWaylandSurfaceCreateInfoKHR =
    static_cast<VkStructureType>(1000006000);
constexpr VkStructureType kVkStructureTypeAndroidSurfaceCreateInfoKHR =
    static_cast<VkStructureType>(1000008000);

struct DongVkXlibSurfaceCreateInfoKHR {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           dpy;
    unsigned long   window;
};

struct DongVkWaylandSurfaceCreateInfoKHR {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           display;
    void*           surface;
};

struct DongVkAndroidSurfaceCreateInfoKHR {
    VkStructureType sType;
    const void*     pNext;
    VkFlags         flags;
    void*           window;
};

using PFN_DongCreateXlibSurfaceKHR = VkResult(VKAPI_PTR*)(
    VkInstance, const DongVkXlibSurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
using PFN_DongCreateWaylandSurfaceKHR = VkResult(VKAPI_PTR*)(
    VkInstance, const DongVkWaylandSurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
using PFN_DongCreateAndroidSurfaceKHR = VkResult(VKAPI_PTR*)(
    VkInstance, const DongVkAndroidSurfaceCreateInfoKHR*, const VkAllocationCallbacks*, VkSurfaceKHR*);
#endif

struct alignas(16) Scene3DUniformsV2 {
    float mvp[16];
    float model[16];
    float color[4];
    float highlight[4];
};
static_assert(sizeof(Scene3DUniformsV2) == 160u, "Scene3DUniformsV2 must be 160 bytes");

void applyVulkanClipFix(const float in_mvp[16], float out_mvp[16]) noexcept {
    for (int col = 0; col < 4; ++col) {
        const float x = in_mvp[col * 4 + 0];
        const float y = in_mvp[col * 4 + 1];
        const float z = in_mvp[col * 4 + 2];
        const float w = in_mvp[col * 4 + 3];
        out_mvp[col * 4 + 0] = x;
        out_mvp[col * 4 + 1] = -y;
        out_mvp[col * 4 + 2] = 0.5f * z + 0.5f * w;
        out_mvp[col * 4 + 3] = w;
    }
}

void setIdentityMat4(float out_m[16]) noexcept {
    std::memset(out_m, 0, sizeof(float) * 16u);
    out_m[0] = out_m[5] = out_m[10] = out_m[15] = 1.0f;
}

} // namespace

struct VulkanOpsV2::Impl {
    // =========================================================================
    // Slab / Block VkDeviceMemory Sub-Allocator
    // Linear buffers and optimal images use disjoint SlabBlocks so
    // bufferImageGranularity conflicts cannot occur under any packing pattern.
    // =========================================================================
    struct MemSlice {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
        void* mapped = nullptr;
        uint32_t block_id = UINT32_MAX; // UINT32_MAX = dedicated vkAllocateMemory
        bool dedicated_mapped = false;
    };

    struct SlabFreeRange {
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
    };

    struct SlabBlock {
        uint32_t block_id = 0;
        uint32_t memory_type_index = 0;
        bool is_optimal_image = false;
        bool host_visible = false;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped_base = nullptr;
        VkDeviceSize capacity = 0;
        uint32_t live_allocations = 0;
        std::vector<SlabFreeRange> free_ranges;
    };

    struct BufferObj {
        VkBuffer buffer = VK_NULL_HANDLE;
        MemSlice mem{};
        size_t size = 0;
        bool device_local_only = false;
    };

    struct TextureObj {
        VkImage image = VK_NULL_HANDLE;
        MemSlice mem{};
        VkImageView view = VK_NULL_HANDLE;
        VkImageView fb_view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mip_levels = 1u;
        DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM;
        VkFormat vk_format = VK_FORMAT_R8G8B8A8_UNORM;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        bool render_target = false;
        bool mipmaps_dirty = false;
        bool dirty_for_shader_read = false;
        bool external_image = false;
        bool owns_view = true;
        uint64_t external_native_handle = 0;
        DongGpuExternalReleaseFnV2 release_cb = nullptr;
        void* release_user_data = nullptr;
    };

    struct PipelineObj {
        VkShaderModule vs = VK_NULL_HANDLE;
        VkShaderModule fs = VK_NULL_HANDLE;
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::vector<DongGpuShaderBindingDescV2> bindings;
    };

    struct SubmissionSlot {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        std::vector<VkDescriptorPool> desc_pools;
        size_t active_desc_pool = 0;
        std::vector<BufferObj> staging_bufs;
        BufferObj transient_staging{};
        size_t transient_staging_used = 0;
        BufferObj transient_ubo{};
        size_t transient_ubo_used = 0;
        VkPipeline bound_graphics_pipeline = VK_NULL_HANDLE;
        bool has_pending_buffer_transfers = false;
        uint64_t fence_value = 0;
        bool recording = false;
    };

    struct PresentFrameSlot {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore acquire_sem = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool submitted = false;
    };

    struct DeferredDestroy {
        uint64_t fence_value = 0;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkImage image = VK_NULL_HANDLE;
        MemSlice mem{};
        VkImageView view = VK_NULL_HANDLE;
        VkImageView extra_view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VkShaderModule vs = VK_NULL_HANDLE;
        VkShaderModule fs = VK_NULL_HANDLE;
        DongGpuExternalReleaseFnV2 external_release_cb = nullptr;
        void* external_release_user = nullptr;
        uint64_t external_native_handle = 0;
    };

    VulkanOpsV2Config cfg{};
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties mem_props{};
    VkPhysicalDeviceLimits limits{};
    bool anisotropy_supported = false;
    float max_anisotropy = 1.0f;
    VkFormat scene3d_depth_format = VK_FORMAT_D32_SFLOAT;
    bool vsync = true;
    uint32_t queue_family = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VkPipelineCache pipeline_cache = VK_NULL_HANDLE;

    VkRenderPass rp_clear_rgba8 = VK_NULL_HANDLE;
    VkRenderPass rp_load_rgba8 = VK_NULL_HANDLE;
    VkRenderPass rp_clear_bgra8 = VK_NULL_HANDLE;
    VkRenderPass rp_load_bgra8 = VK_NULL_HANDLE;
    VkRenderPass rp_clear_rgba16f = VK_NULL_HANDLE;
    VkRenderPass rp_load_rgba16f = VK_NULL_HANDLE;

    uint64_t next_handle = 1;
    uint64_t next_fence = 1;
    uint64_t completed_fence = 0;
    uint64_t last_submitted_fence = 0;
    uint64_t queue_submit_count = 0;

    uint32_t next_slab_block_id = 1u;
    std::vector<SlabBlock> slab_blocks;
    size_t active_sub_allocations = 0;
    size_t active_dedicated_allocations = 0;

    std::unordered_map<DongGpuHandleV2, BufferObj> buffers;
    std::unordered_map<DongGpuHandleV2, TextureObj> textures;
    std::unordered_map<DongGpuHandleV2, VkSampler> samplers;
    std::unordered_map<DongGpuHandleV2, PipelineObj> pipelines;
    std::vector<DongGpuHandleV2> dirty_shader_read_textures;
    std::vector<DeferredDestroy> deferred_destroys;

    std::vector<std::unique_ptr<SubmissionSlot>> free_slots;
    std::vector<std::unique_ptr<SubmissionSlot>> in_flight_slots;
    std::unique_ptr<SubmissionSlot> active_slot;

    bool in_copy_pass = false;
    bool in_render_pass = false;
    DongGpuHandleV2 active_rt = kInvalidGpuHandleV2;
    uint32_t active_rt_w = 0;
    uint32_t active_rt_h = 0;

    // Optional native surface + 2-frames-in-flight swapchain presentation state.
    bool surface_ext_enabled = false;
    bool swapchain_ext_enabled = false;
    PFN_vkDestroySurfaceKHR pfn_destroy_surface = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR pfn_get_surface_support = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR pfn_get_surface_caps = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR pfn_get_surface_formats = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR pfn_get_surface_present_modes = nullptr;
    PFN_vkCreateSwapchainKHR pfn_create_swapchain = nullptr;
    PFN_vkDestroySwapchainKHR pfn_destroy_swapchain = nullptr;
    PFN_vkGetSwapchainImagesKHR pfn_get_swapchain_images = nullptr;
    PFN_vkAcquireNextImageKHR pfn_acquire_next_image = nullptr;
    PFN_vkQueuePresentKHR pfn_queue_present = nullptr;

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
    uint32_t swapchain_w = 0;
    uint32_t swapchain_h = 0;
    uint32_t swapchain_requested_w = 0;
    uint32_t swapchain_requested_h = 0;
    bool swapchain_needs_recreate = false;
    std::vector<VkImage> swapchain_images;
    std::vector<VkSemaphore> present_done_sems;
    PresentFrameSlot present_frames[kVulkanFramesInFlightV2]{};
    uint32_t present_frame_index = 0u;

    // Lazy Scene3D + HUD overlay rendering resources.
    bool scene3d_initialized = false;
    VkRenderPass rp_scene3d_depth = VK_NULL_HANDLE;
    VkShaderModule scene3d_vs = VK_NULL_HANDLE;
    VkShaderModule scene3d_fs = VK_NULL_HANDLE;
    VkDescriptorSetLayout scene3d_dsl = VK_NULL_HANDLE;
    VkPipelineLayout scene3d_pipe_layout = VK_NULL_HANDLE;
    VkPipeline scene3d_pipe_depth = VK_NULL_HANDLE;
    VkPipeline scene3d_pipe_floor = VK_NULL_HANDLE;
    VkPipeline scene3d_pipe_nodepth = VK_NULL_HANDLE;
    VkSampler scene3d_sampler = VK_NULL_HANDLE;

    VkImage scene3d_white_img = VK_NULL_HANDLE;
    MemSlice scene3d_white_mem{};
    VkImageView scene3d_white_view = VK_NULL_HANDLE;
    bool scene3d_white_uploaded = false;

    VkImage scene3d_depth_img = VK_NULL_HANDLE;
    MemSlice scene3d_depth_mem{};
    VkImageView scene3d_depth_view = VK_NULL_HANDLE;
    uint32_t scene3d_depth_w = 0;
    uint32_t scene3d_depth_h = 0;
    VkFramebuffer scene3d_fb = VK_NULL_HANDLE;
    DongGpuHandleV2 scene3d_fb_target = kInvalidGpuHandleV2;
    VkImageView scene3d_fb_color_view = VK_NULL_HANDLE;

    bool hasPendingGpuWork() const noexcept {
        return !in_flight_slots.empty() || (active_slot && active_slot->recording);
    }

    uint64_t retireFenceTag() const noexcept {
        return (active_slot && active_slot->recording) ? next_fence : last_submitted_fence;
    }

    void markTextureDirtyForShaderRead(DongGpuHandleV2 h, TextureObj& tex) {
        if (!tex.dirty_for_shader_read && tex.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            tex.dirty_for_shader_read = true;
            dirty_shader_read_textures.push_back(h);
        }
    }

    VkRenderPass renderPassFor(VkFormat fmt, bool clear) const noexcept {
        if (fmt == VK_FORMAT_R16G16B16A16_SFLOAT) {
            return clear ? rp_clear_rgba16f : rp_load_rgba16f;
        }
        if (fmt == VK_FORMAT_B8G8R8A8_UNORM) {
            return clear ? rp_clear_bgra8 : rp_load_bgra8;
        }
        if (fmt == VK_FORMAT_R8G8B8A8_UNORM) {
            return clear ? rp_clear_rgba8 : rp_load_rgba8;
        }
        return VK_NULL_HANDLE;
    }

    // -------------------------------------------------------------------------
    // Slab / Block VkDeviceMemory Sub-Allocator Implementation
    // -------------------------------------------------------------------------
    bool allocateMemorySlice(const VkMemoryRequirements& req,
                             uint32_t mem_type_idx,
                             bool is_optimal_image,
                             bool want_host_map,
                             MemSlice& out) {
        out = {};
        if (mem_type_idx == UINT32_MAX || req.size == 0u) return false;
        const VkDeviceSize align = std::max<VkDeviceSize>(req.alignment, 16u);
        const VkDeviceSize block_target = static_cast<VkDeviceSize>(
            is_optimal_image ? std::max<size_t>(cfg.image_slab_block_bytes, 4u * 1024u * 1024u)
                             : std::max<size_t>(cfg.buffer_slab_block_bytes, 4u * 1024u * 1024u));

        // Large allocations (> 50% of slab block size) receive a dedicated allocation.
        if (req.size > (block_target / 2u)) {
            VkMemoryAllocateInfo mai{};
            mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = mem_type_idx;
            VkDeviceMemory mem = VK_NULL_HANDLE;
            if (vkAllocateMemory(device, &mai, nullptr, &mem) != VK_SUCCESS) {
                return false;
            }
            void* mapped = nullptr;
            if (want_host_map) {
                if (vkMapMemory(device, mem, 0u, req.size, 0u, &mapped) != VK_SUCCESS) {
                    vkFreeMemory(device, mem, nullptr);
                    return false;
                }
            }
            out.memory = mem;
            out.offset = 0u;
            out.size = req.size;
            out.mapped = mapped;
            out.block_id = UINT32_MAX;
            out.dedicated_mapped = (mapped != nullptr);
            ++active_dedicated_allocations;
            return true;
        }

        auto tryAllocFromBlock = [&](SlabBlock& blk) -> bool {
            for (size_t i = 0; i < blk.free_ranges.size(); ++i) {
                const VkDeviceSize r_begin = blk.free_ranges[i].offset;
                const VkDeviceSize r_end = r_begin + blk.free_ranges[i].size;
                const VkDeviceSize aligned_begin = alignUpVk(r_begin, align);
                if (aligned_begin + req.size <= r_end) {
                    const VkDeviceSize prefix = aligned_begin - r_begin;
                    const VkDeviceSize suffix = r_end - (aligned_begin + req.size);
                    if (prefix > 0u && suffix > 0u) {
                        blk.free_ranges[i] = {r_begin, prefix};
                        blk.free_ranges.insert(blk.free_ranges.begin() + static_cast<std::ptrdiff_t>(i + 1u),
                                               SlabFreeRange{aligned_begin + req.size, suffix});
                    } else if (prefix > 0u) {
                        blk.free_ranges[i] = {r_begin, prefix};
                    } else if (suffix > 0u) {
                        blk.free_ranges[i] = {aligned_begin + req.size, suffix};
                    } else {
                        blk.free_ranges.erase(blk.free_ranges.begin() + static_cast<std::ptrdiff_t>(i));
                    }
                    ++blk.live_allocations;
                    ++active_sub_allocations;
                    out.memory = blk.memory;
                    out.offset = aligned_begin;
                    out.size = req.size;
                    out.mapped = blk.mapped_base ? (static_cast<uint8_t*>(blk.mapped_base) + aligned_begin) : nullptr;
                    out.block_id = blk.block_id;
                    out.dedicated_mapped = false;
                    return true;
                }
            }
            return false;
        };

        for (auto& blk : slab_blocks) {
            if (blk.memory_type_index == mem_type_idx &&
                blk.is_optimal_image == is_optimal_image &&
                blk.host_visible == want_host_map) {
                if (tryAllocFromBlock(blk)) return true;
            }
        }

        // Allocate a new slab block and sub-allocate from offset 0.
        const VkDeviceSize alloc_cap = std::max(block_target, alignUpVk(req.size * 2u, 65536u));
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = alloc_cap;
        mai.memoryTypeIndex = mem_type_idx;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        if (vkAllocateMemory(device, &mai, nullptr, &mem) != VK_SUCCESS) {
            return false;
        }
        void* mapped_base = nullptr;
        if (want_host_map) {
            if (vkMapMemory(device, mem, 0u, alloc_cap, 0u, &mapped_base) != VK_SUCCESS) {
                vkFreeMemory(device, mem, nullptr);
                return false;
            }
        }
        SlabBlock blk{};
        blk.block_id = next_slab_block_id++;
        blk.memory_type_index = mem_type_idx;
        blk.is_optimal_image = is_optimal_image;
        blk.host_visible = want_host_map;
        blk.memory = mem;
        blk.mapped_base = mapped_base;
        blk.capacity = alloc_cap;
        blk.free_ranges.push_back({0u, alloc_cap});
        slab_blocks.push_back(std::move(blk));
        return tryAllocFromBlock(slab_blocks.back());
    }

    void freeMemorySlice(MemSlice& slice) {
        if (!slice.memory) {
            slice = {};
            return;
        }
        if (slice.block_id == UINT32_MAX) {
            if (slice.dedicated_mapped) {
                vkUnmapMemory(device, slice.memory);
            }
            vkFreeMemory(device, slice.memory, nullptr);
            if (active_dedicated_allocations > 0u) --active_dedicated_allocations;
            slice = {};
            return;
        }

        for (size_t bi = 0; bi < slab_blocks.size(); ++bi) {
            auto& blk = slab_blocks[bi];
            if (blk.block_id != slice.block_id) continue;
            if (blk.live_allocations > 0u) --blk.live_allocations;
            if (active_sub_allocations > 0u) --active_sub_allocations;

            // Insert & coalesce free range sorted by offset.
            SlabFreeRange returned{slice.offset, slice.size};
            auto pos = std::lower_bound(
                blk.free_ranges.begin(), blk.free_ranges.end(), returned.offset,
                [](const SlabFreeRange& a, VkDeviceSize off) { return a.offset < off; });
            auto it = blk.free_ranges.insert(pos, returned);

            // Merge with next neighbor if contiguous.
            auto next_it = it + 1;
            if (next_it != blk.free_ranges.end() && it->offset + it->size == next_it->offset) {
                it->size += next_it->size;
                blk.free_ranges.erase(next_it);
            }
            // Merge with previous neighbor if contiguous.
            if (it != blk.free_ranges.begin()) {
                auto prev_it = it - 1;
                if (prev_it->offset + prev_it->size == it->offset) {
                    prev_it->size += it->size;
                    blk.free_ranges.erase(it);
                }
            }

            // Keep 1 warm empty slab per (memory_type, kind); release extra completely-idle slabs.
            if (blk.live_allocations == 0u) {
                size_t empty_peers = 0u;
                for (const auto& other : slab_blocks) {
                    if (other.live_allocations == 0u &&
                        other.memory_type_index == blk.memory_type_index &&
                        other.is_optimal_image == blk.is_optimal_image &&
                        other.host_visible == blk.host_visible) {
                        ++empty_peers;
                    }
                }
                if (empty_peers > 1u) {
                    if (blk.mapped_base) vkUnmapMemory(device, blk.memory);
                    vkFreeMemory(device, blk.memory, nullptr);
                    slab_blocks.erase(slab_blocks.begin() + static_cast<std::ptrdiff_t>(bi));
                }
            }
            break;
        }
        slice = {};
    }

    void destroyAllSlabBlocks() {
        for (auto& blk : slab_blocks) {
            if (blk.mapped_base && blk.memory) {
                vkUnmapMemory(device, blk.memory);
            }
            if (blk.memory) {
                vkFreeMemory(device, blk.memory, nullptr);
            }
        }
        slab_blocks.clear();
        active_sub_allocations = 0u;
        active_dedicated_allocations = 0u;
    }

    void destroyDeferredEntry(DeferredDestroy& d) {
        if (d.framebuffer) vkDestroyFramebuffer(device, d.framebuffer, nullptr);
        if (d.extra_view) vkDestroyImageView(device, d.extra_view, nullptr);
        if (d.view) vkDestroyImageView(device, d.view, nullptr);
        if (d.image) vkDestroyImage(device, d.image, nullptr);
        if (d.pipeline) vkDestroyPipeline(device, d.pipeline, nullptr);
        if (d.pipe_layout) vkDestroyPipelineLayout(device, d.pipe_layout, nullptr);
        if (d.dsl) vkDestroyDescriptorSetLayout(device, d.dsl, nullptr);
        if (d.vs) vkDestroyShaderModule(device, d.vs, nullptr);
        if (d.fs) vkDestroyShaderModule(device, d.fs, nullptr);
        if (d.sampler) vkDestroySampler(device, d.sampler, nullptr);
        if (d.buffer) vkDestroyBuffer(device, d.buffer, nullptr);
        if (d.mem.memory) freeMemorySlice(d.mem);
        if (d.external_release_cb) {
            d.external_release_cb(d.external_release_user, d.external_native_handle);
        }
        d = {};
    }

    void reapDeferredDestroys(bool force_all) {
        size_t keep = 0;
        for (size_t i = 0; i < deferred_destroys.size(); ++i) {
            if (force_all || deferred_destroys[i].fence_value <= completed_fence) {
                destroyDeferredEntry(deferred_destroys[i]);
            } else {
                deferred_destroys[keep++] = deferred_destroys[i];
            }
        }
        deferred_destroys.resize(keep);
    }

    // Host-visible buffer (used for transient staging / readback / Scene3D UBO arena).
    bool createHostBuffer(size_t size, VkBufferUsageFlags usage, BufferObj& out) {
        out = {};
        out.size = size;
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = usage;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device, &bci, nullptr, &out.buffer) != VK_SUCCESS) {
            return false;
        }
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, out.buffer, &req);
        uint32_t mem_idx = findMemoryType(
            mem_props, req.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (mem_idx == UINT32_MAX ||
            !allocateMemorySlice(req, mem_idx, false, true, out.mem) ||
            vkBindBufferMemory(device, out.buffer, out.mem.memory, out.mem.offset) != VK_SUCCESS) {
            if (out.buffer) vkDestroyBuffer(device, out.buffer, nullptr);
            if (out.mem.memory) freeMemorySlice(out.mem);
            out = {};
            return false;
        }
        out.device_local_only = false;
        return true;
    }

    // DEVICE_LOCAL SSBO/UBO buffer: prefers ReBAR (DEVICE_LOCAL | HOST_VISIBLE | HOST_COHERENT),
    // otherwise allocates pure DEVICE_LOCAL and stages writes via CopyPass vkCmdCopyBuffer.
    bool createDeviceBuffer(size_t size, VkBufferUsageFlags usage, BufferObj& out) {
        out = {};
        out.size = size;
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device, &bci, nullptr, &out.buffer) != VK_SUCCESS) {
            return false;
        }
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, out.buffer, &req);

        uint32_t rebar_idx = UINT32_MAX;
        if (!cfg.force_staged_device_local_buffers) {
            rebar_idx = findMemoryType(
                mem_props, req.memoryTypeBits,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }

        if (rebar_idx != UINT32_MAX &&
            allocateMemorySlice(req, rebar_idx, false, true, out.mem)) {
            if (vkBindBufferMemory(device, out.buffer, out.mem.memory, out.mem.offset) == VK_SUCCESS) {
                out.device_local_only = false;
                return true;
            }
            freeMemorySlice(out.mem);
        }

        const uint32_t dev_idx = findMemoryType(
            mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (dev_idx != UINT32_MAX &&
            allocateMemorySlice(req, dev_idx, false, false, out.mem)) {
            if (vkBindBufferMemory(device, out.buffer, out.mem.memory, out.mem.offset) == VK_SUCCESS) {
                out.device_local_only = true;
                return true;
            }
            freeMemorySlice(out.mem);
        }

        vkDestroyBuffer(device, out.buffer, nullptr);
        out = {};
        return createHostBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, out);
    }

    void destroyBufferObj(BufferObj& b, bool allow_defer = false) {
        if (allow_defer && hasPendingGpuWork()) {
            DeferredDestroy d{};
            d.fence_value = retireFenceTag();
            d.buffer = b.buffer;
            d.mem = b.mem;
            deferred_destroys.push_back(d);
        } else {
            if (b.buffer) vkDestroyBuffer(device, b.buffer, nullptr);
            if (b.mem.memory) freeMemorySlice(b.mem);
        }
        b = {};
    }

    void destroyTextureObj(TextureObj& t, bool allow_defer = false) {
        VkImageView extra_v = (t.owns_view && t.fb_view && t.fb_view != t.view) ? t.fb_view : VK_NULL_HANDLE;
        VkImageView main_v = t.owns_view ? t.view : VK_NULL_HANDLE;
        VkImage owned_img = t.external_image ? VK_NULL_HANDLE : t.image;
        if (allow_defer && hasPendingGpuWork()) {
            DeferredDestroy d{};
            d.fence_value = retireFenceTag();
            d.framebuffer = t.framebuffer;
            d.view = main_v;
            d.extra_view = extra_v;
            d.image = owned_img;
            d.mem = t.mem;
            d.external_release_cb = t.release_cb;
            d.external_release_user = t.release_user_data;
            d.external_native_handle = t.external_native_handle;
            deferred_destroys.push_back(d);
        } else {
            if (t.framebuffer) vkDestroyFramebuffer(device, t.framebuffer, nullptr);
            if (extra_v) vkDestroyImageView(device, extra_v, nullptr);
            if (main_v) vkDestroyImageView(device, main_v, nullptr);
            if (owned_img) vkDestroyImage(device, owned_img, nullptr);
            if (t.mem.memory) freeMemorySlice(t.mem);
            if (t.release_cb) t.release_cb(t.release_user_data, t.external_native_handle);
        }
        t = {};
    }

    bool allocateFromSlotArena(SubmissionSlot& slot,
                               BufferObj& arena,
                               size_t& used,
                               VkBufferUsageFlags usage,
                               size_t bytes,
                               size_t alignment,
                               size_t min_capacity,
                               VkBuffer& out_buf,
                               size_t& out_offset,
                               void*& out_mapped) {
        const size_t aligned_off = alignUp(used, std::max<size_t>(alignment, 16u));
        if (arena.buffer && arena.mem.mapped && aligned_off + bytes <= arena.size) {
            out_buf = arena.buffer;
            out_offset = aligned_off;
            out_mapped = static_cast<uint8_t*>(arena.mem.mapped) + aligned_off;
            used = aligned_off + bytes;
            return true;
        }
        if (used == 0u) {
            const size_t target_cap = std::max(
                std::max(arena.size * 2u, min_capacity),
                alignUp(bytes, 65536u));
            BufferObj grown{};
            if (!createHostBuffer(target_cap, usage, grown)) {
                return false;
            }
            if (arena.buffer) {
                destroyBufferObj(arena, true);
            }
            arena = grown;
            out_buf = arena.buffer;
            out_offset = 0u;
            out_mapped = arena.mem.mapped;
            used = bytes;
            return true;
        }
        BufferObj tmp{};
        if (!createHostBuffer(bytes, usage, tmp)) {
            return false;
        }
        out_buf = tmp.buffer;
        out_offset = 0u;
        out_mapped = tmp.mem.mapped;
        slot.staging_bufs.push_back(tmp);
        return true;
    }

    void flushPendingBufferTransfers(SubmissionSlot& slot) noexcept {
        if (!slot.has_pending_buffer_transfers) return;
        VkMemoryBarrier mb{};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(slot.cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0u, 1u, &mb, 0u, nullptr, 0u, nullptr);
        slot.has_pending_buffer_transfers = false;
    }

    void flushDirtyShaderReadTextures(VkCommandBuffer cmd, DongGpuHandleV2 exclude_rt) {
        if (dirty_shader_read_textures.empty()) return;
        size_t keep = 0u;
        for (size_t i = 0; i < dirty_shader_read_textures.size(); ++i) {
            const DongGpuHandleV2 h = dirty_shader_read_textures[i];
            if (h == exclude_rt) {
                dirty_shader_read_textures[keep++] = h;
                continue;
            }
            auto it = textures.find(h);
            if (it == textures.end()) {
                continue;
            }
            auto& tex = it->second;
            tex.dirty_for_shader_read = false;
            if (tex.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                if (tex.mip_levels > 1u && tex.mipmaps_dirty) {
                    generateMipmaps(cmd, tex);
                } else {
                    transitionTracked(cmd, tex.image, tex.layout,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, tex.mip_levels);
                }
            }
        }
        dirty_shader_read_textures.resize(keep);
    }

    void generateMipmaps(VkCommandBuffer cmd, TextureObj& t) noexcept {
        if (t.mip_levels <= 1u || !t.mipmaps_dirty) return;
        transitionTracked(cmd, t.image, t.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0u, 1u);
        cmdTransitionImage(cmd, t.image,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           0u, VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           1u, t.mip_levels - 1u);

        int32_t mip_w = static_cast<int32_t>(t.width);
        int32_t mip_h = static_cast<int32_t>(t.height);
        for (uint32_t i = 1u; i < t.mip_levels; ++i) {
            const int32_t next_w = std::max(1, mip_w >> 1);
            const int32_t next_h = std::max(1, mip_h >> 1);
            VkImageBlit blit{};
            blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.srcSubresource.mipLevel = i - 1u;
            blit.srcSubresource.layerCount = 1u;
            blit.srcOffsets[0] = {0, 0, 0};
            blit.srcOffsets[1] = {mip_w, mip_h, 1};
            blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.dstSubresource.mipLevel = i;
            blit.dstSubresource.layerCount = 1u;
            blit.dstOffsets[0] = {0, 0, 0};
            blit.dstOffsets[1] = {next_w, next_h, 1};
            vkCmdBlitImage(cmd,
                           t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1u, &blit, VK_FILTER_LINEAR);

            cmdTransitionImage(cmd, t.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                               VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                               i - 1u, 1u);

            if (i + 1u < t.mip_levels) {
                cmdTransitionImage(cmd, t.image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   i, 1u);
            } else {
                cmdTransitionImage(cmd, t.image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                   VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                   i, 1u);
            }
            mip_w = next_w;
            mip_h = next_h;
        }
        t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        t.mipmaps_dirty = false;
    }

    void destroyPipelineObj(PipelineObj& p, bool allow_defer = false) {
        if (allow_defer && hasPendingGpuWork()) {
            DeferredDestroy d{};
            d.fence_value = retireFenceTag();
            d.pipeline = p.pipeline;
            d.pipe_layout = p.layout;
            d.dsl = p.dsl;
            d.vs = p.vs;
            d.fs = p.fs;
            deferred_destroys.push_back(d);
        } else {
            if (p.pipeline) vkDestroyPipeline(device, p.pipeline, nullptr);
            if (p.layout) vkDestroyPipelineLayout(device, p.layout, nullptr);
            if (p.dsl) vkDestroyDescriptorSetLayout(device, p.dsl, nullptr);
            if (p.vs) vkDestroyShaderModule(device, p.vs, nullptr);
            if (p.fs) vkDestroyShaderModule(device, p.fs, nullptr);
        }
        p = {};
    }

    VkRenderPass createRenderPass(VkFormat fmt, VkAttachmentLoadOp load_op, VkImageLayout initial_layout) {
        VkAttachmentDescription att{};
        att.format = fmt;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = load_op;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = initial_layout;
        att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_ref{};
        color_ref.attachment = 0u;
        color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1u;
        subpass.pColorAttachments = &color_ref;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0u;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_SHADER_READ_BIT;

        deps[1].srcSubpass = 0u;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1u;
        rpci.pAttachments = &att;
        rpci.subpassCount = 1u;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 2u;
        rpci.pDependencies = deps;

        VkRenderPass rp = VK_NULL_HANDLE;
        if (vkCreateRenderPass(device, &rpci, nullptr, &rp) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return rp;
    }

    VkDescriptorPool createDescPool() {
        const uint32_t n = std::max<uint32_t>(cfg.max_descriptor_sets_per_pool, 16u);
        VkDescriptorPoolSize sizes[4] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, n * 2u},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, n * 4u},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,  n * 3u},
            {VK_DESCRIPTOR_TYPE_SAMPLER,        n * 2u},
        };
        VkDescriptorPoolCreateInfo dpci{};
        dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.maxSets = n;
        dpci.poolSizeCount = 4u;
        dpci.pPoolSizes = sizes;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (vkCreateDescriptorPool(device, &dpci, nullptr, &pool) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return pool;
    }

    VkDescriptorSet allocateDescSet(SubmissionSlot& slot, VkDescriptorSetLayout dsl) {
        VkDescriptorSet ds = VK_NULL_HANDLE;
        while (slot.active_desc_pool < slot.desc_pools.size()) {
            VkDescriptorSetAllocateInfo dsai{};
            dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            dsai.descriptorPool = slot.desc_pools[slot.active_desc_pool];
            dsai.descriptorSetCount = 1u;
            dsai.pSetLayouts = &dsl;
            const VkResult r = vkAllocateDescriptorSets(device, &dsai, &ds);
            if (r == VK_SUCCESS) {
                return ds;
            }
            if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) {
                return VK_NULL_HANDLE;
            }
            ++slot.active_desc_pool;
        }
        VkDescriptorPool extra = createDescPool();
        if (!extra) return VK_NULL_HANDLE;
        slot.desc_pools.push_back(extra);
        slot.active_desc_pool = slot.desc_pools.size() - 1u;
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = extra;
        dsai.descriptorSetCount = 1u;
        dsai.pSetLayouts = &dsl;
        if (vkAllocateDescriptorSets(device, &dsai, &ds) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return ds;
    }

    SubmissionSlot* createSlot() {
        auto slot = std::make_unique<SubmissionSlot>();
        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = cmd_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1u;
        if (vkAllocateCommandBuffers(device, &cbai, &slot->cmd) != VK_SUCCESS) {
            return nullptr;
        }
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateFence(device, &fci, nullptr, &slot->fence) != VK_SUCCESS) {
            vkFreeCommandBuffers(device, cmd_pool, 1u, &slot->cmd);
            return nullptr;
        }
        VkDescriptorPool pool = createDescPool();
        if (!pool) {
            vkDestroyFence(device, slot->fence, nullptr);
            vkFreeCommandBuffers(device, cmd_pool, 1u, &slot->cmd);
            return nullptr;
        }
        slot->desc_pools.push_back(pool);
        SubmissionSlot* raw = slot.get();
        free_slots.push_back(std::move(slot));
        return raw;
    }

    void resetCompletedSlot(SubmissionSlot& slot) {
        if (slot.fence_value > completed_fence) {
            completed_fence = slot.fence_value;
        }
        for (auto& sb : slot.staging_bufs) {
            destroyBufferObj(sb);
        }
        slot.staging_bufs.clear();
        slot.transient_staging_used = 0u;
        slot.transient_ubo_used = 0u;
        slot.bound_graphics_pipeline = VK_NULL_HANDLE;
        slot.has_pending_buffer_transfers = false;
        for (VkDescriptorPool p : slot.desc_pools) {
            vkResetDescriptorPool(device, p, 0u);
        }
        slot.active_desc_pool = 0;
        vkResetCommandBuffer(slot.cmd, 0u);
        vkResetFences(device, 1u, &slot.fence);
        slot.recording = false;
    }

    void pollCompletedSlots() {
        size_t keep = 0;
        for (size_t i = 0; i < in_flight_slots.size(); ++i) {
            auto& slot = in_flight_slots[i];
            if (vkGetFenceStatus(device, slot->fence) == VK_SUCCESS) {
                resetCompletedSlot(*slot);
                free_slots.push_back(std::move(slot));
            } else {
                in_flight_slots[keep++] = std::move(slot);
            }
        }
        in_flight_slots.resize(keep);
        reapDeferredDestroys(false);
    }

    // 2-frames-in-flight command/descriptor-pool/fence ring:
    // allows up to kVulkanFramesInFlightV2 concurrent submissions before throttling on the oldest fence.
    SubmissionSlot* ensureActiveSlot() {
        if (!active_slot) {
            pollCompletedSlots();
            while (free_slots.empty() && in_flight_slots.size() >= kVulkanFramesInFlightV2) {
                (void)vkWaitForFences(device, 1u, &in_flight_slots.front()->fence, VK_TRUE, UINT64_MAX);
                pollCompletedSlots();
            }
            if (free_slots.empty()) {
                if (!createSlot()) return nullptr;
            }
            active_slot = std::move(free_slots.back());
            free_slots.pop_back();
        }
        if (!active_slot->recording) {
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (vkBeginCommandBuffer(active_slot->cmd, &bi) != VK_SUCCESS) {
                return nullptr;
            }
            active_slot->bound_graphics_pipeline = VK_NULL_HANDLE;
            active_slot->has_pending_buffer_transfers = false;
            active_slot->recording = true;
        }
        return active_slot.get();
    }

    void destroySlot(SubmissionSlot& s) {
        for (auto& sb : s.staging_bufs) {
            destroyBufferObj(sb);
        }
        s.staging_bufs.clear();
        destroyBufferObj(s.transient_staging, false);
        destroyBufferObj(s.transient_ubo, false);
        s.transient_staging_used = 0u;
        s.transient_ubo_used = 0u;
        for (VkDescriptorPool p : s.desc_pools) {
            if (p) vkDestroyDescriptorPool(device, p, nullptr);
        }
        s.desc_pools.clear();
        if (s.fence) vkDestroyFence(device, s.fence, nullptr);
        if (s.cmd) vkFreeCommandBuffers(device, cmd_pool, 1u, &s.cmd);
        s = {};
    }

    bool loadWsiProcs() noexcept {
        if (!instance || !device) return false;
        pfn_destroy_surface = reinterpret_cast<PFN_vkDestroySurfaceKHR>(
            vkGetInstanceProcAddr(instance, "vkDestroySurfaceKHR"));
        pfn_get_surface_support = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceSupportKHR"));
        pfn_get_surface_caps = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
        pfn_get_surface_formats = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceFormatsKHR"));
        pfn_get_surface_present_modes = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(
            vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfacePresentModesKHR"));
        pfn_create_swapchain = reinterpret_cast<PFN_vkCreateSwapchainKHR>(
            vkGetDeviceProcAddr(device, "vkCreateSwapchainKHR"));
        pfn_destroy_swapchain = reinterpret_cast<PFN_vkDestroySwapchainKHR>(
            vkGetDeviceProcAddr(device, "vkDestroySwapchainKHR"));
        pfn_get_swapchain_images = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(
            vkGetDeviceProcAddr(device, "vkGetSwapchainImagesKHR"));
        pfn_acquire_next_image = reinterpret_cast<PFN_vkAcquireNextImageKHR>(
            vkGetDeviceProcAddr(device, "vkAcquireNextImageKHR"));
        pfn_queue_present = reinterpret_cast<PFN_vkQueuePresentKHR>(
            vkGetDeviceProcAddr(device, "vkQueuePresentKHR"));
        return pfn_destroy_surface && pfn_get_surface_support && pfn_get_surface_caps &&
               pfn_get_surface_formats && pfn_get_surface_present_modes &&
               pfn_create_swapchain && pfn_destroy_swapchain && pfn_get_swapchain_images &&
               pfn_acquire_next_image && pfn_queue_present;
    }

    void waitPresentFrames() {
        if (!device) return;
        for (uint32_t i = 0; i < kVulkanFramesInFlightV2; ++i) {
            auto& pf = present_frames[i];
            if (pf.submitted && pf.fence) {
                (void)vkWaitForFences(device, 1u, &pf.fence, VK_TRUE, UINT64_MAX);
                (void)vkResetFences(device, 1u, &pf.fence);
                pf.submitted = false;
            }
        }
    }

    bool initPresentFrameSlots() {
        for (uint32_t i = 0; i < kVulkanFramesInFlightV2; ++i) {
            auto& pf = present_frames[i];
            VkCommandBufferAllocateInfo cbai{};
            cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cbai.commandPool = cmd_pool;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1u;
            if (vkAllocateCommandBuffers(device, &cbai, &pf.cmd) != VK_SUCCESS) {
                return false;
            }
            VkSemaphoreCreateInfo sem_ci{};
            sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (vkCreateSemaphore(device, &sem_ci, nullptr, &pf.acquire_sem) != VK_SUCCESS) {
                return false;
            }
            VkFenceCreateInfo fci{};
            fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            if (vkCreateFence(device, &fci, nullptr, &pf.fence) != VK_SUCCESS) {
                return false;
            }
            pf.submitted = false;
        }
        present_frame_index = 0u;
        return true;
    }

    void destroyPresentFrameSlots() {
        waitPresentFrames();
        for (uint32_t i = 0; i < kVulkanFramesInFlightV2; ++i) {
            auto& pf = present_frames[i];
            if (pf.fence) vkDestroyFence(device, pf.fence, nullptr);
            if (pf.acquire_sem) vkDestroySemaphore(device, pf.acquire_sem, nullptr);
            if (pf.cmd && cmd_pool) vkFreeCommandBuffers(device, cmd_pool, 1u, &pf.cmd);
            pf = {};
        }
        present_frame_index = 0u;
    }

    void destroySwapchainOnly() {
        if (device) {
            waitPresentFrames();
            vkDeviceWaitIdle(device);
            for (VkSemaphore sem : present_done_sems) {
                if (sem) vkDestroySemaphore(device, sem, nullptr);
            }
            present_done_sems.clear();
            if (swapchain && pfn_destroy_swapchain) {
                pfn_destroy_swapchain(device, swapchain, nullptr);
            }
        }
        swapchain = VK_NULL_HANDLE;
        swapchain_images.clear();
        swapchain_format = VK_FORMAT_UNDEFINED;
        swapchain_w = 0u;
        swapchain_h = 0u;
        swapchain_needs_recreate = false;
    }

    bool createOrRecreateSwapchain(uint32_t width, uint32_t height) {
        if (!device || !physical || !surface || !pfn_get_surface_caps ||
            !pfn_get_surface_formats || !pfn_create_swapchain || !pfn_get_swapchain_images) {
            return false;
        }
        if (width == 0u || height == 0u) {
            return false;
        }
        swapchain_requested_w = width;
        swapchain_requested_h = height;

        waitPresentFrames();
        vkDeviceWaitIdle(device);

        VkSurfaceCapabilitiesKHR caps{};
        if (pfn_get_surface_caps(physical, surface, &caps) != VK_SUCCESS) {
            return false;
        }
        if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0u) {
            return false;
        }

        VkExtent2D extent{};
        if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.height != UINT32_MAX) {
            extent = caps.currentExtent;
        } else {
            extent.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (extent.width == 0u || extent.height == 0u) {
            return false;
        }

        uint32_t fmt_count = 0u;
        pfn_get_surface_formats(physical, surface, &fmt_count, nullptr);
        if (fmt_count == 0u) return false;
        std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
        pfn_get_surface_formats(physical, surface, &fmt_count, fmts.data());

        VkSurfaceFormatKHR chosen_fmt = fmts[0];
        auto supportsBlitDst = [&](VkFormat f) -> bool {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(physical, f, &fp);
            return (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0u;
        };
        const VkFormat preferred[] = {
            VK_FORMAT_B8G8R8A8_UNORM,
            VK_FORMAT_R8G8B8A8_UNORM,
            VK_FORMAT_B8G8R8A8_SRGB,
            VK_FORMAT_R8G8B8A8_SRGB,
        };
        bool found_pref = false;
        for (VkFormat pf : preferred) {
            for (const auto& sf : fmts) {
                if (sf.format == pf && sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                    supportsBlitDst(sf.format)) {
                    chosen_fmt = sf;
                    found_pref = true;
                    break;
                }
            }
            if (found_pref) break;
        }
        if (!found_pref) {
            for (const auto& sf : fmts) {
                if (supportsBlitDst(sf.format)) {
                    chosen_fmt = sf;
                    break;
                }
            }
        }

        uint32_t img_count = std::max(caps.minImageCount, kVulkanFramesInFlightV2 + 1u);
        if (caps.maxImageCount > 0u && img_count > caps.maxImageCount) {
            img_count = caps.maxImageCount;
        }

        VkCompositeAlphaFlagBitsKHR comp_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0u) {
            const VkCompositeAlphaFlagBitsKHR alpha_candidates[] = {
                VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
                VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
            };
            for (auto ca : alpha_candidates) {
                if (caps.supportedCompositeAlpha & ca) {
                    comp_alpha = ca;
                    break;
                }
            }
        }

        VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) {
            usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        }

        VkPresentModeKHR chosen_present_mode = VK_PRESENT_MODE_FIFO_KHR;
        if (!vsync && pfn_get_surface_present_modes) {
            uint32_t pm_count = 0u;
            if (pfn_get_surface_present_modes(physical, surface, &pm_count, nullptr) == VK_SUCCESS && pm_count > 0u) {
                std::vector<VkPresentModeKHR> modes(pm_count);
                if (pfn_get_surface_present_modes(physical, surface, &pm_count, modes.data()) == VK_SUCCESS) {
                    bool has_mailbox = false;
                    bool has_immediate = false;
                    for (VkPresentModeKHR m : modes) {
                        if (m == VK_PRESENT_MODE_MAILBOX_KHR) has_mailbox = true;
                        else if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) has_immediate = true;
                    }
                    if (has_mailbox) chosen_present_mode = VK_PRESENT_MODE_MAILBOX_KHR;
                    else if (has_immediate) chosen_present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
                }
            }
        }

        VkSwapchainKHR old_sc = swapchain;
        VkSwapchainCreateInfoKHR sci{};
        sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sci.surface = surface;
        sci.minImageCount = img_count;
        sci.imageFormat = chosen_fmt.format;
        sci.imageColorSpace = chosen_fmt.colorSpace;
        sci.imageExtent = extent;
        sci.imageArrayLayers = 1u;
        sci.imageUsage = usage;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                               ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                               : caps.currentTransform;
        sci.compositeAlpha = comp_alpha;
        sci.presentMode = chosen_present_mode;
        sci.clipped = VK_TRUE;
        sci.oldSwapchain = old_sc;

        VkSwapchainKHR new_sc = VK_NULL_HANDLE;
        if (pfn_create_swapchain(device, &sci, nullptr, &new_sc) != VK_SUCCESS) {
            return false;
        }
        if (old_sc && pfn_destroy_swapchain) {
            pfn_destroy_swapchain(device, old_sc, nullptr);
        }
        swapchain = new_sc;
        swapchain_format = chosen_fmt.format;
        swapchain_w = extent.width;
        swapchain_h = extent.height;
        swapchain_needs_recreate = false;

        uint32_t sc_img_count = 0u;
        pfn_get_swapchain_images(device, swapchain, &sc_img_count, nullptr);
        swapchain_images.resize(sc_img_count);
        if (sc_img_count > 0u) {
            pfn_get_swapchain_images(device, swapchain, &sc_img_count, swapchain_images.data());
        }

        for (VkSemaphore sem : present_done_sems) {
            if (sem) vkDestroySemaphore(device, sem, nullptr);
        }
        present_done_sems.clear();
        present_done_sems.resize(sc_img_count, VK_NULL_HANDLE);
        VkSemaphoreCreateInfo sem_ci{};
        sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        for (uint32_t i = 0u; i < sc_img_count; ++i) {
            if (vkCreateSemaphore(device, &sem_ci, nullptr, &present_done_sems[i]) != VK_SUCCESS) {
                destroySwapchainOnly();
                return false;
            }
        }
        return sc_img_count > 0u;
    }

    bool finalizeAttachedSurface(uint32_t width, uint32_t height) {
        VkBool32 supported = VK_FALSE;
        if (pfn_get_surface_support(physical, queue_family, surface, &supported) != VK_SUCCESS ||
            supported != VK_TRUE) {
            return false;
        }
        if (!initPresentFrameSlots()) {
            return false;
        }
        if (!createOrRecreateSwapchain(width > 0u ? width : 1u, height > 0u ? height : 1u)) {
            return false;
        }
        return true;
    }

    void destroyScene3DDepthAndFb(bool allow_defer) {
        if (!device) return;
        if (allow_defer && hasPendingGpuWork()) {
            if (scene3d_fb || scene3d_depth_view || scene3d_depth_img || scene3d_depth_mem.memory) {
                DeferredDestroy d{};
                d.fence_value = retireFenceTag();
                d.framebuffer = scene3d_fb;
                d.view = scene3d_depth_view;
                d.image = scene3d_depth_img;
                d.mem = scene3d_depth_mem;
                deferred_destroys.push_back(d);
            }
        } else {
            if (scene3d_fb) vkDestroyFramebuffer(device, scene3d_fb, nullptr);
            if (scene3d_depth_view) vkDestroyImageView(device, scene3d_depth_view, nullptr);
            if (scene3d_depth_img) vkDestroyImage(device, scene3d_depth_img, nullptr);
            if (scene3d_depth_mem.memory) freeMemorySlice(scene3d_depth_mem);
        }
        scene3d_fb = VK_NULL_HANDLE;
        scene3d_fb_target = kInvalidGpuHandleV2;
        scene3d_fb_color_view = VK_NULL_HANDLE;
        scene3d_depth_view = VK_NULL_HANDLE;
        scene3d_depth_img = VK_NULL_HANDLE;
        scene3d_depth_mem = {};
        scene3d_depth_w = 0u;
        scene3d_depth_h = 0u;
    }

    void destroyScene3DResources() {
        if (!device) return;
        destroyScene3DDepthAndFb(false);
        if (scene3d_white_view) vkDestroyImageView(device, scene3d_white_view, nullptr);
        if (scene3d_white_img) vkDestroyImage(device, scene3d_white_img, nullptr);
        if (scene3d_white_mem.memory) freeMemorySlice(scene3d_white_mem);
        scene3d_white_view = VK_NULL_HANDLE;
        scene3d_white_img = VK_NULL_HANDLE;
        scene3d_white_mem = {};
        scene3d_white_uploaded = false;

        if (scene3d_sampler) vkDestroySampler(device, scene3d_sampler, nullptr);
        if (scene3d_pipe_depth) vkDestroyPipeline(device, scene3d_pipe_depth, nullptr);
        if (scene3d_pipe_floor) vkDestroyPipeline(device, scene3d_pipe_floor, nullptr);
        if (scene3d_pipe_nodepth) vkDestroyPipeline(device, scene3d_pipe_nodepth, nullptr);
        if (scene3d_pipe_layout) vkDestroyPipelineLayout(device, scene3d_pipe_layout, nullptr);
        if (scene3d_dsl) vkDestroyDescriptorSetLayout(device, scene3d_dsl, nullptr);
        if (scene3d_vs) vkDestroyShaderModule(device, scene3d_vs, nullptr);
        if (scene3d_fs) vkDestroyShaderModule(device, scene3d_fs, nullptr);
        if (rp_scene3d_depth) vkDestroyRenderPass(device, rp_scene3d_depth, nullptr);

        scene3d_sampler = VK_NULL_HANDLE;
        scene3d_pipe_depth = VK_NULL_HANDLE;
        scene3d_pipe_floor = VK_NULL_HANDLE;
        scene3d_pipe_nodepth = VK_NULL_HANDLE;
        scene3d_pipe_layout = VK_NULL_HANDLE;
        scene3d_dsl = VK_NULL_HANDLE;
        scene3d_vs = VK_NULL_HANDLE;
        scene3d_fs = VK_NULL_HANDLE;
        rp_scene3d_depth = VK_NULL_HANDLE;
        scene3d_initialized = false;
    }

    bool ensureScene3DResources() {
        if (scene3d_initialized) return true;
        if (!device) return false;

        const embedded_shaders::EmbeddedShader* shader =
            embedded_shaders::findShader("scene3d_textured_v2.slang");
        if (!shader) return false;

        const embedded_shaders::ByteSlice vs_code = embedded_shaders::findBlob(
            shader, "vsMain", embedded_shaders::ShaderStage::Vertex,
            embedded_shaders::ShaderTarget::Spirv);
        const embedded_shaders::ByteSlice fs_code = embedded_shaders::findBlob(
            shader, "fsMain", embedded_shaders::ShaderStage::Fragment,
            embedded_shaders::ShaderTarget::Spirv);
        if (!vs_code.data || !fs_code.data || (vs_code.size % 4u) != 0u || (fs_code.size % 4u) != 0u) {
            return false;
        }

        VkAttachmentDescription atts[2]{};
        atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        atts[1].format = scene3d_depth_format;
        atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_ref{0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref{1u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1u;
        subpass.pColorAttachments = &color_ref;
        subpass.pDepthStencilAttachment = &depth_ref;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0u;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_SHADER_READ_BIT;

        deps[1].srcSubpass = 0u;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT |
                                VK_ACCESS_SHADER_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 2u;
        rpci.pAttachments = atts;
        rpci.subpassCount = 1u;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 2u;
        rpci.pDependencies = deps;
        if (vkCreateRenderPass(device, &rpci, nullptr, &rp_scene3d_depth) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        VkShaderModuleCreateInfo vs_ci{};
        vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        vs_ci.codeSize = vs_code.size;
        vs_ci.pCode = reinterpret_cast<const uint32_t*>(vs_code.data);
        if (vkCreateShaderModule(device, &vs_ci, nullptr, &scene3d_vs) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        VkShaderModuleCreateInfo fs_ci{};
        fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        fs_ci.codeSize = fs_code.size;
        fs_ci.pCode = reinterpret_cast<const uint32_t*>(fs_code.data);
        if (vkCreateShaderModule(device, &fs_ci, nullptr, &scene3d_fs) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        VkDescriptorSetLayoutBinding dsl_bindings[kMaxDrawBindingsV2]{};
        const size_t bcount = std::min<size_t>(shader->binding_count, kMaxDrawBindingsV2);
        for (size_t i = 0; i < bcount; ++i) {
            const auto& b = shader->bindings[i];
            dsl_bindings[i].binding = b.slot;
            dsl_bindings[i].descriptorType = toVkDescriptorType(static_cast<DongGpuBindingKindV2>(b.kind));
            dsl_bindings[i].descriptorCount = 1u;
            dsl_bindings[i].stageFlags = toVkStageFlags(b.stage_mask);
        }

        VkDescriptorSetLayoutCreateInfo dsl_ci{};
        dsl_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dsl_ci.bindingCount = static_cast<uint32_t>(bcount);
        dsl_ci.pBindings = dsl_bindings;
        if (vkCreateDescriptorSetLayout(device, &dsl_ci, nullptr, &scene3d_dsl) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        VkPipelineLayoutCreateInfo pl_ci{};
        pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pl_ci.setLayoutCount = 1u;
        pl_ci.pSetLayouts = &scene3d_dsl;
        if (vkCreatePipelineLayout(device, &pl_ci, nullptr, &scene3d_pipe_layout) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        auto buildPipe = [&](VkBool32 depth_test, VkBool32 depth_write, VkPipeline& out_pipe) -> bool {
            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[0].module = scene3d_vs;
            stages[0].pName = "main";
            stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].module = scene3d_fs;
            stages[1].pName = "main";

            VkPipelineVertexInputStateCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

            VkPipelineInputAssemblyStateCreateInfo ia{};
            ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            VkPipelineViewportStateCreateInfo vp{};
            vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            vp.viewportCount = 1u;
            vp.scissorCount = 1u;

            VkPipelineRasterizationStateCreateInfo rs{};
            rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_NONE;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;

            VkPipelineMultisampleStateCreateInfo ms{};
            ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

            VkPipelineDepthStencilStateCreateInfo ds{};
            ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            ds.depthTestEnable = depth_test;
            ds.depthWriteEnable = depth_write;
            ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

            VkPipelineColorBlendAttachmentState cba{};
            cba.blendEnable = VK_TRUE;
            cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cba.colorBlendOp = VK_BLEND_OP_ADD;
            cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cba.alphaBlendOp = VK_BLEND_OP_ADD;
            cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                 VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendStateCreateInfo cb{};
            cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            cb.attachmentCount = 1u;
            cb.pAttachments = &cba;

            const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn{};
            dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
            dyn.dynamicStateCount = 2u;
            dyn.pDynamicStates = dyn_states;

            VkGraphicsPipelineCreateInfo gpci{};
            gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            gpci.stageCount = 2u;
            gpci.pStages = stages;
            gpci.pVertexInputState = &vi;
            gpci.pInputAssemblyState = &ia;
            gpci.pViewportState = &vp;
            gpci.pRasterizationState = &rs;
            gpci.pMultisampleState = &ms;
            gpci.pDepthStencilState = &ds;
            gpci.pColorBlendState = &cb;
            gpci.pDynamicState = &dyn;
            gpci.layout = scene3d_pipe_layout;
            gpci.renderPass = rp_scene3d_depth;
            gpci.subpass = 0u;
            return vkCreateGraphicsPipelines(device, pipeline_cache, 1u, &gpci, nullptr, &out_pipe) == VK_SUCCESS;
        };

        if (!buildPipe(VK_TRUE, VK_TRUE, scene3d_pipe_depth) ||
            !buildPipe(VK_TRUE, VK_FALSE, scene3d_pipe_floor) ||
            !buildPipe(VK_FALSE, VK_FALSE, scene3d_pipe_nodepth)) {
            destroyScene3DResources();
            return false;
        }

        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.mipLodBias = -0.35f;
        sci.anisotropyEnable = anisotropy_supported ? VK_TRUE : VK_FALSE;
        sci.maxAnisotropy = anisotropy_supported ? max_anisotropy : 1.0f;
        sci.minLod = 0.0f;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        if (vkCreateSampler(device, &sci, nullptr, &scene3d_sampler) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {1u, 1u, 1u};
        ici.mipLevels = 1u;
        ici.arrayLayers = 1u;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device, &ici, nullptr, &scene3d_white_img) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, scene3d_white_img, &req);
        const uint32_t mem_idx =
            findMemoryType(mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mem_idx == UINT32_MAX ||
            !allocateMemorySlice(req, mem_idx, true, false, scene3d_white_mem) ||
            vkBindImageMemory(device, scene3d_white_img, scene3d_white_mem.memory, scene3d_white_mem.offset) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = scene3d_white_img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = 1u;
        vci.subresourceRange.layerCount = 1u;
        if (vkCreateImageView(device, &vci, nullptr, &scene3d_white_view) != VK_SUCCESS) {
            destroyScene3DResources();
            return false;
        }

        scene3d_initialized = true;
        return true;
    }

    bool ensureScene3DDepthAndFb(DongGpuHandleV2 target_rt, const TextureObj& rt) {
        const VkImageView color_att_view = rt.fb_view ? rt.fb_view : rt.view;
        if (!device || !rp_scene3d_depth || !color_att_view || rt.width == 0u || rt.height == 0u) {
            return false;
        }
        if (scene3d_fb && scene3d_depth_view && scene3d_depth_w == rt.width &&
            scene3d_depth_h == rt.height && scene3d_fb_target == target_rt &&
            scene3d_fb_color_view == color_att_view) {
            return true;
        }

        const bool need_depth = (!scene3d_depth_view || scene3d_depth_w != rt.width ||
                                 scene3d_depth_h != rt.height);

        if (need_depth) {
            destroyScene3DDepthAndFb(true);
            VkImageCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            dci.imageType = VK_IMAGE_TYPE_2D;
            dci.format = scene3d_depth_format;
            dci.extent = {rt.width, rt.height, 1u};
            dci.mipLevels = 1u;
            dci.arrayLayers = 1u;
            dci.samples = VK_SAMPLE_COUNT_1_BIT;
            dci.tiling = VK_IMAGE_TILING_OPTIMAL;
            dci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            dci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            dci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (vkCreateImage(device, &dci, nullptr, &scene3d_depth_img) != VK_SUCCESS) {
                destroyScene3DDepthAndFb(false);
                return false;
            }
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(device, scene3d_depth_img, &req);
            const uint32_t mem_idx =
                findMemoryType(mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (mem_idx == UINT32_MAX ||
                !allocateMemorySlice(req, mem_idx, true, false, scene3d_depth_mem) ||
                vkBindImageMemory(device, scene3d_depth_img, scene3d_depth_mem.memory, scene3d_depth_mem.offset) != VK_SUCCESS) {
                destroyScene3DDepthAndFb(false);
                return false;
            }
            VkImageViewCreateInfo dvci{};
            dvci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            dvci.image = scene3d_depth_img;
            dvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            dvci.format = scene3d_depth_format;
            dvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            dvci.subresourceRange.levelCount = 1u;
            dvci.subresourceRange.layerCount = 1u;
            if (vkCreateImageView(device, &dvci, nullptr, &scene3d_depth_view) != VK_SUCCESS) {
                destroyScene3DDepthAndFb(false);
                return false;
            }
            scene3d_depth_w = rt.width;
            scene3d_depth_h = rt.height;
        } else if (scene3d_fb) {
            if (hasPendingGpuWork()) {
                DeferredDestroy d{};
                d.fence_value = retireFenceTag();
                d.framebuffer = scene3d_fb;
                deferred_destroys.push_back(d);
            } else {
                vkDestroyFramebuffer(device, scene3d_fb, nullptr);
            }
            scene3d_fb = VK_NULL_HANDLE;
            scene3d_fb_target = kInvalidGpuHandleV2;
            scene3d_fb_color_view = VK_NULL_HANDLE;
        }

        const VkImageView fb_atts[2] = {color_att_view, scene3d_depth_view};
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = rp_scene3d_depth;
        fbci.attachmentCount = 2u;
        fbci.pAttachments = fb_atts;
        fbci.width = rt.width;
        fbci.height = rt.height;
        fbci.layers = 1u;
        if (vkCreateFramebuffer(device, &fbci, nullptr, &scene3d_fb) != VK_SUCCESS) {
            scene3d_fb = VK_NULL_HANDLE;
            return false;
        }
        scene3d_fb_target = target_rt;
        scene3d_fb_color_view = color_att_view;
        return true;
    }
};

VulkanOpsV2::~VulkanOpsV2() {
    shutdown();
}

bool VulkanOpsV2::init(const VulkanOpsV2Config& config) {
    shutdown();
    impl_ = new Impl();
    impl_->cfg = config;

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "dong_v2";
    app.apiVersion = VK_API_VERSION_1_2;

    std::vector<const char*> inst_exts;
    if (config.enable_surface_extensions) {
        uint32_t ext_count = 0u;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr) == VK_SUCCESS && ext_count > 0u) {
            std::vector<VkExtensionProperties> avail(ext_count);
            if (vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, avail.data()) == VK_SUCCESS &&
                hasExtension(avail, "VK_KHR_surface")) {
                bool added_platform = false;
#if defined(_WIN32)
                if (hasExtension(avail, "VK_KHR_win32_surface")) {
                    inst_exts.push_back("VK_KHR_win32_surface");
                    added_platform = true;
                }
#elif !defined(__APPLE__)
                if (hasExtension(avail, "VK_KHR_xlib_surface")) {
                    inst_exts.push_back("VK_KHR_xlib_surface");
                    added_platform = true;
                }
                if (hasExtension(avail, "VK_KHR_wayland_surface")) {
                    inst_exts.push_back("VK_KHR_wayland_surface");
                    added_platform = true;
                }
                if (hasExtension(avail, "VK_KHR_android_surface")) {
                    inst_exts.push_back("VK_KHR_android_surface");
                    added_platform = true;
                }
#endif
                if (added_platform) {
                    inst_exts.push_back("VK_KHR_surface");
                    impl_->surface_ext_enabled = true;
                }
            }
        }
    }

    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = static_cast<uint32_t>(inst_exts.size());
    ici.ppEnabledExtensionNames = inst_exts.empty() ? nullptr : inst_exts.data();
    if (vkCreateInstance(&ici, nullptr, &impl_->instance) != VK_SUCCESS) {
        shutdown();
        return false;
    }

    uint32_t dev_count = 0;
    vkEnumeratePhysicalDevices(impl_->instance, &dev_count, nullptr);
    if (dev_count == 0) {
        shutdown();
        return false;
    }
    std::vector<VkPhysicalDevice> devs(dev_count);
    vkEnumeratePhysicalDevices(impl_->instance, &dev_count, devs.data());

    VkPhysicalDevice chosen = VK_NULL_HANDLE;
    uint32_t chosen_qf = 0;
    VkPhysicalDeviceProperties chosen_props{};
    bool chosen_has_swapchain = false;
    int chosen_score = -1;

    for (VkPhysicalDevice d : devs) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(d, &props);
        if (props.apiVersion < VK_API_VERSION_1_2) continue;

        VkPhysicalDeviceVulkan11Features v11_query{};
        v11_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        VkPhysicalDeviceFeatures2 feat2{};
        feat2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        feat2.pNext = &v11_query;
        vkGetPhysicalDeviceFeatures2(d, &feat2);
        if (!v11_query.shaderDrawParameters) continue;

        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qf_count, nullptr);
        std::vector<VkQueueFamilyProperties> qfs(qf_count);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qf_count, qfs.data());
        uint32_t gfx_qf = UINT32_MAX;
        for (uint32_t i = 0; i < qf_count; ++i) {
            if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                gfx_qf = i;
                break;
            }
        }
        if (gfx_qf == UINT32_MAX) continue;

        bool has_swapchain = false;
        if (impl_->surface_ext_enabled) {
            uint32_t dext_count = 0u;
            if (vkEnumerateDeviceExtensionProperties(d, nullptr, &dext_count, nullptr) == VK_SUCCESS && dext_count > 0u) {
                std::vector<VkExtensionProperties> dexts(dext_count);
                if (vkEnumerateDeviceExtensionProperties(d, nullptr, &dext_count, dexts.data()) == VK_SUCCESS) {
                    has_swapchain = hasExtension(dexts, "VK_KHR_swapchain");
                }
            }
        }

        const int score = scorePhysicalDevice(props.deviceType, config.prefer_software_device) +
                          (has_swapchain ? 1000 : 0);
        if (!chosen || score > chosen_score) {
            chosen = d;
            chosen_qf = gfx_qf;
            chosen_props = props;
            chosen_has_swapchain = has_swapchain;
            chosen_score = score;
        }
    }
    if (!chosen) {
        shutdown();
        return false;
    }

    impl_->physical = chosen;
    impl_->queue_family = chosen_qf;
    impl_->limits = chosen_props.limits;
    impl_->swapchain_ext_enabled = impl_->surface_ext_enabled && chosen_has_swapchain;
    vkGetPhysicalDeviceMemoryProperties(chosen, &impl_->mem_props);
    std::strncpy(device_name_, chosen_props.deviceName, sizeof(device_name_) - 1u);
    device_name_[sizeof(device_name_) - 1u] = '\0';
    api_version_ = chosen_props.apiVersion;

    VkPhysicalDeviceFeatures avail_feats{};
    vkGetPhysicalDeviceFeatures(chosen, &avail_feats);
    VkPhysicalDeviceFeatures enabled_feats{};
    if (avail_feats.samplerAnisotropy == VK_TRUE) {
        enabled_feats.samplerAnisotropy = VK_TRUE;
        impl_->anisotropy_supported = true;
        impl_->max_anisotropy = std::clamp(chosen_props.limits.maxSamplerAnisotropy, 1.0f, 16.0f);
    }

    const VkFormat depth_candidates[3] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM,
    };
    for (VkFormat df : depth_candidates) {
        VkFormatProperties dfp{};
        vkGetPhysicalDeviceFormatProperties(chosen, df, &dfp);
        if ((dfp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0u) {
            impl_->scene3d_depth_format = df;
            break;
        }
    }

    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = chosen_qf;
    qci.queueCount = 1u;
    qci.pQueuePriorities = &prio;

    VkPhysicalDeviceVulkan11Features v11_enable{};
    v11_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    v11_enable.shaderDrawParameters = VK_TRUE;

    std::vector<const char*> dev_exts;
    if (impl_->swapchain_ext_enabled) {
        dev_exts.push_back("VK_KHR_swapchain");
    }

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext = &v11_enable;
    dci.queueCreateInfoCount = 1u;
    dci.pQueueCreateInfos = &qci;
    dci.pEnabledFeatures = &enabled_feats;
    dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
    dci.ppEnabledExtensionNames = dev_exts.empty() ? nullptr : dev_exts.data();
    if (vkCreateDevice(chosen, &dci, nullptr, &impl_->device) != VK_SUCCESS) {
        shutdown();
        return false;
    }
    vkGetDeviceQueue(impl_->device, chosen_qf, 0u, &impl_->queue);

    VkPipelineCacheCreateInfo pcci{};
    pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    (void)vkCreatePipelineCache(impl_->device, &pcci, nullptr, &impl_->pipeline_cache);

    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = chosen_qf;
    if (vkCreateCommandPool(impl_->device, &cpci, nullptr, &impl_->cmd_pool) != VK_SUCCESS) {
        shutdown();
        return false;
    }

    impl_->rp_clear_rgba8 = impl_->createRenderPass(
        VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED);
    impl_->rp_load_rgba8 = impl_->createRenderPass(
        VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    impl_->rp_clear_bgra8 = impl_->createRenderPass(
        VK_FORMAT_B8G8R8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED);
    impl_->rp_load_bgra8 = impl_->createRenderPass(
        VK_FORMAT_B8G8R8A8_UNORM, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    impl_->rp_clear_rgba16f = impl_->createRenderPass(
        VK_FORMAT_R16G16B16A16_SFLOAT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED);
    impl_->rp_load_rgba16f = impl_->createRenderPass(
        VK_FORMAT_R16G16B16A16_SFLOAT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (!impl_->rp_clear_rgba8 || !impl_->rp_load_rgba8 ||
        !impl_->rp_clear_bgra8 || !impl_->rp_load_bgra8 ||
        !impl_->rp_clear_rgba16f || !impl_->rp_load_rgba16f) {
        shutdown();
        return false;
    }

    initialized_ = true;
    return true;
}

void VulkanOpsV2::shutdown() {
    if (!impl_) {
        initialized_ = false;
        return;
    }
    detachSwapchain();
    if (impl_->device) {
        vkDeviceWaitIdle(impl_->device);
        impl_->destroyScene3DResources();
        if (impl_->active_slot) {
            impl_->destroySlot(*impl_->active_slot);
            impl_->active_slot.reset();
        }
        for (auto& s : impl_->in_flight_slots) {
            impl_->destroySlot(*s);
        }
        impl_->in_flight_slots.clear();
        for (auto& s : impl_->free_slots) {
            impl_->destroySlot(*s);
        }
        impl_->free_slots.clear();
        impl_->reapDeferredDestroys(true);

        for (auto& [_, p] : impl_->pipelines) impl_->destroyPipelineObj(p);
        impl_->pipelines.clear();
        for (auto& [_, s] : impl_->samplers) vkDestroySampler(impl_->device, s, nullptr);
        impl_->samplers.clear();
        for (auto& [_, t] : impl_->textures) impl_->destroyTextureObj(t);
        impl_->textures.clear();
        impl_->dirty_shader_read_textures.clear();
        for (auto& [_, b] : impl_->buffers) impl_->destroyBufferObj(b);
        impl_->buffers.clear();

        impl_->destroyAllSlabBlocks();

        if (impl_->rp_clear_rgba8) vkDestroyRenderPass(impl_->device, impl_->rp_clear_rgba8, nullptr);
        if (impl_->rp_load_rgba8) vkDestroyRenderPass(impl_->device, impl_->rp_load_rgba8, nullptr);
        if (impl_->rp_clear_bgra8) vkDestroyRenderPass(impl_->device, impl_->rp_clear_bgra8, nullptr);
        if (impl_->rp_load_bgra8) vkDestroyRenderPass(impl_->device, impl_->rp_load_bgra8, nullptr);
        if (impl_->rp_clear_rgba16f) vkDestroyRenderPass(impl_->device, impl_->rp_clear_rgba16f, nullptr);
        if (impl_->rp_load_rgba16f) vkDestroyRenderPass(impl_->device, impl_->rp_load_rgba16f, nullptr);
        if (impl_->pipeline_cache) vkDestroyPipelineCache(impl_->device, impl_->pipeline_cache, nullptr);
        if (impl_->cmd_pool) vkDestroyCommandPool(impl_->device, impl_->cmd_pool, nullptr);
        vkDestroyDevice(impl_->device, nullptr);
    }
    if (impl_->instance) {
        vkDestroyInstance(impl_->instance, nullptr);
    }
    delete impl_;
    impl_ = nullptr;
    initialized_ = false;
    device_name_[0] = '\0';
    api_version_ = 0u;
}

DongGpuOpsV2 VulkanOpsV2::ops() noexcept {
    DongGpuOpsV2 o{};
    o.user_data = this;
    o.create_buffer = sCreateBuffer;
    o.destroy_buffer = sDestroyBuffer;
    o.create_texture = sCreateTexture;
    o.destroy_texture = sDestroyTexture;
    o.create_sampler = sCreateSampler;
    o.destroy_sampler = sDestroySampler;
    o.create_pipeline = sCreatePipeline;
    o.destroy_pipeline = sDestroyPipeline;
    o.begin_copy_pass = sBeginCopyPass;
    o.upload_buffer_region = sUploadBufferRegion;
    o.upload_texture_subrect = sUploadTextureSubrect;
    o.copy_texture_subrect = sCopyTextureSubrect;
    o.end_copy_pass = sEndCopyPass;
    o.begin_render_pass = sBeginRenderPass;
    o.set_scissor = sSetScissor;
    o.draw_instanced = sDrawInstanced;
    o.end_render_pass = sEndRenderPass;
    o.submit_and_signal = sSubmitAndSignal;
    o.query_completed_fence = sQueryCompletedFence;
    o.wait_fence = sWaitFence;
    o.import_external_texture = sImportExternalTexture;
    o.release_external_texture = sReleaseExternalTexture;
    o.readback_texture_rgba8 = sReadbackTextureRGBA8;
    return o;
}

DongGpuSurfaceOpsV2 VulkanOpsV2::surfaceOps() noexcept {
    DongGpuSurfaceOpsV2 s{};
    s.user_data = this;
    s.attach_surface = sAttachSurface;
    s.resize_surface = sResizeSurface;
    s.set_vsync = sSetSurfaceVsync;
    s.present_texture = sPresentSurfaceTexture;
    s.detach_surface = sDetachSurface;
    s.has_surface = sHasSurface;
    return s;
}

DongGpuHandleV2 VulkanOpsV2::createOffscreenTarget(uint32_t width, uint32_t height,
                                                   DongGpuTextureFormatV2 format,
                                                   bool enable_mipmaps) {
    DongGpuTextureDescV2 desc{};
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.render_target = DONG_TRUE;
    desc.enable_mipmaps = enable_mipmaps ? DONG_TRUE : DONG_FALSE;
    desc.debug_name = "dong_vk_offscreen_rt";
    return sCreateTexture(this, &desc);
}

void VulkanOpsV2::setVsync(bool enabled) noexcept {
    if (!impl_) return;
    if (impl_->vsync != enabled) {
        impl_->vsync = enabled;
        if (impl_->swapchain != VK_NULL_HANDLE) {
            impl_->swapchain_needs_recreate = true;
        }
    }
}

void VulkanOpsV2::destroyOffscreenTarget(DongGpuHandleV2 handle) {
    sDestroyTexture(this, handle);
}

bool VulkanOpsV2::readbackTextureRGBA8(DongGpuHandleV2 tex,
                                       std::vector<uint8_t>& out_rgba,
                                       uint32_t& out_w,
                                       uint32_t& out_h) {
    if (!impl_ || !initialized_ || impl_->in_render_pass || impl_->in_copy_pass) return false;
    auto it = impl_->textures.find(tex);
    if (it == impl_->textures.end()) return false;
    if (it->second.format != DongGpuTextureFormatV2::RGBA8_UNORM &&
        it->second.format != DongGpuTextureFormatV2::BGRA8_UNORM) {
        return false;
    }
    auto& t = it->second;
    const size_t bytes = static_cast<size_t>(t.width) * static_cast<size_t>(t.height) * 4u;
    Impl::BufferObj staging{};
    if (!impl_->createHostBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, staging)) {
        return false;
    }

    auto* slot = impl_->ensureActiveSlot();
    if (!slot) {
        impl_->destroyBufferObj(staging);
        return false;
    }
    const VkImageLayout restore_layout =
        (t.mip_levels > 1u && !t.mipmaps_dirty)
            ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            : (t.render_target ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                               : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    transitionTracked(slot->cmd, t.image, t.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0u, 1u);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1u;
    region.imageExtent = {t.width, t.height, 1u};
    vkCmdCopyImageToBuffer(slot->cmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging.buffer, 1u, &region);
    transitionTracked(slot->cmd, t.image, t.layout, restore_layout, 0u, 1u);
    if (restore_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        impl_->markTextureDirtyForShaderRead(tex, t);
    }

    const uint64_t prev_submitted = impl_->last_submitted_fence;
    const uint64_t f = sSubmitAndSignal(this);
    if (f == 0u || f <= prev_submitted) {
        impl_->destroyBufferObj(staging);
        return false;
    }
    sWaitFence(this, f);

    out_w = t.width;
    out_h = t.height;
    out_rgba.resize(bytes);
    std::memcpy(out_rgba.data(), staging.mem.mapped, bytes);
    if (t.format == DongGpuTextureFormatV2::BGRA8_UNORM) {
        for (size_t i = 0; i + 3u < bytes; i += 4u) {
            std::swap(out_rgba[i], out_rgba[i + 2u]);
        }
    }
    impl_->destroyBufferObj(staging);
    return true;
}

bool VulkanOpsV2::attachXlibWindow(void* display, unsigned long window, uint32_t width, uint32_t height) {
#if !defined(_WIN32) && !defined(__APPLE__)
    if (!impl_ || !initialized_ || !impl_->surface_ext_enabled || !impl_->swapchain_ext_enabled ||
        !display || window == 0ul) {
        return false;
    }
    detachSwapchain();
    if (!impl_->loadWsiProcs()) return false;

    auto pfn_create_xlib = reinterpret_cast<PFN_DongCreateXlibSurfaceKHR>(
        vkGetInstanceProcAddr(impl_->instance, "vkCreateXlibSurfaceKHR"));
    if (!pfn_create_xlib) return false;

    DongVkXlibSurfaceCreateInfoKHR sci{};
    sci.sType = kVkStructureTypeXlibSurfaceCreateInfoKHR;
    sci.dpy = display;
    sci.window = window;
    if (pfn_create_xlib(impl_->instance, &sci, nullptr, &impl_->surface) != VK_SUCCESS ||
        !impl_->surface) {
        impl_->surface = VK_NULL_HANDLE;
        return false;
    }
    if (!impl_->finalizeAttachedSurface(width, height)) {
        detachSwapchain();
        return false;
    }
    return true;
#else
    (void)display;
    (void)window;
    (void)width;
    (void)height;
    return false;
#endif
}

bool VulkanOpsV2::attachWaylandWindow(void* wl_display, void* wl_surface, uint32_t width, uint32_t height) {
#if !defined(_WIN32) && !defined(__APPLE__)
    if (!impl_ || !initialized_ || !impl_->surface_ext_enabled || !impl_->swapchain_ext_enabled ||
        !wl_display || !wl_surface) {
        return false;
    }
    detachSwapchain();
    if (!impl_->loadWsiProcs()) return false;

    auto pfn_create_wl = reinterpret_cast<PFN_DongCreateWaylandSurfaceKHR>(
        vkGetInstanceProcAddr(impl_->instance, "vkCreateWaylandSurfaceKHR"));
    if (!pfn_create_wl) return false;

    DongVkWaylandSurfaceCreateInfoKHR sci{};
    sci.sType = kVkStructureTypeWaylandSurfaceCreateInfoKHR;
    sci.display = wl_display;
    sci.surface = wl_surface;
    if (pfn_create_wl(impl_->instance, &sci, nullptr, &impl_->surface) != VK_SUCCESS ||
        !impl_->surface) {
        impl_->surface = VK_NULL_HANDLE;
        return false;
    }
    if (!impl_->finalizeAttachedSurface(width, height)) {
        detachSwapchain();
        return false;
    }
    return true;
#else
    (void)wl_display;
    (void)wl_surface;
    (void)width;
    (void)height;
    return false;
#endif
}

bool VulkanOpsV2::attachAndroidWindow(void* native_window, uint32_t width, uint32_t height) {
#if !defined(_WIN32) && !defined(__APPLE__)
    if (!impl_ || !initialized_ || !impl_->surface_ext_enabled || !impl_->swapchain_ext_enabled ||
        !native_window) {
        return false;
    }
    detachSwapchain();
    if (!impl_->loadWsiProcs()) return false;

    auto pfn_create_android = reinterpret_cast<PFN_DongCreateAndroidSurfaceKHR>(
        vkGetInstanceProcAddr(impl_->instance, "vkCreateAndroidSurfaceKHR"));
    if (!pfn_create_android) return false;

    DongVkAndroidSurfaceCreateInfoKHR sci{};
    sci.sType = kVkStructureTypeAndroidSurfaceCreateInfoKHR;
    sci.window = native_window;
    if (pfn_create_android(impl_->instance, &sci, nullptr, &impl_->surface) != VK_SUCCESS ||
        !impl_->surface) {
        impl_->surface = VK_NULL_HANDLE;
        return false;
    }
    if (!impl_->finalizeAttachedSurface(width, height)) {
        detachSwapchain();
        return false;
    }
    return true;
#else
    (void)native_window;
    (void)width;
    (void)height;
    return false;
#endif
}

bool VulkanOpsV2::attachWin32Window(void* hinstance, void* hwnd, uint32_t width, uint32_t height) {
#if defined(_WIN32)
    if (!impl_ || !initialized_ || !impl_->surface_ext_enabled || !impl_->swapchain_ext_enabled ||
        !hinstance || !hwnd) {
        return false;
    }
    detachSwapchain();
    if (!impl_->loadWsiProcs()) return false;

    auto pfn_create_win32 = reinterpret_cast<PFN_DongCreateWin32SurfaceKHR>(
        vkGetInstanceProcAddr(impl_->instance, "vkCreateWin32SurfaceKHR"));
    if (!pfn_create_win32) return false;

    DongVkWin32SurfaceCreateInfoKHR sci{};
    sci.sType = kVkStructureTypeWin32SurfaceCreateInfoKHR;
    sci.hinstance = hinstance;
    sci.hwnd = hwnd;
    if (pfn_create_win32(impl_->instance, &sci, nullptr, &impl_->surface) != VK_SUCCESS ||
        !impl_->surface) {
        impl_->surface = VK_NULL_HANDLE;
        return false;
    }
    if (!impl_->finalizeAttachedSurface(width, height)) {
        detachSwapchain();
        return false;
    }
    return true;
#else
    (void)hinstance;
    (void)hwnd;
    (void)width;
    (void)height;
    return false;
#endif
}

bool VulkanOpsV2::resizeSwapchain(uint32_t width, uint32_t height) {
    if (!impl_ || !initialized_ || !impl_->surface) return false;
    if (width == 0u || height == 0u) return false;
    return impl_->createOrRecreateSwapchain(width, height);
}

bool VulkanOpsV2::presentTexture(DongGpuHandleV2 src_rgba_tex) {
    if (!impl_ || !initialized_ || !impl_->swapchain ||
        impl_->in_render_pass || impl_->in_copy_pass) {
        return false;
    }
    auto it = impl_->textures.find(src_rgba_tex);
    if (it == impl_->textures.end() ||
        (it->second.format != DongGpuTextureFormatV2::RGBA8_UNORM &&
         it->second.format != DongGpuTextureFormatV2::BGRA8_UNORM)) {
        return false;
    }

    // Flush any pending recorded command buffer on this queue so src_rgba_tex contents are visible.
    if (impl_->active_slot && impl_->active_slot->recording) {
        (void)sSubmitAndSignal(this);
    }

    if (impl_->swapchain_needs_recreate) {
        if (!impl_->createOrRecreateSwapchain(impl_->swapchain_requested_w, impl_->swapchain_requested_h)) {
            return false;
        }
    }

    const uint32_t slot_idx = impl_->present_frame_index;
    auto& pf = impl_->present_frames[slot_idx];
    if (!pf.cmd || !pf.acquire_sem || !pf.fence) {
        return false;
    }

    // Wait on frame (N - 2)'s presentation blit BEFORE reusing this ring slot (zero post-present stall!).
    if (pf.submitted) {
        (void)vkWaitForFences(impl_->device, 1u, &pf.fence, VK_TRUE, UINT64_MAX);
        (void)vkResetFences(impl_->device, 1u, &pf.fence);
        pf.submitted = false;
    }
    impl_->pollCompletedSlots();

    uint32_t img_idx = 0u;
    VkResult acq = impl_->pfn_acquire_next_image(
        impl_->device, impl_->swapchain, UINT64_MAX, pf.acquire_sem, VK_NULL_HANDLE, &img_idx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        if (!impl_->createOrRecreateSwapchain(impl_->swapchain_requested_w, impl_->swapchain_requested_h)) {
            return false;
        }
        acq = impl_->pfn_acquire_next_image(
            impl_->device, impl_->swapchain, UINT64_MAX, pf.acquire_sem, VK_NULL_HANDLE, &img_idx);
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
        return false;
    }
    if (img_idx >= impl_->swapchain_images.size() || img_idx >= impl_->present_done_sems.size()) {
        return false;
    }
    const bool suboptimal = (acq == VK_SUBOPTIMAL_KHR);

    auto& src = it->second;
    VkImage dst_img = impl_->swapchain_images[img_idx];
    VkSemaphore render_done_sem = impl_->present_done_sems[img_idx];

    auto recoverAcquireSem = [&]() {
        if (impl_->device) {
            impl_->waitPresentFrames();
            vkDeviceWaitIdle(impl_->device);
            if (pf.acquire_sem) {
                vkDestroySemaphore(impl_->device, pf.acquire_sem, nullptr);
                pf.acquire_sem = VK_NULL_HANDLE;
            }
            VkSemaphoreCreateInfo sem_ci{};
            sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            (void)vkCreateSemaphore(impl_->device, &sem_ci, nullptr, &pf.acquire_sem);
        }
        impl_->swapchain_needs_recreate = true;
    };

    if (vkResetCommandBuffer(pf.cmd, 0u) != VK_SUCCESS) {
        recoverAcquireSem();
        return false;
    }
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(pf.cmd, &bi) != VK_SUCCESS) {
        recoverAcquireSem();
        return false;
    }

    transitionTracked(pf.cmd, src.image, src.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0u, 1u);
    cmdTransitionImage(pf.cmd, dst_img,
                       VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       0u, VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    if (((impl_->swapchain_format == VK_FORMAT_R8G8B8A8_SRGB &&
          src.format == DongGpuTextureFormatV2::RGBA8_UNORM) ||
         (impl_->swapchain_format == VK_FORMAT_B8G8R8A8_SRGB &&
          src.format == DongGpuTextureFormatV2::BGRA8_UNORM)) &&
        src.width == impl_->swapchain_w && src.height == impl_->swapchain_h) {
        VkImageCopy copy{};
        copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.srcSubresource.layerCount = 1u;
        copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.dstSubresource.layerCount = 1u;
        copy.extent = {src.width, src.height, 1u};
        vkCmdCopyImage(pf.cmd,
                       src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1u, &copy);
    } else {
        VkImageBlit blit{};
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.layerCount = 1u;
        blit.srcOffsets[0] = {0, 0, 0};
        blit.srcOffsets[1] = {static_cast<int32_t>(src.width), static_cast<int32_t>(src.height), 1};
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.layerCount = 1u;
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {static_cast<int32_t>(impl_->swapchain_w), static_cast<int32_t>(impl_->swapchain_h), 1};
        vkCmdBlitImage(pf.cmd,
                       src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1u, &blit, VK_FILTER_LINEAR);
    }

    cmdTransitionImage(pf.cmd, dst_img,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                       VK_ACCESS_TRANSFER_WRITE_BIT, 0u,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    transitionTracked(pf.cmd, src.image, src.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, 1u);

    if (vkEndCommandBuffer(pf.cmd) != VK_SUCCESS) {
        recoverAcquireSem();
        return false;
    }

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1u;
    si.pWaitSemaphores = &pf.acquire_sem;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &pf.cmd;
    si.signalSemaphoreCount = 1u;
    si.pSignalSemaphores = &render_done_sem;
    if (vkQueueSubmit(impl_->queue, 1u, &si, pf.fence) != VK_SUCCESS) {
        recoverAcquireSem();
        return false;
    }
    pf.submitted = true;
    ++impl_->queue_submit_count;
    impl_->present_frame_index = (slot_idx + 1u) % kVulkanFramesInFlightV2;

    VkPresentInfoKHR pi{};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1u;
    pi.pWaitSemaphores = &render_done_sem;
    pi.swapchainCount = 1u;
    pi.pSwapchains = &impl_->swapchain;
    pi.pImageIndices = &img_idx;
    const VkResult pres = impl_->pfn_queue_present(impl_->queue, &pi);

    if (suboptimal || pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        impl_->swapchain_needs_recreate = true;
    }
    return pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR || pres == VK_ERROR_OUT_OF_DATE_KHR;
}

void VulkanOpsV2::detachSwapchain() {
    if (!impl_) return;
    impl_->destroySwapchainOnly();
    if (impl_->device) {
        impl_->destroyPresentFrameSlots();
    }
    if (impl_->surface && impl_->instance && impl_->pfn_destroy_surface) {
        impl_->pfn_destroy_surface(impl_->instance, impl_->surface, nullptr);
    }
    impl_->surface = VK_NULL_HANDLE;
}

bool VulkanOpsV2::hasSwapchain() const noexcept {
    return impl_ && impl_->swapchain != VK_NULL_HANDLE;
}

bool VulkanOpsV2::renderScene3DFrame(DongGpuHandleV2 target_rt, const Scene3DPassDescV2& desc) {
    if (!impl_ || !initialized_ || impl_->in_render_pass || impl_->in_copy_pass) return false;
    auto rt_it = impl_->textures.find(target_rt);
    if (rt_it == impl_->textures.end() || !rt_it->second.render_target ||
        rt_it->second.vk_format != VK_FORMAT_R8G8B8A8_UNORM) {
        return false;
    }
    auto& rt = rt_it->second;
    const uint32_t rw = (desc.width > 0u) ? std::min(desc.width, rt.width) : rt.width;
    const uint32_t rh = (desc.height > 0u) ? std::min(desc.height, rt.height) : rt.height;
    if (rw == 0u || rh == 0u) return false;

    if (!impl_->ensureScene3DResources()) return false;
    if (!impl_->ensureScene3DDepthAndFb(target_rt, rt)) return false;

    auto* slot = impl_->ensureActiveSlot();
    if (!slot) return false;

    impl_->flushPendingBufferTransfers(*slot);

    if (!impl_->scene3d_white_uploaded) {
        const uint32_t white_px = 0xFFFFFFFFu;
        VkBuffer staging_buf = VK_NULL_HANDLE;
        size_t staging_off = 0u;
        void* staging_ptr = nullptr;
        if (!impl_->allocateFromSlotArena(*slot, slot->transient_staging, slot->transient_staging_used,
                                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                          sizeof(white_px), 16u, 65536u,
                                          staging_buf, staging_off, staging_ptr)) {
            return false;
        }
        std::memcpy(staging_ptr, &white_px, sizeof(white_px));
        VkImageLayout white_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        transitionTracked(slot->cmd, impl_->scene3d_white_img, white_layout,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region{};
        region.bufferOffset = static_cast<VkDeviceSize>(staging_off);
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1u;
        region.imageExtent = {1u, 1u, 1u};
        vkCmdCopyBufferToImage(slot->cmd, staging_buf, impl_->scene3d_white_img,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
        transitionTracked(slot->cmd, impl_->scene3d_white_img, white_layout,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        impl_->scene3d_white_uploaded = true;
    }

    struct PreparedDraw {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        Scene3DUniformsV2 ubo{};
    };
    std::vector<PreparedDraw> draws;
    draws.reserve(desc.quad_count + desc.overlay_count);

    auto appendQuad = [&](const Scene3DQuadDrawV2& q) {
        VkImageView view = VK_NULL_HANDLE;
        if (q.is_floor_grid) {
            view = impl_->scene3d_white_view;
        } else {
            if (q.texture == kInvalidGpuHandleV2 || q.texture == target_rt) return;
            auto tit = impl_->textures.find(q.texture);
            if (tit == impl_->textures.end()) return;
            auto& tex = tit->second;
            if (tex.mip_levels > 1u && tex.mipmaps_dirty && q.mipmaps_dirty) {
                impl_->generateMipmaps(slot->cmd, tex);
            } else if (tex.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                if (tex.mip_levels > 1u && tex.mipmaps_dirty) {
                    impl_->generateMipmaps(slot->cmd, tex);
                } else {
                    transitionTracked(slot->cmd, tex.image, tex.layout,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, tex.mip_levels);
                }
            }
            view = tex.view;
        }
        PreparedDraw pd{};
        if (desc.depth_test) {
            pd.pipeline = (q.is_floor_grid || q.translucent) ? impl_->scene3d_pipe_floor
                                                             : impl_->scene3d_pipe_depth;
        } else {
            pd.pipeline = impl_->scene3d_pipe_nodepth;
        }
        pd.view = view;
        applyVulkanClipFix(q.mvp, pd.ubo.mvp);
        std::memcpy(pd.ubo.model, q.model, sizeof(pd.ubo.model));
        std::memcpy(pd.ubo.color, q.color, sizeof(pd.ubo.color));
        pd.ubo.highlight[0] = q.highlighted ? 1.0f : 0.0f;
        pd.ubo.highlight[1] = 0.0f;
        pd.ubo.highlight[2] = q.is_floor_grid ? 1.0f : 0.0f;
        pd.ubo.highlight[3] = 0.0f;
        draws.push_back(pd);
    };

    if (desc.quads && desc.quad_count > 0u) {
        // 1. Floor grids (depth test ON, depth write OFF)
        for (size_t i = 0; i < desc.quad_count; ++i) {
            if (desc.quads[i].is_floor_grid) appendQuad(desc.quads[i]);
        }
        // 2. Opaque 3D HTML screens (depth test ON, depth write ON) before any translucent screens
        struct DepthEntry {
            size_t idx;
            float depth;
        };
        std::vector<DepthEntry> opaque_order;
        std::vector<DepthEntry> translucent_order;
        opaque_order.reserve(desc.quad_count);
        translucent_order.reserve(desc.quad_count);
        for (size_t i = 0; i < desc.quad_count; ++i) {
            if (desc.quads[i].is_floor_grid) continue;
            const float cz = desc.quads[i].mvp[14];
            const float cw = desc.quads[i].mvp[15];
            const float ndc_z = (cw > 1e-5f || cw < -1e-5f) ? (cz / cw) : 1.0f;
            if (desc.quads[i].translucent) {
                translucent_order.push_back(DepthEntry{i, ndc_z});
            } else {
                opaque_order.push_back(DepthEntry{i, ndc_z});
            }
        }
        std::stable_sort(opaque_order.begin(), opaque_order.end(),
                         [](const DepthEntry& a, const DepthEntry& b) { return a.depth > b.depth; });
        std::stable_sort(translucent_order.begin(), translucent_order.end(),
                         [](const DepthEntry& a, const DepthEntry& b) { return a.depth > b.depth; });
        for (const auto& entry : opaque_order) {
            appendQuad(desc.quads[entry.idx]);
        }
        // 3. Translucent 3D HTML screens back-to-front (depth test ON, depth write OFF)
        for (const auto& entry : translucent_order) {
            appendQuad(desc.quads[entry.idx]);
        }
    }

    if (desc.overlays && desc.overlay_count > 0u) {
        const float fw = static_cast<float>(rw);
        const float fh = static_cast<float>(rh);
        for (size_t i = 0; i < desc.overlay_count; ++i) {
            const auto& ov = desc.overlays[i];
            if (ov.texture == kInvalidGpuHandleV2 || ov.texture == target_rt) continue;
            if (ov.w <= 0.0f || ov.h <= 0.0f || ov.opacity <= 0.0f) continue;
            auto tit = impl_->textures.find(ov.texture);
            if (tit == impl_->textures.end()) continue;
            transitionTracked(slot->cmd, tit->second.image, tit->second.layout,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

            const float x0 = (ov.x / fw) * 2.0f - 1.0f;
            const float x1 = ((ov.x + ov.w) / fw) * 2.0f - 1.0f;
            const float y0 = (ov.y / fh) * 2.0f - 1.0f;
            const float y1 = ((ov.y + ov.h) / fh) * 2.0f - 1.0f;
            const float sx = x1 - x0;
            const float sy = y1 - y0;
            const float cx = 0.5f * (x0 + x1);
            const float cy = 0.5f * (y0 + y1);

            PreparedDraw pd{};
            pd.pipeline = impl_->scene3d_pipe_nodepth;
            pd.view = tit->second.view;
            std::memset(pd.ubo.mvp, 0, sizeof(pd.ubo.mvp));
            pd.ubo.mvp[0] = sx;
            pd.ubo.mvp[5] = sy;
            pd.ubo.mvp[10] = 1.0f;
            pd.ubo.mvp[12] = cx;
            pd.ubo.mvp[13] = cy;
            pd.ubo.mvp[15] = 1.0f;
            setIdentityMat4(pd.ubo.model);
            pd.ubo.color[0] = ov.opacity;
            pd.ubo.color[1] = ov.opacity;
            pd.ubo.color[2] = ov.opacity;
            pd.ubo.color[3] = ov.opacity;
            pd.ubo.highlight[0] = 0.0f;
            pd.ubo.highlight[1] = 1.0f;
            pd.ubo.highlight[2] = 0.0f;
            pd.ubo.highlight[3] = 0.0f;
            draws.push_back(pd);
        }
    }

    const size_t ubo_align = std::max<size_t>(
        static_cast<size_t>(impl_->limits.minUniformBufferOffsetAlignment), 256u);
    const size_t ubo_stride = alignUp(sizeof(Scene3DUniformsV2), ubo_align);
    VkBuffer ubo_vk_buf = VK_NULL_HANDLE;
    size_t ubo_base_offset = 0u;
    void* ubo_mapped = nullptr;
    if (!draws.empty()) {
        if (!impl_->allocateFromSlotArena(*slot, slot->transient_ubo, slot->transient_ubo_used,
                                          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                          draws.size() * ubo_stride, ubo_align, 65536u,
                                          ubo_vk_buf, ubo_base_offset, ubo_mapped)) {
            return false;
        }
        auto* dst_ptr = static_cast<uint8_t*>(ubo_mapped);
        for (size_t i = 0; i < draws.size(); ++i) {
            std::memcpy(dst_ptr + i * ubo_stride, &draws[i].ubo, sizeof(Scene3DUniformsV2));
        }
    }

    VkClearValue clear_vals[2]{};
    clear_vals[0].color.float32[0] = desc.bg_color[0];
    clear_vals[0].color.float32[1] = desc.bg_color[1];
    clear_vals[0].color.float32[2] = desc.bg_color[2];
    clear_vals[0].color.float32[3] = desc.bg_color[3];
    clear_vals[1].depthStencil.depth = 1.0f;
    clear_vals[1].depthStencil.stencil = 0u;

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = impl_->rp_scene3d_depth;
    rpbi.framebuffer = impl_->scene3d_fb;
    rpbi.renderArea.offset = {0, 0};
    rpbi.renderArea.extent = {rw, rh};
    rpbi.clearValueCount = 2u;
    rpbi.pClearValues = clear_vals;

    vkCmdBeginRenderPass(slot->cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    rt.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (rt.mip_levels > 1u) rt.mipmaps_dirty = true;
    impl_->markTextureDirtyForShaderRead(target_rt, rt);

    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = 0.0f;
    vp.width = static_cast<float>(rw);
    vp.height = static_cast<float>(rh);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(slot->cmd, 0u, 1u, &vp);

    VkRect2D scissor{{0, 0}, {rw, rh}};
    vkCmdSetScissor(slot->cmd, 0u, 1u, &scissor);

    VkPipeline bound_pipe = VK_NULL_HANDLE;
    for (size_t i = 0; i < draws.size(); ++i) {
        const auto& d = draws[i];
        VkDescriptorSet ds = impl_->allocateDescSet(*slot, impl_->scene3d_dsl);
        if (!ds) continue;

        VkDescriptorImageInfo tex_info{};
        tex_info.imageView = d.view;
        tex_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorImageInfo samp_info{};
        samp_info.sampler = impl_->scene3d_sampler;

        VkDescriptorBufferInfo buf_info{};
        buf_info.buffer = ubo_vk_buf;
        buf_info.offset = static_cast<VkDeviceSize>(ubo_base_offset + i * ubo_stride);
        buf_info.range = sizeof(Scene3DUniformsV2);

        VkWriteDescriptorSet writes[3]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = ds;
        writes[0].dstBinding = 0u;
        writes[0].descriptorCount = 1u;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        writes[0].pImageInfo = &tex_info;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = ds;
        writes[1].dstBinding = 1u;
        writes[1].descriptorCount = 1u;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        writes[1].pImageInfo = &samp_info;

        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = ds;
        writes[2].dstBinding = 2u;
        writes[2].descriptorCount = 1u;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[2].pBufferInfo = &buf_info;

        vkUpdateDescriptorSets(impl_->device, 3u, writes, 0u, nullptr);

        if (d.pipeline != bound_pipe) {
            vkCmdBindPipeline(slot->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipeline);
            bound_pipe = d.pipeline;
        }
        vkCmdBindDescriptorSets(slot->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                impl_->scene3d_pipe_layout, 0u, 1u, &ds, 0u, nullptr);
        vkCmdDraw(slot->cmd, 6u, 1u, 0u, 0u);
    }

    vkCmdEndRenderPass(slot->cmd);
    slot->bound_graphics_pipeline = VK_NULL_HANDLE;

    const uint64_t prev_submitted = impl_->last_submitted_fence;
    const uint64_t f = sSubmitAndSignal(this);
    impl_->pollCompletedSlots();
    return f > prev_submitted;
}

VulkanOpsV2LiveCounts VulkanOpsV2::liveCounts() const noexcept {
    VulkanOpsV2LiveCounts c{};
    if (!impl_) return c;
    c.buffers = impl_->buffers.size();
    c.textures = impl_->textures.size();
    c.samplers = impl_->samplers.size();
    c.pipelines = impl_->pipelines.size();
    for (const auto& [_, t] : impl_->textures) {
        if (t.framebuffer) ++c.framebuffers;
    }
    if (impl_->active_slot) c.staging_buffers += impl_->active_slot->staging_bufs.size();
    for (const auto& s : impl_->in_flight_slots) c.staging_buffers += s->staging_bufs.size();
    for (const auto& s : impl_->free_slots) c.staging_buffers += s->staging_bufs.size();

    size_t internal_slot_arenas = 0u;
    auto countSlotArenas = [&](const Impl::SubmissionSlot& s) {
        if (s.transient_staging.buffer && s.transient_staging.mem.block_id != UINT32_MAX) ++internal_slot_arenas;
        if (s.transient_ubo.buffer && s.transient_ubo.mem.block_id != UINT32_MAX) ++internal_slot_arenas;
    };
    if (impl_->active_slot) countSlotArenas(*impl_->active_slot);
    for (const auto& s : impl_->in_flight_slots) countSlotArenas(*s);
    for (const auto& s : impl_->free_slots) countSlotArenas(*s);

    c.memory_blocks = impl_->slab_blocks.size() + impl_->active_dedicated_allocations;
    c.sub_allocations = (impl_->active_sub_allocations >= internal_slot_arenas)
                            ? (impl_->active_sub_allocations - internal_slot_arenas)
                            : 0u;
    c.dedicated_allocations = impl_->active_dedicated_allocations;
    c.queue_submits = impl_->queue_submit_count;
    c.frames_in_flight_limit = kVulkanFramesInFlightV2;
    return c;
}

uint64_t VulkanOpsV2::queueSubmitCount() const noexcept {
    return impl_ ? impl_->queue_submit_count : 0u;
}

DongGpuHandleV2 VulkanOpsV2::sCreateBuffer(void* ctx, const DongGpuBufferDescV2* desc) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || desc->size_bytes == 0) return kInvalidGpuHandleV2;
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (desc->usage == DongGpuBufferUsageV2::Uniform) usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    else usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

    Impl::BufferObj b{};
    if (!self->impl_->createDeviceBuffer(desc->size_bytes, usage, b)) return kInvalidGpuHandleV2;
    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->buffers.emplace(h, b);
    return h;
}

void VulkanOpsV2::sDestroyBuffer(void* ctx, DongGpuHandleV2 buf) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->buffers.find(buf);
    if (it == self->impl_->buffers.end()) return;
    self->impl_->destroyBufferObj(it->second, true);
    self->impl_->buffers.erase(it);
}

DongGpuHandleV2 VulkanOpsV2::sCreateTexture(void* ctx, const DongGpuTextureDescV2* desc) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || desc->width == 0 || desc->height == 0) return kInvalidGpuHandleV2;
    auto* impl = self->impl_;
    if (impl->limits.maxImageDimension2D > 0 &&
        (desc->width > impl->limits.maxImageDimension2D || desc->height > impl->limits.maxImageDimension2D)) {
        return kInvalidGpuHandleV2;
    }

    const VkFormat vk_fmt = toVkFormat(desc->format);
    uint32_t mip_levels = 1u;
    if (desc->enable_mipmaps) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(impl->physical, vk_fmt, &fp);
        const VkFormatFeatureFlags req_feats =
            VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((fp.optimalTilingFeatures & req_feats) == req_feats) {
            mip_levels = computeMipLevels(desc->width, desc->height);
        }
    }

    Impl::TextureObj t{};
    t.width = desc->width;
    t.height = desc->height;
    t.mip_levels = mip_levels;
    t.format = desc->format;
    t.vk_format = vk_fmt;
    t.render_target = (desc->render_target != DONG_FALSE);
    t.layout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (t.render_target) {
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = t.vk_format;
    ici.extent = {desc->width, desc->height, 1u};
    ici.mipLevels = t.mip_levels;
    ici.arrayLayers = 1u;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(impl->device, &ici, nullptr, &t.image) != VK_SUCCESS) return kInvalidGpuHandleV2;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(impl->device, t.image, &req);
    const uint32_t mem_idx = findMemoryType(
        impl->mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_idx == UINT32_MAX ||
        !impl->allocateMemorySlice(req, mem_idx, true, false, t.mem) ||
        vkBindImageMemory(impl->device, t.image, t.mem.memory, t.mem.offset) != VK_SUCCESS) {
        impl->destroyTextureObj(t);
        return kInvalidGpuHandleV2;
    }

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = t.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = t.vk_format;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.baseMipLevel = 0u;
    vci.subresourceRange.levelCount = t.mip_levels;
    vci.subresourceRange.layerCount = 1u;
    if (vkCreateImageView(impl->device, &vci, nullptr, &t.view) != VK_SUCCESS) {
        impl->destroyTextureObj(t);
        return kInvalidGpuHandleV2;
    }
    if (t.mip_levels > 1u) {
        vci.subresourceRange.levelCount = 1u;
        if (vkCreateImageView(impl->device, &vci, nullptr, &t.fb_view) != VK_SUCCESS) {
            impl->destroyTextureObj(t);
            return kInvalidGpuHandleV2;
        }
    } else {
        t.fb_view = t.view;
    }

    if (t.render_target) {
        VkRenderPass rp = impl->renderPassFor(t.vk_format, true);
        if (!rp) {
            impl->destroyTextureObj(t);
            return kInvalidGpuHandleV2;
        }
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = rp;
        fbci.attachmentCount = 1u;
        fbci.pAttachments = &t.fb_view;
        fbci.width = desc->width;
        fbci.height = desc->height;
        fbci.layers = 1u;
        if (vkCreateFramebuffer(impl->device, &fbci, nullptr, &t.framebuffer) != VK_SUCCESS) {
            impl->destroyTextureObj(t);
            return kInvalidGpuHandleV2;
        }
    }

    const DongGpuHandleV2 h = impl->next_handle++;
    auto [it, _] = impl->textures.emplace(h, t);
    impl->markTextureDirtyForShaderRead(h, it->second);
    return h;
}

void VulkanOpsV2::sDestroyTexture(void* ctx, DongGpuHandleV2 tex) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto* impl = self->impl_;
    if (tex == impl->scene3d_fb_target && impl->scene3d_fb) {
        if (impl->hasPendingGpuWork()) {
            Impl::DeferredDestroy d{};
            d.fence_value = impl->retireFenceTag();
            d.framebuffer = impl->scene3d_fb;
            impl->deferred_destroys.push_back(d);
        } else {
            vkDestroyFramebuffer(impl->device, impl->scene3d_fb, nullptr);
        }
        impl->scene3d_fb = VK_NULL_HANDLE;
        impl->scene3d_fb_target = kInvalidGpuHandleV2;
        impl->scene3d_fb_color_view = VK_NULL_HANDLE;
    }
    auto it = impl->textures.find(tex);
    if (it == impl->textures.end()) return;
    impl->destroyTextureObj(it->second, true);
    impl->textures.erase(it);
}

DongGpuHandleV2 VulkanOpsV2::sImportExternalTexture(void* ctx, const DongGpuExternalTextureDescV2* desc) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || desc->width == 0u || desc->height == 0u || desc->native_handle == 0u) {
        return kInvalidGpuHandleV2;
    }
    auto* impl = self->impl_;

    if (desc->kind == DONG_GPU_EXT_TEX_OPAQUE_HOST) {
        auto src_it = impl->textures.find(static_cast<DongGpuHandleV2>(desc->native_handle));
        if (src_it == impl->textures.end()) return kInvalidGpuHandleV2;
        if (src_it->second.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            if (auto* slot = impl->ensureActiveSlot()) {
                transitionTracked(slot->cmd, src_it->second.image, src_it->second.layout,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, src_it->second.mip_levels);
                src_it->second.dirty_for_shader_read = false;
            }
        }
        Impl::TextureObj t = src_it->second;
        t.mem = {};
        t.framebuffer = VK_NULL_HANDLE;
        t.fb_view = VK_NULL_HANDLE;
        t.render_target = false;
        t.external_image = true;
        t.owns_view = false;
        t.dirty_for_shader_read = false;
        t.external_native_handle = desc->native_handle;
        t.release_cb = desc->release_callback;
        t.release_user_data = desc->release_user_data;
        const DongGpuHandleV2 h = impl->next_handle++;
        auto [it, _] = impl->textures.emplace(h, t);
        if (it->second.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            impl->markTextureDirtyForShaderRead(h, it->second);
        }
        return h;
    }

    if (desc->kind != DONG_GPU_EXT_TEX_VULKAN_IMAGE) {
        return kInvalidGpuHandleV2;
    }

#if defined(VK_USE_64_BIT_PTR_DEFINES) && (VK_USE_64_BIT_PTR_DEFINES == 1)
    VkImage vk_img = reinterpret_cast<VkImage>(static_cast<uintptr_t>(desc->native_handle));
    VkImageView ext_view = reinterpret_cast<VkImageView>(static_cast<uintptr_t>(desc->native_view));
#else
    VkImage vk_img = static_cast<VkImage>(desc->native_handle);
    VkImageView ext_view = static_cast<VkImageView>(desc->native_view);
#endif
    if (vk_img == VK_NULL_HANDLE) return kInvalidGpuHandleV2;

    Impl::TextureObj t{};
    t.image = vk_img;
    t.width = desc->width;
    t.height = desc->height;
    t.mip_levels = 1u;
    t.format = desc->format;
    t.vk_format = (desc->native_format != 0u) ? static_cast<VkFormat>(desc->native_format)
                                              : toVkFormat(desc->format);
    t.layout = (desc->native_layout != 0u) ? static_cast<VkImageLayout>(desc->native_layout)
                                           : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t.render_target = false;
    t.external_image = true;
    t.external_native_handle = desc->native_handle;
    t.release_cb = desc->release_callback;
    t.release_user_data = desc->release_user_data;

    if (ext_view != VK_NULL_HANDLE) {
        t.view = ext_view;
        t.fb_view = ext_view;
        t.owns_view = false;
    } else {
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = t.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = t.vk_format;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = 1u;
        vci.subresourceRange.layerCount = 1u;
        if (vkCreateImageView(impl->device, &vci, nullptr, &t.view) != VK_SUCCESS) {
            return kInvalidGpuHandleV2;
        }
        t.fb_view = t.view;
        t.owns_view = true;
    }

    const DongGpuHandleV2 h = impl->next_handle++;
    auto [it, _] = impl->textures.emplace(h, t);
    impl->markTextureDirtyForShaderRead(h, it->second);
    return h;
}

void VulkanOpsV2::sReleaseExternalTexture(void* ctx, DongGpuHandleV2 tex) {
    sDestroyTexture(ctx, tex);
}

DongBool VulkanOpsV2::sReadbackTextureRGBA8(void* ctx, DongGpuHandleV2 tex,
                                            uint8_t* out_rgba, size_t capacity_bytes,
                                            uint32_t* out_width, uint32_t* out_height) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return DONG_FALSE;
    auto it = self->impl_->textures.find(tex);
    if (it == self->impl_->textures.end()) return DONG_FALSE;
    if (out_width) *out_width = it->second.width;
    if (out_height) *out_height = it->second.height;
    const size_t needed = static_cast<size_t>(it->second.width) * static_cast<size_t>(it->second.height) * 4u;
    if (!out_rgba) return DONG_TRUE;
    if (capacity_bytes < needed) return DONG_FALSE;

    std::vector<uint8_t> tmp;
    uint32_t w = 0u, h = 0u;
    if (!self->readbackTextureRGBA8(tex, tmp, w, h) || tmp.size() < needed) {
        return DONG_FALSE;
    }
    std::memcpy(out_rgba, tmp.data(), needed);
    return DONG_TRUE;
}

DongGpuHandleV2 VulkanOpsV2::sCreateSampler(void* ctx, DongGpuSamplerFilterV2 filter) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return kInvalidGpuHandleV2;
    const VkFilter f = (filter == DongGpuSamplerFilterV2::Linear) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = f;
    sci.minFilter = f;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler samp = VK_NULL_HANDLE;
    if (vkCreateSampler(self->impl_->device, &sci, nullptr, &samp) != VK_SUCCESS) {
        return kInvalidGpuHandleV2;
    }
    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->samplers.emplace(h, samp);
    return h;
}

void VulkanOpsV2::sDestroySampler(void* ctx, DongGpuHandleV2 sampler) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->samplers.find(sampler);
    if (it == self->impl_->samplers.end()) return;
    if (self->impl_->hasPendingGpuWork()) {
        Impl::DeferredDestroy d{};
        d.fence_value = self->impl_->retireFenceTag();
        d.sampler = it->second;
        self->impl_->deferred_destroys.push_back(d);
    } else {
        vkDestroySampler(self->impl_->device, it->second, nullptr);
    }
    self->impl_->samplers.erase(it);
}

DongGpuHandleV2 VulkanOpsV2::sCreatePipeline(void* ctx, const DongGpuPipelineDescV2* desc) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || !desc->vs_code.data || !desc->fs_code.data) {
        return kInvalidGpuHandleV2;
    }
    if (desc->vs_code.size == 0 || (desc->vs_code.size % 4u) != 0u ||
        desc->fs_code.size == 0 || (desc->fs_code.size % 4u) != 0u ||
        (desc->binding_count > 0 && !desc->bindings) ||
        desc->binding_count > kMaxDrawBindingsV2) {
        return kInvalidGpuHandleV2;
    }
    auto* impl = self->impl_;
    VkRenderPass rp = impl->renderPassFor(toVkFormat(desc->color_format), true);
    if (!rp) {
        return kInvalidGpuHandleV2;
    }
    Impl::PipelineObj p{};
    if (desc->binding_count > 0) {
        p.bindings.assign(desc->bindings, desc->bindings + desc->binding_count);
    }

    VkShaderModuleCreateInfo vs_ci{};
    vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    vs_ci.codeSize = desc->vs_code.size;
    vs_ci.pCode = reinterpret_cast<const uint32_t*>(desc->vs_code.data);
    if (vkCreateShaderModule(impl->device, &vs_ci, nullptr, &p.vs) != VK_SUCCESS) return kInvalidGpuHandleV2;

    VkShaderModuleCreateInfo fs_ci{};
    fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    fs_ci.codeSize = desc->fs_code.size;
    fs_ci.pCode = reinterpret_cast<const uint32_t*>(desc->fs_code.data);
    if (vkCreateShaderModule(impl->device, &fs_ci, nullptr, &p.fs) != VK_SUCCESS) {
        impl->destroyPipelineObj(p);
        return kInvalidGpuHandleV2;
    }

    VkDescriptorSetLayoutBinding dsl_bindings[kMaxDrawBindingsV2]{};
    for (size_t i = 0; i < desc->binding_count; ++i) {
        const auto& b = desc->bindings[i];
        dsl_bindings[i].binding = b.slot;
        dsl_bindings[i].descriptorType = toVkDescriptorType(b.kind);
        dsl_bindings[i].descriptorCount = 1u;
        dsl_bindings[i].stageFlags = toVkStageFlags(b.stage_mask);
    }

    VkDescriptorSetLayoutCreateInfo dsl_ci{};
    dsl_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dsl_ci.bindingCount = static_cast<uint32_t>(desc->binding_count);
    dsl_ci.pBindings = desc->binding_count > 0 ? dsl_bindings : nullptr;
    if (vkCreateDescriptorSetLayout(impl->device, &dsl_ci, nullptr, &p.dsl) != VK_SUCCESS) {
        impl->destroyPipelineObj(p);
        return kInvalidGpuHandleV2;
    }

    VkPipelineLayoutCreateInfo pl_ci{};
    pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl_ci.setLayoutCount = 1u;
    pl_ci.pSetLayouts = &p.dsl;
    if (vkCreatePipelineLayout(impl->device, &pl_ci, nullptr, &p.layout) != VK_SUCCESS) {
        impl->destroyPipelineObj(p);
        return kInvalidGpuHandleV2;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = p.vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = p.fs;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = desc->triangle_strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                                       : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1u;
    vp.scissorCount = 1u;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1u;
    cb.pAttachments = &cba;

    const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2u;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2u;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = p.layout;
    gpci.renderPass = rp;
    gpci.subpass = 0u;

    if (vkCreateGraphicsPipelines(impl->device, impl->pipeline_cache, 1u, &gpci, nullptr, &p.pipeline) != VK_SUCCESS) {
        impl->destroyPipelineObj(p);
        return kInvalidGpuHandleV2;
    }

    const DongGpuHandleV2 h = impl->next_handle++;
    impl->pipelines.emplace(h, std::move(p));
    return h;
}

void VulkanOpsV2::sDestroyPipeline(void* ctx, DongGpuHandleV2 pipe) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->pipelines.find(pipe);
    if (it == self->impl_->pipelines.end()) return;
    self->impl_->destroyPipelineObj(it->second, true);
    self->impl_->pipelines.erase(it);
}

void VulkanOpsV2::sBeginCopyPass(void* ctx) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    (void)self->impl_->ensureActiveSlot();
    self->impl_->in_copy_pass = true;
}

void VulkanOpsV2::sUploadBufferRegion(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                                      const void* data, size_t size_bytes) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !data || size_bytes == 0) return;
    auto* impl = self->impl_;
    auto it = impl->buffers.find(buf);
    if (it == impl->buffers.end() ||
        dst_offset > it->second.size ||
        size_bytes > it->second.size - dst_offset) {
        return;
    }
    auto& b = it->second;
    if (b.mem.mapped && !b.device_local_only) {
        std::memcpy(static_cast<uint8_t*>(b.mem.mapped) + dst_offset, data, size_bytes);
        return;
    }
    if (impl->in_render_pass) return;
    auto* slot = impl->ensureActiveSlot();
    if (!slot) return;

    VkBuffer staging_buf = VK_NULL_HANDLE;
    size_t staging_offset = 0u;
    void* staging_mapped = nullptr;
    if (!impl->allocateFromSlotArena(*slot, slot->transient_staging, slot->transient_staging_used,
                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     size_bytes, 16u, 262144u,
                                     staging_buf, staging_offset, staging_mapped)) {
        return;
    }
    std::memcpy(staging_mapped, data, size_bytes);
    VkBufferCopy region{};
    region.srcOffset = static_cast<VkDeviceSize>(staging_offset);
    region.dstOffset = static_cast<VkDeviceSize>(dst_offset);
    region.size = static_cast<VkDeviceSize>(size_bytes);
    vkCmdCopyBuffer(slot->cmd, staging_buf, b.buffer, 1u, &region);
    slot->has_pending_buffer_transfers = true;
}

void VulkanOpsV2::sUploadTextureSubrect(void* ctx, DongGpuHandleV2 tex,
                                        uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                        const void* data, size_t row_pitch_bytes) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !data || w == 0 || h == 0) return;
    auto* impl = self->impl_;
    if (impl->in_render_pass) return;
    auto it = impl->textures.find(tex);
    if (it == impl->textures.end()) return;
    auto& t = it->second;
    if (x >= t.width || y >= t.height || w > t.width - x || h > t.height - y) return;
    const size_t tight_pitch = static_cast<size_t>(w) * bytesPerPixel(t.format);
    if (row_pitch_bytes < tight_pitch) return;
    if (static_cast<size_t>(h) > (SIZE_MAX / tight_pitch)) return;
    auto* slot = impl->ensureActiveSlot();
    if (!slot) return;

    const size_t total_bytes = tight_pitch * static_cast<size_t>(h);
    VkBuffer staging_buf = VK_NULL_HANDLE;
    size_t staging_offset = 0u;
    void* staging_mapped = nullptr;
    if (!impl->allocateFromSlotArena(*slot, slot->transient_staging, slot->transient_staging_used,
                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     total_bytes, 16u, 262144u,
                                     staging_buf, staging_offset, staging_mapped)) {
        return;
    }

    if (row_pitch_bytes == tight_pitch) {
        std::memcpy(staging_mapped, data, total_bytes);
    } else {
        const auto* src = static_cast<const uint8_t*>(data);
        auto* dst = static_cast<uint8_t*>(staging_mapped);
        for (uint32_t row = 0; row < h; ++row) {
            std::memcpy(dst + row * tight_pitch, src + row * row_pitch_bytes, tight_pitch);
        }
    }

    transitionTracked(slot->cmd, t.image, t.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0u, 1u);
    VkBufferImageCopy region{};
    region.bufferOffset = static_cast<VkDeviceSize>(staging_offset);
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1u;
    region.imageOffset = {static_cast<int32_t>(x), static_cast<int32_t>(y), 0};
    region.imageExtent = {w, h, 1u};
    vkCmdCopyBufferToImage(slot->cmd, staging_buf, t.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
    transitionTracked(slot->cmd, t.image, t.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, 1u);
}

void VulkanOpsV2::sCopyTextureSubrect(void* ctx,
                                      DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                                      DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                                      uint32_t w, uint32_t h) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || w == 0u || h == 0u || src_tex == dst_tex) return;
    auto* impl = self->impl_;
    if (impl->in_render_pass) return;
    auto sit = impl->textures.find(src_tex);
    auto dit = impl->textures.find(dst_tex);
    if (sit == impl->textures.end() || dit == impl->textures.end()) return;
    auto& st = sit->second;
    auto& dt = dit->second;
    if (src_x >= st.width || src_y >= st.height || dst_x >= dt.width || dst_y >= dt.height) return;
    const uint32_t cw = std::min({w, st.width - src_x, dt.width - dst_x});
    const uint32_t ch = std::min({h, st.height - src_y, dt.height - dst_y});
    if (cw == 0u || ch == 0u) return;
    auto* slot = impl->ensureActiveSlot();
    if (!slot) return;

    transitionTracked(slot->cmd, st.image, st.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0u, 1u);
    transitionTracked(slot->cmd, dt.image, dt.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0u, 1u);

    VkImageCopy region{};
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1u;
    region.srcOffset = {static_cast<int32_t>(src_x), static_cast<int32_t>(src_y), 0};
    region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.dstSubresource.layerCount = 1u;
    region.dstOffset = {static_cast<int32_t>(dst_x), static_cast<int32_t>(dst_y), 0};
    region.extent = {cw, ch, 1u};
    vkCmdCopyImage(slot->cmd,
                   st.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   dt.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1u, &region);

    const VkImageLayout src_restore = st.render_target ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                                                       : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    transitionTracked(slot->cmd, st.image, st.layout, src_restore, 0u, 1u);
    if (src_restore != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        impl->markTextureDirtyForShaderRead(src_tex, st);
    }
    transitionTracked(slot->cmd, dt.image, dt.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, 1u);
}

void VulkanOpsV2::sEndCopyPass(void* ctx) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    self->impl_->in_copy_pass = false;
}

void VulkanOpsV2::sBeginRenderPass(void* ctx, DongGpuHandleV2 target_rt,
                                   const float clear_color[4], DongBool clear,
                                   uint32_t width, uint32_t height) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || width == 0 || height == 0) return;
    auto* impl = self->impl_;
    auto it = impl->textures.find(target_rt);
    if (it == impl->textures.end() || !it->second.framebuffer) return;
    const bool do_clear = (clear != DONG_FALSE);
    VkRenderPass rp = impl->renderPassFor(it->second.vk_format, do_clear);
    if (!rp) return;
    auto* slot = impl->ensureActiveSlot();
    if (!slot) return;

    auto& rt = it->second;
    const uint32_t clamped_w = std::min(width, rt.width);
    const uint32_t clamped_h = std::min(height, rt.height);
    if (clamped_w == 0 || clamped_h == 0) return;

    impl->flushPendingBufferTransfers(*slot);

    if (!do_clear) {
        transitionTracked(slot->cmd, rt.image, rt.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0u, 1u);
    }

    // O(dirty) transition of only finished offscreen RTs / newly created sampled textures.
    impl->flushDirtyShaderReadTextures(slot->cmd, target_rt);

    VkClearValue cv{};
    if (clear_color) {
        cv.color.float32[0] = clear_color[0];
        cv.color.float32[1] = clear_color[1];
        cv.color.float32[2] = clear_color[2];
        cv.color.float32[3] = clear_color[3];
    }

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = rp;
    rpbi.framebuffer = rt.framebuffer;
    rpbi.renderArea.offset = {0, 0};
    rpbi.renderArea.extent = {clamped_w, clamped_h};
    rpbi.clearValueCount = do_clear ? 1u : 0u;
    rpbi.pClearValues = do_clear ? &cv : nullptr;

    vkCmdBeginRenderPass(slot->cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    slot->bound_graphics_pipeline = VK_NULL_HANDLE;
    rt.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (rt.mip_levels > 1u) {
        rt.mipmaps_dirty = true;
    }
    impl->markTextureDirtyForShaderRead(target_rt, rt);

    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = static_cast<float>(clamped_h);
    vp.width = static_cast<float>(clamped_w);
    vp.height = -static_cast<float>(clamped_h);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(slot->cmd, 0u, 1u, &vp);

    VkRect2D scissor{{0, 0}, {clamped_w, clamped_h}};
    vkCmdSetScissor(slot->cmd, 0u, 1u, &scissor);

    impl->in_render_pass = true;
    impl->active_rt = target_rt;
    impl->active_rt_w = clamped_w;
    impl->active_rt_h = clamped_h;
}

void VulkanOpsV2::sSetScissor(void* ctx, const DongGpuScissorV2* scissor) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !self->impl_->in_render_pass || !self->impl_->active_slot) return;
    VkRect2D sc{};
    if (scissor) {
        const int64_t rt_w = static_cast<int64_t>(self->impl_->active_rt_w);
        const int64_t rt_h = static_cast<int64_t>(self->impl_->active_rt_h);
        const int64_t x0 = std::clamp<int64_t>(scissor->x, 0, rt_w);
        const int64_t y0 = std::clamp<int64_t>(scissor->y, 0, rt_h);
        const int64_t x1 = std::clamp<int64_t>(static_cast<int64_t>(scissor->x) + scissor->w, x0, rt_w);
        const int64_t y1 = std::clamp<int64_t>(static_cast<int64_t>(scissor->y) + scissor->h, y0, rt_h);
        sc.offset = {static_cast<int32_t>(x0), static_cast<int32_t>(y0)};
        sc.extent = {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)};
    } else {
        sc.offset = {0, 0};
        sc.extent = {self->impl_->active_rt_w, self->impl_->active_rt_h};
    }
    vkCmdSetScissor(self->impl_->active_slot->cmd, 0u, 1u, &sc);
}

void VulkanOpsV2::sDrawInstanced(void* ctx, const DongGpuDrawDescV2* desc) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !self->impl_->in_render_pass || !desc) return;
    if ((desc->binding_count > 0 && !desc->bindings) || desc->binding_count > kMaxDrawBindingsV2) return;
    auto* impl = self->impl_;
    auto pit = impl->pipelines.find(desc->pipeline);
    if (pit == impl->pipelines.end() || !impl->active_slot) return;
    auto& pipe = pit->second;
    auto* slot = impl->active_slot.get();

    VkDescriptorSet ds = impl->allocateDescSet(*slot, pipe.dsl);
    if (!ds) return;

    // Fixed stack-allocated descriptor arrays: zero per-draw heap allocations and stable addresses.
    VkDescriptorBufferInfo buf_infos[kMaxDrawBindingsV2]{};
    VkDescriptorImageInfo img_infos[kMaxDrawBindingsV2]{};
    VkWriteDescriptorSet writes[kMaxDrawBindingsV2]{};
    size_t buf_count = 0u;
    size_t img_count = 0u;
    uint32_t write_count = 0u;

    for (size_t i = 0; i < desc->binding_count; ++i) {
        const auto& b = desc->bindings[i];
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = ds;
        w.dstBinding = b.slot;
        w.descriptorCount = 1u;
        w.descriptorType = toVkDescriptorType(b.kind);

        if (b.kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER ||
            b.kind == DONG_GPU_BINDING_KIND_BUFFER) {
            auto bit = impl->buffers.find(b.handle);
            if (bit == impl->buffers.end()) return;
            VkDescriptorBufferInfo& bi = buf_infos[buf_count++];
            bi.buffer = bit->second.buffer;
            bi.offset = b.buffer_offset;
            bi.range = (b.buffer_size > 0) ? b.buffer_size : VK_WHOLE_SIZE;
            w.pBufferInfo = &bi;
        } else if (b.kind == DONG_GPU_BINDING_KIND_TEXTURE) {
            if (b.handle == impl->active_rt) return;
            auto tit = impl->textures.find(b.handle);
            if (tit == impl->textures.end()) return;
            if (tit->second.external_image && !tit->second.owns_view && tit->second.external_native_handle != 0u) {
                if (auto sit = impl->textures.find(static_cast<DongGpuHandleV2>(tit->second.external_native_handle));
                    sit != impl->textures.end()) {
                    if (b.handle == impl->active_rt || sit->first == impl->active_rt) return;
                    tit->second.layout = sit->second.layout;
                }
            }
            if (tit->second.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                return;
            }
            VkDescriptorImageInfo& ii = img_infos[img_count++];
            ii.imageView = tit->second.view;
            ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            w.pImageInfo = &ii;
        } else if (b.kind == DONG_GPU_BINDING_KIND_SAMPLER) {
            auto sit = impl->samplers.find(b.handle);
            if (sit == impl->samplers.end()) return;
            VkDescriptorImageInfo& ii = img_infos[img_count++];
            ii.sampler = sit->second;
            w.pImageInfo = &ii;
        } else {
            continue;
        }
        writes[write_count++] = w;
    }

    if (write_count > 0u) {
        vkUpdateDescriptorSets(impl->device, write_count, writes, 0u, nullptr);
    }
    if (slot->bound_graphics_pipeline != pipe.pipeline) {
        vkCmdBindPipeline(slot->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe.pipeline);
        slot->bound_graphics_pipeline = pipe.pipeline;
    }
    vkCmdBindDescriptorSets(slot->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe.layout,
                            0u, 1u, &ds, 0u, nullptr);
    vkCmdDraw(slot->cmd, desc->vertex_count, desc->instance_count, 0u, desc->first_instance);
}

void VulkanOpsV2::sEndRenderPass(void* ctx) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || !self->impl_->in_render_pass || !self->impl_->active_slot) return;
    auto* impl = self->impl_;
    vkCmdEndRenderPass(impl->active_slot->cmd);
    impl->active_slot->bound_graphics_pipeline = VK_NULL_HANDLE;
    impl->in_render_pass = false;
    impl->active_rt = kInvalidGpuHandleV2;
    impl->active_rt_w = 0u;
    impl->active_rt_h = 0u;
}

uint64_t VulkanOpsV2::sSubmitAndSignal(void* ctx) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return 0u;
    auto* impl = self->impl_;
    if (!impl->active_slot || !impl->active_slot->recording) {
        return impl->last_submitted_fence;
    }
    auto slot = std::move(impl->active_slot);
    if (impl->in_render_pass) {
        vkCmdEndRenderPass(slot->cmd);
        slot->bound_graphics_pipeline = VK_NULL_HANDLE;
        impl->in_render_pass = false;
        impl->active_rt = kInvalidGpuHandleV2;
        impl->active_rt_w = 0u;
        impl->active_rt_h = 0u;
    }
    impl->in_copy_pass = false;

    if (vkEndCommandBuffer(slot->cmd) != VK_SUCCESS) {
        impl->destroySlot(*slot);
        return impl->last_submitted_fence;
    }

    const uint64_t fval = impl->next_fence;
    slot->fence_value = fval;

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &slot->cmd;
    if (vkQueueSubmit(impl->queue, 1u, &si, slot->fence) != VK_SUCCESS) {
        impl->destroySlot(*slot);
        return impl->last_submitted_fence;
    }
    ++impl->queue_submit_count;
    ++impl->next_fence;
    impl->last_submitted_fence = fval;
    impl->in_flight_slots.push_back(std::move(slot));
    return fval;
}

uint64_t VulkanOpsV2::sQueryCompletedFence(void* ctx) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_) return 0u;
    self->impl_->pollCompletedSlots();
    return self->impl_->completed_fence;
}

void VulkanOpsV2::sWaitFence(void* ctx, uint64_t fence_value) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !self->impl_ || fence_value == 0u) return;
    auto* impl = self->impl_;
    for (auto& s : impl->in_flight_slots) {
        if (s->fence_value <= fence_value) {
            (void)vkWaitForFences(impl->device, 1u, &s->fence, VK_TRUE, UINT64_MAX);
        }
    }
    impl->pollCompletedSlots();
}

DongBool VulkanOpsV2::sAttachSurface(void* ctx, const DongGpuSurfaceDescV2* desc) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self || !desc || desc->struct_size < sizeof(DongGpuSurfaceDescV2)) return DONG_FALSE;
    self->setVsync(desc->vsync != DONG_FALSE);
    switch (desc->kind) {
        case DONG_GPU_SURFACE_WIN32:
            return self->attachWin32Window(desc->handle_a, desc->handle_b, desc->width, desc->height)
                       ? DONG_TRUE : DONG_FALSE;
        case DONG_GPU_SURFACE_XLIB:
            return self->attachXlibWindow(desc->handle_a,
                                          static_cast<unsigned long>(reinterpret_cast<uintptr_t>(desc->handle_b)),
                                          desc->width, desc->height)
                       ? DONG_TRUE : DONG_FALSE;
        case DONG_GPU_SURFACE_WAYLAND:
            return self->attachWaylandWindow(desc->handle_a, desc->handle_b, desc->width, desc->height)
                       ? DONG_TRUE : DONG_FALSE;
        case DONG_GPU_SURFACE_ANDROID:
            return self->attachAndroidWindow(desc->handle_a, desc->width, desc->height)
                       ? DONG_TRUE : DONG_FALSE;
        default:
            return DONG_FALSE;
    }
}

DongBool VulkanOpsV2::sResizeSurface(void* ctx, uint32_t width, uint32_t height, float dpi_scale) {
    (void)dpi_scale;
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self) return DONG_FALSE;
    return self->resizeSwapchain(width, height) ? DONG_TRUE : DONG_FALSE;
}

void VulkanOpsV2::sSetSurfaceVsync(void* ctx, DongBool enabled) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (self) self->setVsync(enabled != DONG_FALSE);
}

DongBool VulkanOpsV2::sPresentSurfaceTexture(void* ctx, DongGpuHandleV2 src_rgba_tex) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (!self) return DONG_FALSE;
    return self->presentTexture(src_rgba_tex) ? DONG_TRUE : DONG_FALSE;
}

void VulkanOpsV2::sDetachSurface(void* ctx) {
    auto* self = static_cast<VulkanOpsV2*>(ctx);
    if (self) self->detachSwapchain();
}

DongBool VulkanOpsV2::sHasSurface(const void* ctx) {
    const auto* self = static_cast<const VulkanOpsV2*>(ctx);
    return (self && self->hasSwapchain()) ? DONG_TRUE : DONG_FALSE;
}

} // namespace dong::gpu_backend::v2
