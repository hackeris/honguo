// SPDX-License-Identifier: GPL-3.0-or-later
// Report the device available to the same app child that will run gpu-host.
#include "session.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <vulkan/vulkan.h>

int honguo_graphics_probe(honguo::Report &report)
{
    VkApplicationInfo info{};
    info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    info.pApplicationName = "Honguo";
    uint32_t loader = VK_API_VERSION_1_0;
    auto version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
    if (version) version(&loader);
    info.apiVersion = loader >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
    VkInstanceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &info;
    VkInstance instance{};
    VkResult rc = vkCreateInstance(&create, nullptr, &instance);
    if (rc != VK_SUCCESS) {
        snprintf(report.diagnostic, sizeof report.diagnostic, "vkCreateInstance=%d loader=%x", rc, loader);
        return 1;
    }
    uint32_t count = 0;
    rc = vkEnumeratePhysicalDevices(instance, &count, nullptr);
    if (rc != VK_SUCCESS || !count) {
        snprintf(report.diagnostic, sizeof report.diagnostic, "vkEnumeratePhysicalDevices=%d count=%u", rc, count);
        vkDestroyInstance(instance, nullptr);
        return 2;
    }
    std::vector<VkPhysicalDevice> devices(count);
    rc = vkEnumeratePhysicalDevices(instance, &count, devices.data());
    int result = 3;
    if (rc == VK_SUCCESS && count) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(devices[0], &props);
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(devices[0], &features);
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties(devices[0], nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> all(n);
        if (vkEnumerateDeviceExtensionProperties(devices[0], nullptr, &n, all.data()) != VK_SUCCESS) all.clear();
        auto has = [&](const char *ext) {
            for (auto &item : all) if (!strcmp(item.extensionName, ext)) return 1;
            return 0;
        };
        const uint32_t v = props.apiVersion;
        snprintf(report.output, sizeof report.output, "%.48s Vulkan %u.%u.%u id=%04x driver=%x ext=%u", props.deviceName,
            VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v), VK_VERSION_PATCH(v),
            props.vendorID, props.driverVersion, n);
        snprintf(report.diagnostic, sizeof report.diagnostic, "int64=%u atomics=%u indexing=%d timeline=%d dynamicRendering=%d sync2=%d "
                   "bufferAddress=%d memoryFd=%d ohosBuffer=%d",
            features.shaderInt64, features.fragmentStoresAndAtomics, has("VK_EXT_descriptor_indexing"),
            has("VK_KHR_timeline_semaphore"), has("VK_KHR_dynamic_rendering"), has("VK_KHR_synchronization2"),
            has("VK_KHR_buffer_device_address"), has("VK_KHR_external_memory_fd"), has("VK_OHOS_external_memory"));
        result = 0;
    }
    vkDestroyInstance(instance, nullptr);
    return result;
}
