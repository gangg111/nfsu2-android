#include <android_native_app_glue.h>
#include <android/log.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <vector>
#include <map>
#include <cmath>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <string>
#include <cstring>
#include <thread>
#include <chrono>
#include <filesystem>
#include <cstdlib>
#include <unistd.h>
#include "vertex_formats.h"
#include "guest_memory.h"
#include "game_data.h"
#include "guest_runtime.h"
#include "d3d9_bridge.h"
#include "guest_boot_worker.h"
#include "gamepad_input.h"
#include "vulkan_driver.h"
#include "nfs_widescreen.h"

static void showStatus(android_app* app, const char* message) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID method = env->GetMethodID(cls, "setStatus", "(Ljava/lang/String;)V");
    if (method) {
        jstring text = env->NewStringUTF(message);
        env->CallVoidMethod(app->activity->clazz, method, text);
        env->DeleteLocalRef(text);
    }
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    env->DeleteLocalRef(cls);
    app->activity->vm->DetachCurrentThread();
}

// Independent bring-up target. No guest game code is executed yet.
static void check(VkResult r, const char* operation) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(r));
}
#define VK_CHECK(call) check((call), #call)
struct Renderer {
    VkInstance instance{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family{};
    VkSwapchainKHR swapchain{};
    VkExtent2D extent{};
    VkRenderPass pass{};
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkSemaphore acquired{};
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> frames;
    std::vector<VkSemaphore> ready;
    uint64_t presented = 0;

    void stop() {
        if (device) {
            vkDeviceWaitIdle(device);
            for (auto f : frames) vkDestroyFramebuffer(device, f, nullptr);
            for (auto v : views) vkDestroyImageView(device, v, nullptr);
            for (auto s : ready) vkDestroySemaphore(device, s, nullptr);
            if (acquired) vkDestroySemaphore(device, acquired, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (pass) vkDestroyRenderPass(device, pass, nullptr);
            if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        *this = Renderer{};
    }
    void start(ANativeWindow* window) {
        const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "NFSU2 Vulkan 1.1 bootstrap";
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &app; ci.enabledExtensionCount = 2; ci.ppEnabledExtensionNames = extensions;
        VK_CHECK(vkCreateInstance(&ci, nullptr, &instance));
        VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        sci.window = window;
        VK_CHECK(vkCreateAndroidSurfaceKHR(instance, &sci, nullptr, &surface));
        uint32_t count = 0;
        VK_CHECK(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        std::vector<VkPhysicalDevice> devices(count);
        VK_CHECK(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(candidate, &props);
            if (props.apiVersion < VK_API_VERSION_1_1) continue;
            uint32_t ec = 0;
            VK_CHECK(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &ec, nullptr));
            std::vector<VkExtensionProperties> exts(ec);
            VK_CHECK(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &ec, exts.data()));
            bool hasSwapchain = false;
            for (auto& e : exts) hasSwapchain |= std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
            if (!hasSwapchain) continue;
            uint32_t qc = 0; vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qc, nullptr);
            std::vector<VkQueueFamilyProperties> queues(qc);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qc, queues.data());
            for (uint32_t i = 0; i < qc; ++i) {
                VkBool32 present = false;
                VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present));
                if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) { gpu = candidate; family = i; break; }
            }
            if (gpu) {
                __android_log_print(ANDROID_LOG_INFO, "NFSU2", "GPU %s; API %u.%u; required Vulkan 1.1", props.deviceName,
                    VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion));
                auto vertexMissing = unsupportedD3DVertexFormats(candidate, vkGetPhysicalDeviceFormatProperties);
                __android_log_print(vertexMissing.empty() ? ANDROID_LOG_INFO : ANDROID_LOG_WARN, "NFSU2",
                    "D3D9 vertex types without Vulkan vertex fetch: %s", vertexMissing.empty() ? "none" : vertexMissing.c_str());
                break;
            }
        }
        if (!gpu) throw std::runtime_error("No Vulkan 1.1 graphics/present device");
        float priority = 1.f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = family; qci.queueCount = 1; qci.pQueuePriorities = &priority;
        const char* dext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1; dci.ppEnabledExtensionNames = &dext;
        // No optional physical-device features or newer Vulkan extensions.
        VK_CHECK(vkCreateDevice(gpu, &dci, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);
        VkSurfaceCapabilitiesKHR caps{};
        VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) throw std::runtime_error("Surface lacks color attachment usage");
        uint32_t fc = 0; VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &fc, nullptr));
        if (!fc) throw std::runtime_error("Surface has no formats");
        std::vector<VkSurfaceFormatKHR> formats(fc);
        VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &fc, formats.data()));
        auto format = formats.front();
        if (format.format == VK_FORMAT_UNDEFINED) format.format = VK_FORMAT_R8G8B8A8_UNORM;
        for (auto f : formats) if (f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) { format = f; break; }
        extent = caps.currentExtent;
        if (extent.width == UINT32_MAX) {
            extent.width = std::clamp(uint32_t(std::max(1, ANativeWindow_getWidth(window))), caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(uint32_t(std::max(1, ANativeWindow_getHeight(window))), caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (!extent.width || !extent.height) throw std::runtime_error("Surface is minimized");
        VkSwapchainCreateInfoKHR sw{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sw.surface = surface; sw.minImageCount = caps.minImageCount + 1;
        if (caps.maxImageCount) sw.minImageCount = std::min(sw.minImageCount, caps.maxImageCount);
        sw.imageFormat = format.format; sw.imageColorSpace = format.colorSpace; sw.imageExtent = extent;
        sw.imageArrayLayers = 1; sw.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sw.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; sw.preTransform = caps.currentTransform;
        for (auto bit : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                         VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
            if (caps.supportedCompositeAlpha & bit) { sw.compositeAlpha = bit; break; }
        sw.presentMode = VK_PRESENT_MODE_FIFO_KHR; sw.clipped = VK_TRUE;
        VK_CHECK(vkCreateSwapchainKHR(device, &sw, nullptr, &swapchain));
        uint32_t ic = 0; VK_CHECK(vkGetSwapchainImagesKHR(device, swapchain, &ic, nullptr));
        std::vector<VkImage> images(ic); VK_CHECK(vkGetSwapchainImagesKHR(device, swapchain, &ic, images.data()));
        VkAttachmentDescription attachment{};
        attachment.format = format.format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{}; sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1; sub.pColorAttachments = &ref;
        VkSubpassDependency dep{}; dep.srcSubpass = VK_SUBPASS_EXTERNAL; dep.dstSubpass = 0;
        dep.srcStageMask = dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1; rp.pAttachments = &attachment; rp.subpassCount = 1; rp.pSubpasses = &sub;
        rp.dependencyCount = 1; rp.pDependencies = &dep;
        VK_CHECK(vkCreateRenderPass(device, &rp, nullptr, &pass));
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(device, &sem, nullptr, &acquired));
        for (auto image : images) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageView view{}; VK_CHECK(vkCreateImageView(device, &vi, nullptr, &view)); views.push_back(view);
            VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fb.renderPass = pass; fb.attachmentCount = 1; fb.pAttachments = &views.back();
            fb.width = extent.width; fb.height = extent.height; fb.layers = 1;
            VkFramebuffer frame{}; VK_CHECK(vkCreateFramebuffer(device, &fb, nullptr, &frame)); frames.push_back(frame);
            VkSemaphore s{}; VK_CHECK(vkCreateSemaphore(device, &sem, nullptr, &s)); ready.push_back(s);
        }
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.queueFamilyIndex = family; cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VK_CHECK(vkCreateCommandPool(device, &cp, nullptr, &pool));
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device, &ca, &command));
        __android_log_print(ANDROID_LOG_INFO, "NFSU2", "Vulkan ready %ux%u; game draw bridge pending", extent.width, extent.height);
    }
    bool draw() {
        uint32_t index;
        auto result = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) return false;
        if (result != VK_SUBOPTIMAL_KHR) check(result, "acquire");
        VK_CHECK(vkResetCommandBuffer(command, 0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(command, &begin));
        VkClearValue color{}; color.color = {{0.035f, 0.16f, 0.22f, 1.f}};
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = pass; rp.framebuffer = frames[index]; rp.renderArea.extent = extent;
        rp.clearValueCount = 1; rp.pClearValues = &color;
        vkCmdBeginRenderPass(command, &rp, VK_SUBPASS_CONTENTS_INLINE); vkCmdEndRenderPass(command);
        VK_CHECK(vkEndCommandBuffer(command));
        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &acquired; submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
        submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &ready[index];
        VK_CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1; present.pWaitSemaphores = &ready[index];
        present.swapchainCount = 1; present.pSwapchains = &swapchain; present.pImageIndices = &index;
        result = vkQueuePresentKHR(queue, &present);
        // Deliberately serialized for bring-up; replace with frame fences for the game renderer.
        VK_CHECK(vkQueueWaitIdle(queue));
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) return false;
        check(result, "present");
        if (++presented == 1 || presented % 300 == 0)
            __android_log_print(ANDROID_LOG_INFO, "NFSU2", "Presented frames: %llu", static_cast<unsigned long long>(presented));
        return true;
    }
};
struct Host {
    Renderer renderer;
    bool resumed = false;
    bool failed = false;
    bool guestAttempted = false;
    std::string guestStatus;
    GuestBootWorker guestWorker;
};
static GamepadInput gamepad;
// Device ids the Java side accepted as real gamepads (updateGamepads). Events
// from anything else never reach the pad: several MediaTek phones expose
// sensors and side keys as joysticks whose X axis rests off centre.
static std::mutex gamepadDevicesMutex;
static std::vector<int32_t> gamepadDevices;
static std::atomic<bool> gamepadsRemoved{false};
static std::map<int32_t,std::array<jint,5>> gamepadAxesRaw;   // what Java last said about each pad
static std::map<int32_t,PadAxes> gamepadAxes;   // per accepted device; guarded by gamepadDevicesMutex
static PadAxes& padAxesFor(const AInputEvent* event){return gamepadAxes[AInputEvent_getDeviceId(event)];}
static bool acceptedGamepad(const AInputEvent* event){
    std::lock_guard<std::mutex> lock(gamepadDevicesMutex);
    return std::find(gamepadDevices.begin(),gamepadDevices.end(),AInputEvent_getDeviceId(event))!=gamepadDevices.end();
}
static void setPadKey(unsigned scan,bool down){setGuestKey(scan,down);}
static void publishPad(){
    auto state=gamepad.padState();
    // Z: LT pushes it one way and RT the other, as DirectInput shows an Xbox pad.
    const float axes[6]={state.leftX,state.leftY,state.leftTrigger-state.rightTrigger,state.rightX,state.rightY,0.f};
    setGuestPad(axes,state.buttons,state.hatX,state.hatY);
}
static void onCommand(android_app* app, int32_t command) {
    auto& h = *static_cast<Host*>(app->userData);
    if (command == APP_CMD_RESUME) { h.resumed = true; h.failed = false; }
    if (command == APP_CMD_PAUSE) { setGuestPaused(true);gamepad.releaseAll(setPadKey);clearGuestInput();h.resumed = false; h.renderer.stop();acknowledgeD3D9Surface(false);setD3D9HostWindow(nullptr); }
    if (command == APP_CMD_TERM_WINDOW || command == APP_CMD_WINDOW_RESIZED || command == APP_CMD_INIT_WINDOW) {
        setGuestPaused(true);h.renderer.stop(); h.failed = false;
        acknowledgeD3D9Surface(false);setD3D9HostWindow(nullptr);
    }
}
// Set when the player actually uses the pad (a button, a stick past half way,
// a trigger), so the touch controls can hide again after a touch revealed
// them; GameActivity polls it with the driving-mode check.
static std::atomic<bool> gamepadUsed{false};
static void notePadUse(const AInputEvent* event){
    if(AInputEvent_getType(event)==AINPUT_EVENT_TYPE_KEY){if(AKeyEvent_getAction(event)==AKEY_EVENT_ACTION_DOWN)gamepadUsed=true;return;}
    for(int32_t axis:{AMOTION_EVENT_AXIS_X,AMOTION_EVENT_AXIS_Y,AMOTION_EVENT_AXIS_Z,AMOTION_EVENT_AXIS_RZ,AMOTION_EVENT_AXIS_HAT_X,AMOTION_EVENT_AXIS_HAT_Y})
        if(std::fabs(AMotionEvent_getAxisValue(event,axis,0))>.5f){gamepadUsed=true;return;}
    for(int32_t axis:{AMOTION_EVENT_AXIS_LTRIGGER,AMOTION_EVENT_AXIS_RTRIGGER,AMOTION_EVENT_AXIS_BRAKE,AMOTION_EVENT_AXIS_GAS})
        if(AMotionEvent_getAxisValue(event,axis,0)>.3f){gamepadUsed=true;return;}
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGamepadUsed(JNIEnv*,jclass){return gamepadUsed.exchange(false)?JNI_TRUE:JNI_FALSE;}
// The overlay waits for a pad button to assign (GameActivity.capturePadButton): -2 not waiting, -1
// waiting, else the GamepadInput::Button pressed. Pad input meanwhile goes to the capture, not the game.
static std::atomic<int> padCapture{-2};
static bool capturePad(const AInputEvent* event){
    if(padCapture.load()==-2||!acceptedGamepad(event))return false;
    int found=-1;
    if(AInputEvent_getType(event)==AINPUT_EVENT_TYPE_KEY){
        if(AKeyEvent_getAction(event)==AKEY_EVENT_ACTION_DOWN&&AKeyEvent_getRepeatCount(event)==0){
            std::lock_guard<std::mutex> lock(gamepadDevicesMutex);found=GamepadInput::buttonFor(AKeyEvent_getKeyCode(event),padAxesFor(event).order);
        }
    }else{
        if(!(AInputEvent_getSource(event)&AINPUT_SOURCE_CLASS_JOYSTICK))return true;
        float left,right;{std::lock_guard<std::mutex> lock(gamepadDevicesMutex);GamepadInput::triggers(event,padAxesFor(event),left,right);}
        if(left>.6f)found=GamepadInput::L2;else if(right>.6f)found=GamepadInput::R2;
        // Most pads send the d-pad as the hat axes, not as keys.
        float hatX=AMotionEvent_getAxisValue(event,AMOTION_EVENT_AXIS_HAT_X,0),hatY=AMotionEvent_getAxisValue(event,AMOTION_EVENT_AXIS_HAT_Y,0);
        if(hatX<-.5f)found=GamepadInput::Left;else if(hatX>.5f)found=GamepadInput::Right;
        else if(hatY<-.5f)found=GamepadInput::Up;else if(hatY>.5f)found=GamepadInput::Down;
    }
    if(found>=0){int waiting=-1;padCapture.compare_exchange_strong(waiting,found);}
    return true;
}
// The Xbox pad the app reads over USB itself (XboxUsb.java): same path as an Android pad, capture included.
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_UsbPad_nativeUsbPad(JNIEnv* env,jclass,jint buttons,jfloatArray values){
    float axes[6]{};if(values&&env->GetArrayLength(values)>=6)env->GetFloatArrayRegion(values,0,6,axes);
    static uint32_t held=0;uint32_t pressed=uint32_t(buttons)&~held;held=uint32_t(buttons);
#ifdef NFS_DIAGNOSTICS
    guestDumpPadButtons=held;
#endif
    if(padCapture.load()!=-2){
        int found=-1;
        for(unsigned b=0;b<GamepadInput::ButtonCount&&found<0;++b)if(pressed>>b&1u)found=int(b);
        if(found<0&&axes[4]>.6f)found=GamepadInput::L2;else if(found<0&&axes[5]>.6f)found=GamepadInput::R2;
        if(found>=0){int waiting=-1;padCapture.compare_exchange_strong(waiting,found);}
        return;
    }
    // A press while a movie plays skips it; that button stays away from the game until it is let go.
    static uint32_t skipped=0;skipped&=held;
    if(pressed&&requestGuestMovieSkip())skipped|=pressed;
    buttons=jint(held&~skipped);
    if(pressed||std::fabs(axes[0])>.5f||std::fabs(axes[1])>.5f||axes[4]>.3f||axes[5]>.3f)gamepadUsed=true;
    gamepad.setKeyEmulation(!guestGamepadInUse());
    {std::lock_guard<std::mutex> lock(gamepadDevicesMutex);gamepad.raw(uint32_t(buttons),axes,guestDrivingControls(),setPadKey);}
    publishPad();
}
// The overlay driven by a pad Android reads: its Xbox/PS/Home button (BUTTON_MODE) always reaches the
// overlay (opens or closes it); while the overlay is open the pad's d-pad, left stick, A and B drive it
// instead of the game. GameActivity polls the held state every tick: 1 up, 2 down, 4 left, 8 right,
// 16 accept, 32 back, 64 the guide button.
static std::atomic<bool> padMenu{false};
static std::atomic<uint32_t> padMenuKeys{0},padMenuAxes{0};
static bool padMenuInput(const AInputEvent* event){
    if(!acceptedGamepad(event))return false;
    bool open=padMenu.load();
    if(AInputEvent_getType(event)==AINPUT_EVENT_TYPE_KEY){
        int32_t code=AKeyEvent_getKeyCode(event),action=AKeyEvent_getAction(event);
        uint32_t bit=0;
        if(code==AKEYCODE_BUTTON_MODE)bit=64;
        else if(open){
            int button;{std::lock_guard<std::mutex> lock(gamepadDevicesMutex);button=GamepadInput::buttonFor(code,padAxesFor(event).order);}
            switch(code){case AKEYCODE_DPAD_UP:bit=1;break;case AKEYCODE_DPAD_DOWN:bit=2;break;
                case AKEYCODE_DPAD_LEFT:bit=4;break;case AKEYCODE_DPAD_RIGHT:bit=8;break;case AKEYCODE_BACK:bit=32;break;default:break;}
            if(button==GamepadInput::A)bit=16;else if(button==GamepadInput::B)bit=32;
        }
        if(bit){if(action==AKEY_EVENT_ACTION_DOWN)padMenuKeys|=bit;else if(action==AKEY_EVENT_ACTION_UP)padMenuKeys&=~bit;return true;}
        return open;
    }
    if(!open)return false;
    if(AInputEvent_getSource(event)&AINPUT_SOURCE_CLASS_JOYSTICK){
        float x=AMotionEvent_getAxisValue(event,AMOTION_EVENT_AXIS_X,0),y=AMotionEvent_getAxisValue(event,AMOTION_EVENT_AXIS_Y,0);
        float hatX=AMotionEvent_getAxisValue(event,AMOTION_EVENT_AXIS_HAT_X,0),hatY=AMotionEvent_getAxisValue(event,AMOTION_EVENT_AXIS_HAT_Y,0);
        uint32_t bits=0;
        if(y<-.6f||hatY<-.5f)bits|=1;if(y>.6f||hatY>.5f)bits|=2;
        if(x<-.6f||hatX<-.5f)bits|=4;if(x>.6f||hatX>.5f)bits|=8;
        padMenuAxes=bits;
    }
    return true;
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativePadMenu(JNIEnv*,jclass,jboolean open){
    bool now=open==JNI_TRUE;
    if(padMenu.exchange(now)==now)return;
    if(now){{std::lock_guard<std::mutex> lock(gamepadDevicesMutex);gamepad.releaseAll(setPadKey);}publishPad();}   // nothing stays held in the game
    else{padMenuKeys&=64u;padMenuAxes=0;}
}
extern "C" JNIEXPORT jint JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativePadMenuState(JNIEnv*,jclass){return jint(padMenuKeys.load()|padMenuAxes.load());}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativePadCapture(JNIEnv*,jclass,jboolean start){padCapture=start==JNI_TRUE?-1:-2;}
extern "C" JNIEXPORT jint JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativePadCaptured(JNIEnv*,jclass){int v=padCapture.load();return v>=0?v:-1;}
static int32_t onInput(android_app*,AInputEvent* event){
    int32_t type=AInputEvent_getType(event);
    if((type==AINPUT_EVENT_TYPE_KEY||type==AINPUT_EVENT_TYPE_MOTION)&&capturePad(event))return 1;
    if((type==AINPUT_EVENT_TYPE_KEY||type==AINPUT_EVENT_TYPE_MOTION)&&padMenuInput(event))return 1;
    gamepad.setKeyEmulation(!guestGamepadInUse());
    if(type==AINPUT_EVENT_TYPE_MOTION){
        if(!acceptedGamepad(event))return 0;
        bool handled;{std::lock_guard<std::mutex> lock(gamepadDevicesMutex);handled=gamepad.motion(event,padAxesFor(event),guestDrivingControls(),setPadKey);}if(handled){notePadUse(event);publishPad();}return handled?1:0;
    }
    if(type!=AINPUT_EVENT_TYPE_KEY)return 0;
    // Any key of an accepted pad, whatever source it reports (pads in keyboard
    // mode send KEYBOARD); keys it does not map fall through to the table below.
    // While a movie plays, the first press of any pad or keyboard key skips it and stays out of the game.
    if(AKeyEvent_getAction(event)==AKEY_EVENT_ACTION_DOWN&&AKeyEvent_getRepeatCount(event)==0){
        int32_t code=AKeyEvent_getKeyCode(event);
        if(code!=AKEYCODE_VOLUME_UP&&code!=AKEYCODE_VOLUME_DOWN&&code!=AKEYCODE_VOLUME_MUTE&&code!=AKEYCODE_BUTTON_MODE&&
           code!=AKEYCODE_HOME&&code!=AKEYCODE_APP_SWITCH&&code!=AKEYCODE_POWER&&requestGuestMovieSkip())return 1;
    }
    bool padKey=false;
    if(acceptedGamepad(event)){std::lock_guard<std::mutex> lock(gamepadDevicesMutex);padKey=gamepad.key(event,padAxesFor(event),guestDrivingControls(),setPadKey);}
    if(padKey){notePadUse(event);publishPad();return 1;}
    // Everything else from a pad stays in the game too (its Xbox/PS/Home button, the touchpad click,
    // Share, extra buttons): returned unhandled, Android turns pad buttons into Back, Home or the system's
    // own actions and the pad would drive the phone. Only the volume keys still reach it.
    if(acceptedGamepad(event)){
        int32_t code=AKeyEvent_getKeyCode(event);
        if(code!=AKEYCODE_VOLUME_UP&&code!=AKEYCODE_VOLUME_DOWN&&code!=AKEYCODE_VOLUME_MUTE)return 1;
    }
    int32_t key=AKeyEvent_getKeyCode(event);unsigned scan=0;
    switch(key){
    case AKEYCODE_DPAD_UP:scan=0xc8;break;case AKEYCODE_DPAD_DOWN:scan=0xd0;break;
    case AKEYCODE_DPAD_LEFT:scan=0xcb;break;case AKEYCODE_DPAD_RIGHT:scan=0xcd;break;
    case AKEYCODE_ENTER:case AKEYCODE_BUTTON_A:scan=0x1c;break;
    case AKEYCODE_ESCAPE:case AKEYCODE_BACK:case AKEYCODE_BUTTON_B:scan=1;break;
    case AKEYCODE_SPACE:case AKEYCODE_BUTTON_X:scan=0x39;break;
    case AKEYCODE_DEL:scan=0xe;break;
    case AKEYCODE_SHIFT_LEFT:case AKEYCODE_BUTTON_Y:scan=0x2a;break;
    case AKEYCODE_CTRL_LEFT:scan=0x1d;break;case AKEYCODE_TAB:scan=0xf;break;
    default:{static const unsigned letters[]={0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c};
        if(key>=AKEYCODE_A&&key<=AKEYCODE_Z)scan=letters[key-AKEYCODE_A];
        else if(key>=AKEYCODE_0&&key<=AKEYCODE_9)scan=key==AKEYCODE_0?0xb:unsigned(key-AKEYCODE_0)+1;
        break;}
    }
    if(!scan)return 0;int action=AKeyEvent_getAction(event);
    if(action!=AKEY_EVENT_ACTION_DOWN&&action!=AKEY_EVENT_ACTION_UP)return 0;
    setGuestKey(scan,action==AKEY_EVENT_ACTION_DOWN);return 1;
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeKey(JNIEnv*,jclass,jint scan,jboolean down){
    setGuestKey(unsigned(scan),down==JNI_TRUE);
    __android_log_print(ANDROID_LOG_INFO,"NFSU2","Android touch DIK=%02x down=%d",unsigned(scan),int(down));
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeMovieSkip(JNIEnv*,jclass){return requestGuestMovieSkip()?JNI_TRUE:JNI_FALSE;}
extern "C" JNIEXPORT jboolean JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeDrivingControls(JNIEnv*,jclass){return guestDrivingControls()?JNI_TRUE:JNI_FALSE;}
extern "C" JNIEXPORT jboolean JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeTextFieldActive(JNIEnv*,jclass){return guestTextFieldActive()?JNI_TRUE:JNI_FALSE;}
extern "C" JNIEXPORT jstring JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeTakeNotice(JNIEnv* env,jclass){
    std::string notice=takeGuestNotice();return notice.empty()?nullptr:env->NewStringUTF(notice.c_str());
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativePointer(JNIEnv*,jclass,jfloat x,jfloat y,jint phase){
    setGuestPointer(x,y,phase);
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeTypeText(JNIEnv* env,jclass,jstring value,jboolean replace){
    if(!value)return;
    const jchar* chars=env->GetStringChars(value,nullptr);if(!chars)return;
    jsize length=env->GetStringLength(value);
    std::vector<uint32_t> characters;if(replace==JNI_TRUE)characters.assign(40,8);
    for(jsize i=0;i<length&&i<40;++i)if(chars[i]>=0x20&&chars[i]<0x7f)characters.push_back(chars[i]);
    env->ReleaseStringChars(value,chars);
    typeGuestText(characters);
    __android_log_print(ANDROID_LOG_INFO,"NFSU2","Android text delivered to guest: %d characters",int(length));
}
// Direct typing: printable ASCII, backspace (8) and Esc (27, cancels the game's text field).
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeTypeChars(JNIEnv* env,jclass,jintArray codes){
    if(!codes)return;
    jsize count=env->GetArrayLength(codes);std::vector<jint> values(static_cast<size_t>(count));
    if(count)env->GetIntArrayRegion(codes,0,count,values.data());
    std::vector<uint32_t> characters;
    for(jint c:values)if(c==8||c==27||(c>=0x20&&c<0x7f))characters.push_back(uint32_t(c));
    if(!characters.empty())typeGuestText(characters);
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeLanguage(JNIEnv* env,jclass,jstring language){
    const char* value=env->GetStringUTFChars(language,nullptr);if(!value)return;
    setGuestLanguage(value);env->ReleaseStringUTFChars(language,value);
}
// The window's size from its view: ANativeWindow_getWidth gives the buffer size after
// ANativeWindow_setBuffersGeometry (test 30: 1638x1476 buffers on a 2184x1968 screen made a resize
// every frame).
static std::atomic<uint32_t> viewWidth{0},viewHeight{0};
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeWindowSize(JNIEnv*,jclass,jint width,jint height){
    viewWidth=uint32_t(width);viewHeight=uint32_t(height);
}
static bool windowSize(unsigned& width,unsigned& height){
    width=viewWidth.load();height=viewHeight.load();return width&&height;
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeResolution(JNIEnv*,jclass,jint width,jint height,jint percent){setGuestResolution(unsigned(width),unsigned(height),int(percent));}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeFrameLimit(JNIEnv*,jclass,jint cap){setGuestFrameLimit(unsigned(cap));}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGpuTurbo(JNIEnv*,jclass,jboolean automatic){setGuestGpuTurbo(automatic==JNI_TRUE);}
// Frame generation (lsfg_bridge.cpp, libnfs_lsfg.so): the player's Lossless.dll is read before the
// game makes its Vulkan device; the multiplier then changes from the overlay at any time.
extern "C" bool nfsLsfgPrepare(const char* dllPath);
extern "C" void nfsLsfgSetMultiplier(int multiplier,bool performance,int flowPercent);
extern "C" uint32_t nfsLsfgShownFrames();
extern "C" JNIEXPORT jint JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeFrameGenerationShown(JNIEnv*,jclass){return jint(nfsLsfgShownFrames());}
extern "C" JNIEXPORT jboolean JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeFrameGenerationPrepare(JNIEnv* env,jclass,jstring dll){
    const char* path=env->GetStringUTFChars(dll,nullptr);if(!path)return JNI_FALSE;
    bool ok=nfsLsfgPrepare(path);env->ReleaseStringUTFChars(dll,path);return ok?JNI_TRUE:JNI_FALSE;
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeFrameGeneration(JNIEnv*,jclass,jint multiplier,jboolean performance,jint flowPercent){
    nfsLsfgSetMultiplier(int(multiplier),performance==JNI_TRUE,int(flowPercent));
}
extern "C" JNIEXPORT jint JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativePresentedFrames(JNIEnv*,jclass){return jint(guestPresentedFrames());}
extern "C" JNIEXPORT jint JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeFrameIntervals(JNIEnv* env,jclass,jintArray out){
    uint32_t values[256];unsigned count=guestFrameIntervals(values,std::min<unsigned>(256u,unsigned(env->GetArrayLength(out))));
    env->SetIntArrayRegion(out,0,jsize(count),reinterpret_cast<const jint*>(values));return jint(count);}
// The overlay's driving buttons (GameActivity.PAD_ACTIONS order): a GamepadInput::Button per action, -1 none.
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGamepadActions(JNIEnv* env,jclass,jintArray buttons){
    jint values[GamepadInput::ActionCount];jsize count=std::min<jsize>(env->GetArrayLength(buttons),GamepadInput::ActionCount);
    env->GetIntArrayRegion(buttons,0,count,values);
    int mapped[GamepadInput::ActionCount];for(jsize i=0;i<count;++i)mapped[i]=int(values[i]);
    GamepadInput::setActions(mapped,unsigned(count));
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGamepadConnected(JNIEnv*,jclass,jboolean connected){setGuestPadConnected(connected==JNI_TRUE);}
// The game's force feedback as motor levels: strong (low) in bits 8..15, weak (high) in 0..7, 0..255.
extern "C" JNIEXPORT jint JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeRumble(JNIEnv*,jclass){
    float strong,weak;guestRumble(strong,weak);
    return jint(std::lround(strong*255.f))<<8|jint(std::lround(weak*255.f));
}
// The player car for the DualSense triggers (guestCarState); in diagnostic builds it also logs
// the driving object's changing fields every 2 s while driving.
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeCarState(JNIEnv* env,jclass,jfloatArray values){
#ifdef NFS_DIAGNOSTICS
    static auto last=std::chrono::steady_clock::now();
    if(guestDrivingControls()&&std::chrono::steady_clock::now()-last>std::chrono::milliseconds(200)){last=std::chrono::steady_clock::now();guestDumpCarObject();}
#endif
    float state[6];guestCarState(state);
    if(values&&env->GetArrayLength(values)>=6)env->SetFloatArrayRegion(values,0,6,state);
}
// Per accepted pad: {device id, left trigger axis, right trigger axis, right stick X, right stick Y, flags}
// (GameActivity.padAxes; -1 axis: the usual LTRIGGER/BRAKE, RTRIGGER/GAS, or no right stick axis; flags
// bit 0/1: that trigger rests at -1).
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGamepadAxes(JNIEnv* env,jclass,jintArray flat){
    jsize count=env->GetArrayLength(flat);std::vector<jint> v(static_cast<size_t>(count));if(count)env->GetIntArrayRegion(flat,0,count,v.data());
    std::lock_guard<std::mutex> lock(gamepadDevicesMutex);
    std::map<int32_t,PadAxes> next;std::map<int32_t,std::array<jint,5>> nextRaw;
    for(jsize i=0;i+5<count;i+=6){
        PadAxes pad;pad.lt=v[i+1];pad.rt=v[i+2];pad.rx=v[i+3];pad.ry=v[i+4];pad.ltFull=v[i+5]&1;pad.rtFull=(v[i+5]&2)!=0;
        pad.autoPair=(v[i+5]&4)!=0;pad.order=uint8_t((v[i+5]>>3)&3);
        auto old=gamepadAxes.find(v[i]);
        // The same pad described the same way again (a device change notice): keep what was learnt from
        // its resting axes (armed triggers, the pair found to be the triggers).
        std::array<jint,5> raw{{v[i+1],v[i+2],v[i+3],v[i+4],v[i+5]}};
        auto seen=gamepadAxesRaw.find(v[i]);
        if(old!=gamepadAxes.end()&&seen!=gamepadAxesRaw.end()&&seen->second==raw)pad=old->second;
        nextRaw[v[i]]=raw;
        __android_log_print(ANDROID_LOG_INFO,"NFS","Pad %d axes: LT %d RT %d right stick %d/%d flags %d",v[i],pad.lt,pad.rt,pad.rx,pad.ry,v[i+5]);
        next[v[i]]=pad;
    }
    gamepadAxes=std::move(next);gamepadAxesRaw=std::move(nextRaw);
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGamepadDevices(JNIEnv* env,jclass,jintArray ids){
    std::vector<int32_t> devices;
    if(ids){jsize count=env->GetArrayLength(ids);devices.resize(size_t(count));if(count)env->GetIntArrayRegion(ids,0,count,devices.data());}
    std::lock_guard<std::mutex> lock(gamepadDevicesMutex);
    if(devices!=gamepadDevices)__android_log_print(ANDROID_LOG_INFO,"NFS","Accepted gamepads: %zu device(s)",devices.size());
    if(devices.size()<gamepadDevices.size())gamepadsRemoved=true;
    gamepadDevices=std::move(devices);
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeWidescreen(JNIEnv*,jclass,jboolean enabled){setGuestWidescreen(enabled==JNI_TRUE);}
// Minimap at the top-left: the bottom-left corner sits under the steering thumb.
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeOnlineServer(JNIEnv* env,jclass,jstring host){
    const char* text=env->GetStringUTFChars(host,nullptr);setGuestOnlineServer(text?text:"");env->ReleaseStringUTFChars(host,text);
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeMinimapTop(JNIEnv*,jclass,jboolean top){nfs_widescreen_set_minimap_offset(top==JNI_TRUE?-230.0f:0.0f);}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeHudTargets(JNIEnv* env,jclass,jfloatArray out){
    float values[21];guestHudTargets(values);env->SetFloatArrayRegion(out,0,21,values);}
// The game HUD editor: the four zones' boxes (out[16]) and the HUD package of the current mode.
extern "C" JNIEXPORT jstring JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeHudLayout(JNIEnv* env,jclass,jfloatArray out){
    float values[16];std::string mode;guestHudLayout(values,mode);env->SetFloatArrayRegion(out,0,16,values);return env->NewStringUTF(mode.c_str());}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeSetHudOffsets(JNIEnv* env,jclass,jfloatArray values){
    float dxdy[8]={};if(env->GetArrayLength(values)>=8)env->GetFloatArrayRegion(values,0,8,dxdy);setGuestHudOffsets(dxdy);}
static bool compatCpuTextures=false;static unsigned compatBackBuffers=2;
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeBackBuffers(JNIEnv*,jclass,jint count){
    compatBackBuffers=unsigned(count);setD3D9Compatibility(compatCpuTextures,compatBackBuffers);
}
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeCpuTextures(JNIEnv*,jclass,jboolean enabled){
    compatCpuTextures=enabled==JNI_TRUE;setD3D9Compatibility(compatCpuTextures,compatBackBuffers);
}
// A driver imported in the launcher replaces the system one for DXVK. The bootstrap
// renderer, which links the system loader, is then skipped so one process never
// drives the GPU through two Vulkan drivers.
static bool customVulkanDriver=false;
static std::string customVulkanError;
extern "C" void dxvkAndroidSetInstanceProcAddr(PFN_vkGetInstanceProcAddr entry);
extern "C" JNIEXPORT void JNICALL Java_com_nfsu2_androidevolved_GameActivity_nativeGpuDriver(JNIEnv* env,jclass,jstring hooks,jstring temp,jstring directory,jstring library){
    auto text=[&](jstring value){const char* c=value?env->GetStringUTFChars(value,nullptr):nullptr;std::string r=c?c:"";if(c)env->ReleaseStringUTFChars(value,c);return r;};
    std::string h=text(hooks),t=text(temp),d=text(directory),l=text(library);
    if(l.empty())return;
    customVulkanDriver=true;
    void* handle=nfsOpenVulkan(h.c_str(),t.c_str(),d.c_str(),l.c_str());
    auto entry=nfsVulkanEntry(handle);
    if(!entry){customVulkanError="No se pudo cargar el driver Vulkan "+l+". Elige el driver del sistema en el launcher.";return;}
    dxvkAndroidSetInstanceProcAddr(entry);
}
static void configurePipelineCache(android_app* app){
    const char* files=app->activity->internalDataPath;
    setenv("DXVK_STATE_CACHE","0",1); // Keep startup usable if cache storage is unavailable.
    if(!files||!*files)return;
    // Renderer cache epoch 2: avoid stale caches from the old DXVK preparation.
    // Keep the directory name in sync with GraphicsCache.java.
    auto directory=std::filesystem::path(files).parent_path()/"cache"/"dxvk-v2";
    std::error_code error;std::filesystem::create_directories(directory,error);
    if(error||access(directory.c_str(),W_OK)!=0){
        __android_log_print(ANDROID_LOG_WARN,"NFSU2","DXVK pipeline state cache unavailable; continuing without it");return;
    }
    setenv("DXVK_STATE_CACHE_PATH",directory.c_str(),1);
    setenv("DXVK_STATE_CACHE","1",1);
    __android_log_print(ANDROID_LOG_INFO,"NFSU2","DXVK persistent pipeline state cache: %s",directory.c_str());
}
void android_main(android_app* app) {
    configurePipelineCache(app);
    Host host; app->userData = &host; app->onAppCmd = onCommand;app->onInputEvent=onInput;
    try {
        testGuestMemory();
        __android_log_print(ANDROID_LOG_INFO, "NFSU2", "Guest memory self-check passed (32-bit offsets on ARM64)");
    } catch (const std::exception& e) {
        __android_log_print(ANDROID_LOG_ERROR, "NFSU2", "%s", e.what());
        ANativeActivity_finish(app->activity);
        host.failed = true;
    }
    while (!app->destroyRequested) {
        int events; android_poll_source* source = nullptr;
        const bool active = host.resumed && app->window && !host.failed;
        int id = ALooper_pollOnce(active ? (d3d9RequestsSurface()?16:0) : -1, nullptr, &events, reinterpret_cast<void**>(&source));
        if (id >= 0 && source) source->process(app, source);
        if(gamepadsRemoved.exchange(false)){gamepad.releaseAll(setPadKey);publishPad();}
        gamepad.setKeyEmulation(!guestGamepadInUse());if(gamepad.refresh(guestDrivingControls(),setPadKey))publishPad();
        if (app->destroyRequested) break;
        if(guestQuitRequested()&&!host.failed){host.failed=true;ANativeActivity_finish(app->activity);continue;}
        if (!host.resumed || !app->window || host.failed) continue;
        try {
            setD3D9HostWindow(app->window);
            if(d3d9RequestsSurface()){host.renderer.stop();acknowledgeD3D9Surface(true);}
            setGuestPaused(false);
            if(!customVulkanError.empty())throw std::runtime_error(customVulkanError);
            if (!host.renderer.device&&!d3d9RequestsSurface()&&!(customVulkanDriver&&host.guestAttempted)) {
                checkGameData();
                if(customVulkanDriver){
                    unsigned width,height;
                    if(!windowSize(width,height)){width=unsigned(ANativeWindow_getWidth(app->window));height=unsigned(ANativeWindow_getHeight(app->window));}
                    setGuestDisplaySize(width,height);
                }else{
                    host.renderer.start(app->window);
                    unsigned width,height;
                    if(!windowSize(width,height)){width=host.renderer.extent.width;height=host.renderer.extent.height;}
                    setGuestDisplaySize(width,height);
                }
                if (!host.guestAttempted) {
                    host.guestAttempted = true;
                    host.guestWorker.start(std::string(kGameRoot) + "/SPEED2.EXE");
                }
            }
            // A foldable folded or unfolded: the same window with another size.
            unsigned viewW,viewH;
            if(host.guestAttempted&&windowSize(viewW,viewH))guestDisplayResized(viewW,viewH);
            auto status=host.guestWorker.status();
            if(status!=host.guestStatus){
                host.guestStatus=status;
                showStatus(app,("Datos accesibles: memoria interna/nfsu2\nVulkan 1.1: presentación activa\n"+status).c_str());
            }
            if (host.renderer.device&&!host.renderer.draw()) host.renderer.stop();
        } catch (const std::exception& e) {
            __android_log_print(ANDROID_LOG_ERROR, "NFSU2", "%s", e.what());
            showStatus(app, e.what());
            host.renderer.stop(); host.failed = true;
        }
    }
    host.renderer.stop();
    acknowledgeD3D9Surface(false);setD3D9HostWindow(nullptr);
}
