// SPDX-License-Identifier: GPL-3.0-or-later
// Report the device available to the same app child that will run gpu-host.
#include "session.h"
#include <cstdio>
#include <cstdlib>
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
    info.apiVersion = loader >= VK_API_VERSION_1_2 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_0;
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
        VkPhysicalDeviceVulkan12Features v12{};
        v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        if (props.apiVersion >= VK_API_VERSION_1_2 && info.apiVersion >= VK_API_VERSION_1_2) {
            VkPhysicalDeviceFeatures2 query{};
            query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            query.pNext = &v12;
            vkGetPhysicalDeviceFeatures2(devices[0], &query);
        }
        // Use upstream's smaller workgroup profile only where required.
        // This process hosts exactly one device for its lifetime.
        const auto &limits = props.limits;
        const bool small = !v12.shaderOutputLayer || limits.maxComputeWorkGroupInvocations < 1024 ||
            limits.maxComputeWorkGroupSize[0] < 1024 || limits.maxComputeWorkGroupSize[1] < 1024;
        if (small) setenv("M2V_SMALL_FLOOR", "1", 1);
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
                   "bufferAddress=%d memoryFd=%d ohosBuffer=%d group=%u layer=%u small=%d",
            features.shaderInt64, features.fragmentStoresAndAtomics, has("VK_EXT_descriptor_indexing"),
            has("VK_KHR_timeline_semaphore"), has("VK_KHR_dynamic_rendering"), has("VK_KHR_synchronization2"),
            has("VK_KHR_buffer_device_address"), has("VK_KHR_external_memory_fd"), has("VK_OHOS_external_memory"),
            limits.maxComputeWorkGroupInvocations, v12.shaderOutputLayer, small);
        result = 0;
    }
    vkDestroyInstance(instance, nullptr);
    return result;
}
