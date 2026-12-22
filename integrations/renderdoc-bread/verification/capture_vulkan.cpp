// Standalone, headless Vulkan regression test. The sample explicitly requests the
// capture layer when creating its own instance. No global layer registration.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
#define VK_NO_PROTOTYPES
#include "renderdoc/driver/vulkan/official/vulkan.h"
#include "renderdoc/api/app/renderdoc_app.h"

static void check(VkResult result, const char *name)
{
  if(result != VK_SUCCESS)
    throw std::runtime_error(std::string(name) + " failed: " + std::to_string(result));
}

#define CALL(name, ...) check(name(__VA_ARGS__), #name)
#define LOAD(name)                                                                   \
  auto name = reinterpret_cast<PFN_##name>(getProc(instance, #name));                  \
  if(!name) throw std::runtime_error("Missing " #name)

int wmain(int argc, wchar_t **argv)
{
  if(argc != 3)
    return 2;
  try
  {
    HMODULE loader = LoadLibraryExW(L"vulkan-1.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!loader)
      throw std::runtime_error("Vulkan loader unavailable");
    auto getProc = (PFN_vkGetInstanceProcAddr)GetProcAddress(loader, "vkGetInstanceProcAddr");
    if(!getProc)
      throw std::runtime_error("Missing vkGetInstanceProcAddr");
    VkInstance instance = VK_NULL_HANDLE;
    LOAD(vkCreateInstance);
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Bread Vulkan verification";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledLayerCount = 1;
    char name[VK_MAX_EXTENSION_NAME_SIZE];
    if(!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[1], -1, name, sizeof(name),
                            nullptr, nullptr))
      throw std::runtime_error("Invalid layer name");
    const char *layerName = name;
    info.ppEnabledLayerNames = &layerName;
    CALL(vkCreateInstance, &info, nullptr, &instance);

    HMODULE module = GetModuleHandleW(L"TinecmaTool.dll");
    wchar_t path[32768];
    DWORD size = module ? GetModuleFileNameW(module, path, 32768) : 0;
    if(!size || size >= 32768 || _wcsicmp(path, argv[2]) != 0)
      throw std::runtime_error("Unexpected Vulkan capture DLL");
    auto getAPI = (pTINECMATOOL_GetAPI)GetProcAddress(module, "TINECMATOOL_GetAPI");
    RENDERDOC_API_1_6_0 *api = nullptr;
    if(!getAPI || !getAPI(eRENDERDOC_API_Version_1_6_0, (void **)&api))
      throw std::runtime_error("Capture layer API unavailable");
    api->SetCaptureFilePathTemplate("fixture");

    LOAD(vkEnumeratePhysicalDevices);
    LOAD(vkGetPhysicalDeviceQueueFamilyProperties);
    LOAD(vkCreateDevice);
    LOAD(vkGetDeviceQueue);
    LOAD(vkCreateCommandPool);
    LOAD(vkAllocateCommandBuffers);
    LOAD(vkCreateBuffer);
    LOAD(vkGetBufferMemoryRequirements);
    LOAD(vkAllocateMemory);
    LOAD(vkBindBufferMemory);
    LOAD(vkBeginCommandBuffer);
    LOAD(vkCmdFillBuffer);
    LOAD(vkEndCommandBuffer);
    LOAD(vkQueueSubmit);
    LOAD(vkQueueWaitIdle);
    LOAD(vkDestroyBuffer);
    LOAD(vkFreeMemory);
    LOAD(vkDestroyCommandPool);
    LOAD(vkDestroyDevice);
    LOAD(vkDestroyInstance);

    uint32_t count = 0;
    CALL(vkEnumeratePhysicalDevices, instance, &count, nullptr);
    if(!count)
      throw std::runtime_error("No Vulkan device");
    std::vector<VkPhysicalDevice> gpus(count);
    CALL(vkEnumeratePhysicalDevices, instance, &count, gpus.data());
    VkPhysicalDevice gpu = gpus.front();
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());
    uint32_t family = 0;
    while(family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
      ++family;
    if(family == count)
      throw std::runtime_error("No graphics queue");
    float priority = 1.0f;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    VkDevice device;
    CALL(vkCreateDevice, gpu, &di, nullptr, &device);
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);

    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = 256;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer;
    CALL(vkCreateBuffer, device, &bi, nullptr, &buffer);
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkMemoryAllocateInfo mi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mi.allocationSize = req.size;
    if(!req.memoryTypeBits)
      throw std::runtime_error("No buffer memory type");
    while(!(req.memoryTypeBits & (1U << mi.memoryTypeIndex)))
      ++mi.memoryTypeIndex;
    VkDeviceMemory memory;
    CALL(vkAllocateMemory, device, &mi, nullptr, &memory);
    CALL(vkBindBufferMemory, device, buffer, memory, 0);
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex = family;
    VkCommandPool pool;
    CALL(vkCreateCommandPool, device, &pi, nullptr, &pool);
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    CALL(vkAllocateCommandBuffers, device, &ai, &cmd);

    void *target = RENDERDOC_DEVICEPOINTER_FROM_VKINSTANCE(instance);
    api->StartFrameCapture(target, nullptr);
    if(!api->IsFrameCapturing())
      throw std::runtime_error("Vulkan capture did not start");
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CALL(vkBeginCommandBuffer, cmd, &begin);
    vkCmdFillBuffer(cmd, buffer, 0, bi.size, 0x1234abcd);
    CALL(vkEndCommandBuffer, cmd);
    VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    CALL(vkQueueSubmit, queue, 1, &submit, VK_NULL_HANDLE);
    CALL(vkQueueWaitIdle, queue);
    if(!api->EndFrameCapture(target, nullptr) || api->GetNumCaptures() != 1)
      throw std::runtime_error("Vulkan capture failed to finish");
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyBuffer(device, buffer, nullptr);
    vkFreeMemory(device, memory, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
    return 0;
  }
  catch(const std::exception &err)
  {
    fprintf(stderr, "%s\n", err.what());
    return 1;
  }
}
