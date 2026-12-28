// Private Android WSI capabilities. Guest extension enumeration stays filtered by guest_vk.c.
typedef struct maintenance_physical {
    VkPhysicalDevice handle;
    struct maintenance_physical *next;
} maintenance_physical;

typedef struct maintenance_instance {
    VkInstance handle;
    PFN_vkGetPhysicalDeviceFeatures2 features2;
    int needs_core11;
    maintenance_physical *physical;
    struct maintenance_instance *next;
} maintenance_instance;

typedef struct maintenance_device {
    VkDevice handle;
    struct maintenance_device *next;
} maintenance_device;

static pthread_mutex_t maintenance_lock = PTHREAD_MUTEX_INITIALIZER;
static maintenance_instance *maintenance_instances;
static maintenance_device *maintenance_devices;

static int maintenance_trace(void) {
    const char *value = getenv("DM_GUEST_VK_MAINTENANCE_TRACE");
    return value && atoi(value);
}
#define MAINT_TRACE(...) do { if (maintenance_trace()) LOG("[guest-wsi] maintenance: " __VA_ARGS__); } while (0)

static int maintenance_requested(const char *const *names, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; i++) if (!strcmp(names[i], name)) return 1;
    return 0;
}

static VkExtensionProperties *maintenance_extensions(VkPhysicalDevice physical, uint32_t *count) {
    *count = 0;
    VkResult result = physical ? host_vkEnumerateDeviceExtensionProperties(physical, NULL, count, NULL)
                               : host_vkEnumerateInstanceExtensionProperties(NULL, count, NULL);
    if (result != VK_SUCCESS || !*count) {
        MAINT_TRACE("%s extension count query result %d, count %u", physical ? "device" : "instance", result, *count);
        return NULL;
    }
    VkExtensionProperties *props = calloc(*count, sizeof(*props));
    if (!props) { MAINT_TRACE("cannot allocate %u extension records", *count); return NULL; }
    result = physical ? host_vkEnumerateDeviceExtensionProperties(physical, NULL, count, props)
                      : host_vkEnumerateInstanceExtensionProperties(NULL, count, props);
    if (result != VK_SUCCESS) {
        MAINT_TRACE("%s extension list result %d", physical ? "device" : "instance", result);
        free(props); return NULL;
    }
    return props;
}

static int maintenance_advertised(const VkExtensionProperties *props, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; i++) if (!strcmp(props[i].extensionName, name)) return 1;
    return 0;
}

static int maintenance_unavailable(VkResult result) {
    return result == VK_ERROR_EXTENSION_NOT_PRESENT || result == VK_ERROR_FEATURE_NOT_PRESENT || result == VK_ERROR_INITIALIZATION_FAILED;
}

static VkResult guest_wsi_create_instance(const VkInstanceCreateInfo *info, VkInstance *out) {
    // The bridge accepts at most VK_KHR_surface and the translated Android surface extension.
    const char *names[5];
    uint32_t n = info->enabledExtensionCount;
    MAINT_TRACE("instance request: %u extensions, %u layers", n, info->enabledLayerCount);
    for (uint32_t i = 0; i < n; i++) MAINT_TRACE("requested instance extension %s", info->ppEnabledExtensionNames[i]);
    if (n > 2 || !maintenance_requested(info->ppEnabledExtensionNames, n, VK_KHR_SURFACE_EXTENSION_NAME)) {
        MAINT_TRACE("instance skipped: no requested KHR_surface or unexpected extension count");
        return host_vkCreateInstance(info, NULL, out);
    }
    uint32_t count;
    VkExtensionProperties *props = maintenance_extensions(VK_NULL_HANDLE, &count);
    if (!props) return host_vkCreateInstance(info, NULL, out);
    int surface = maintenance_advertised(props, count, VK_KHR_SURFACE_EXTENSION_NAME);
    int surface_maintenance = maintenance_advertised(props, count, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
    int capabilities2 = maintenance_advertised(props, count, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
    int properties2 = maintenance_advertised(props, count, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    free(props);
    uint32_t api = info->pApplicationInfo ? info->pApplicationInfo->apiVersion : 0;
    MAINT_TRACE("instance loader reports %u extensions: KHR_surface=%d EXT_surface_maintenance1=%d KHR_get_surface_capabilities2=%d KHR_get_physical_device_properties2=%d requested API=%#x",
                count, surface, surface_maintenance, capabilities2, properties2, api);
    if (!surface || !surface_maintenance || !capabilities2 || (!properties2 && api < VK_API_VERSION_1_1)) return host_vkCreateInstance(info, NULL, out);
    maintenance_instance *entry = calloc(1, sizeof(*entry));
    if (!entry) { MAINT_TRACE("cannot allocate instance record"); return host_vkCreateInstance(info, NULL, out); }
    for (uint32_t i = 0; i < n; i++) names[i] = info->ppEnabledExtensionNames[i];
    names[n++] = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME;
    names[n++] = VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME;
    if (properties2) names[n++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    VkInstanceCreateInfo translated = *info;
    translated.enabledExtensionCount = n;
    translated.ppEnabledExtensionNames = names;
    VkResult result = host_vkCreateInstance(&translated, NULL, out);
    MAINT_TRACE("create instance with %u enabled extensions returned %d", n, result);
    if (result != VK_SUCCESS) {
        free(entry);
        return maintenance_unavailable(result) ? host_vkCreateInstance(info, NULL, out) : result;
    }
    entry->handle = *out;
    entry->needs_core11 = !properties2;
    entry->features2 = (PFN_vkGetPhysicalDeviceFeatures2)host_vkGetInstanceProcAddr(*out,
        properties2 ? "vkGetPhysicalDeviceFeatures2KHR" : "vkGetPhysicalDeviceFeatures2");
    MAINT_TRACE("instance %p feature query vkGetPhysicalDeviceFeatures2%s %s", (void *)*out, properties2 ? "KHR" : "", entry->features2 ? "available" : "absent");
    if (!entry->features2) { free(entry); return VK_SUCCESS; }
    pthread_mutex_lock(&maintenance_lock);
    entry->next = maintenance_instances;
    maintenance_instances = entry;
    pthread_mutex_unlock(&maintenance_lock);
    return VK_SUCCESS;
}

static VkResult guest_wsi_enumerate_physical(VkInstance instance, uint32_t *count, VkPhysicalDevice *out) {
    VkResult result = host_vkEnumeratePhysicalDevices(instance, count, out);
    MAINT_TRACE("enumerate physical devices of %p: result=%d list=%d count=%u", (void *)instance, result, out != NULL,
                result == VK_SUCCESS || result == VK_INCOMPLETE ? *count : 0);
    if (!out || (result != VK_SUCCESS && result != VK_INCOMPLETE)) return result;
    pthread_mutex_lock(&maintenance_lock);
    for (maintenance_instance *entry = maintenance_instances; entry; entry = entry->next) {
        if (entry->handle != instance) continue;
        for (uint32_t i = 0; i < *count; i++) {
            maintenance_physical *p = entry->physical;
            while (p && p->handle != out[i]) p = p->next;
            if (p) continue;
            p = malloc(sizeof(*p));
            if (p) {
                p->handle = out[i]; p->next = entry->physical; entry->physical = p;
                MAINT_TRACE("registered physical device %p under instance %p", (void *)out[i], (void *)instance);
            } else MAINT_TRACE("cannot allocate physical device record for %p", (void *)out[i]);
        }
        break;
    }
    pthread_mutex_unlock(&maintenance_lock);
    return result;
}

static PFN_vkGetPhysicalDeviceFeatures2 maintenance_feature_query(VkPhysicalDevice physical) {
    PFN_vkGetPhysicalDeviceFeatures2 fn = NULL;
    int needs_core11 = 0;
    pthread_mutex_lock(&maintenance_lock);
    for (maintenance_instance *entry = maintenance_instances; entry && !fn; entry = entry->next) {
        for (maintenance_physical *p = entry->physical; p; p = p->next) {
            if (p->handle == physical) { fn = entry->features2; needs_core11 = entry->needs_core11; break; }
        }
    }
    pthread_mutex_unlock(&maintenance_lock);
    if (fn && needs_core11) {
        VkPhysicalDeviceProperties props;
        host_vkGetPhysicalDeviceProperties(physical, &props);
        MAINT_TRACE("physical device %p core-1.1 feature query requires API 1.1, reported %#x", (void *)physical, props.apiVersion);
        if (props.apiVersion < VK_API_VERSION_1_1) return NULL;
    }
    return fn;
}

static VkResult guest_wsi_create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo *info, VkDevice *out) {
    // The guest bridge accepts only an optional VK_KHR_swapchain and no feature chain.
    MAINT_TRACE("physical device %p: create request has %u extensions", (void *)physical, info->enabledExtensionCount);
    if (info->pNext || info->enabledExtensionCount != 1 ||
        strcmp(info->ppEnabledExtensionNames[0], VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        MAINT_TRACE("device skipped: requires KHR_swapchain and a clean feature chain");
        return host_vkCreateDevice(physical, info, NULL, out);
    }
    PFN_vkGetPhysicalDeviceFeatures2 query = maintenance_feature_query(physical);
    if (!query) { MAINT_TRACE("no usable registered feature query for physical device %p", (void *)physical); return host_vkCreateDevice(physical, info, NULL, out); }
    uint32_t count;
    VkExtensionProperties *props = maintenance_extensions(physical, &count);
    if (!props) return host_vkCreateDevice(physical, info, NULL, out);
    int swapchain = maintenance_advertised(props, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    int maintenance = maintenance_advertised(props, count, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
    MAINT_TRACE("physical device %p reports %u extensions: KHR_swapchain=%d EXT_swapchain_maintenance1=%d", (void *)physical, count, swapchain, maintenance);
    free(props);
    if (!swapchain || !maintenance) return host_vkCreateDevice(physical, info, NULL, out);
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT feature = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT
    };
    VkPhysicalDeviceFeatures2 supported = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &feature};
    query(physical, &supported);
    MAINT_TRACE("physical device %p reports swapchainMaintenance1=%u", (void *)physical, feature.swapchainMaintenance1);
    if (!feature.swapchainMaintenance1) return host_vkCreateDevice(physical, info, NULL, out);
    maintenance_device *entry = malloc(sizeof(*entry));
    if (!entry) { MAINT_TRACE("cannot allocate device record"); return host_vkCreateDevice(physical, info, NULL, out); }
    const char *names[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME};
    VkDeviceCreateInfo translated = *info;  // keep the guest's queues and enabled core features
    translated.enabledExtensionCount = 2;
    translated.ppEnabledExtensionNames = names;
    translated.pNext = &feature;
    VkResult result = host_vkCreateDevice(physical, &translated, NULL, out);
    MAINT_TRACE("create device with EXT_swapchain_maintenance1 returned %d", result);
    if (result != VK_SUCCESS) {
        free(entry);
        return maintenance_unavailable(result) ? host_vkCreateDevice(physical, info, NULL, out) : result;
    }
    entry->handle = *out;
    pthread_mutex_lock(&maintenance_lock);
    entry->next = maintenance_devices;
    maintenance_devices = entry;
    pthread_mutex_unlock(&maintenance_lock);
    return VK_SUCCESS;
}

static int guest_wsi_has_present_fences(VkDevice device) {
    pthread_mutex_lock(&maintenance_lock);
    maintenance_device *entry = maintenance_devices;
    while (entry && entry->handle != device) entry = entry->next;
    int enabled = entry != NULL;
    pthread_mutex_unlock(&maintenance_lock);
    return enabled;
}

static void guest_wsi_forget_maintenance_device(VkDevice device) {
    pthread_mutex_lock(&maintenance_lock);
    maintenance_device **slot = &maintenance_devices;
    while (*slot && (*slot)->handle != device) slot = &(*slot)->next;
    if (*slot) { maintenance_device *entry = *slot; *slot = entry->next; free(entry); }
    pthread_mutex_unlock(&maintenance_lock);
}

static void guest_wsi_forget_instance(VkInstance instance) {
    pthread_mutex_lock(&maintenance_lock);
    maintenance_instance **slot = &maintenance_instances;
    while (*slot && (*slot)->handle != instance) slot = &(*slot)->next;
    if (*slot) {
        maintenance_instance *entry = *slot;
        *slot = entry->next;
        while (entry->physical) {
            maintenance_physical *p = entry->physical;
            entry->physical = p->next; free(p);
        }
        free(entry);
    }
    pthread_mutex_unlock(&maintenance_lock);
}
#undef MAINT_TRACE
