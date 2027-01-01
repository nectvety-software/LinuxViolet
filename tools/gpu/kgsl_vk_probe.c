/* kgsl_vk_probe.c - direct Turnip (Vulkan) KGSL probe for Adreno 612.
 *
 * Loads libvulkan_freedreno.so directly (no system Vulkan loader needed),
 * creates an instance/device on /dev/kgsl-3d0, runs a small clear+copy
 * command buffer and reports timing. Build dynamically for aarch64 musl:
 *   zig cc -target aarch64-linux-musl -dynamic -I mesa/include \
 *       -o kgsl_vk_probe kgsl_vk_probe.c -ldl
 */
#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

typedef PFN_vkVoidFunction (VKAPI_PTR *ICD_GIPA)(VkInstance, const char *);
typedef VkResult (VKAPI_PTR *PFN_icdNeg)(uint32_t *);

int main(int argc, char **argv)
{
    const char *libpath = argc > 1 ? argv[1] : "./libvulkan_freedreno.so";
    int iters = argc > 2 ? atoi(argv[2]) : 200;
    if(iters < 1) iters = 1;
    void *lib = dlopen(libpath, RTLD_NOW | RTLD_LOCAL);
    if(!lib) {
        fprintf(stderr, "dlopen %s: %s\n", libpath, dlerror());
        return 1;
    }
    ICD_GIPA gipa = (ICD_GIPA)dlsym(lib, "vk_icdGetInstanceProcAddr");
    PFN_icdNeg neg = (PFN_icdNeg)dlsym(lib, "vk_icdNegotiateLoaderICDInterfaceVersion");
    if(neg) {
        uint32_t ver = 7;
        VkResult r = neg(&ver);
        printf("icd_negotiate rc=%d version=%u\n", r, ver);
    }
    if(!gipa) {
        fprintf(stderr, "no vk_icdGetInstanceProcAddr: %s\n", dlerror());
        return 1;
    }
#define GET(name) ((PFN_##name)gipa(instance, #name))
#define GETI(name) ((PFN_##name)gipa(NULL, #name))
    PFN_vkEnumerateInstanceVersion enum_ver = (PFN_vkEnumerateInstanceVersion)gipa(NULL, "vkEnumerateInstanceVersion");
    uint32_t iver = VK_API_VERSION_1_0;
    if(enum_ver) {
        VkResult r = enum_ver(&iver);
        printf("instance_version rc=%d 0x%x (%u.%u.%u)\n", r, iver,
               VK_API_VERSION_MAJOR(iver), VK_API_VERSION_MINOR(iver),
               VK_API_VERSION_PATCH(iver));
    }
    PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    if(!create_instance) {
        fprintf(stderr, "no vkCreateInstance\n");
        return 1;
    }
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "kgsl_vk_probe",
        .applicationVersion = 1,
        .pEngineName = "none",
        .engineVersion = 1,
        .apiVersion = iver >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0,
    };
    const char *exts[] = { "VK_KHR_get_physical_device_properties2" };
    int use_ext = 0;
    PFN_vkEnumerateInstanceExtensionProperties eiep =
        (PFN_vkEnumerateInstanceExtensionProperties)gipa(NULL, "vkEnumerateInstanceExtensionProperties");
    if(eiep) {
        uint32_t count = 0;
        eiep(NULL, &count, NULL);
        VkExtensionProperties *props = calloc(count ? count : 1, sizeof(*props));
        if(props && count) {
            eiep(NULL, &count, props);
            for(uint32_t i = 0; i < count; i++) {
                if(!strcmp(props[i].extensionName, exts[0])) use_ext = 1;
                printf("  inst_ext %s\n", props[i].extensionName);
            }
        }
        free(props);
    }
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledExtensionCount = use_ext ? 1 : 0,
        .ppEnabledExtensionNames = use_ext ? exts : NULL,
    };
    VkInstance instance = VK_NULL_HANDLE;
    VkResult res = create_instance(&ici, NULL, &instance);
    printf("vkCreateInstance rc=%d instance=%p\n", res, (void *)instance);
    if(res != VK_SUCCESS) return 2;

    PFN_vkEnumeratePhysicalDevices enum_pd = GET(vkEnumeratePhysicalDevices);
    PFN_vkGetPhysicalDeviceProperties get_props = GET(vkGetPhysicalDeviceProperties);
    PFN_vkGetPhysicalDeviceMemoryProperties get_mem = GET(vkGetPhysicalDeviceMemoryProperties);
    PFN_vkGetPhysicalDeviceQueueFamilyProperties get_qf = GET(vkGetPhysicalDeviceQueueFamilyProperties);
    PFN_vkCreateDevice create_device = GET(vkCreateDevice);
    PFN_vkGetDeviceProcAddr gdpa = GET(vkGetDeviceProcAddr);
    PFN_vkDestroyInstance destroy_instance = GET(vkDestroyInstance);
    if(!enum_pd || !get_props || !create_device || !gdpa) {
        fprintf(stderr, "missing instance functions\n");
        return 3;
    }
    uint32_t npd = 0;
    res = enum_pd(instance, &npd, NULL);
    printf("vkEnumeratePhysicalDevices count rc=%d count=%u\n", res, npd);
    if(res != VK_SUCCESS || npd == 0) return 4;
    VkPhysicalDevice pds[8];
    if(npd > 8) npd = 8;
    res = enum_pd(instance, &npd, pds);
    if(res != VK_SUCCESS) return 4;
    for(uint32_t i = 0; i < npd; i++) {
        VkPhysicalDeviceProperties p;
        get_props(pds[i], &p);
        printf("pd[%u]: %s api=%u.%u.%u driver=%u vendor=0x%04x device=0x%04x type=%d\n",
               i, p.deviceName, VK_API_VERSION_MAJOR(p.apiVersion),
               VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion),
               p.driverVersion, p.vendorID, p.deviceID, p.deviceType);
    }
    VkPhysicalDevice pd = pds[0];
    VkPhysicalDeviceMemoryProperties mp;
    if(get_mem) {
        get_mem(pd, &mp);
        printf("memory: %u heaps, %u types\n", mp.memoryHeapCount, mp.memoryTypeCount);
        for(uint32_t i = 0; i < mp.memoryHeapCount; i++)
            printf("  heap[%u] size=%llu flags=0x%x\n", i,
                   (unsigned long long)mp.memoryHeaps[i].size,
                   mp.memoryHeaps[i].flags);
        for(uint32_t i = 0; i < mp.memoryTypeCount; i++)
            printf("  type[%u] heap=%u flags=0x%x\n", i,
                   mp.memoryTypes[i].heapIndex, mp.memoryTypes[i].propertyFlags);
    }
    uint32_t nqf = 0;
    if(get_qf) {
        get_qf(pd, &nqf, NULL);
        VkQueueFamilyProperties qf[8];
        if(nqf > 8) nqf = 8;
        get_qf(pd, &nqf, qf);
        for(uint32_t i = 0; i < nqf; i++)
            printf("queue[%u] flags=0x%x count=%u\n", i, qf[i].queueFlags, qf[i].queueCount);
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0,
        .queueCount = 1,
        .pQueuePriorities = &prio,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
    };
    VkDevice dev = VK_NULL_HANDLE;
    double t0 = now_ms();
    res = create_device(pd, &dci, NULL, &dev);
    printf("vkCreateDevice rc=%d dev=%p (%.1f ms)\n", res, (void *)dev, now_ms() - t0);
    if(res != VK_SUCCESS) return 5;
#define DGET(name) ((PFN_##name)gdpa(dev, #name))
    PFN_vkGetDeviceQueue get_queue = DGET(vkGetDeviceQueue);
    PFN_vkCreateCommandPool create_pool = DGET(vkCreateCommandPool);
    PFN_vkAllocateCommandBuffers alloc_cmd = DGET(vkAllocateCommandBuffers);
    PFN_vkBeginCommandBuffer begin_cmd = DGET(vkBeginCommandBuffer);
    PFN_vkEndCommandBuffer end_cmd = DGET(vkEndCommandBuffer);
    PFN_vkCreateImage create_image = DGET(vkCreateImage);
    PFN_vkGetImageMemoryRequirements img_req = DGET(vkGetImageMemoryRequirements);
    PFN_vkCreateBuffer create_buf = DGET(vkCreateBuffer);
    PFN_vkGetBufferMemoryRequirements buf_req = DGET(vkGetBufferMemoryRequirements);
    PFN_vkAllocateMemory alloc_mem = DGET(vkAllocateMemory);
    PFN_vkBindImageMemory bind_img = DGET(vkBindImageMemory);
    PFN_vkBindBufferMemory bind_buf = DGET(vkBindBufferMemory);
    PFN_vkMapMemory map_mem = DGET(vkMapMemory);
    PFN_vkUnmapMemory unmap_mem = DGET(vkUnmapMemory);
    PFN_vkFreeMemory free_mem = DGET(vkFreeMemory);
    PFN_vkDestroyImage destroy_img = DGET(vkDestroyImage);
    PFN_vkDestroyBuffer destroy_buf = DGET(vkDestroyBuffer);
    PFN_vkCmdPipelineBarrier cmd_barrier = DGET(vkCmdPipelineBarrier);
    PFN_vkCmdClearColorImage cmd_clear = DGET(vkCmdClearColorImage);
    PFN_vkCmdCopyImageToBuffer cmd_copy = DGET(vkCmdCopyImageToBuffer);
    PFN_vkQueueSubmit queue_submit = DGET(vkQueueSubmit);
    PFN_vkQueueWaitIdle queue_wait = DGET(vkQueueWaitIdle);
    PFN_vkCreateFence create_fence = DGET(vkCreateFence);
    PFN_vkWaitForFences wait_fences = DGET(vkWaitForFences);
    PFN_vkResetCommandBuffer reset_cmd = DGET(vkResetCommandBuffer);
    PFN_vkResetFences reset_fences = DGET(vkResetFences);
    PFN_vkDestroyFence destroy_fence = DGET(vkDestroyFence);
    PFN_vkDestroyCommandPool destroy_pool = DGET(vkDestroyCommandPool);
    PFN_vkDestroyDevice destroy_dev = DGET(vkDestroyDevice);
    if(!get_queue || !create_pool || !alloc_cmd || !begin_cmd || !end_cmd ||
       !create_image || !create_buf || !alloc_mem || !map_mem ||
       !cmd_barrier || !cmd_clear || !cmd_copy || !queue_submit) {
        fprintf(stderr, "missing device functions\n");
        return 6;
    }
    VkQueue queue = VK_NULL_HANDLE;
    get_queue(dev, 0, 0, &queue);
    VkCommandPoolCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = 0,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    };
    VkCommandPool pool = VK_NULL_HANDLE;
    res = create_pool(dev, &pci, NULL, &pool);
    printf("vkCreateCommandPool rc=%d\n", res);
    if(res != VK_SUCCESS) return 7;
    VkCommandBufferAllocateInfo cai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    res = alloc_cmd(dev, &cai, &cmd);
    printf("vkAllocateCommandBuffers rc=%d\n", res);
    if(res != VK_SUCCESS) return 7;

    const uint32_t W = 64, H = 64;
    const VkDeviceSize img_size = (VkDeviceSize)W * H * 4;
    VkImageCreateInfo imci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { W, H, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage image = VK_NULL_HANDLE;
    res = create_image(dev, &imci, NULL, &image);
    printf("vkCreateImage rc=%d\n", res);
    if(res != VK_SUCCESS) return 8;
    VkMemoryRequirements imr;
    img_req(dev, image, &imr);
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = img_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buffer = VK_NULL_HANDLE;
    res = create_buf(dev, &bci, NULL, &buffer);
    printf("vkCreateBuffer rc=%d\n", res);
    if(res != VK_SUCCESS) return 8;
    VkMemoryRequirements bmr;
    buf_req(dev, buffer, &bmr);
    uint32_t mt_idx = 0;
    int found = 0;
    for(uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if((bmr.memoryTypeBits & (1u << i)) &&
           (mp.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
               (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            mt_idx = i; found = 1; break;
        }
    }
    if(!found) {
        for(uint32_t i = 0; i < mp.memoryTypeCount; i++)
            if(bmr.memoryTypeBits & (1u << i)) { mt_idx = i; break; }
    }
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = imr.size,
        .memoryTypeIndex = mt_idx,
    };
    VkDeviceMemory img_mem = VK_NULL_HANDLE, buf_mem = VK_NULL_HANDLE;
    res = alloc_mem(dev, &mai, NULL, &img_mem);
    printf("alloc image mem rc=%d size=%llu type=%u\n", res,
           (unsigned long long)imr.size, mt_idx);
    if(res != VK_SUCCESS) return 9;
    res = bind_img(dev, image, img_mem, 0);
    if(res != VK_SUCCESS) { printf("bind image rc=%d\n", res); return 9; }
    mai.allocationSize = bmr.size;
    res = alloc_mem(dev, &mai, NULL, &buf_mem);
    printf("alloc buf mem rc=%d size=%llu type=%u\n", res,
           (unsigned long long)bmr.size, mt_idx);
    if(res != VK_SUCCESS) return 9;
    res = bind_buf(dev, buffer, buf_mem, 0);
    if(res != VK_SUCCESS) { printf("bind buffer rc=%d\n", res); return 9; }
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence = VK_NULL_HANDLE;
    res = create_fence ? create_fence(dev, &fci, NULL, &fence) : VK_ERROR_UNKNOWN;
    printf("vkCreateFence rc=%d\n", res);
    if(res != VK_SUCCESS) return 10;

    VkImageSubresourceRange range = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel = 0, .levelCount = 1,
        .baseArrayLayer = 0, .layerCount = 1,
    };
    VkClearColorValue clear = { .float32 = { 1.0f, 0.25f, 0.5f, 1.0f } };
    VkBufferImageCopy bic = {
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1,
        },
        .imageOffset = { 0, 0, 0 },
        .imageExtent = { W, H, 1 },
    };
    VkCommandBufferBeginInfo cbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    double t_submit = 0.0;
    double t_first = 0.0;
    VkResult last = VK_SUCCESS;
    for(int it = 0; it < iters; it++) {
        if(it > 0 && reset_cmd) {
            VkResult rr = reset_cmd(cmd, 0);
            if(rr != VK_SUCCESS) { last = rr; break; }
        }
        res = begin_cmd(cmd, &cbi);
        if(res != VK_SUCCESS) { last = res; break; }
        VkImageMemoryBarrier b1 = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = range,
        };
        cmd_barrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        cmd_clear(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  &clear, 1, &range);
        VkImageMemoryBarrier b2 = b1;
        b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b2.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b2.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        cmd_barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
        cmd_copy(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &bic);
        res = end_cmd(cmd);
        if(res != VK_SUCCESS) { last = res; break; }
        if(reset_fences && fence) reset_fences(dev, 1, &fence);
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1,
            .pCommandBuffers = &cmd,
        };
        double ts = now_ms();
        res = queue_submit(queue, 1, &si, fence);
        if(res != VK_SUCCESS) { last = res; printf("submit it=%d rc=%d\n", it, res); break; }
        if(fence && wait_fences) {
            res = wait_fences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
            if(res != VK_SUCCESS) { last = res; printf("wait it=%d rc=%d\n", it, res); break; }
        } else if(queue_wait) {
            res = queue_wait(queue);
            if(res != VK_SUCCESS) { last = res; break; }
        }
        double te = now_ms();
        if(it == 0) t_first = te - ts;
        t_submit += te - ts;
        if(it == 0) {
            t0 = now_ms();
            void *ptr = NULL;
            res = map_mem(dev, buf_mem, 0, VK_WHOLE_SIZE, 0, &ptr);
            printf("vkMapMemory rc=%d ptr=%p\n", res, ptr);
            if(res == VK_SUCCESS && ptr) {
                const uint8_t *p = (const uint8_t *)ptr;
                printf("first pixels: %02x %02x %02x %02x | %02x %02x %02x %02x | mid %02x %02x %02x %02x\n",
                       p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
                       p[(H / 2 * W + W / 2) * 4 + 0],
                       p[(H / 2 * W + W / 2) * 4 + 1],
                       p[(H / 2 * W + W / 2) * 4 + 2],
                       p[(H / 2 * W + W / 2) * 4 + 3]);
                /* Expected clear (1.0, 0.25, 0.5, 1.0) in RGBA8 -> ff 40 80 ff. */
                int ok = 1;
                for(uint32_t k = 0; k < W * H; k++) {
                    if(p[k * 4 + 0] != 0xff || p[k * 4 + 1] != 0x40 ||
                       p[k * 4 + 2] != 0x80 || p[k * 4 + 3] != 0xff) {
                        ok = 0; break;
                    }
                }
                printf("pixel_check=%s\n", ok ? "PASS" : "FAIL");
                if(unmap_mem) unmap_mem(dev, buf_mem);
            }
            printf("first_submit_wait_ms=%.3f\n", t_first);
        }
    }
    printf("iterations=%d total_wait_ms=%.3f avg_wait_ms=%.3f fps=%.1f last_rc=%d\n",
           iters, t_submit, t_submit / iters, iters * 1000.0 / (t_submit > 0 ? t_submit : 1), last);
    if(reset_cmd) reset_cmd(cmd, 0);
    if(destroy_fence && fence) destroy_fence(dev, fence, NULL);
    if(destroy_pool) destroy_pool(dev, pool, NULL);
    if(destroy_buf) destroy_buf(dev, buffer, NULL);
    if(destroy_img) destroy_img(dev, image, NULL);
    if(free_mem) { free_mem(dev, buf_mem, NULL); free_mem(dev, img_mem, NULL); }
    if(destroy_dev) destroy_dev(dev, NULL);
    destroy_instance(instance, NULL);
    dlclose(lib);
    return last == VK_SUCCESS ? 0 : 11;
}
