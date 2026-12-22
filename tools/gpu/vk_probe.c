/* vk_probe.c - loaderless smoke test for the Turnip (KGSL) ICD.
 *
 * dlopens libvulkan_freedreno.so, creates an instance through
 * vkGetInstanceProcAddr, enumerates physical devices and prints the GPU name
 * and driver version. This is the first on-device check of the Vulkan KGSL
 * backend - no Vulkan loader or WSI needed.
 */
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define ICD_PATH "/usr/lib/libvulkan_freedreno.so"

int main(void)
{
    void *h = dlopen(ICD_PATH, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) {
        fprintf(stderr, "dlopen %s: %s\n", ICD_PATH, dlerror());
        return 1;
    }
    PFN_vkGetInstanceProcAddr gipa =
        (PFN_vkGetInstanceProcAddr)dlsym(h, "vk_icdGetInstanceProcAddr");
    if (gipa == NULL)
        gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
    if (gipa == NULL) {
        fprintf(stderr, "no vk_icdGetInstanceProcAddr/vkGetInstanceProcAddr\n");
        return 1;
    }

    VkApplicationInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    ai.pApplicationName = "vk-probe";
    ai.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &ai;

    PFN_vkCreateInstance create =
        (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    VkInstance inst = VK_NULL_HANDLE;
    VkResult r = create(&ci, NULL, &inst);
    printf("vkCreateInstance -> %d\n", r);
    if (r != VK_SUCCESS)
        return 1;

    PFN_vkEnumeratePhysicalDevices epd =
        (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties gpp =
        (PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties");
    uint32_t n = 0;
    epd(inst, &n, NULL);
    printf("physical devices: %u\n", n);
    if (n == 0)
        return 1;
    VkPhysicalDevice devs[4];
    if (n > 4)
        n = 4;
    epd(inst, &n, devs);
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        gpp(devs[i], &p);
        printf("device[%u]: %s api=%u.%u.%u driver=0x%08x vendor=0x%04x type=%d\n",
               i, p.deviceName, VK_VERSION_MAJOR(p.apiVersion),
               VK_VERSION_MINOR(p.apiVersion), VK_VERSION_PATCH(p.apiVersion),
               p.driverVersion, p.vendorID, (int)p.deviceType);
    }

    PFN_vkDestroyInstance destroy =
        (PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance");
    if (destroy != NULL)
        destroy(inst, NULL);
    return 0;
}
