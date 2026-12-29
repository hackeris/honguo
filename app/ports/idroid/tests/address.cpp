// SPDX-License-Identifier: GPL-3.0-or-later
// Run our compute fixture twice, with distinct logical devices. In particular
// the second run must not be allowed to use shaderInt64.
#include <vulkan/vulkan.h>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <vector>

static void check(VkResult result, int line)
{
    if (result != VK_SUCCESS) {
        std::fprintf(stderr, "Vulkan failure at %d (%d)\n", line, result);
        std::exit(1);
    }
}
#define VK_CHECK(call) check((call), __LINE__)

constexpr unsigned count = 256, fields = 24;
using Data = std::array<uint64_t, count * (2 + fields)>;

static void run(VkPhysicalDevice gpu, uint32_t queueIndex, const char *path, bool wide, Data &data)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    assert(length > 0 && length % 4 == 0);
    std::vector<uint32_t> code(length / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char *>(code.data()), length);
    assert(file.good());

    float priority = 1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = queueIndex;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    VkPhysicalDeviceFeatures features{};
    features.shaderInt64 = wide;
    VkPhysicalDeviceBufferDeviceAddressFeatures address{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    address.bufferDeviceAddress = VK_TRUE;
    VkDeviceCreateInfo create{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create.pNext = &address;
    create.pQueueCreateInfos = &qi;
    create.queueCreateInfoCount = 1;
    create.pEnabledFeatures = &features;
    VkDevice device;
    VK_CHECK(vkCreateDevice(gpu, &create, nullptr, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, queueIndex, 0, &queue);

    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = sizeof data;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkBuffer buffer;
    VK_CHECK(vkCreateBuffer(device, &bi, nullptr, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.pNext = &flags;
    alloc.allocationSize = req.size;
    constexpr auto mask = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (; alloc.memoryTypeIndex < props.memoryTypeCount; alloc.memoryTypeIndex++) {
        auto i = alloc.memoryTypeIndex;
        if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & mask) == mask)
            break;
    }
    assert(alloc.memoryTypeIndex < props.memoryTypeCount);
    VkDeviceMemory memory;
    VK_CHECK(vkAllocateMemory(device, &alloc, nullptr, &memory));
    VK_CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    void *map;
    VK_CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &map));
    std::memcpy(map, data.data(), sizeof data);
    VkBufferDeviceAddressInfo ai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    ai.buffer = buffer;
    const auto ptr = vkGetBufferDeviceAddress(device, &ai);
    assert(ptr != 0);
    VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shader.codeSize = length;
    shader.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(device, &shader, nullptr, &module));
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(ptr)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    VkPipelineLayout layout;
    VK_CHECK(vkCreatePipelineLayout(device, &li, nullptr, &layout));
    VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pi.layout = layout;
    pi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pi.stage.module = module;
    pi.stage.pName = "main";
    VkPipeline pipeline;
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &pipeline));
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.queueFamilyIndex = queueIndex;
    VkCommandPool pool;
    VK_CHECK(vkCreateCommandPool(device, &pci, nullptr, &pool));
    VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ci.commandPool = pool;
    ci.commandBufferCount = 1;
    VkCommandBuffer commands;
    VK_CHECK(vkAllocateCommandBuffers(device, &ci, &commands));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK_CHECK(vkBeginCommandBuffer(commands, &begin));
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(ptr), &ptr);
    vkCmdDispatch(commands, count / 32, 1, 1);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                         1, &barrier, 0, nullptr, 0, nullptr);
    VK_CHECK(vkEndCommandBuffer(commands));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &commands;
    VK_CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    VK_CHECK(vkQueueWaitIdle(queue));
    std::memcpy(data.data(), map, sizeof data);
    vkUnmapMemory(device, memory);
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyPipeline(device, pipeline, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyShaderModule(device, module, nullptr);
    vkDestroyBuffer(device, buffer, nullptr);
    vkFreeMemory(device, memory, nullptr);
    vkDestroyDevice(device, nullptr);
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    VkInstance instance;
    VK_CHECK(vkCreateInstance(&info, nullptr, &instance));
    uint32_t n = 0;
    VK_CHECK(vkEnumeratePhysicalDevices(instance, &n, nullptr));
    assert(n);
    std::vector<VkPhysicalDevice> devices(n);
    VK_CHECK(vkEnumeratePhysicalDevices(instance, &n, devices.data()));
    VkPhysicalDevice gpu = devices[0];
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
    std::vector<VkQueueFamilyProperties> queues(n);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, queues.data());
    uint32_t family = 0;
    while (family < n && !(queues[family].queueFlags & VK_QUEUE_COMPUTE_BIT))
        ++family;
    assert(family < n);
    Data reference{};
    std::mt19937_64 random(0x48474f);
    constexpr uint64_t edges[] = {0, 1, 0xffffffffu, 1ull << 32, 1ull << 63, UINT64_MAX, INT64_MAX, 31};
    for (unsigned i = 0; i < count; ++i) {
        reference[2 * i] = i < 64 ? edges[i / 8] : random();
        reference[2 * i + 1] = i < 64 ? edges[i % 8] : random();
    }
    auto translated = reference;
    run(gpu, family, argv[1], true, reference);
    run(gpu, family, argv[2], false, translated);
    vkDestroyInstance(instance, nullptr);
    for (unsigned i = 0; i < count; ++i) {
        unsigned pos = count * 2 + i * fields;
        assert(reference[pos] == i * 16);
        for (unsigned j = 0; j < fields; ++j) {
            if (translated[pos + j] != reference[pos + j]) {
                std::fprintf(stderr, "mismatch row %u field %u\n", i, j);
                return 1;
            }
        }
    }
    std::printf("%u address and integer results match with shaderInt64 off\n", count * fields);
}
