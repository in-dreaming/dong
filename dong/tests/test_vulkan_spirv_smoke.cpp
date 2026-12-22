// Zero-compiler Vulkan smoke test for embedded Slang SPIR-V v2 shaders.
// Links ONLY -lvulkan (no slang-compiler, no dxcompiler, no SDL3).
// Creates VkShaderModule, VkDescriptorSetLayout, VkPipelineLayout, and
// VkGraphicsPipeline directly from dong_shaders_embedded.hpp BindingDesc[].

#ifndef DONG_SHADER_TARGET_SPIRV
#define DONG_SHADER_TARGET_SPIRV 1
#endif

#include <vulkan/vulkan.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../backends/gpu/generated_shaders/dong_shaders_embedded.hpp"
#include "../backends/gpu/shaders/dong_shader_types_v2.h"

namespace {

using namespace dong::gpu_backend::embedded_shaders;

constexpr uint32_t kWidth = 256u;
constexpr uint32_t kHeight = 256u;
constexpr float kPi = 3.14159265358979323846f;

int g_failures = 0;

void checkTrue(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        g_failures++;
    }
}

#define CHECK(x) checkTrue((x), #x, __LINE__)
#define VK_CHECK(expr)                                                            \
    do {                                                                          \
        VkResult _res = (expr);                                                   \
        if (_res != VK_SUCCESS) {                                                 \
            std::fprintf(stderr, "VK FAIL line %d: %s -> %d\n", __LINE__, #expr,  \
                         static_cast<int>(_res));                                 \
            return 1;                                                             \
        }                                                                         \
    } while (0)

struct SceneUniforms {
    float viewport[4];
    float transform[16];
};
static_assert(sizeof(SceneUniforms) == 80, "Uniform buffer must be 80 bytes");

// Deterministic IEEE-754 float32 -> float16 (round-to-nearest-even).
uint16_t floatToHalf(float f) noexcept {
    uint32_t x = 0u;
    std::memcpy(&x, &f, sizeof(x));
    const uint32_t sign = (x >> 16u) & 0x8000u;
    const int32_t exp = static_cast<int32_t>((x >> 23u) & 0xFFu) - 127;
    uint32_t mant = x & 0x007FFFFFu;
    if (exp > 15) {
        return static_cast<uint16_t>(sign | 0x7C00u | (mant ? 0x0200u : 0u));
    }
    if (exp > -15) {
        const uint32_t h_exp = static_cast<uint32_t>(exp + 15) << 10u;
        const uint32_t round_bit = 0x00001000u;
        mant += round_bit;
        if (mant & 0x00800000u) {
            return static_cast<uint16_t>(sign | (h_exp + 0x0400u));
        }
        return static_cast<uint16_t>(sign | h_exp | (mant >> 13u));
    }
    if (exp >= -24) {
        mant |= 0x00800000u;
        const uint32_t shift = static_cast<uint32_t>(-14 - exp);
        return static_cast<uint16_t>(sign | (mant >> (shift + 13u)));
    }
    return static_cast<uint16_t>(sign);
}

VkDescriptorType toVkDescriptorType(BindingKind kind) noexcept {
    switch (kind) {
        case BindingKind::ConstantBuffer:
            return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case BindingKind::Buffer:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case BindingKind::Texture:
            return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        case BindingKind::Sampler:
            return VK_DESCRIPTOR_TYPE_SAMPLER;
        default:
            return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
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

struct BufferObj {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
};

struct ImageObj {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct PipelineObj {
    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule fs = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

VkResult createHostBuffer(VkDevice device,
                          const VkPhysicalDeviceMemoryProperties& mem_props,
                          VkDeviceSize size,
                          VkBufferUsageFlags usage,
                          const void* initial_data,
                          BufferObj& out) {
    out.size = size;
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateBuffer(device, &bci, nullptr, &out.buffer);
    if (r != VK_SUCCESS) return r;

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, out.buffer, &req);
    const uint32_t mem_idx = findMemoryType(
        mem_props, req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mem_idx == UINT32_MAX) return VK_ERROR_OUT_OF_DEVICE_MEMORY;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mem_idx;
    r = vkAllocateMemory(device, &mai, nullptr, &out.memory);
    if (r != VK_SUCCESS) return r;
    r = vkBindBufferMemory(device, out.buffer, out.memory, 0);
    if (r != VK_SUCCESS) return r;

    if (initial_data) {
        void* mapped = nullptr;
        r = vkMapMemory(device, out.memory, 0, size, 0, &mapped);
        if (r != VK_SUCCESS) return r;
        std::memcpy(mapped, initial_data, static_cast<size_t>(size));
        vkUnmapMemory(device, out.memory);
    }
    return VK_SUCCESS;
}

void destroyBuffer(VkDevice device, BufferObj& b) {
    if (b.buffer) vkDestroyBuffer(device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(device, b.memory, nullptr);
    b = {};
}

VkResult createImage2D(VkDevice device,
                       const VkPhysicalDeviceMemoryProperties& mem_props,
                       uint32_t width, uint32_t height,
                       VkFormat format,
                       VkImageUsageFlags usage,
                       ImageObj& out) {
    out.width = width;
    out.height = height;
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {width, height, 1u};
    ici.mipLevels = 1u;
    ici.arrayLayers = 1u;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(device, &ici, nullptr, &out.image);
    if (r != VK_SUCCESS) return r;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device, out.image, &req);
    const uint32_t mem_idx =
        findMemoryType(mem_props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_idx == UINT32_MAX) return VK_ERROR_OUT_OF_DEVICE_MEMORY;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mem_idx;
    r = vkAllocateMemory(device, &mai, nullptr, &out.memory);
    if (r != VK_SUCCESS) return r;
    r = vkBindImageMemory(device, out.image, out.memory, 0);
    if (r != VK_SUCCESS) return r;

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = out.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = 1u;
    vci.subresourceRange.layerCount = 1u;
    return vkCreateImageView(device, &vci, nullptr, &out.view);
}

void destroyImage(VkDevice device, ImageObj& img) {
    if (img.view) vkDestroyImageView(device, img.view, nullptr);
    if (img.image) vkDestroyImage(device, img.image, nullptr);
    if (img.memory) vkFreeMemory(device, img.memory, nullptr);
    img = {};
}

void cmdTransitionImage(VkCommandBuffer cmd, VkImage image,
                        VkImageLayout old_layout, VkImageLayout new_layout,
                        VkAccessFlags src_access, VkAccessFlags dst_access,
                        VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1u;
    barrier.subresourceRange.layerCount = 1u;
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

VkResult buildPipelineFromEmbedded(VkDevice device,
                                   VkRenderPass render_pass,
                                   const char* shader_name,
                                   PipelineObj& out) {
    const EmbeddedShader* shader = findShader(shader_name);
    if (!shader) {
        std::fprintf(stderr, "Missing embedded shader: %s\n", shader_name);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const ByteSlice vs_code = findBlob(shader, "vsMain", ShaderStage::Vertex, ShaderTarget::Spirv);
    const ByteSlice fs_code = findBlob(shader, "fsMain", ShaderStage::Fragment, ShaderTarget::Spirv);
    if (!vs_code.data || !fs_code.data || (vs_code.size % 4u) != 0u || (fs_code.size % 4u) != 0u) {
        std::fprintf(stderr, "Invalid SPIR-V blob for %s\n", shader_name);
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    VkShaderModuleCreateInfo vs_ci{};
    vs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    vs_ci.codeSize = vs_code.size;
    vs_ci.pCode = reinterpret_cast<const uint32_t*>(vs_code.data);
    VkResult r = vkCreateShaderModule(device, &vs_ci, nullptr, &out.vs);
    if (r != VK_SUCCESS) return r;

    VkShaderModuleCreateInfo fs_ci{};
    fs_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    fs_ci.codeSize = fs_code.size;
    fs_ci.pCode = reinterpret_cast<const uint32_t*>(fs_code.data);
    r = vkCreateShaderModule(device, &fs_ci, nullptr, &out.fs);
    if (r != VK_SUCCESS) return r;

    // Build descriptor set layout directly from reflected BindingDesc[] (zero slang-compiler!).
    std::vector<VkDescriptorSetLayoutBinding> bindings(shader->binding_count);
    for (size_t i = 0; i < shader->binding_count; ++i) {
        const BindingDesc& bd = shader->bindings[i];
        bindings[i].binding = bd.slot;
        bindings[i].descriptorType = toVkDescriptorType(bd.kind);
        bindings[i].descriptorCount = 1u;
        bindings[i].stageFlags = toVkStageFlags(bd.stage_mask);
    }
    VkDescriptorSetLayoutCreateInfo dsl_ci{};
    dsl_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dsl_ci.bindingCount = static_cast<uint32_t>(bindings.size());
    dsl_ci.pBindings = bindings.data();
    r = vkCreateDescriptorSetLayout(device, &dsl_ci, nullptr, &out.dsl);
    if (r != VK_SUCCESS) return r;

    VkPipelineLayoutCreateInfo pl_ci{};
    pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl_ci.setLayoutCount = 1u;
    pl_ci.pSetLayouts = &out.dsl;
    r = vkCreatePipelineLayout(device, &pl_ci, nullptr, &out.layout);
    if (r != VK_SUCCESS) return r;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = out.vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = out.fs;
    stages[1].pName = "main";

    // Zero vertex buffers / attributes (SV_VertexID 0..3 instanced triangle strip).
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

    // Vulkan 1.1+ negative viewport height flips Y so px.y=0 maps to framebuffer row 0.
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = static_cast<float>(kHeight);
    viewport.width = static_cast<float>(kWidth);
    viewport.height = -static_cast<float>(kHeight);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {kWidth, kHeight};

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1u;
    vp.pViewports = &viewport;
    vp.scissorCount = 1u;
    vp.pScissors = &scissor;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Premultiplied alpha blending: One, InvSrcAlpha, Add.
    VkPipelineColorBlendAttachmentState att{};
    att.blendEnable = VK_TRUE;
    att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    att.colorBlendOp = VK_BLEND_OP_ADD;
    att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    att.alphaBlendOp = VK_BLEND_OP_ADD;
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1u;
    cb.pAttachments = &att;

    VkGraphicsPipelineCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pci.stageCount = 2u;
    pci.pStages = stages;
    pci.pVertexInputState = &vi;
    pci.pInputAssemblyState = &ia;
    pci.pViewportState = &vp;
    pci.pRasterizationState = &rs;
    pci.pMultisampleState = &ms;
    pci.pColorBlendState = &cb;
    pci.layout = out.layout;
    pci.renderPass = render_pass;
    pci.subpass = 0u;
    return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1u, &pci, nullptr, &out.pipeline);
}

void destroyPipeline(VkDevice device, PipelineObj& p) {
    if (p.pipeline) vkDestroyPipeline(device, p.pipeline, nullptr);
    if (p.layout) vkDestroyPipelineLayout(device, p.layout, nullptr);
    if (p.dsl) vkDestroyDescriptorSetLayout(device, p.dsl, nullptr);
    if (p.fs) vkDestroyShaderModule(device, p.fs, nullptr);
    if (p.vs) vkDestroyShaderModule(device, p.vs, nullptr);
    p = {};
}

const uint8_t* pixelAt(const uint8_t* rgba, uint32_t x, uint32_t y) {
    return rgba + (static_cast<size_t>(y) * kWidth + x) * 4u;
}

} // namespace

int main() {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "dong_vulkan_spirv_smoke";
    // Embedded Slang SPIR-V uses spirv_1_5, which requires Vulkan 1.2+.
    app.apiVersion = VK_API_VERSION_1_2;

    VkInstanceCreateInfo inst_ci{};
    inst_ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    inst_ci.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    VK_CHECK(vkCreateInstance(&inst_ci, nullptr, &instance));

    uint32_t dev_count = 0;
    VK_CHECK(vkEnumeratePhysicalDevices(instance, &dev_count, nullptr));
    CHECK(dev_count > 0u);
    std::vector<VkPhysicalDevice> phys_devs(dev_count);
    VK_CHECK(vkEnumeratePhysicalDevices(instance, &dev_count, phys_devs.data()));

    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties dev_props{};
    for (VkPhysicalDevice d : phys_devs) {
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.apiVersion < VK_API_VERSION_1_2) continue;
        if (!phys) {
            phys = d;
            dev_props = p;
        }
        if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
            phys = d;
            dev_props = p;
            break;
        }
    }
    CHECK(phys != VK_NULL_HANDLE);
    std::printf("Vulkan device: %s (api %u.%u.%u)\n",
                dev_props.deviceName,
                VK_API_VERSION_MAJOR(dev_props.apiVersion),
                VK_API_VERSION_MINOR(dev_props.apiVersion),
                VK_API_VERSION_PATCH(dev_props.apiVersion));

    uint32_t qf_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qf_count, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qf_count);
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qf_count, qfs.data());
    uint32_t qf_idx = UINT32_MAX;
    for (uint32_t i = 0; i < qf_count; ++i) {
        if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            qf_idx = i;
            break;
        }
    }
    CHECK(qf_idx != UINT32_MAX);

    VkPhysicalDeviceVulkan11Features v11_query{};
    v11_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    VkPhysicalDeviceFeatures2 feat2{};
    feat2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    feat2.pNext = &v11_query;
    vkGetPhysicalDeviceFeatures2(phys, &feat2);
    CHECK(v11_query.shaderDrawParameters == VK_TRUE);

    const float q_prio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = qf_idx;
    qci.queueCount = 1u;
    qci.pQueuePriorities = &q_prio;

    VkPhysicalDeviceVulkan11Features v11_enable{};
    v11_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    v11_enable.shaderDrawParameters = VK_TRUE;

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext = &v11_enable;
    dci.queueCreateInfoCount = 1u;
    dci.pQueueCreateInfos = &qci;
    VkDevice device = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDevice(phys, &dci, nullptr, &device));

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, qf_idx, 0u, &queue);

    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);

    // Offscreen render target + render pass + framebuffer.
    ImageObj color_target{};
    VK_CHECK(createImage2D(device, mem_props, kWidth, kHeight,
                           VK_FORMAT_R8G8B8A8_UNORM,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                           color_target));

    VkAttachmentDescription color_att{};
    color_att.format = VK_FORMAT_R8G8B8A8_UNORM;
    color_att.samples = VK_SAMPLE_COUNT_1_BIT;
    color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

    VkAttachmentReference color_ref{0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1u;
    subpass.pColorAttachments = &color_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0u;
    dep.srcStageMask = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1u;
    rpci.pAttachments = &color_att;
    rpci.subpassCount = 1u;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1u;
    rpci.pDependencies = &dep;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VK_CHECK(vkCreateRenderPass(device, &rpci, nullptr, &render_pass));

    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = render_pass;
    fbci.attachmentCount = 1u;
    fbci.pAttachments = &color_target.view;
    fbci.width = kWidth;
    fbci.height = kHeight;
    fbci.layers = 1u;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VK_CHECK(vkCreateFramebuffer(device, &fbci, nullptr, &framebuffer));

    // Build BOTH pipelines strictly from embedded SPIR-V + BindingDesc[].
    PipelineObj uber_pipe{};
    PipelineObj slug_pipe{};
    VK_CHECK(buildPipelineFromEmbedded(device, render_pass, "uber_quad_v2.slang", uber_pipe));
    VK_CHECK(buildPipelineFromEmbedded(device, render_pass, "slug_text_v2.slang", slug_pipe));
    std::printf("Pipelines created cleanly from embedded SPIR-V (zero slang-compiler/DXC/SDL3)\n");

    // Prepare uniform buffer (identity column-major transform).
    SceneUniforms ubo{};
    ubo.viewport[0] = static_cast<float>(kWidth);
    ubo.viewport[1] = static_cast<float>(kHeight);
    ubo.viewport[2] = 1.0f / static_cast<float>(kWidth);
    ubo.viewport[3] = 1.0f / static_cast<float>(kHeight);
    ubo.transform[0] = ubo.transform[5] = ubo.transform[10] = ubo.transform[15] = 1.0f;

    BufferObj ubo_buf{};
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(ubo),
                              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &ubo, ubo_buf));

    // Prepare 6 UberQuadInstanceV2 primitives.
    const DongGradientStopV2 grad_stops[4] = {
        // Linear gradient (0..1): red -> green
        {{1.0f, 0.0f, 0.0f, 1.0f}, 0.0f, {0.0f, 0.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f, 1.0f}, 1.0f, {0.0f, 0.0f, 0.0f}},
        // Radial gradient (2..3): white -> transparent
        {{1.0f, 1.0f, 1.0f, 1.0f}, 0.0f, {0.0f, 0.0f, 0.0f}},
        {{0.0f, 0.0f, 0.0f, 0.0f}, 1.0f, {0.0f, 0.0f, 0.0f}},
    };

    DongUberQuadInstanceV2 instances[6]{};
    // (a) Solid red rect
    instances[0].rect[0] = 8.0f;  instances[0].rect[1] = 8.0f;
    instances[0].rect[2] = 64.0f; instances[0].rect[3] = 64.0f;
    instances[0].color[0] = 1.0f; instances[0].color[3] = 1.0f;
    instances[0].params[0] = static_cast<float>(DONG_UBER_MAT_SOLID_RECT);

    // (b) 4-corner asymmetric rounded blue rect (tl=24, tr=0, br=24, bl=0)
    instances[1].rect[0] = 88.0f; instances[1].rect[1] = 8.0f;
    instances[1].rect[2] = 64.0f; instances[1].rect[3] = 64.0f;
    instances[1].color[2] = 1.0f; instances[1].color[3] = 1.0f;
    instances[1].radii[0] = 24.0f; instances[1].radii[1] = 0.0f;
    instances[1].radii[2] = 24.0f; instances[1].radii[3] = 0.0f;
    instances[1].params[0] = static_cast<float>(DONG_UBER_MAT_ROUNDED_RECT_FILL);

    // (c) Inset box-shadow card
    instances[2].rect[0] = 168.0f; instances[2].rect[1] = 8.0f;
    instances[2].rect[2] = 72.0f;  instances[2].rect[3] = 64.0f;
    instances[2].color[3] = 1.0f;  // premul black
    instances[2].radii[0] = instances[2].radii[1] = instances[2].radii[2] = instances[2].radii[3] = 8.0f;
    instances[2].params[0] = static_cast<float>(DONG_UBER_MAT_INSET_BOX_SHADOW);
    instances[2].params[2] = 10.0f; // blur
    instances[2].params[3] = 4.0f;  // spread

    // (d) Linear gradient bar (left -> right: angle = +pi/2)
    instances[3].rect[0] = 8.0f;   instances[3].rect[1] = 92.0f;
    instances[3].rect[2] = 240.0f; instances[3].rect[3] = 32.0f;
    instances[3].params[0] = static_cast<float>(DONG_UBER_MAT_LINEAR_GRADIENT);
    instances[3].uv_or_grad[0] = kPi * 0.5f;
    instances[3].aux_index = 0u;
    instances[3].aux_count = 2u;

    // (e) Radial gradient circle
    instances[4].rect[0] = 8.0f;  instances[4].rect[1] = 144.0f;
    instances[4].rect[2] = 80.0f; instances[4].rect[3] = 80.0f;
    instances[4].radii[0] = instances[4].radii[1] = instances[4].radii[2] = instances[4].radii[3] = 40.0f;
    instances[4].params[0] = static_cast<float>(DONG_UBER_MAT_RADIAL_GRADIENT);
    instances[4].uv_or_grad[0] = 0.5f; instances[4].uv_or_grad[1] = 0.5f;
    instances[4].uv_or_grad[2] = 0.5f; instances[4].uv_or_grad[3] = 0.5f;
    instances[4].aux_index = 2u;
    instances[4].aux_count = 2u;

    // (f) Rounded-clipped solid yellow child (tests AA intermediate alpha at clip edge!)
    instances[5].rect[0] = 104.0f; instances[5].rect[1] = 144.0f;
    instances[5].rect[2] = 80.0f;  instances[5].rect[3] = 80.0f;
    instances[5].color[0] = 1.0f;  instances[5].color[1] = 1.0f; instances[5].color[3] = 1.0f;
    instances[5].params[0] = static_cast<float>(DONG_UBER_MAT_SOLID_RECT);
    instances[5].clip_rect[0] = 104.0f; instances[5].clip_rect[1] = 144.0f;
    instances[5].clip_rect[2] = 184.0f; instances[5].clip_rect[3] = 224.0f;
    instances[5].clip_radii[0] = instances[5].clip_radii[1] =
        instances[5].clip_radii[2] = instances[5].clip_radii[3] = 24.0f;

    DongNineSliceParamsV2 dummy_ns{};
    BufferObj inst_buf{}, grad_buf{}, ns_buf{};
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(instances),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, instances, inst_buf));
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(grad_stops),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, grad_stops, grad_buf));
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(dummy_ns),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &dummy_ns, ns_buf));

    // Prepare dummy 1x1 atlas texture + sampler for uber_quad_v2 bindings 4 & 5.
    const uint32_t white_px = 0xFFFFFFFFu;
    BufferObj atlas_stage{};
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(white_px),
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &white_px, atlas_stage));
    ImageObj atlas_img{};
    VK_CHECK(createImage2D(device, mem_props, 1u, 1u, VK_FORMAT_R8G8B8A8_UNORM,
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           atlas_img));
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    VkSampler sampler = VK_NULL_HANDLE;
    VK_CHECK(vkCreateSampler(device, &sci, nullptr, &sampler));

    // Prepare 1-glyph mock Slug data: filled square [0.2, 0.8] x [0.2, 0.8] in EM [0, 1]^2.
    // 4 line-segment quadratic Beziers (midpoint control point), CW orientation:
    //   Edge 0 (left up):     (0.2,0.2)->(0.2,0.5)->(0.2,0.8)  at curveLoc (0,0)
    //   Edge 1 (top right):   (0.2,0.8)->(0.5,0.8)->(0.8,0.8)  at curveLoc (2,0)
    //   Edge 2 (right down):  (0.8,0.8)->(0.8,0.5)->(0.8,0.2)  at curveLoc (4,0)
    //   Edge 3 (bottom left): (0.8,0.2)->(0.5,0.2)->(0.2,0.2)  at curveLoc (6,0)
    const float curves_f32[8 * 4] = {
        0.2f, 0.2f, 0.2f, 0.5f,   0.2f, 0.8f, 0.0f, 0.0f, // Edge 0
        0.2f, 0.8f, 0.5f, 0.8f,   0.8f, 0.8f, 0.0f, 0.0f, // Edge 1
        0.8f, 0.8f, 0.8f, 0.5f,   0.8f, 0.2f, 0.0f, 0.0f, // Edge 2
        0.8f, 0.2f, 0.5f, 0.2f,   0.2f, 0.2f, 0.0f, 0.0f, // Edge 3
    };
    uint16_t curves_f16[8 * 4]{};
    for (size_t i = 0; i < 8u * 4u; ++i) {
        curves_f16[i] = floatToHalf(curves_f32[i]);
    }
    // Band texture (RG16_UINT, 6x1):
    //   (0,0): hband0 header = {count=2, offset=2}
    //   (1,0): vband0 header = {count=2, offset=4}
    //   (2,0): Edge 2 (max x=0.8) -> curveLoc (4, 0)
    //   (3,0): Edge 0 (max x=0.2) -> curveLoc (0, 0)
    //   (4,0): Edge 1 (max y=0.8) -> curveLoc (2, 0)
    //   (5,0): Edge 3 (max y=0.2) -> curveLoc (6, 0)
    const uint16_t bands_u16[6 * 2] = {
        2u, 2u,
        2u, 4u,
        4u, 0u,
        0u, 0u,
        2u, 0u,
        6u, 0u,
    };

    BufferObj curve_stage{}, band_stage{};
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(curves_f16),
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT, curves_f16, curve_stage));
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(bands_u16),
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT, bands_u16, band_stage));

    ImageObj curve_img{}, band_img{};
    VK_CHECK(createImage2D(device, mem_props, 8u, 1u, VK_FORMAT_R16G16B16A16_SFLOAT,
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           curve_img));
    VK_CHECK(createImage2D(device, mem_props, 6u, 1u, VK_FORMAT_R16G16_UINT,
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           band_img));

    DongSlugGlyphInstanceV2 glyph{};
    glyph.rect[0] = 200.0f; glyph.rect[1] = 148.0f;
    glyph.rect[2] = 48.0f;  glyph.rect[3] = 48.0f;
    glyph.em_rect[0] = 0.0f; glyph.em_rect[1] = 0.0f;
    glyph.em_rect[2] = 1.0f; glyph.em_rect[3] = 1.0f;
    glyph.band_transform[0] = 1.0f; glyph.band_transform[1] = 1.0f;
    glyph.packed_glyph_loc = 0u;
    glyph.packed_band_max = 0u;
    glyph.color_rgba8 = 0x00FFFFFFu; // premul cyan
    glyph.clip_index = DONG_NO_CLIP_INDEX;

    DongClipRectV2 dummy_clip{};
    BufferObj glyph_buf{}, clip_buf{};
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(glyph),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &glyph, glyph_buf));
    VK_CHECK(createHostBuffer(device, mem_props, sizeof(dummy_clip),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &dummy_clip, clip_buf));

    BufferObj readback_buf{};
    VK_CHECK(createHostBuffer(device, mem_props, static_cast<VkDeviceSize>(kWidth) * kHeight * 4u,
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, nullptr, readback_buf));

    // Descriptor pool & sets.
    const VkDescriptorPoolSize pool_sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2u},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5u},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3u},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 1u},
    };
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 2u;
    dpci.poolSizeCount = sizeof(pool_sizes) / sizeof(pool_sizes[0]);
    dpci.pPoolSizes = pool_sizes;
    VkDescriptorPool desc_pool = VK_NULL_HANDLE;
    VK_CHECK(vkCreateDescriptorPool(device, &dpci, nullptr, &desc_pool));

    VkDescriptorSetLayout dsls[2] = {uber_pipe.dsl, slug_pipe.dsl};
    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = desc_pool;
    dsai.descriptorSetCount = 2u;
    dsai.pSetLayouts = dsls;
    VkDescriptorSet sets[2]{};
    VK_CHECK(vkAllocateDescriptorSets(device, &dsai, sets));

    // Bind uber_quad_v2 descriptors (0..5).
    VkDescriptorBufferInfo uber_ubo{ubo_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo uber_inst{inst_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo uber_grad{grad_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo uber_ns{ns_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo uber_tex{VK_NULL_HANDLE, atlas_img.view,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo uber_samp{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};

    VkWriteDescriptorSet writes[11]{};
    writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[0], 0u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &uber_ubo, nullptr};
    writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[0], 1u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &uber_inst, nullptr};
    writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[0], 2u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &uber_grad, nullptr};
    writes[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[0], 3u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &uber_ns, nullptr};
    writes[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[0], 4u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &uber_tex, nullptr, nullptr};
    writes[5] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[0], 5u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_SAMPLER, &uber_samp, nullptr, nullptr};

    // Bind slug_text_v2 descriptors (0..4).
    VkDescriptorBufferInfo slug_ubo{ubo_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo slug_glyph{glyph_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo slug_clip{clip_buf.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo slug_curve{VK_NULL_HANDLE, curve_img.view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo slug_band{VK_NULL_HANDLE, band_img.view,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

    writes[6] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[1], 0u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &slug_ubo, nullptr};
    writes[7] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[1], 1u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &slug_glyph, nullptr};
    writes[8] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[1], 2u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &slug_clip, nullptr};
    writes[9] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[1], 3u, 0u, 1u,
                 VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &slug_curve, nullptr, nullptr};
    writes[10] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[1], 4u, 0u, 1u,
                  VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &slug_band, nullptr, nullptr};
    vkUpdateDescriptorSets(device, 11u, writes, 0u, nullptr);

    // Command pool & buffer.
    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.queueFamilyIndex = qf_idx;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VK_CHECK(vkCreateCommandPool(device, &cpci, nullptr, &cmd_pool));

    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = cmd_pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1u;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateCommandBuffers(device, &cbai, &cmd));

    VkCommandBufferBeginInfo cbbi{};
    cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &cbbi));

    // Upload atlas, curve (RGBA16_FLOAT), and band (RG16_UINT) images.
    auto uploadImage = [&](ImageObj& img, VkBuffer stage) {
        cmdTransitionImage(cmd, img.image, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           0, VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1u;
        region.imageExtent = {img.width, img.height, 1u};
        vkCmdCopyBufferToImage(cmd, stage, img.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
        cmdTransitionImage(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    };
    uploadImage(atlas_img, atlas_stage.buffer);
    uploadImage(curve_img, curve_stage.buffer);
    uploadImage(band_img, band_stage.buffer);

    VkClearValue clear{};
    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = render_pass;
    rpbi.framebuffer = framebuffer;
    rpbi.renderArea.extent = {kWidth, kHeight};
    rpbi.clearValueCount = 1u;
    rpbi.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    // Draw 1: all 6 UberQuadInstanceV2 primitives in 1 instanced draw!
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, uber_pipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, uber_pipe.layout,
                            0u, 1u, &sets[0], 0u, nullptr);
    vkCmdDraw(cmd, 4u, 6u, 0u, 0u);

    // Draw 2: 1-glyph Slug vector draw (RGBA16_FLOAT curve + RG16_UINT band)!
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, slug_pipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, slug_pipe.layout,
                            0u, 1u, &sets[1], 0u, nullptr);
    vkCmdDraw(cmd, 4u, 1u, 0u, 0u);

    vkCmdEndRenderPass(cmd);

    // Copy offscreen target to host-visible readback buffer.
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1u;
    copy.imageExtent = {kWidth, kHeight, 1u};
    vkCmdCopyImageToBuffer(cmd, color_target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           readback_buf.buffer, 1u, &copy);

    VK_CHECK(vkEndCommandBuffer(cmd));

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(queue, 1u, &si, VK_NULL_HANDLE));
    VK_CHECK(vkQueueWaitIdle(queue));

    // Readback & verify pixels.
    void* mapped = nullptr;
    VK_CHECK(vkMapMemory(device, readback_buf.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    const uint8_t* rgba = static_cast<const uint8_t*>(mapped);

    // (a) Solid red rect
    const uint8_t* p_red = pixelAt(rgba, 40, 40);
    std::printf("  (a) solid red (40,40)     = (%u,%u,%u,%u)\n", p_red[0], p_red[1], p_red[2], p_red[3]);
    CHECK(p_red[0] == 255 && p_red[1] == 0 && p_red[2] == 0 && p_red[3] == 255);

    // (b) 4-corner asymmetric rounded blue rect (tl=24, tr=0, br=24, bl=0)
    const uint8_t* p_b_mid = pixelAt(rgba, 120, 40);
    const uint8_t* p_b_tl = pixelAt(rgba, 90, 10);
    const uint8_t* p_b_tr = pixelAt(rgba, 150, 10);
    const uint8_t* p_b_br = pixelAt(rgba, 150, 70);
    const uint8_t* p_b_bl = pixelAt(rgba, 90, 70);
    std::printf("  (b) asym blue mid=(%u,%u,%u,%u) tl=(%u) tr=(%u) br=(%u) bl=(%u)\n",
                p_b_mid[0], p_b_mid[1], p_b_mid[2], p_b_mid[3],
                p_b_tl[3], p_b_tr[3], p_b_br[3], p_b_bl[3]);
    CHECK(p_b_mid[0] == 0 && p_b_mid[1] == 0 && p_b_mid[2] == 255 && p_b_mid[3] == 255);
    CHECK(p_b_tl[3] == 0);
    CHECK(p_b_tr[2] == 255 && p_b_tr[3] == 255);
    CHECK(p_b_br[3] == 0);
    CHECK(p_b_bl[2] == 255 && p_b_bl[3] == 255);

    // (c) Inset box-shadow card (spread=4, blur=10 -> cutout at x=172; at x=170.5, d=+1.5 -> ~158)
    const uint8_t* p_sh_edge = pixelAt(rgba, 170, 40);
    const uint8_t* p_sh_ctr = pixelAt(rgba, 204, 40);
    std::printf("  (c) inset shadow edge_a=%u center_a=%u\n", p_sh_edge[3], p_sh_ctr[3]);
    CHECK(p_sh_edge[3] >= 145 && p_sh_edge[3] <= 170 && p_sh_ctr[3] < 20 && p_sh_edge[0] == 0);

    // (d) Linear gradient bar (red -> green)
    const uint8_t* p_gl = pixelAt(rgba, 16, 108);
    const uint8_t* p_gm = pixelAt(rgba, 128, 108);
    const uint8_t* p_gr = pixelAt(rgba, 240, 108);
    std::printf("  (d) linear grad L=(%u,%u,%u,%u) M=(%u,%u,%u,%u) R=(%u,%u,%u,%u)\n",
                p_gl[0], p_gl[1], p_gl[2], p_gl[3],
                p_gm[0], p_gm[1], p_gm[2], p_gm[3],
                p_gr[0], p_gr[1], p_gr[2], p_gr[3]);
    CHECK(p_gl[0] > 230 && p_gl[1] < 30 && p_gl[3] == 255);
    CHECK(p_gm[0] >= 105 && p_gm[0] <= 150 && p_gm[1] >= 105 && p_gm[1] <= 150 && p_gm[3] == 255);
    CHECK(p_gr[1] > 230 && p_gr[0] < 30 && p_gr[3] == 255);

    // (e) Radial gradient circle (white -> transparent)
    const uint8_t* p_rc = pixelAt(rgba, 48, 184);
    const uint8_t* p_rm = pixelAt(rgba, 68, 184);
    const uint8_t* p_ro = pixelAt(rgba, 12, 148);
    std::printf("  (e) radial grad ctr=(%u,%u,%u,%u) mid_a=%u corner_a=%u\n",
                p_rc[0], p_rc[1], p_rc[2], p_rc[3], p_rm[3], p_ro[3]);
    CHECK(p_rc[0] > 230 && p_rc[1] > 230 && p_rc[2] > 230 && p_rc[3] > 230);
    CHECK(p_rm[3] > 80 && p_rm[3] < 180);
    CHECK(p_ro[3] == 0);

    // (f) Rounded-clipped yellow child: verify AA intermediate alpha pixels (0 < a < 255).
    const uint8_t* p_cc = pixelAt(rgba, 144, 184);
    const uint8_t* p_co = pixelAt(rgba, 106, 146);
    int aa_clip_pixels = 0;
    bool premul_ok = true;
    for (uint32_t y = 144; y < 168; ++y) {
        for (uint32_t x = 104; x < 128; ++x) {
            const uint8_t* px = pixelAt(rgba, x, y);
            if (px[3] > 0 && px[3] < 255) {
                aa_clip_pixels++;
                if (px[0] > px[3] || px[1] > px[3] || px[2] > px[3]) {
                    premul_ok = false;
                }
            }
        }
    }
    std::printf("  (f) aa rounded clip ctr=(%u,%u,%u,%u) outside_a=%u aa_edge_px=%d premul=%d\n",
                p_cc[0], p_cc[1], p_cc[2], p_cc[3], p_co[3], aa_clip_pixels, premul_ok ? 1 : 0);
    CHECK(p_cc[0] == 255 && p_cc[1] == 255 && p_cc[2] == 0 && p_cc[3] == 255);
    CHECK(p_co[3] == 0);
    CHECK(aa_clip_pixels >= 6);
    CHECK(premul_ok);

    // (g) Slug v2 vector glyph draw (RGBA16_FLOAT curves + RG16_UINT bands)
    const uint8_t* p_sg_in = pixelAt(rgba, 224, 172);
    const uint8_t* p_sg_out = pixelAt(rgba, 202, 172);
    int slug_cov_pixels = 0;
    for (uint32_t y = 148; y < 196; ++y) {
        for (uint32_t x = 200; x < 248; ++x) {
            const uint8_t* px = pixelAt(rgba, x, y);
            if (px[3] > 128 && px[1] > 128 && px[2] > 128 && px[0] == 0) {
                slug_cov_pixels++;
            }
        }
    }
    std::printf("  (g) slug_text_v2 in=(%u,%u,%u,%u) out_a=%u covered_px=%d\n",
                p_sg_in[0], p_sg_in[1], p_sg_in[2], p_sg_in[3], p_sg_out[3], slug_cov_pixels);
    CHECK(p_sg_in[0] == 0 && p_sg_in[1] >= 240 && p_sg_in[2] >= 240 && p_sg_in[3] >= 240);
    CHECK(p_sg_out[3] == 0);
    CHECK(slug_cov_pixels > 600 && slug_cov_pixels < 1200);

    vkUnmapMemory(device, readback_buf.memory);

    // Clean teardown of every Vulkan handle.
    vkDestroyCommandPool(device, cmd_pool, nullptr);
    vkDestroyDescriptorPool(device, desc_pool, nullptr);
    destroyBuffer(device, readback_buf);
    destroyBuffer(device, clip_buf);
    destroyBuffer(device, glyph_buf);
    destroyImage(device, band_img);
    destroyImage(device, curve_img);
    destroyBuffer(device, band_stage);
    destroyBuffer(device, curve_stage);
    vkDestroySampler(device, sampler, nullptr);
    destroyImage(device, atlas_img);
    destroyBuffer(device, atlas_stage);
    destroyBuffer(device, ns_buf);
    destroyBuffer(device, grad_buf);
    destroyBuffer(device, inst_buf);
    destroyBuffer(device, ubo_buf);
    destroyPipeline(device, slug_pipe);
    destroyPipeline(device, uber_pipe);
    vkDestroyFramebuffer(device, framebuffer, nullptr);
    vkDestroyRenderPass(device, render_pass, nullptr);
    destroyImage(device, color_target);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);

    if (g_failures == 0) {
        std::printf("PASS: all Vulkan SPIR-V v2 smoke assertions succeeded\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d assertion(s)\n", g_failures);
    return 1;
}
