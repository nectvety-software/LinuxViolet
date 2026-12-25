/* qeaf_gpu_helper.c - privileged GPU worker for the QEAF runtime.
 *
 * Runs as a separate DYNAMIC musl process (qeaf-run itself is static and
 * cannot dlopen), owns the Adreno device through Turnip/KGSL and answers a
 * tiny line protocol on stdin/stdout:
 *
 *   INFO              -> OK <vendor> <api> <driver_version> <device name...>
 *   FILL <size> <pat> -> OK <first word, hex>   (GPU fill + fence + readback)
 *   QUIT              -> exits
 *
 * Errors are "ERR <QEAF_GPU_ERR_*>": -3 argument, -4 limit, -7 io, -8
 * unsupported. The Turnip ICD only exports the ICD interface, so every Vulkan
 * entry point is reached through vk_icdGetInstanceProcAddr (like
 * tools/gpu/vk_probe.c). No app data crosses this boundary.
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include <vulkan/vulkan.h>

#define ICD_PATH "/usr/lib/libvulkan_freedreno.so"

static VkInstance g_inst;
static VkPhysicalDevice g_phys;
static VkPhysicalDeviceProperties g_props;
static VkDevice g_dev;
static VkQueue g_queue;
static uint32_t g_qf;
static VkCommandPool g_pool;
static PFN_vkGetInstanceProcAddr g_gipa;
static int g_tried, g_ok;
static VkBuffer g_export_buf;
static VkDeviceMemory g_export_mem;
static uint32_t g_export_size;

/* Sends `line` plus the fd as SCM_RIGHTS ancillary data. */
static int send_fd(int sock, const char *line, int fd)
{
    struct msghdr mh;
    struct iovec io;
    char cbuf[CMSG_SPACE(sizeof(int))];
    memset(&mh, 0, sizeof(mh));
    memset(cbuf, 0, sizeof(cbuf));
    io.iov_base = (void *)line;
    io.iov_len = strlen(line);
    mh.msg_iov = &io;
    mh.msg_iovlen = 1;
    mh.msg_control = cbuf;
    mh.msg_controllen = sizeof(cbuf);
    struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
    cm->cmsg_level = SOL_SOCKET;
    cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cm), &fd, sizeof(int));
    return sendmsg(sock, &mh, 0);
}

static int gpu_init(void)
{
    if (g_tried)
        return g_ok;
    g_tried = 1;
    void *h = dlopen(ICD_PATH, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL)
        return 0;
    g_gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vk_icdGetInstanceProcAddr");
    if (g_gipa == NULL)
        g_gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
    if (g_gipa == NULL)
        return 0;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)
        g_gipa(NULL, "vkCreateInstance");
    if (create == NULL)
        return 0;
    VkApplicationInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    ai.pApplicationName = "qeaf-gpu-helper";
    ai.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &ai;
    if (create(&ci, NULL, &g_inst) != VK_SUCCESS)
        return 0;
    PFN_vkEnumeratePhysicalDevices epd = (PFN_vkEnumeratePhysicalDevices)
        g_gipa(g_inst, "vkEnumeratePhysicalDevices");
    uint32_t n = 1;
    if (epd == NULL || epd(g_inst, &n, &g_phys) != VK_SUCCESS || n == 0)
        return 0;
    PFN_vkGetPhysicalDeviceProperties gpp = (PFN_vkGetPhysicalDeviceProperties)
        g_gipa(g_inst, "vkGetPhysicalDeviceProperties");
    gpp(g_phys, &g_props);
    PFN_vkGetPhysicalDeviceQueueFamilyProperties gqf =
        (PFN_vkGetPhysicalDeviceQueueFamilyProperties)
            g_gipa(g_inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    uint32_t qn = 0;
    gqf(g_phys, &qn, NULL);
    VkQueueFamilyProperties qp[8];
    if (qn > 8)
        qn = 8;
    gqf(g_phys, &qn, qp);
    g_qf = ~0u;
    for (uint32_t i = 0; i < qn; i++)
        if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            g_qf = i;
            break;
        }
    if (g_qf == ~0u)
        return 0;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci;
    memset(&qci, 0, sizeof(qci));
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = g_qf;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof(dci));
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    PFN_vkCreateDevice create_dev = (PFN_vkCreateDevice)
        g_gipa(g_inst, "vkCreateDevice");
    if (create_dev == NULL)
        return 0;
    /* Enable dma-buf export when Turnip supports it (WSI W1b). */
    const char *exts[2];
    uint32_t next = 0;
    PFN_vkEnumerateDeviceExtensionProperties edep =
        (PFN_vkEnumerateDeviceExtensionProperties)
            g_gipa(g_inst, "vkEnumerateDeviceExtensionProperties");
    if (edep != NULL) {
        uint32_t en = 0;
        edep(g_phys, NULL, &en, NULL);
        VkExtensionProperties ep[128];
        if (en > 128)
            en = 128;
        edep(g_phys, NULL, &en, ep);
        for (uint32_t i = 0; i < en; i++)
            if (strcmp(ep[i].extensionName, "VK_KHR_external_memory_fd") == 0)
                exts[next++] = "VK_KHR_external_memory_fd";
    }
    dci.enabledExtensionCount = next;
    dci.ppEnabledExtensionNames = exts;
    if (create_dev(g_phys, &dci, NULL, &g_dev) != VK_SUCCESS)
        return 0;
    PFN_vkGetDeviceQueue gq = (PFN_vkGetDeviceQueue)
        g_gipa(g_inst, "vkGetDeviceQueue");
    gq(g_dev, g_qf, 0, &g_queue);
    VkCommandPoolCreateInfo pci;
    memset(&pci, 0, sizeof(pci));
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.queueFamilyIndex = g_qf;
    PFN_vkCreateCommandPool ccp = (PFN_vkCreateCommandPool)
        g_gipa(g_inst, "vkCreateCommandPool");
    if (ccp == NULL || ccp(g_dev, &pci, NULL, &g_pool) != VK_SUCCESS)
        return 0;
    g_ok = 1;
    return 1;
}

/* Submits the recorded fill command, waits for the fence and reads the first
 * word back; the fence and the command buffer are released here. */
static int gpu_submit_fill(VkCommandBuffer cmd, VkDeviceMemory mem,
                          uint32_t *first)
{
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)
        g_gipa(g_inst, "vkGetDeviceProcAddr");
    if (gdpa == NULL)
        return -8;
    PFN_vkCreateFence cf = (PFN_vkCreateFence)gdpa(g_dev, "vkCreateFence");
    PFN_vkQueueSubmit qs = (PFN_vkQueueSubmit)gdpa(g_dev, "vkQueueSubmit");
    PFN_vkWaitForFences wff = (PFN_vkWaitForFences)gdpa(g_dev, "vkWaitForFences");
    PFN_vkMapMemory mm = (PFN_vkMapMemory)gdpa(g_dev, "vkMapMemory");
    PFN_vkUnmapMemory um = (PFN_vkUnmapMemory)gdpa(g_dev, "vkUnmapMemory");
    PFN_vkDestroyFence df = (PFN_vkDestroyFence)gdpa(g_dev, "vkDestroyFence");
    PFN_vkFreeCommandBuffers fcb = (PFN_vkFreeCommandBuffers)
        gdpa(g_dev, "vkFreeCommandBuffers");
    int rc = -8;
    if (cf && qs && wff && mm && um && df) {
        VkFenceCreateInfo fci;
        memset(&fci, 0, sizeof(fci));
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkFence fence = VK_NULL_HANDLE;
        cf(g_dev, &fci, NULL, &fence);
        VkSubmitInfo si;
        memset(&si, 0, sizeof(si));
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        rc = -7;
        if (qs(g_queue, 1, &si, fence) == VK_SUCCESS &&
            wff(g_dev, 1, &fence, VK_TRUE, 2000000000ull) == VK_SUCCESS) {
            void *map = NULL;
            if (mm(g_dev, mem, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS) {
                if (first)
                    *first = *(const uint32_t *)map;
                um(g_dev, mem);
                rc = 0;
            }
        }
        df(g_dev, fence, NULL);
    }
    if (fcb)
        fcb(g_dev, g_pool, 1, &cmd);
    return rc;
}

static int gpu_fill(uint32_t size, uint32_t pattern, uint32_t *first)
{
    if (!gpu_init())
        return -8;
    if (size > (1u << 20))
        return -4;
    if (size < 4)
        size = 4;
    size &= ~3u;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)
        g_gipa(g_inst, "vkGetDeviceProcAddr");
    PFN_vkGetPhysicalDeviceMemoryProperties gpmp =
        (PFN_vkGetPhysicalDeviceMemoryProperties)
            g_gipa(g_inst, "vkGetPhysicalDeviceMemoryProperties");
    if (gdpa == NULL || gpmp == NULL)
        return -8;
    PFN_vkCreateBuffer cb = (PFN_vkCreateBuffer)gdpa(g_dev, "vkCreateBuffer");
    PFN_vkGetBufferMemoryRequirements gbmr = (PFN_vkGetBufferMemoryRequirements)
        gdpa(g_dev, "vkGetBufferMemoryRequirements");
    PFN_vkAllocateMemory am = (PFN_vkAllocateMemory)gdpa(g_dev, "vkAllocateMemory");
    PFN_vkBindBufferMemory bbm = (PFN_vkBindBufferMemory)
        gdpa(g_dev, "vkBindBufferMemory");
    PFN_vkAllocateCommandBuffers acb = (PFN_vkAllocateCommandBuffers)
        gdpa(g_dev, "vkAllocateCommandBuffers");
    PFN_vkBeginCommandBuffer bcb = (PFN_vkBeginCommandBuffer)
        gdpa(g_dev, "vkBeginCommandBuffer");
    PFN_vkCmdFillBuffer cfb = (PFN_vkCmdFillBuffer)gdpa(g_dev, "vkCmdFillBuffer");
    PFN_vkEndCommandBuffer ecb = (PFN_vkEndCommandBuffer)
        gdpa(g_dev, "vkEndCommandBuffer");
    PFN_vkDestroyBuffer db = (PFN_vkDestroyBuffer)gdpa(g_dev, "vkDestroyBuffer");
    PFN_vkFreeMemory fm = (PFN_vkFreeMemory)gdpa(g_dev, "vkFreeMemory");
    if (!cb || !gbmr || !am || !bbm || !acb || !bcb || !cfb || !ecb || !db ||
        !fm)
        return -8;

    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buf = VK_NULL_HANDLE;
    if (cb(g_dev, &bci, NULL, &buf) != VK_SUCCESS)
        return -7;
    VkMemoryRequirements mr;
    gbmr(g_dev, buf, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    gpmp(g_phys, &mp);
    int mt = -1;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if (!(mr.memoryTypeBits & (1u << i)))
            continue;
        VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
        if ((f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            mt = (int)i;
            break;
        }
        if (mt < 0 && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            mt = (int)i;
    }
    if (mt < 0) {
        db(g_dev, buf, NULL);
        return -8;
    }
    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = (uint32_t)mt;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (am(g_dev, &mai, NULL, &mem) != VK_SUCCESS) {
        db(g_dev, buf, NULL);
        return -7;
    }
    bbm(g_dev, buf, mem, 0);
    VkCommandBufferAllocateInfo cbi;
    memset(&cbi, 0, sizeof(cbi));
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = g_pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    acb(g_dev, &cbi, &cmd);
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bcb(cmd, &bi);
    cfb(cmd, buf, 0, size, pattern);
    ecb(cmd);
    int rc = gpu_submit_fill(cmd, mem, first);
    db(g_dev, buf, NULL);
    fm(g_dev, mem, NULL);
    return rc;
}

/* Allocates a dma-buf backed GPU buffer and returns its fd (WSI W1b). */
static int gpu_buffer(uint32_t size)
{
    if (!gpu_init())
        return -8;
    if (g_export_mem != VK_NULL_HANDLE)
        return -5;
    if (size < 4096)
        size = 4096;
    if (size > (16u << 20))
        return -4;
    size = (size + 4095u) & ~4095u;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)
        g_gipa(g_inst, "vkGetDeviceProcAddr");
    PFN_vkGetPhysicalDeviceMemoryProperties gpmp =
        (PFN_vkGetPhysicalDeviceMemoryProperties)
            g_gipa(g_inst, "vkGetPhysicalDeviceMemoryProperties");
    PFN_vkCreateBuffer cb = (PFN_vkCreateBuffer)gdpa(g_dev, "vkCreateBuffer");
    PFN_vkGetBufferMemoryRequirements gbmr = (PFN_vkGetBufferMemoryRequirements)
        gdpa(g_dev, "vkGetBufferMemoryRequirements");
    PFN_vkAllocateMemory am = (PFN_vkAllocateMemory)gdpa(g_dev, "vkAllocateMemory");
    PFN_vkBindBufferMemory bbm = (PFN_vkBindBufferMemory)
        gdpa(g_dev, "vkBindBufferMemory");
    PFN_vkGetMemoryFdKHR getfd = (PFN_vkGetMemoryFdKHR)
        gdpa(g_dev, "vkGetMemoryFdKHR");
    PFN_vkDestroyBuffer db = (PFN_vkDestroyBuffer)gdpa(g_dev, "vkDestroyBuffer");
    PFN_vkFreeMemory fm = (PFN_vkFreeMemory)gdpa(g_dev, "vkFreeMemory");
    if (!cb || !gbmr || !am || !bbm || !getfd || !db || !fm)
        return -8;
    VkExternalMemoryBufferCreateInfo ext;
    memset(&ext, 0, sizeof(ext));
    ext.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.pNext = &ext;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buf = VK_NULL_HANDLE;
    if (cb(g_dev, &bci, NULL, &buf) != VK_SUCCESS)
        return -7;
    VkMemoryRequirements mr;
    gbmr(g_dev, buf, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    gpmp(g_phys, &mp);
    int mt = -1;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if (!(mr.memoryTypeBits & (1u << i)))
            continue;
        VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
        if ((f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            mt = (int)i;
            break;
        }
        if (mt < 0 && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            mt = (int)i;
    }
    if (mt < 0) {
        db(g_dev, buf, NULL);
        return -8;
    }
    VkExportMemoryAllocateInfo exp;
    memset(&exp, 0, sizeof(exp));
    exp.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &exp;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = (uint32_t)mt;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (am(g_dev, &mai, NULL, &mem) != VK_SUCCESS) {
        db(g_dev, buf, NULL);
        return -7;
    }
    bbm(g_dev, buf, mem, 0);
    VkMemoryGetFdInfoKHR gi;
    memset(&gi, 0, sizeof(gi));
    gi.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    gi.memory = mem;
    gi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    int fd = -1;
    if (getfd(g_dev, &gi, &fd) != VK_SUCCESS || fd < 0) {
        fm(g_dev, mem, NULL);
        db(g_dev, buf, NULL);
        return -7;
    }
    g_export_buf = buf;
    g_export_mem = mem;
    g_export_size = size;
    return fd;
}

/* Fills the exported dma-buf with a 32-bit pattern via a GPU compute/copy
 * job and waits for the fence so the display can flip it immediately (WSI W2).
 * Returns 0 on success, negative QEAF_GPU_ERR_* on failure. */
static int gpu_fill_export(uint32_t pattern)
{
    if (!gpu_init() || g_export_buf == VK_NULL_HANDLE ||
        g_export_mem == VK_NULL_HANDLE)
        return -8;
    if (g_export_size < 4)
        return -4;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)
        g_gipa(g_inst, "vkGetDeviceProcAddr");
    PFN_vkAllocateCommandBuffers acb = (PFN_vkAllocateCommandBuffers)
        gdpa(g_dev, "vkAllocateCommandBuffers");
    PFN_vkBeginCommandBuffer bcb = (PFN_vkBeginCommandBuffer)
        gdpa(g_dev, "vkBeginCommandBuffer");
    PFN_vkCmdFillBuffer cfb = (PFN_vkCmdFillBuffer)
        gdpa(g_dev, "vkCmdFillBuffer");
    PFN_vkEndCommandBuffer ecb = (PFN_vkEndCommandBuffer)
        gdpa(g_dev, "vkEndCommandBuffer");
    if (!acb || !bcb || !cfb || !ecb)
        return -8;
    VkCommandBufferAllocateInfo cbi;
    memset(&cbi, 0, sizeof(cbi));
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = g_pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (acb(g_dev, &cbi, &cmd) != VK_SUCCESS)
        return -7;
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bcb(cmd, &bi);
    cfb(cmd, g_export_buf, 0, g_export_size, pattern);
    ecb(cmd);
    /* gpu_submit_fill waits the fence, frees cmd; pass NULL (no readback). */
    return gpu_submit_fill(cmd, g_export_mem, NULL);
}

static void gpu_release_export(void)
{
    if (!gpu_init())
        return;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)
        g_gipa(g_inst, "vkGetDeviceProcAddr");
    PFN_vkDestroyBuffer db = (PFN_vkDestroyBuffer)gdpa(g_dev, "vkDestroyBuffer");
    PFN_vkFreeMemory fm = (PFN_vkFreeMemory)gdpa(g_dev, "vkFreeMemory");
    if (g_export_buf != VK_NULL_HANDLE && db)
        db(g_dev, g_export_buf, NULL);
    if (g_export_mem != VK_NULL_HANDLE && fm)
        fm(g_dev, g_export_mem, NULL);
    g_export_buf = VK_NULL_HANDLE;
    g_export_mem = VK_NULL_HANDLE;
    g_export_size = 0;
}

int main(void)
{
    char line[160];
    while (fgets(line, sizeof(line), stdin)) {
        if (strncmp(line, "INFO", 4) == 0) {
            if (!gpu_init())
                printf("ERR -8\n");
            else
                printf("OK %u %u %u %s\n", g_props.vendorID, g_props.apiVersion,
                       g_props.driverVersion, g_props.deviceName);
        } else if (strncmp(line, "FILL ", 5) == 0) {
            unsigned size = 0, pattern = 0;
            uint32_t first = 0;
            if (sscanf(line + 5, "%u %u", &size, &pattern) != 2) {
                printf("ERR -3\n");
            } else {
                int rc = gpu_fill(size, pattern, &first);
                if (rc == 0)
                    printf("OK 0x%x\n", first);
                else
                    printf("ERR %d\n", rc);
            }
        } else if (strncmp(line, "BUFFER ", 7) == 0) {
            unsigned size = 0;
            if (sscanf(line + 7, "%u", &size) != 1) {
                printf("ERR -3\n");
            } else {
                int fd = gpu_buffer(size);
                if (fd >= 0) {
                    char msg[64];
                    snprintf(msg, sizeof(msg), "OK %u\n", g_export_size);
                    send_fd(1, msg, fd);
                    fflush(stdout);
                    continue;
                }
                printf("ERR %d\n", fd);
            }
        } else if (strncmp(line, "FILL_EXPORT ", 12) == 0) {
            unsigned pattern = 0;
            if (sscanf(line + 12, "%u", &pattern) != 1) {
                printf("ERR -3\n");
            } else {
                int rc = gpu_fill_export(pattern);
                if (rc == 0)
                    printf("OK\n");
                else
                    printf("ERR %d\n", rc);
            }
        } else if (strncmp(line, "RELEASE", 7) == 0) {
            gpu_release_export();
            printf("OK\n");
        } else if (strncmp(line, "QUIT", 4) == 0) {
            return 0;
        } else {
            printf("ERR -3\n");
        }
        fflush(stdout);
    }
    return 0;
}
