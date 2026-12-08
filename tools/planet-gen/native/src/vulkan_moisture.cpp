/*
 * Vulkan compute scaffold for moisture step (D4, optional).
 *
 * This TU is intentionally isolated from the default build:
 * - build_native.cmd does NOT compile it
 * - CMake compiles it only when PLANETGEN_ENABLE_VULKAN=ON and Vulkan SDK is found
 *
 * When compiled with PLANETGEN_HAS_VULKAN and Vulkan headers available, it provides
 * host-side Vulkan dispatch scaffold (instance/device/buffer/pipeline/command).
 * Without Vulkan SDK it compiles as a stub returning PG_ERR_NOT_IMPLEMENTED.
 *
 * ABI integration (optional): pg_moisture_step_range_vulkan(...) same contract as
 * pg_moisture_step_range but dispatches compute shader. Not wired into default
 * auto backend; caller selects explicitly.
 */

#include "planetgen_kernels.h"

#include <cstdint>
#include <vector>

#if defined(PLANETGEN_HAS_VULKAN)
#  include <vulkan/vulkan.h>
#endif

namespace {

#if defined(PLANETGEN_HAS_VULKAN)

/* Minimal host-side scaffold: create instance/device, buffers, pipeline, dispatch. */
struct VkContext {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
};

static bool vk_init(VkContext& ctx) {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "planetgen_kernels";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (vkCreateInstance(&ici, nullptr, &ctx.instance) != VK_SUCCESS) return false;

    uint32_t nphys = 0;
    vkEnumeratePhysicalDevices(ctx.instance, &nphys, nullptr);
    if (nphys == 0) return false;
    std::vector<VkPhysicalDevice> phys(nphys);
    vkEnumeratePhysicalDevices(ctx.instance, &nphys, phys.data());
    ctx.phys = phys[0];

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.phys, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.phys, &nq, qprops.data());
    bool found = false;
    for (uint32_t i = 0; i < nq; ++i) {
        if (qprops[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { ctx.queue_family = i; found = true; break; }
    }
    if (!found) return false;

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = ctx.queue_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    if (vkCreateDevice(ctx.phys, &dci, nullptr, &ctx.device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(ctx.device, ctx.queue_family, 0, &ctx.queue);

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.queueFamilyIndex = ctx.queue_family;
    if (vkCreateCommandPool(ctx.device, &pci, nullptr, &ctx.cmd_pool) != VK_SUCCESS) return false;
    return true;
}

static void vk_destroy(VkContext& ctx) {
    if (ctx.cmd_pool) vkDestroyCommandPool(ctx.device, ctx.cmd_pool, nullptr);
    if (ctx.device) vkDestroyDevice(ctx.device, nullptr);
    if (ctx.instance) vkDestroyInstance(ctx.instance, nullptr);
    ctx = {};
}

#endif

} // namespace

extern "C" PG_API int32_t pg_moisture_step_range_vulkan(
        double* /*w*/,
        const double* /*u*/,
        const double* /*v*/,
        const double* /*t_sfc*/,
        const double* /*height_m*/,
        const uint8_t* /*is_water*/,
        const double* /*lat_deg*/,
        int32_t /*ny*/,
        int32_t /*nx*/,
        double /*dt_seconds*/,
        double /*pressure_pa*/,
        double /*gravity*/,
        double /*radius_m*/,
        double /*w_max_mm*/,
        double /*convergence_k*/,
        int32_t /*step_from*/,
        int32_t /*step_to*/,
        double* /*p_ls*/,
        double* /*p_conv*/,
        double* /*p_oro*/,
        double* /*evap*/) {
#if defined(PLANETGEN_HAS_VULKAN)
    /* Scaffold: initialize Vulkan context. Full buffer/pipeline/dispatch wiring
     * is intentionally minimal; the compute shader (moisture_step.comp.glsl)
     * implements the per-cell rate/update. A production path would:
     *  1) create storage buffers for w/w_sat/div/oro/is_water/accumulators
     *  2) upload inputs
     *  3) create descriptor set layout + pipeline (moisture_step.comp.spv)
     *  4) dispatch ceil(n/256) workgroups per step, with barriers between steps
     *  5) read back w and accumulators
     * For now we validate context init and report not-implemented for the full step. */
    VkContext ctx;
    if (!vk_init(ctx)) {
        vk_destroy(ctx);
        return PG_ERR_NOT_IMPLEMENTED;
    }
    vk_destroy(ctx);
    return PG_ERR_NOT_IMPLEMENTED; /* dispatch not wired; fallback to CPU */
#else
    return PG_ERR_NOT_IMPLEMENTED;
#endif
}
