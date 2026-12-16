#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <filesystem>

namespace vc {

class ShaderModule {
public:
    ShaderModule() = default;
    ~ShaderModule();

    ShaderModule(const ShaderModule&) = delete;
    ShaderModule& operator=(const ShaderModule&) = delete;
    ShaderModule(ShaderModule&& other) noexcept;
    ShaderModule& operator=(ShaderModule&& other) noexcept;

    static ShaderModule load(VkDevice device, const std::filesystem::path& path);

    [[nodiscard]] VkShaderModule handle() const noexcept { return m_module; }

private:
    void destroy();

    VkDevice m_device = VK_NULL_HANDLE;
    VkShaderModule m_module = VK_NULL_HANDLE;
};

struct GraphicsPipelineDesc {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule vertexShader = VK_NULL_HANDLE;
    VkShaderModule fragmentShader = VK_NULL_HANDLE;

    const VkVertexInputBindingDescription* bindings = nullptr;
    std::uint32_t bindingCount = 0;
    const VkVertexInputAttributeDescription* attributes = nullptr;
    std::uint32_t attributeCount = 0;

    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkCullModeFlags cullMode = VK_CULL_MODE_NONE;
    bool enableBlend = false;
};

class GraphicsPipeline {
public:
    GraphicsPipeline() = default;
    ~GraphicsPipeline();

    GraphicsPipeline(const GraphicsPipeline&) = delete;
    GraphicsPipeline& operator=(const GraphicsPipeline&) = delete;
    GraphicsPipeline(GraphicsPipeline&& other) noexcept;
    GraphicsPipeline& operator=(GraphicsPipeline&& other) noexcept;

    static GraphicsPipeline create(VkDevice device, const GraphicsPipelineDesc& desc);

    [[nodiscard]] VkPipeline handle() const noexcept { return m_pipeline; }

private:
    void destroy();

    VkDevice m_device = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
};

} // namespace vc
