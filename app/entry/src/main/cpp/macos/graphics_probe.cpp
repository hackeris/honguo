// SPDX-License-Identifier: GPL-3.0-or-later
// Report the device available to the same app child that will run gpu-host.
#include "session.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <chrono>
#include <native_buffer/native_buffer.h>
#include <hilog/log.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_ohos.h>
#include <unistd.h>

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
        VkPhysicalDeviceSynchronization2FeaturesKHR s2f{};
        s2f.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
        if (props.apiVersion >= VK_API_VERSION_1_2 && info.apiVersion >= VK_API_VERSION_1_2) {
            v12.pNext = &s2f;
            VkPhysicalDeviceFeatures2 query{};
            query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            query.pNext = &v12;
            vkGetPhysicalDeviceFeatures2(devices[0], &query);
        }
        OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoProbe",
            "[PROBE-FEATS] timeline=%{public}u sync2=%{public}u rtDescArr=%{public}u partialBound=%{public}u "
            "updAfterBind(sampled=%{public}u,sImg=%{public}u,sBuf=%{public}u) nonUnif(sampled=%{public}u,sImg=%{public}u,sBuf=%{public}u) "
            "bda=%{public}u shaderOutLayer=%{public}u",
            v12.timelineSemaphore, s2f.synchronization2,
            v12.runtimeDescriptorArray, v12.descriptorBindingPartiallyBound,
            v12.descriptorBindingSampledImageUpdateAfterBind,
            v12.descriptorBindingStorageImageUpdateAfterBind,
            v12.descriptorBindingStorageBufferUpdateAfterBind,
            v12.shaderSampledImageArrayNonUniformIndexing,
            v12.shaderStorageImageArrayNonUniformIndexing,
            v12.shaderStorageBufferArrayNonUniformIndexing,
            v12.bufferDeviceAddress, v12.shaderOutputLayer);
        fprintf(stderr,
            "[PROBE-FEATS] timeline=%u sync2=%u rtDescArr=%u partialBound=%u "
            "updAfterBind(sampled=%u,sImg=%u,sBuf=%u) nonUnif(sampled=%u,sImg=%u,sBuf=%u) "
            "bda=%u shaderOutLayer=%u\n",
            v12.timelineSemaphore, s2f.synchronization2,
            v12.runtimeDescriptorArray, v12.descriptorBindingPartiallyBound,
            v12.descriptorBindingSampledImageUpdateAfterBind,
            v12.descriptorBindingStorageImageUpdateAfterBind,
            v12.descriptorBindingStorageBufferUpdateAfterBind,
            v12.shaderSampledImageArrayNonUniformIndexing,
            v12.shaderStorageImageArrayNonUniformIndexing,
            v12.shaderStorageBufferArrayNonUniformIndexing,
            v12.bufferDeviceAddress, v12.shaderOutputLayer);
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
        char ohos_info[256] = {};
        if (has("VK_OHOS_external_memory")) {
            float prio = 1.0f;
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = 0;
            qci.queueCount = 1;
            qci.pQueuePriorities = &prio;
            const char *devExts[] = { VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME };
            VkDeviceCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            dci.queueCreateInfoCount = 1;
            dci.pQueueCreateInfos = &qci;
            dci.enabledExtensionCount = 1;
            dci.ppEnabledExtensionNames = devExts;
            VkDevice dev = VK_NULL_HANDLE;
            VkResult drc = vkCreateDevice(devices[0], &dci, nullptr, &dev);
            auto getProps = dev ? reinterpret_cast<PFN_vkGetNativeBufferPropertiesOHOS>(
                vkGetDeviceProcAddr(dev, "vkGetNativeBufferPropertiesOHOS")) : nullptr;
            auto probeNb = [&](const char *tag, uint64_t usage, char *out, size_t cap) {
                OH_NativeBuffer_Config cfg{};
                cfg.width = 4096; cfg.height = 1024;
                cfg.format = NATIVEBUFFER_PIXEL_FMT_RGBA_8888;
                cfg.usage = usage;
                OH_NativeBuffer *nb = OH_NativeBuffer_Alloc(&cfg);
                if (!nb) { snprintf(out, cap, "%s=alloc_fail", tag); return; }
                VkNativeBufferPropertiesOHOS np{};
                np.sType = VK_STRUCTURE_TYPE_NATIVE_BUFFER_PROPERTIES_OHOS;
                VkResult prc = getProps ? getProps(dev, nb, &np) : VK_ERROR_EXTENSION_NOT_PRESENT;
                VkResult arc = VK_ERROR_INITIALIZATION_FAILED, brc = VK_ERROR_INITIALIZATION_FAILED;
                if (prc == VK_SUCCESS && np.memoryTypeBits) {
                    uint32_t mti = __builtin_ctz(np.memoryTypeBits);
                    VkImportNativeBufferInfoOHOS imp{};
                    imp.sType = VK_STRUCTURE_TYPE_IMPORT_NATIVE_BUFFER_INFO_OHOS;
                    imp.buffer = nb;
                    VkMemoryAllocateInfo mai{};
                    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                    mai.pNext = &imp;
                    mai.allocationSize = np.allocationSize;
                    mai.memoryTypeIndex = mti;
                    VkDeviceMemory mem = VK_NULL_HANDLE;
                    arc = vkAllocateMemory(dev, &mai, nullptr, &mem);
                    if (arc == VK_SUCCESS && mem) {
                        VkBufferCreateInfo bci{};
                        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
                        bci.size = 16ULL * 1024 * 1024;
                        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
                        VkBuffer buf = VK_NULL_HANDLE;
                        if (vkCreateBuffer(dev, &bci, nullptr, &buf) == VK_SUCCESS) {
                            brc = vkBindBufferMemory(dev, buf, mem, 0);
                            vkDestroyBuffer(dev, buf, nullptr);
                        }
                        vkFreeMemory(dev, mem, nullptr);
                    }
                }
                void *ptr = nullptr;
                int mrc = OH_NativeBuffer_Map(nb, &ptr);
                uint64_t nbUs = 0, ramUs = 0;
                if (!mrc && ptr) {
                    volatile uint64_t sink = 0;
                    const size_t words = (256 * 1024) / 8;
                    std::vector<uint64_t> ram(words, 0x5a5a5a5a5a5a5a5aULL);
                    auto t0 = std::chrono::steady_clock::now();
                    for (int r = 0; r < 4; ++r) {
                        auto *p = ram.data();
                        for (size_t i = 0; i < words; ++i) sink += p[i];
                    }
                    auto t1 = std::chrono::steady_clock::now();
                    for (int r = 0; r < 4; ++r) {
                        auto *p = static_cast<const uint64_t *>(ptr);
                        for (size_t i = 0; i < words; ++i) sink += p[i];
                    }
                    auto t2 = std::chrono::steady_clock::now();
                    for (int r = 0; r < 4; ++r) {
                        memcpy(ptr, ram.data(), words * 8);
                    }
                    auto t3 = std::chrono::steady_clock::now();
                    (void)sink;
                    ramUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() / 4;
                    nbUs = std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count() / 4;
                    uint64_t wrUs = std::chrono::duration_cast<std::chrono::microseconds>(t3 - t2).count() / 4;
                    OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoProbe",
                        "[PROBE-NB-BW] %{public}s read=%{public}lluus write=%{public}lluus ram=%{public}lluus (256KiB)",
                        tag, (unsigned long long)nbUs, (unsigned long long)wrUs, (unsigned long long)ramUs);
                    OH_NativeBuffer_Unmap(nb);
                }
                snprintf(out, cap, "%s(prc=%d,arc=%d,brc=%d,nb=%lluus,ram=%lluus,sz=%lluMiB,bits=%#x)",
                    tag, prc, arc, brc, (unsigned long long)nbUs, (unsigned long long)ramUs,
                    (unsigned long long)(np.allocationSize >> 20), np.memoryTypeBits);
                OH_NativeBuffer_Unreference(nb);
            };
            char b1[120] = {}, b2[120] = {};
            const uint64_t baseU = NATIVEBUFFER_USAGE_CPU_READ | NATIVEBUFFER_USAGE_CPU_WRITE |
                                   NATIVEBUFFER_USAGE_MEM_DMA | NATIVEBUFFER_USAGE_HW_RENDER |
                                   NATIVEBUFFER_USAGE_HW_TEXTURE;
            probeNb("nb", baseU, b1, sizeof b1);
            probeNb("nbC", baseU | (1ULL << 5) /* MEM_MMZ_CACHE */ | (1ULL << 16) /* CPU_READ_OFTEN */, b2, sizeof b2);
            // Probe NativeBuffer -> VkImage (1920x1080 RGBA8)
            {
                OH_NativeBuffer_Config icfg{};
                icfg.width = 1920; icfg.height = 1080;
                icfg.format = NATIVEBUFFER_PIXEL_FMT_RGBA_8888;
                icfg.usage = baseU | (1ULL << 5) | (1ULL << 16);
                OH_NativeBuffer *inb = OH_NativeBuffer_Alloc(&icfg);
                VkResult iprc = VK_ERROR_INITIALIZATION_FAILED, iarc = VK_ERROR_INITIALIZATION_FAILED;
                VkResult icrc = VK_ERROR_INITIALIZATION_FAILED, ibrc = VK_ERROR_INITIALIZATION_FAILED;
                uint32_t ibits = 0; uint64_t isz = 0;
                if (inb) {
                    VkNativeBufferPropertiesOHOS inp{};
                    inp.sType = VK_STRUCTURE_TYPE_NATIVE_BUFFER_PROPERTIES_OHOS;
                    iprc = getProps ? getProps(dev, inb, &inp) : VK_ERROR_EXTENSION_NOT_PRESENT;
                    ibits = inp.memoryTypeBits; isz = inp.allocationSize;
                    if (iprc == VK_SUCCESS && inp.memoryTypeBits) {
                        VkExternalMemoryImageCreateInfo emi{};
                        emi.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
                        emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OHOS_NATIVE_BUFFER_BIT_OHOS;
                        VkImageCreateInfo imgci{};
                        imgci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                        imgci.pNext = &emi;
                        imgci.imageType = VK_IMAGE_TYPE_2D;
                        imgci.format = VK_FORMAT_R8G8B8A8_UNORM;
                        imgci.extent = {1920, 1080, 1};
                        imgci.mipLevels = 1; imgci.arrayLayers = 1;
                        imgci.samples = VK_SAMPLE_COUNT_1_BIT;
                        imgci.tiling = VK_IMAGE_TILING_OPTIMAL;
                        imgci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                        imgci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                        imgci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                        VkImage img = VK_NULL_HANDLE;
                        icrc = vkCreateImage(dev, &imgci, nullptr, &img);
                        VkImportNativeBufferInfoOHOS iimp{};
                        iimp.sType = VK_STRUCTURE_TYPE_IMPORT_NATIVE_BUFFER_INFO_OHOS;
                        iimp.buffer = inb;
                        VkMemoryAllocateInfo imai{};
                        imai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                        imai.pNext = &iimp;
                        imai.allocationSize = inp.allocationSize;
                        imai.memoryTypeIndex = __builtin_ctz(inp.memoryTypeBits);
                        VkDeviceMemory imem = VK_NULL_HANDLE;
                        iarc = vkAllocateMemory(dev, &imai, nullptr, &imem);
                        if (icrc == VK_SUCCESS && iarc == VK_SUCCESS && img && imem) {
                            ibrc = vkBindImageMemory(dev, img, imem, 0);
                        }
                        if (img) vkDestroyImage(dev, img, nullptr);
                        if (imem) vkFreeMemory(dev, imem, nullptr);
                    }
                    OH_NativeBuffer_Unreference(inb);
                }
                OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoProbe",
                    "[PROBE-NB-IMAGE] prc=%{public}d icrc=%{public}d iarc=%{public}d ibrc=%{public}d sz=%{public}lluMiB bits=%{public}#x",
                    iprc, icrc, iarc, ibrc, (unsigned long long)(isz >> 20), ibits);
                fprintf(stderr, "[PROBE-NB-IMAGE] prc=%d icrc=%d iarc=%d ibrc=%d sz=%lluMiB bits=%#x\n",
                    iprc, icrc, iarc, ibrc, (unsigned long long)(isz >> 20), ibits);
            }
            snprintf(ohos_info, sizeof ohos_info, " drc=%d %s %s", drc, b1, b2);
            if (dev) vkDestroyDevice(dev, nullptr);
        }
        // Probe Semaphore / Fence SYNC_FD export capability
        if (has("VK_KHR_external_semaphore_fd") || has("VK_KHR_external_fence_fd")) {
            float prio = 1.0f;
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = 0; qci.queueCount = 1; qci.pQueuePriorities = &prio;
            std::vector<const char *> exts;
            if (has("VK_KHR_external_semaphore_fd")) exts.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
            if (has("VK_KHR_external_fence_fd")) exts.push_back(VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME);
            VkDeviceCreateInfo dci{};
            dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
            dci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
            dci.ppEnabledExtensionNames = exts.data();
            VkDevice sdev = VK_NULL_HANDLE;
            VkResult sdrc = vkCreateDevice(devices[0], &dci, nullptr, &sdev);
            int semFdRc = -99, fenceFdRc = -99;
            if (sdrc == VK_SUCCESS && sdev) {
                auto getSemFd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
                    vkGetDeviceProcAddr(sdev, "vkGetSemaphoreFdKHR"));
                auto getFenceFd = reinterpret_cast<PFN_vkGetFenceFdKHR>(
                    vkGetDeviceProcAddr(sdev, "vkGetFenceFdKHR"));
                if (getSemFd) {
                    VkExportSemaphoreCreateInfo esci{};
                    esci.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
                    esci.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
                    VkSemaphoreCreateInfo sci{};
                    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
                    sci.pNext = &esci;
                    VkSemaphore sem = VK_NULL_HANDLE;
                    semFdRc = vkCreateSemaphore(sdev, &sci, nullptr, &sem);
                    if (sem) vkDestroySemaphore(sdev, sem, nullptr);
                }
                if (getFenceFd) {
                    VkExportFenceCreateInfo efci{};
                    efci.sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO;
                    efci.handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
                    VkFenceCreateInfo fci{};
                    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                    fci.pNext = &efci;
                    VkFence fence = VK_NULL_HANDLE;
                    VkResult frc = vkCreateFence(sdev, &fci, nullptr, &fence);
                    if (frc == VK_SUCCESS && fence) {
                        VkFenceGetFdInfoKHR gfi{};
                        gfi.sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR;
                        gfi.fence = fence;
                        gfi.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
                        int fd = -1;
                        fenceFdRc = getFenceFd(sdev, &gfi, &fd);
                        if (fd >= 0) close(fd);
                    } else fenceFdRc = frc;
                    if (fence) vkDestroyFence(sdev, fence, nullptr);
                }
                vkDestroyDevice(sdev, nullptr);
            }
            VkPhysicalDeviceExternalSemaphoreInfo semInfo{};
            semInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO;
            semInfo.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
            VkExternalSemaphoreProperties semProps{};
            semProps.sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES;
            vkGetPhysicalDeviceExternalSemaphoreProperties(devices[0], &semInfo, &semProps);
            VkPhysicalDeviceExternalFenceInfo fenInfo{};
            fenInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO;
            fenInfo.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
            VkExternalFenceProperties fenProps{};
            fenProps.sType = VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES;
            vkGetPhysicalDeviceExternalFenceProperties(devices[0], &fenInfo, &fenProps);
            OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoProbe",
                "[PROBE-SYNC-FD] drc=%{public}d semCreate=%{public}d semFeat=%{public}#x fenceExport=%{public}d fenceFeat=%{public}#x",
                sdrc, semFdRc, semProps.externalSemaphoreFeatures, fenceFdRc, fenProps.externalFenceFeatures);
            fprintf(stderr, "[PROBE-SYNC-FD] drc=%d semCreate=%d semFeat=%#x fenceExport=%d fenceFeat=%#x\n",
                sdrc, semFdRc, semProps.externalSemaphoreFeatures, fenceFdRc, fenProps.externalFenceFeatures);
        }
        uint32_t in = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &in, nullptr);
        std::vector<VkExtensionProperties> iall(in);
        if (vkEnumerateInstanceExtensionProperties(nullptr, &in, iall.data()) != VK_SUCCESS) iall.clear();
        auto hasInst = [&](const char *ext) {
            for (auto &item : iall) if (!strcmp(item.extensionName, ext)) return 1;
            return 0;
        };
        snprintf(report.diagnostic, sizeof report.diagnostic,
                   "int64=%u atomics=%u indexing=%d timeline=%d(core=%u) dynamicRendering=%d sync2=%d "
                   "bufferAddress=%d memoryFd=%d dmaBuf=%d extHost=%d rasterOrd=%d fbLoop=%d ohosBuffer=%d "
                   "khrSurf=%d ohosSurf=%d swapchain=%d caps2=%d pid=%d pwait=%d "
                   "swm=%d/%d sfm=%d/%d dtime=%d incp=%d latest=%d cspace=%d "
                   "dynLR=%d lstoreNone=%d gpl=%d pfb=%d pcc=%d memBudget=%d memPrio=%d pexec=%d "
                   "extSemFd=%d extFenceFd=%d rp2=%d group=%u layer=%u small=%d%s",
            features.shaderInt64, features.fragmentStoresAndAtomics, has("VK_EXT_descriptor_indexing"),
            has("VK_KHR_timeline_semaphore"), v12.timelineSemaphore, has("VK_KHR_dynamic_rendering"),
            has("VK_KHR_synchronization2"), has("VK_KHR_buffer_device_address"),
            has("VK_KHR_external_memory_fd"), has("VK_EXT_external_memory_dma_buf"),
            has("VK_EXT_external_memory_host"), has("VK_EXT_rasterization_order_attachment_access"),
            has("VK_EXT_attachment_feedback_loop_layout"), has("VK_OHOS_external_memory"),
            hasInst("VK_KHR_surface"), hasInst("VK_OHOS_surface"), has("VK_KHR_swapchain"),
            hasInst("VK_KHR_get_surface_capabilities2"), has("VK_KHR_present_id"), has("VK_KHR_present_wait"),
            has("VK_KHR_swapchain_maintenance1"), has("VK_EXT_swapchain_maintenance1"),
            hasInst("VK_KHR_surface_maintenance1"), hasInst("VK_EXT_surface_maintenance1"),
            has("VK_GOOGLE_display_timing"), has("VK_KHR_incremental_present"),
            has("VK_EXT_present_mode_fifo_latest_ready"), hasInst("VK_EXT_swapchain_colorspace"),
            has("VK_KHR_dynamic_rendering_local_read"), has("VK_EXT_load_store_op_none"),
            has("VK_EXT_graphics_pipeline_library"), has("VK_EXT_pipeline_creation_feedback"),
            has("VK_EXT_pipeline_creation_cache_control"), has("VK_EXT_memory_budget"),
            has("VK_EXT_memory_priority"), has("VK_KHR_pipeline_executable_properties"),
            has("VK_KHR_external_semaphore_fd"), has("VK_KHR_external_fence_fd"),
            has("VK_KHR_create_renderpass2"),
            limits.maxComputeWorkGroupInvocations, v12.shaderOutputLayer, small, ohos_info);
        result = 0;
    }
    vkDestroyInstance(instance, nullptr);
    return result;
}

int honguo_swapchain_probe(OHNativeWindow *window, char *out, size_t cap)
{
    if (!window) { snprintf(out, cap, "null_window"); return -1; }
    VkApplicationInfo info{};
    info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    info.pApplicationName = "Honguo";
    info.apiVersion = VK_API_VERSION_1_2;
    const char *instExts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_OHOS_SURFACE_EXTENSION_NAME };
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &info;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = instExts;
    VkInstance inst = VK_NULL_HANDLE;
    VkResult rc = vkCreateInstance(&ici, nullptr, &inst);
    if (rc != VK_SUCCESS) { snprintf(out, cap, "inst=%d", rc); return -2; }
    uint32_t pdc = 0;
    vkEnumeratePhysicalDevices(inst, &pdc, nullptr);
    if (!pdc) { vkDestroyInstance(inst, nullptr); snprintf(out, cap, "no_pd"); return -3; }
    std::vector<VkPhysicalDevice> pds(pdc);
    vkEnumeratePhysicalDevices(inst, &pdc, pds.data());
    auto createSurf = reinterpret_cast<PFN_vkCreateSurfaceOHOS>(
        vkGetInstanceProcAddr(inst, "vkCreateSurfaceOHOS"));
    if (!createSurf) { vkDestroyInstance(inst, nullptr); snprintf(out, cap, "no_pfn_surf"); return -4; }
    VkSurfaceCreateInfoOHOS sci{};
    sci.sType = VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_OHOS;
    sci.window = window;
    VkSurfaceKHR surf = VK_NULL_HANDLE;
    rc = createSurf(inst, &sci, nullptr, &surf);
    if (rc != VK_SUCCESS || !surf) { vkDestroyInstance(inst, nullptr); snprintf(out, cap, "surf=%d", rc); return -5; }
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(pds[0], 0, surf, &supported);
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pds[0], surf, &caps);
    uint32_t fc = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(pds[0], surf, &fc, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fc);
    if (fc) vkGetPhysicalDeviceSurfaceFormatsKHR(pds[0], surf, &fc, fmts.data());
    uint32_t pmc = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pds[0], surf, &pmc, nullptr);
    std::vector<VkPresentModeKHR> pms(pmc);
    if (pmc) vkGetPhysicalDeviceSurfacePresentModesKHR(pds[0], surf, &pmc, pms.data());
    char pmBuf[64] = {};
    size_t pmPos = 0;
    for (uint32_t i = 0; i < pmc && pmPos + 8 < sizeof pmBuf; ++i) {
        pmPos += snprintf(pmBuf + pmPos, sizeof pmBuf - pmPos, "%s%d", i ? "," : "", int(pms[i]));
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = 0;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    const char *devExts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = devExts;
    VkDevice dev = VK_NULL_HANDLE;
    rc = vkCreateDevice(pds[0], &dci, nullptr, &dev);
    if (rc != VK_SUCCESS || !dev) {
        vkDestroySurfaceKHR(inst, surf, nullptr);
        vkDestroyInstance(inst, nullptr);
        snprintf(out, cap, "surf=OK sup=%u dev=%d", supported, rc);
        return -6;
    }
    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : caps.minImageExtent;
    uint32_t imgCount = caps.minImageCount < 3 ? 3 : caps.minImageCount;
    if (caps.maxImageCount && imgCount > caps.maxImageCount) imgCount = caps.maxImageCount;
    VkFormat fmt = fc ? fmts[0].format : VK_FORMAT_R8G8B8A8_UNORM;
    VkColorSpaceKHR cs = fc ? fmts[0].colorSpace : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkSwapchainCreateInfoKHR swci{};
    swci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swci.surface = surf;
    swci.minImageCount = imgCount;
    swci.imageFormat = fmt;
    swci.imageColorSpace = cs;
    swci.imageExtent = ext;
    swci.imageArrayLayers = 1;
    swci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    swci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swci.preTransform = caps.currentTransform;
    swci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    swci.clipped = VK_TRUE;
    VkSwapchainKHR swap = VK_NULL_HANDLE;
    rc = vkCreateSwapchainKHR(dev, &swci, nullptr, &swap);
    uint32_t gotImgs = 0;
    if (rc == VK_SUCCESS && swap) {
        vkGetSwapchainImagesKHR(dev, swap, &gotImgs, nullptr);
        vkDestroySwapchainKHR(dev, swap, nullptr);
    }
    char fmtBuf[192] = {};
    size_t fmtPos = 0;
    for (uint32_t i = 0; i < fc && fmtPos + 16 < sizeof fmtBuf; ++i) {
        fmtPos += snprintf(fmtBuf + fmtPos, sizeof fmtBuf - fmtPos, "%s%d/%d",
            i ? "," : "", int(fmts[i].format), int(fmts[i].colorSpace));
    }
    OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoProbe",
        "[PROBE-SWAPCHAIN] imgs=%{public}u..%{public}u pm=[%{public}s] usage=%{public}#x alpha=%{public}#x transform=%{public}#x ext=%{public}ux%{public}u fmts=[%{public}s]",
        caps.minImageCount, caps.maxImageCount, pmBuf,
        caps.supportedUsageFlags, caps.supportedCompositeAlpha, caps.currentTransform,
        ext.width, ext.height, fmtBuf);
    fprintf(stderr,
        "[PROBE-SWAPCHAIN] imgs=%u..%u pm=[%s] usage=%#x alpha=%#x transform=%#x ext=%ux%u fmts=[%s]\n",
        caps.minImageCount, caps.maxImageCount, pmBuf,
        caps.supportedUsageFlags, caps.supportedCompositeAlpha, caps.currentTransform,
        ext.width, ext.height, fmtBuf);
    snprintf(out, cap, "surf=OK sup=%u sw=%d imgs=%u(%u..%u) ext=%ux%u fmt=%d fc=%u pm=[%s] usage=%#x alpha=%#x",
        supported, rc, gotImgs, caps.minImageCount, caps.maxImageCount,
        ext.width, ext.height, int(fmt), fc, pmBuf, caps.supportedUsageFlags, caps.supportedCompositeAlpha);
    vkDestroyDevice(dev, nullptr);
    vkDestroySurfaceKHR(inst, surf, nullptr);
    vkDestroyInstance(inst, nullptr);
    return rc == VK_SUCCESS ? 0 : -7;
}
