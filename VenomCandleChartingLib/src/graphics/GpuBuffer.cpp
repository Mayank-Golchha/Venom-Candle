#include "graphics/GpuBuffer.h"

#include <cstdint>
#include <stdexcept>
#include <utility>

#include "graphics/VulkanCommon.h"

namespace vc {
namespace {

std::uint32_t findMemoryType(VkPhysicalDevice physicalDevice, std::uint32_t typeBits, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memoryProperties);

    for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
        const bool supported = (typeBits & (1u << i)) != 0;
        const bool hasProperties = (memoryProperties.memoryTypes[i].propertyFlags & properties) == properties;
        if (supported && hasProperties) {
            return i;
        }
    }
    throw std::runtime_error("No suitable Vulkan memory type found");
}

} // namespace

GpuBuffer::~GpuBuffer()
{
    destroy();
}

GpuBuffer::GpuBuffer(GpuBuffer&& other) noexcept
{
    moveFrom(other);
}

GpuBuffer& GpuBuffer::operator=(GpuBuffer&& other) noexcept
{
    if (this != &other) {
        destroy();
        moveFrom(other);
    }
    return *this;
}

void GpuBuffer::moveFrom(GpuBuffer& other) noexcept
{
    m_device = other.m_device;
    m_buffer = other.m_buffer;
    m_memory = other.m_memory;
    m_size = other.m_size;
    m_mapped = other.m_mapped;

    other.m_device = VK_NULL_HANDLE;
    other.m_buffer = VK_NULL_HANDLE;
    other.m_memory = VK_NULL_HANDLE;
    other.m_size = 0;
    other.m_mapped = nullptr;
}

void GpuBuffer::create(VkDevice device,
                       VkPhysicalDevice physicalDevice,
                       VkDeviceSize size,
                       VkBufferUsageFlags usage,
                       VkMemoryPropertyFlags properties)
{
    destroy();
    if (size == 0) {
        throw std::runtime_error("Cannot create an empty GPU buffer");
    }

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VK_CHECK(vkCreateBuffer(device, &bufferInfo, nullptr, &m_buffer));

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device, m_buffer, &requirements);

    VkMemoryAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = findMemoryType(physicalDevice, requirements.memoryTypeBits, properties);

    const VkResult allocateResult = vkAllocateMemory(device, &allocateInfo, nullptr, &m_memory);
    if (allocateResult != VK_SUCCESS) {
        vkDestroyBuffer(device, m_buffer, nullptr);
        m_buffer = VK_NULL_HANDLE;
        checkVk(allocateResult, "vkAllocateMemory", __LINE__);
    }

    VK_CHECK(vkBindBufferMemory(device, m_buffer, m_memory, 0));

    if ((properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) {
        VK_CHECK(vkMapMemory(device, m_memory, 0, VK_WHOLE_SIZE, 0, &m_mapped));
    }

    m_device = device;
    m_size = size;
}

void GpuBuffer::destroy()
{
    if (m_device == VK_NULL_HANDLE) {
        return;
    }

    if (m_mapped != nullptr) {
        vkUnmapMemory(m_device, m_memory);
        m_mapped = nullptr;
    }
    if (m_buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(m_device, m_buffer, nullptr);
        m_buffer = VK_NULL_HANDLE;
    }
    if (m_memory != VK_NULL_HANDLE) {
        vkFreeMemory(m_device, m_memory, nullptr);
        m_memory = VK_NULL_HANDLE;
    }
    m_device = VK_NULL_HANDLE;
    m_size = 0;
}

} // namespace vc
