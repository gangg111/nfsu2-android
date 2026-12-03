// In-game Lossless Scaling Frame Generation (LSFG 3.1) for the DXVK swap chain.
//
// lsfg-vk (third_party/lsfg-vk) is a Vulkan layer on Linux. Android does not load layers into a
// release app, but DXVK here takes every Vulkan function through dxvkAndroidGetInstanceProcAddr
// (ports/dxvk_android/android_wsi.cpp), which hands it nfsLsfgWrap(driver): an entry point that
// answers like the layer would. It adds the device extensions the shared images need, gives the
// swap chain more images, and on present copies the game's frame into lsfg's shared images, lets
// framegen (its own VkDevice, images shared as AHardwareBuffers) make the in-between frames and
// presents them before the real one (lsfg-vk's src/context.cpp, unchanged).
//
// The shaders come from the player's own Lossless.dll (Lossless Scaling, bought on Steam), copied
// to the game folder on the phone; nothing of it is in the APK. Without the file, or with the
// generator off, every call goes straight to the driver.
#include "layer.hpp"
#include "hooks.hpp"
#include "context.hpp"
#include "config/config.hpp"
#include "extract/extract.hpp"
#include "utils/utils.hpp"

#include <lsfg_3_1.hpp>
#include <lsfg_3_1p.hpp>

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define LSFG_LOG(...) __android_log_print(ANDROID_LOG_INFO, "NFSU2-LSFG", __VA_ARGS__)

// lsfg-vk reads its settings from a TOML file through these; here they are set from the overlay.
Config::Configuration Config::activeConf{};
void Config::updateConfig(const std::string&) {}
Config::Configuration Config::getConfig(const std::pair<std::string, std::string>&) { return activeConf; }

namespace {
// The driver's entry points (system loader or an adrenotools driver), and what was created with them.
PFN_vkGetInstanceProcAddr nextInstanceProcAddr = nullptr;
PFN_vkGetDeviceProcAddr nextDeviceProcAddr = nullptr;
VkInstance currentInstance = VK_NULL_HANDLE;
VkDevice lastDevice = VK_NULL_HANDLE;   // DXVK's device: functions without a device argument are looked up on it

std::atomic<bool> ready{false};          // the shaders were read from Lossless.dll
std::atomic<int> wantedMultiplier{1};    // from the overlay: 1 off, 2 or 3
std::atomic<bool> wantedPerformance{false};
std::atomic<uint32_t> shownFrames{0};     // frames put on the screen, generated ones included (telemetry)
std::atomic<int> wantedFlow{100};        // flow scale in percent: the size optical flow is computed at
std::atomic<int> builtSetup{1000};       // the setup (wantedSetup) the current swap chain was made for
std::atomic<int> builtMultiplier{1};
// Multiplier, performance mode and flow scale in one number: any change makes a new swap chain.
int wantedSetup() { return wantedMultiplier.load() * 1000 + (wantedPerformance.load() ? 500 : 0) + wantedFlow.load(); }
int initializedMultiplier = 0;           // what framegen was initialised for (it keeps the first value)

std::mutex hookMutex;
std::unordered_map<VkDevice, Hooks::DeviceInfo> devices;
struct SwapchainState { VkDevice device; std::unique_ptr<LsContext> context; };
std::unordered_map<VkSwapchainKHR, SwapchainState> swapchains;

template<typename T> T instanceFunction(VkInstance instance, const char* name) {
    return reinterpret_cast<T>(nextInstanceProcAddr(instance, name));
}
template<typename T> T deviceFunction(VkDevice device, const char* name) {
    return reinterpret_cast<T>(nextDeviceProcAddr(device, name));
}
// One device (DXVK's), so a device function is looked up once.
#define DEVICE_CALL(device, name, ...) \
    static auto fn = deviceFunction<PFN_##name>(device, #name); return fn(__VA_ARGS__)
}

// ---- The "next layer" functions lsfg-vk calls -----------------------------------------------------------
namespace Layer {
VkResult ovkCreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    return instanceFunction<PFN_vkCreateInstance>(nullptr, "vkCreateInstance")(info, allocator, instance);
}
void ovkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
    instanceFunction<PFN_vkDestroyInstance>(instance, "vkDestroyInstance")(instance, allocator);
}
VkResult ovkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device) {
    return instanceFunction<PFN_vkCreateDevice>(currentInstance, "vkCreateDevice")(physical, info, allocator, device);
}
void ovkDestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    deviceFunction<PFN_vkDestroyDevice>(device, "vkDestroyDevice")(device, allocator);
}
// Objects the wrapper creates come straight from the driver, which sets their dispatch itself.
VkResult ovkSetDeviceLoaderData(VkDevice, void*) { return VK_SUCCESS; }
PFN_vkVoidFunction ovkGetInstanceProcAddr(VkInstance instance, const char* name) { return nextInstanceProcAddr(instance, name); }
PFN_vkVoidFunction ovkGetDeviceProcAddr(VkDevice device, const char* name) { return nextDeviceProcAddr(device, name); }
void ovkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physical, uint32_t* count, VkQueueFamilyProperties* properties) {
    instanceFunction<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(currentInstance, "vkGetPhysicalDeviceQueueFamilyProperties")(physical, count, properties);
}
void ovkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties* properties) {
    instanceFunction<PFN_vkGetPhysicalDeviceMemoryProperties>(currentInstance, "vkGetPhysicalDeviceMemoryProperties")(physical, properties);
}
void ovkGetPhysicalDeviceProperties(VkPhysicalDevice physical, VkPhysicalDeviceProperties* properties) {
    instanceFunction<PFN_vkGetPhysicalDeviceProperties>(currentInstance, "vkGetPhysicalDeviceProperties")(physical, properties);
}
VkResult ovkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physical, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* capabilities) {
    return instanceFunction<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(currentInstance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")(physical, surface, capabilities);
}
VkResult ovkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
    DEVICE_CALL(device, vkCreateSwapchainKHR, device, info, allocator, swapchain);
}
VkResult ovkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    static PFN_vkQueuePresentKHR fn = nullptr;
    if (!fn) fn = deviceFunction<PFN_vkQueuePresentKHR>(lastDevice, "vkQueuePresentKHR");
    return fn(queue, info);
}
void ovkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* allocator) {
    DEVICE_CALL(device, vkDestroySwapchainKHR, device, swapchain, allocator);
}
VkResult ovkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count, VkImage* images) {
    DEVICE_CALL(device, vkGetSwapchainImagesKHR, device, swapchain, count, images);
}
VkResult ovkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* buffers) {
    DEVICE_CALL(device, vkAllocateCommandBuffers, device, info, buffers);
}
void ovkFreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t count, const VkCommandBuffer* buffers) {
    DEVICE_CALL(device, vkFreeCommandBuffers, device, pool, count, buffers);
}
VkResult ovkBeginCommandBuffer(VkCommandBuffer buffer, const VkCommandBufferBeginInfo* info) {
    static auto fn = deviceFunction<PFN_vkBeginCommandBuffer>(lastDevice, "vkBeginCommandBuffer"); return fn(buffer, info);
}
VkResult ovkEndCommandBuffer(VkCommandBuffer buffer) {
    static auto fn = deviceFunction<PFN_vkEndCommandBuffer>(lastDevice, "vkEndCommandBuffer"); return fn(buffer);
}
VkResult ovkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo* info, const VkAllocationCallbacks* allocator, VkCommandPool* pool) {
    DEVICE_CALL(device, vkCreateCommandPool, device, info, allocator, pool);
}
void ovkDestroyCommandPool(VkDevice device, VkCommandPool pool, const VkAllocationCallbacks* allocator) {
    DEVICE_CALL(device, vkDestroyCommandPool, device, pool, allocator);
}
VkResult ovkCreateImage(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* allocator, VkImage* image) {
    DEVICE_CALL(device, vkCreateImage, device, info, allocator, image);
}
void ovkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* allocator) {
    DEVICE_CALL(device, vkDestroyImage, device, image, allocator);
}
void ovkGetImageMemoryRequirements(VkDevice device, VkImage image, VkMemoryRequirements* requirements) {
    DEVICE_CALL(device, vkGetImageMemoryRequirements, device, image, requirements);
}
VkResult ovkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    DEVICE_CALL(device, vkBindImageMemory, device, image, memory, offset);
}
VkResult ovkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* allocator, VkDeviceMemory* memory) {
    DEVICE_CALL(device, vkAllocateMemory, device, info, allocator, memory);
}
void ovkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* allocator) {
    DEVICE_CALL(device, vkFreeMemory, device, memory, allocator);
}
VkResult ovkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks* allocator, VkSemaphore* semaphore) {
    DEVICE_CALL(device, vkCreateSemaphore, device, info, allocator, semaphore);
}
void ovkDestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks* allocator) {
    DEVICE_CALL(device, vkDestroySemaphore, device, semaphore, allocator);
}
// The file-descriptor sharing of desktop Linux; the Android path of context.cpp does not use it.
VkResult ovkGetMemoryFdKHR(VkDevice, const VkMemoryGetFdInfoKHR*, int*) { return VK_ERROR_EXTENSION_NOT_PRESENT; }
VkResult ovkGetSemaphoreFdKHR(VkDevice, const VkSemaphoreGetFdInfoKHR*, int*) { return VK_ERROR_EXTENSION_NOT_PRESENT; }
VkResult ovkGetAndroidHardwareBufferPropertiesANDROID(VkDevice device, const AHardwareBuffer* buffer, VkAndroidHardwareBufferPropertiesANDROID* properties) {
    DEVICE_CALL(device, vkGetAndroidHardwareBufferPropertiesANDROID, device, buffer, properties);
}
void ovkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* queue) {
    DEVICE_CALL(device, vkGetDeviceQueue, device, family, index, queue);
}
VkResult ovkQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    static auto fn = deviceFunction<PFN_vkQueueSubmit>(lastDevice, "vkQueueSubmit"); return fn(queue, count, submits, fence);
}
void ovkCmdPipelineBarrier(VkCommandBuffer buffer, VkPipelineStageFlags src, VkPipelineStageFlags dst, VkDependencyFlags flags,
        uint32_t memoryCount, const VkMemoryBarrier* memory, uint32_t bufferCount, const VkBufferMemoryBarrier* buffers,
        uint32_t imageCount, const VkImageMemoryBarrier* images) {
    static auto fn = deviceFunction<PFN_vkCmdPipelineBarrier>(lastDevice, "vkCmdPipelineBarrier");
    fn(buffer, src, dst, flags, memoryCount, memory, bufferCount, buffers, imageCount, images);
}
void ovkCmdBlitImage(VkCommandBuffer buffer, VkImage src, VkImageLayout srcLayout, VkImage dst, VkImageLayout dstLayout,
        uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    static auto fn = deviceFunction<PFN_vkCmdBlitImage>(lastDevice, "vkCmdBlitImage");
    fn(buffer, src, srcLayout, dst, dstLayout, count, regions, filter);
}
VkResult ovkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t* index) {
    DEVICE_CALL(device, vkAcquireNextImageKHR, device, swapchain, timeout, semaphore, fence, index);
}
}
std::unordered_map<std::string, PFN_vkVoidFunction> Hooks::hooks;   // unused here (lsfg-vk's own hooks.cpp is not built)

// ---- The entry points DXVK gets ---------------------------------------------------------------------------
namespace {
VkResult hookCreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    VkResult result = Layer::ovkCreateInstance(info, allocator, instance);
    if (result == VK_SUCCESS) currentInstance = *instance;
    return result;
}

// The extensions the shared AHardwareBuffer images need, added when the driver has them all.
VkResult hookCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device) {
    static const char* const wanted[] = {
        "VK_KHR_external_memory", "VK_ANDROID_external_memory_android_hardware_buffer", "VK_KHR_dedicated_allocation",
        "VK_KHR_get_memory_requirements2", "VK_KHR_sampler_ycbcr_conversion", "VK_EXT_queue_family_foreign",
        "VK_KHR_bind_memory2", "VK_KHR_maintenance1", "VK_KHR_external_semaphore"};
    uint32_t count = 0;
    auto enumerate = instanceFunction<PFN_vkEnumerateDeviceExtensionProperties>(currentInstance, "vkEnumerateDeviceExtensionProperties");
    enumerate(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    enumerate(physical, nullptr, &count, available.data());
    auto has = [&](const char* name) {
        return std::any_of(available.begin(), available.end(), [&](const VkExtensionProperties& e) { return !std::strcmp(e.extensionName, name); });
    };
    bool sharing = ready.load() && std::all_of(std::begin(wanted), std::end(wanted), has);
    std::vector<const char*> extensions(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
    if (sharing) {
        for (const char* name : wanted)
            if (std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return !std::strcmp(e, name); })) extensions.push_back(name);
        // Sync files with framegen's device instead of a CPU wait every frame (context.cpp); optional.
        const char* syncFd = "VK_KHR_external_semaphore_fd";
        if (has(syncFd) && std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return !std::strcmp(e, syncFd); }))
            extensions.push_back(syncFd);
    }
    VkDeviceCreateInfo changed = *info;
    changed.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    changed.ppEnabledExtensionNames = extensions.data();
    VkResult result = Layer::ovkCreateDevice(physical, &changed, allocator, device);
    if (result != VK_SUCCESS) return result;
    if (!nextDeviceProcAddr) nextDeviceProcAddr = instanceFunction<PFN_vkGetDeviceProcAddr>(currentInstance, "vkGetDeviceProcAddr");
    lastDevice = *device;
    if (sharing) {
        std::lock_guard<std::mutex> lock(hookMutex);
        devices[*device] = Hooks::DeviceInfo{*device, physical, Utils::findQueue(*device, physical, &changed, VK_QUEUE_GRAPHICS_BIT)};
        LSFG_LOG("device ready for frame generation");
    } else if (ready.load()) {
        LSFG_LOG("the driver lacks an extension the shared images need: frame generation off");
    }
    return result;
}

void hookDestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    { std::lock_guard<std::mutex> lock(hookMutex); devices.erase(device); }
    Layer::ovkDestroyDevice(device, allocator);
}

VkResult hookCreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
    std::unique_lock<std::mutex> lock(hookMutex);
    auto found = devices.find(device);
    if (info->oldSwapchain) swapchains.erase(info->oldSwapchain);   // its lsfg context goes before the new one
    int multiplier = wantedMultiplier.load();
    builtSetup = wantedSetup(); builtMultiplier = multiplier;
    if (found == devices.end() || multiplier <= 1) { lock.unlock(); return Layer::ovkCreateSwapchainKHR(device, info, allocator, swapchain); }
    Hooks::DeviceInfo deviceInfo = found->second;

    // framegen keeps the frame count and mode it was first set up with: start it again when they change.
    auto& conf = Config::activeConf;
    conf.enable = true; conf.multiplier = static_cast<size_t>(multiplier); conf.flowScale = static_cast<float>(wantedFlow.load()) / 100.0F;
    conf.hdr = false; conf.e_present = VK_PRESENT_MODE_FIFO_KHR; conf.config_file.clear();
    bool performance = wantedPerformance.load();
    int setup = builtSetup.load();
    if (initializedMultiplier != setup) {
        if (initializedMultiplier) { LSFG_3_1::finalize(); LSFG_3_1P::finalize(); }
        initializedMultiplier = setup;
    }
    conf.performance = performance;

    // Room for the generated frames, and the copies in and out of the swap chain images.
    VkSwapchainCreateInfoKHR changed = *info;
    uint32_t most = Utils::getMaxImageCount(deviceInfo.physicalDevice, info->surface);
    changed.minImageCount = std::min(info->minImageCount + static_cast<uint32_t>(multiplier), most ? most : 8u);
    changed.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    changed.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    VkResult result = Layer::ovkCreateSwapchainKHR(device, &changed, allocator, swapchain);
    if (result != VK_SUCCESS) return result;
    try {
        uint32_t count = 0;
        Layer::ovkGetSwapchainImagesKHR(device, *swapchain, &count, nullptr);
        std::vector<VkImage> images(count);
        Layer::ovkGetSwapchainImagesKHR(device, *swapchain, &count, images.data());
        swapchains[*swapchain] = SwapchainState{device, std::make_unique<LsContext>(deviceInfo, *swapchain, info->imageExtent, images)};
        LSFG_LOG("frame generation %dx%s on %ux%u, %u swap chain images", multiplier, performance ? " (performance)" : "",
                 info->imageExtent.width, info->imageExtent.height, count);
    } catch (const std::exception& e) {
        LSFG_LOG("frame generation could not start: %s", e.what());
        swapchains[*swapchain] = SwapchainState{device, nullptr};   // presented as it is
    }
    return VK_SUCCESS;
}

VkResult hookQueuePresent(VkQueue queue, const VkPresentInfoKHR* info) {
    std::unique_lock<std::mutex> lock(hookMutex);
    // A change in the overlay: present this frame, then have DXVK make a new swap chain for the new setting.
    if (wantedSetup() != builtSetup.load() && info->swapchainCount == 1) {
        lock.unlock();
        Layer::ovkQueuePresentKHR(queue, info);
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
    auto found = info->swapchainCount == 1 ? swapchains.find(info->pSwapchains[0]) : swapchains.end();
    if (found == swapchains.end() || !found->second.context) { lock.unlock(); return Layer::ovkQueuePresentKHR(queue, info); }
    auto device = devices.find(found->second.device);
    if (device == devices.end()) { lock.unlock(); return Layer::ovkQueuePresentKHR(queue, info); }
    try {
        std::vector<VkSemaphore> waits(info->pWaitSemaphores, info->pWaitSemaphores + info->waitSemaphoreCount);
        VkResult result = found->second.context->present(device->second, info->pNext, queue, waits, info->pImageIndices[0]);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) shownFrames += static_cast<uint32_t>(builtMultiplier.load());
        return result;
    } catch (const std::exception& e) {
        LSFG_LOG("frame generation failed, switched off: %s", e.what());
        found->second.context.reset();
        wantedMultiplier = 1;
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
}

void hookDestroySwapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* allocator) {
    { std::lock_guard<std::mutex> lock(hookMutex); swapchains.erase(swapchain); }
    Layer::ovkDestroySwapchainKHR(device, swapchain, allocator);
}

PFN_vkVoidFunction deviceProcAddr(VkDevice device, const char* name);
PFN_vkVoidFunction instanceProcAddr(VkInstance instance, const char* name) {
    if (instance && !currentInstance) currentInstance = instance;   // made before Lossless.dll was read
    if (!std::strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&instanceProcAddr);
    if (!std::strcmp(name, "vkCreateInstance")) return reinterpret_cast<PFN_vkVoidFunction>(&hookCreateInstance);
    if (!std::strcmp(name, "vkCreateDevice")) return reinterpret_cast<PFN_vkVoidFunction>(&hookCreateDevice);
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&deviceProcAddr);
    if (PFN_vkVoidFunction hooked = deviceProcAddr(VK_NULL_HANDLE, name)) return hooked;
    return nextInstanceProcAddr(instance, name);
}
PFN_vkVoidFunction deviceProcAddr(VkDevice device, const char* name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&deviceProcAddr);
    if (!std::strcmp(name, "vkDestroyDevice")) return reinterpret_cast<PFN_vkVoidFunction>(&hookDestroyDevice);
    if (!std::strcmp(name, "vkCreateSwapchainKHR")) return reinterpret_cast<PFN_vkVoidFunction>(&hookCreateSwapchain);
    if (!std::strcmp(name, "vkQueuePresentKHR")) return reinterpret_cast<PFN_vkVoidFunction>(&hookQueuePresent);
    if (!std::strcmp(name, "vkDestroySwapchainKHR")) return reinterpret_cast<PFN_vkVoidFunction>(&hookDestroySwapchain);
    if (device == VK_NULL_HANDLE) return nullptr;
    return nextDeviceProcAddr(device, name);
}
}

// ---- Called by the app --------------------------------------------------------------------------------
/** What DXVK uses instead of the driver's vkGetInstanceProcAddr (android_wsi.cpp): the driver itself
 *  while no Lossless.dll was read, the wrapper otherwise. */
extern "C" __attribute__((visibility("default"))) PFN_vkGetInstanceProcAddr nfsLsfgWrap(PFN_vkGetInstanceProcAddr driver) {
    nextInstanceProcAddr = driver;
    return ready.load() ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(&instanceProcAddr) : driver;
}

/** Reads the shaders from the player's Lossless.dll, before the game makes its Vulkan device. */
extern "C" __attribute__((visibility("default"))) bool nfsLsfgPrepare(const char* dllPath) {
    try {
        Config::activeConf.dll = dllPath;
        Extract::extractShaders();
        ready = true;
        LSFG_LOG("shaders read from %s", dllPath);
    } catch (const std::exception& e) {
        LSFG_LOG("no frame generation: %s", e.what());
        ready = false;
    }
    return ready.load();
}

/** The overlay's settings: 1 off, 2 or 3 frames out per game frame; the lighter LSFG; flow scale in percent
 *  (lower: cheaper, coarser motion). Take effect on the next frame. */
extern "C" __attribute__((visibility("default"))) void nfsLsfgSetMultiplier(int multiplier, bool performance, int flowPercent) {
    wantedPerformance = performance;
    wantedFlow = std::clamp(flowPercent, 25, 100);
    wantedMultiplier = std::clamp(multiplier, 1, 3);
}
extern "C" __attribute__((visibility("default"))) bool nfsLsfgReady() { return ready.load(); }
/** Frames the generator put on the screen, the game's own and the generated ones; 0 while it is off. */
extern "C" __attribute__((visibility("default"))) uint32_t nfsLsfgShownFrames() { return shownFrames.load(); }
