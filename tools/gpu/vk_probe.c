/* vk_probe.c - loaderless smoke test for the Turnip (KGSL) ICD.
 *
 * Stage 1: dlopen the ICD, create an instance, enumerate the GPU.
 * Stage 2: create a logical device + queue, allocate a host-visible buffer
 *          through KGSL, run a GPU `vkCmdFillBuffer`, wait on a fence and
 *          read the pattern back from the CPU. A matching pattern proves the
 *          GPU executed the command (not just that the driver loaded).
 *
 * No Vulkan loader or WSI is needed.
 */
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define ICD_PATH "/usr/lib/libvulkan_freedreno.so"

#define CHECK(expr)                                                          \
    do {                                                                     \
        VkResult _r = (expr);                                                \
        if (_r != VK_SUCCESS) {                                               \
            printf("FAIL %s -> %d\n", #expr, _r);                             \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static int find_mem_type(const VkPhysicalDeviceMemoryProperties *mp,
                         uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++)
        if ((bits & (1u << i)) &&
            (mp->memoryTypes[i].propertyFlags & want) == want)
            return (int)i;
    return -1;
}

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
        fprintf(stderr, "no vk_icdGetInstanceProcAddr\n");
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
    PFN_vkGetPhysicalDeviceMemoryProperties gpmp =
        (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
    PFN_vkGetPhysicalDeviceQueueFamilyProperties gqf =
        (PFN_vkGetPhysicalDeviceQueueFamilyProperties)gipa(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    uint32_t n = 0;
    epd(inst, &n, NULL);
    printf("physical devices: %u\n", n);
    if (n == 0)
        return 1;
    VkPhysicalDevice phys;
    n = 1;
    epd(inst, &n, &phys);
    VkPhysicalDeviceProperties props;
    gpp(phys, &props);
    printf("device[0]: %s api=%u.%u.%u driver=0x%08x vendor=0x%04x type=%d\n",
           props.deviceName, VK_VERSION_MAJOR(props.apiVersion),
           VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion),
           props.driverVersion, props.vendorID, (int)props.deviceType);

    /* ---- stage 2: logical device + GPU fill ---- */
    uint32_t qn = 0;
    gqf(phys, &qn, NULL);
    VkQueueFamilyProperties qp[8];
    if (qn > 8)
        qn = 8;
    gqf(phys, &qn, qp);
    uint32_t qf = ~0u;
    for (uint32_t i = 0; i < qn; i++) {
        if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            qf = i;
            break;
        }
    }
    if (qf == ~0u) {
        printf("no graphics queue family\n");
        return 1;
    }
    printf("queue family %u queues=%u\n", qf, qp[qf].queueCount);

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci;
    memset(&qci, 0, sizeof(qci));
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = qf;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof(dci));
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;

    PFN_vkCreateDevice create_dev = (PFN_vkCreateDevice)gipa(inst, "vkCreateDevice");
    VkDevice dev = VK_NULL_HANDLE;
    CHECK(create_dev(phys, &dci, NULL, &dev));
    printf("vkCreateDevice -> ok\n");

    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
    PFN_vkGetDeviceQueue gq = (PFN_vkGetDeviceQueue)gipa(inst, "vkGetDeviceQueue");
    PFN_vkCreateBuffer cb = (PFN_vkCreateBuffer)gdpa(dev, "vkCreateBuffer");
    PFN_vkGetBufferMemoryRequirements gbmr =
        (PFN_vkGetBufferMemoryRequirements)gdpa(dev, "vkGetBufferMemoryRequirements");
    PFN_vkAllocateMemory am = (PFN_vkAllocateMemory)gdpa(dev, "vkAllocateMemory");
    PFN_vkBindBufferMemory bbm = (PFN_vkBindBufferMemory)gdpa(dev, "vkBindBufferMemory");
    PFN_vkCreateCommandPool ccp = (PFN_vkCreateCommandPool)gdpa(dev, "vkCreateCommandPool");
    PFN_vkAllocateCommandBuffers acb =
        (PFN_vkAllocateCommandBuffers)gdpa(dev, "vkAllocateCommandBuffers");
    PFN_vkBeginCommandBuffer bcb = (PFN_vkBeginCommandBuffer)gdpa(dev, "vkBeginCommandBuffer");
    PFN_vkCmdFillBuffer cfb = (PFN_vkCmdFillBuffer)gdpa(dev, "vkCmdFillBuffer");
    PFN_vkEndCommandBuffer ecb = (PFN_vkEndCommandBuffer)gdpa(dev, "vkEndCommandBuffer");
    PFN_vkCreateFence cf = (PFN_vkCreateFence)gdpa(dev, "vkCreateFence");
    PFN_vkQueueSubmit qs = (PFN_vkQueueSubmit)gdpa(dev, "vkQueueSubmit");
    PFN_vkWaitForFences wff = (PFN_vkWaitForFences)gdpa(dev, "vkWaitForFences");
    PFN_vkMapMemory mm = (PFN_vkMapMemory)gdpa(dev, "vkMapMemory");
    PFN_vkUnmapMemory um = (PFN_vkUnmapMemory)gdpa(dev, "vkUnmapMemory");

    VkQueue queue = VK_NULL_HANDLE;
    gq(dev, qf, 0, &queue);

    const VkDeviceSize size = 4096;
    const uint32_t pattern = 0xDEADBEEFu;
    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buf = VK_NULL_HANDLE;
    CHECK(cb(dev, &bci, NULL, &buf));

    VkMemoryRequirements mr;
    gbmr(dev, buf, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    gpmp(phys, &mp);
    int mt = find_mem_type(&mp, mr.memoryTypeBits,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt < 0)
        mt = find_mem_type(&mp, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if (mt < 0) {
        printf("no host-visible memory type (bits 0x%x)\n", mr.memoryTypeBits);
        return 1;
    }
    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = (uint32_t)mt;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    CHECK(am(dev, &mai, NULL, &mem));
    CHECK(bbm(dev, buf, mem, 0));
    printf("buffer+mem KGSL ok (%llu bytes, mem type %d)\n",
           (unsigned long long)mr.size, mt);

    VkCommandPoolCreateInfo pci;
    memset(&pci, 0, sizeof(pci));
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.queueFamilyIndex = qf;
    VkCommandPool pool = VK_NULL_HANDLE;
    CHECK(ccp(dev, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cbi;
    memset(&cbi, 0, sizeof(cbi));
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    CHECK(acb(dev, &cbi, &cmd));

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    CHECK(bcb(cmd, &bi));
    cfb(cmd, buf, 0, size, pattern);
    CHECK(ecb(cmd));

    VkFenceCreateInfo fci;
    memset(&fci, 0, sizeof(fci));
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    CHECK(cf(dev, &fci, NULL, &fence));
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    CHECK(qs(queue, 1, &si, fence));
    CHECK(wff(dev, 1, &fence, VK_TRUE, 2000000000ull));
    printf("queue submit + fence ok\n");

    void *map = NULL;
    CHECK(mm(dev, mem, 0, VK_WHOLE_SIZE, 0, &map));
    uint32_t *px = (uint32_t *)map;
    int ok = 0;
    for (int i = 0; i < (int)(size / 4); i++)
        if (px[i] == pattern)
            ok++;
    printf("readback: %d/%d words == 0x%08x\n", ok, (int)(size / 4), pattern);
    um(dev, mem);
    if (ok != (int)(size / 4)) {
        printf("GPU FILL MISMATCH (first word 0x%08x)\n", px[0]);
        return 1;
    }
    printf("GPU EXECUTION VERIFIED\n");
    return 0;
}
