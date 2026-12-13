// NovaOS Vulkan subset — a software implementation of the Vulkan 1.0 object
// model, rendering through the same rasterizer as kernel/gl.cpp.
//
// Scope: enough of the API for a real 3D program to create an instance, pick a
// physical device, create buffers and memory, record a command buffer with
// vkCmdDraw and submit it.  Shader modules are accepted but not executed: the
// pipeline is fixed-function vertex-colour (position + normal + colour), and the
// model-view-projection matrix arrives as a push constant, which is what a
// hand-written Vulkan demo passes anyway.
//
// Every entry point keeps the exact C signature from vulkan_core.h so programs
// built against the real headers link and call correctly.

#define NOVA_VK_IMPL 1
#include "vulkan_nova.h"
#include "gl.h"
#include "gpu.h"
#include "heap.h"
#include "wm.h"
#include "serial.h"

static void zero_bytes(void* p, int value, usize n)
{
    (void)value;
    u8* b = (u8*)p;
    for (usize i = 0; i < n; ++i) b[i] = 0;
}

static void release(void* p) { (void)p; }

// ---------------------------------------------------------------------------
// Object model.  Handles are pointers to these; destruction only zeroes a slot.
// ---------------------------------------------------------------------------
struct NovaVkInstance { u32 magic; };
struct NovaVkPhysicalDevice { u32 index; };
struct NovaVkDevice { u32 magic; };
struct NovaVkQueue { u32 family; };
struct NovaVkBuffer { void* mem; u64 size; };
struct NovaVkMemory { void* ptr; u64 size; bool mapped; };
// An image owns both its CPU pixels and the texture slot the rasterizer samples.
struct NovaVkImage { u32 width; u32 height; u32 gl_tex; bool ready; };
struct NovaVkImageView { VkImage image; };
struct NovaVkRenderPass { u32 color_format; };
struct NovaVkFramebuffer { u32 width; u32 height; };
struct NovaVkShaderModule { u32 unused; };
struct NovaVkPipelineLayout { u32 unused; };
// `ui_mode` selects the 2D textured path used by egui: the vertex stream is
// (pos.xy, uv.xy, colour RGBA8) and the push constant is a finished MVP.
struct NovaVkPipeline { u32 vertex_stride; u32 flags; bool ui_mode; };
struct NovaVkCommandPool { u32 unused; };

// A command buffer records the draw calls made between Begin and End; Submit
// replays them into the GL pipeline.
struct NovaVkCommandBuffer {
    bool recording;
    bool in_pass;
    VkPipeline pipeline;
    VkBuffer vertex_buffer;
    VkDeviceSize vertex_offset;
    VkImage texture;          // current sampler binding (2D path)
    float mvp[16];
    bool has_mvp;
    int clear_w;
    int clear_h;
    float clear_color[4];
    struct DrawCmd { u32 first; u32 count; VkImage tex; } draws[512];
    u32 draw_count;
};

static NovaVkInstance g_instance = { 0x4E564B49u };
static NovaVkPhysicalDevice g_phys = { 0 };
static NovaVkDevice g_device = { 0x4E564B44u };
static NovaVkQueue g_queue = { 0 };

static NovaVkCommandBuffer g_cmd;

// The window the Vulkan swapchain would target; bound by the app before drawing.
static int g_vk_win = -1;
static u32 g_vk_w = 0, g_vk_h = 0;

void VkBindWindow(int winId)
{
    // Record the window unconditionally: at creation time its client area may
    // not exist yet, and the surface is re-read on every submit anyway.
    g_vk_win = winId;
}

// ---------------------------------------------------------------------------
// Instance and device.
// ---------------------------------------------------------------------------
extern "C" {

VkResult vkCreateInstance(const VkInstanceCreateInfo* info, const void* alloc, VkInstance* out)
{
    (void)info; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    *out = &g_instance;
    return VK_SUCCESS;
}

void vkDestroyInstance(VkInstance instance, const void* alloc)
{
    (void)instance; (void)alloc;
}

VkResult vkEnumeratePhysicalDevices(VkInstance instance, u32* count, VkPhysicalDevice* devices)
{
    (void)instance;
    if (!count) return VK_ERROR_INITIALIZATION_FAILED;
    if (!devices) { *count = 1; return VK_SUCCESS; }
    if (*count < 1) { *count = 1; return VK_INCOMPLETE; }
    devices[0] = &g_phys;
    *count = 1;
    return VK_SUCCESS;
}

void vkGetPhysicalDeviceProperties(VkPhysicalDevice phys, VkPhysicalDeviceProperties* props)
{
    (void)phys;
    if (!props) return;
    zero_bytes(props, 0, sizeof(*props));
    props->apiVersion = 0x00400000u;   // 1.0.0
    props->driverVersion = 1;
    props->vendorID = 0x4E4F5641u;     // "NOVA"
    props->deviceID = 0x0001;
    props->deviceType = 4;             // VK_PHYSICAL_DEVICE_TYPE_CPU
    const char* name = "NovaOS Software GPU";
    unsigned i = 0;
    for (; name[i] && i + 1 < sizeof(props->deviceName); ++i) props->deviceName[i] = name[i];
    props->deviceName[i] = 0;
    props->limits.maxImageDimension2D = 4096;
    props->limits.maxVertexInputAttributes = 16;
    props->limits.maxVertexInputBindings = 4;
}

void vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice phys, VkPhysicalDeviceMemoryProperties* mp)
{
    (void)phys;
    if (!mp) return;
    zero_bytes(mp, 0, sizeof(*mp));
    mp->memoryTypeCount = 1;
    mp->memoryTypes[0].heapIndex = 0;
    mp->memoryTypes[0].propertyFlags = 0x00000003u;  // DEVICE_LOCAL | HOST_VISIBLE
    mp->memoryHeapCount = 1;
    mp->memoryHeaps[0].size = 256ull * 1024 * 1024;
}

void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice phys, u32* count, VkQueueFamilyProperties* props)
{
    (void)phys;
    if (!count) return;
    if (!props) { *count = 1; return; }
    if (*count < 1) { *count = 1; return; }
    zero_bytes(&props[0], 0, sizeof(props[0]));
    props[0].queueFlags = 0x00000001u;   // VK_QUEUE_GRAPHICS_BIT
    props[0].queueCount = 1;
    *count = 1;
}

VkResult vkCreateDevice(VkPhysicalDevice phys, const VkDeviceCreateInfo* info, const void* alloc, VkDevice* out)
{
    (void)phys; (void)info; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    *out = &g_device;
    return VK_SUCCESS;
}

void vkDestroyDevice(VkDevice device, const void* alloc) { (void)device; (void)alloc; }

void vkGetDeviceQueue(VkDevice device, u32 family, u32 index, VkQueue* out)
{
    (void)device; (void)family; (void)index;
    if (out) *out = &g_queue;
}

VkResult vkDeviceWaitIdle(VkDevice device) { (void)device; return VK_SUCCESS; }
VkResult vkQueueWaitIdle(VkQueue queue) { (void)queue; return VK_SUCCESS; }

// ---------------------------------------------------------------------------
extern "C" void* NovaGpuAlloc(u64 size);

// Buffers and memory.  Everything is host memory: this is a CPU device.
// ---------------------------------------------------------------------------
VkResult vkCreateBuffer(VkDevice device, const VkBufferCreateInfo* info, const void* alloc, VkBuffer* out)
{
    (void)device; (void)alloc;
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkBuffer* b = (NovaVkBuffer*)kmalloc(sizeof(NovaVkBuffer));
    if (!b) return VK_ERROR_OUT_OF_HOST_MEMORY;
    b->mem = nullptr;
    b->size = info->size;
    *out = b;
    return VK_SUCCESS;
}

void vkDestroyBuffer(VkDevice device, VkBuffer buffer, const void* alloc)
{
    (void)device; (void)alloc;
    if (buffer) release(buffer);
}

void vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer, VkMemoryRequirements* req)
{
    (void)device;
    if (!req) return;
    req->size = buffer ? buffer->size : 0;
    req->alignment = 16;
    req->memoryTypeBits = 1;
}

VkResult vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const void* alloc, VkDeviceMemory* out)
{
    (void)device; (void)alloc;
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkMemory* m = (NovaVkMemory*)kmalloc(sizeof(NovaVkMemory));
    if (!m) return VK_ERROR_OUT_OF_HOST_MEMORY;
    m->size = info->allocationSize;
    m->ptr = NovaGpuAlloc((u64)m->size);
    m->mapped = false;
    if (!m->ptr) {
        release(m);
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    *out = m;
    return VK_SUCCESS;
}

void vkFreeMemory(VkDevice device, VkDeviceMemory memory, const void* alloc)
{
    (void)device; (void)alloc;
    if (memory) release(memory);
}

VkResult vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset)
{
    (void)device;
    if (!buffer || !memory) return VK_ERROR_INITIALIZATION_FAILED;
    buffer->mem = (u8*)memory->ptr + offset;
    return VK_SUCCESS;
}

VkResult vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
                     VkDeviceSize size, u32 flags, void** data)
{
    (void)device; (void)flags;
    if (!memory || !data) return VK_ERROR_MEMORY_MAP_FAILED;
    memory->mapped = true;
    *data = (u8*)memory->ptr + offset;
    (void)size;
    return VK_SUCCESS;
}

void vkUnmapMemory(VkDevice device, VkDeviceMemory memory)
{
    (void)device;
    if (memory) memory->mapped = false;
}

// ---------------------------------------------------------------------------
// Images, render passes, framebuffers.  The render target is the bound window.
// ---------------------------------------------------------------------------
VkResult vkCreateImage(VkDevice device, const VkImageCreateInfo* info, const void* alloc, VkImage* out)
{
    (void)device; (void)alloc;
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkImage* img = (NovaVkImage*)kmalloc(sizeof(NovaVkImage));
    if (!img) return VK_ERROR_OUT_OF_HOST_MEMORY;
    img->width = info->extent.width;
    img->height = info->extent.height;
    img->gl_tex = 0;
    img->ready = false;
    *out = img;
    return VK_SUCCESS;
}

// --- NovaOS extension: image upload + texture binding ----------------------
// Vulkan proper would stage pixels through a buffer and copy into the image;
// here the device is the CPU, so the pixels are handed over directly and the
// image is registered as a texture in the shared 2D sampler table.
VkResult vkUploadImageNova(VkImage image, const void* rgba, u32 width, u32 height)
{
    if (!image || !rgba || !width || !height) return VK_ERROR_INITIALIZATION_FAILED;
    if (image->gl_tex == 0) {
        u32 id = 0;
        glGenTextures(1, &id);
        if (id == 0) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        image->gl_tex = id;
    }
    image->width = width;
    image->height = height;
    glBindTexture(0x0DE1, image->gl_tex);
    glTexImage2D(0x0DE1, 0, 0x1908, (int)width, (int)height, 0, 0x1908, 0x1401, rgba);
    image->ready = true;
    return VK_SUCCESS;
}

void vkCmdBindTextureNova(VkCommandBuffer cmd, VkImage image)
{
    if (cmd) cmd->texture = image;
}

void vkDestroyImage(VkDevice device, VkImage image, const void* alloc) { (void)device; (void)alloc; (void)image; }

VkResult vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* info, const void* alloc, VkImageView* out)
{
    (void)device; (void)alloc;
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkImageView* v = (NovaVkImageView*)kmalloc(sizeof(NovaVkImageView));
    if (!v) return VK_ERROR_OUT_OF_HOST_MEMORY;
    v->image = info->image;
    *out = v;
    return VK_SUCCESS;
}

void vkDestroyImageView(VkDevice device, VkImageView view, const void* alloc) { (void)device; (void)alloc; (void)view; }

VkResult vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* info, const void* alloc, VkRenderPass* out)
{
    (void)device; (void)info; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkRenderPass* rp = (NovaVkRenderPass*)kmalloc(sizeof(NovaVkRenderPass));
    if (!rp) return VK_ERROR_OUT_OF_HOST_MEMORY;
    rp->color_format = 0;
    *out = rp;
    return VK_SUCCESS;
}

void vkDestroyRenderPass(VkDevice device, VkRenderPass rp, const void* alloc) { (void)device; (void)alloc; (void)rp; }

VkResult vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info, const void* alloc, VkFramebuffer* out)
{
    (void)device; (void)alloc;
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkFramebuffer* fb = (NovaVkFramebuffer*)kmalloc(sizeof(NovaVkFramebuffer));
    if (!fb) return VK_ERROR_OUT_OF_HOST_MEMORY;
    fb->width = info->width;
    fb->height = info->height;
    *out = fb;
    return VK_SUCCESS;
}

void vkDestroyFramebuffer(VkDevice device, VkFramebuffer fb, const void* alloc) { (void)device; (void)alloc; (void)fb; }

// ---------------------------------------------------------------------------
// Shader modules, pipelines.  Shaders are not executed (no SPIR-V interpreter);
// the pipeline stores the vertex stride so vkCmdDraw can walk the buffer.
// ---------------------------------------------------------------------------
VkResult vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* info, const void* alloc, VkShaderModule* out)
{
    (void)device; (void)info; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkShaderModule* m = (NovaVkShaderModule*)kmalloc(sizeof(NovaVkShaderModule));
    if (!m) return VK_ERROR_OUT_OF_HOST_MEMORY;
    m->unused = 0;
    *out = m;
    return VK_SUCCESS;
}

void vkDestroyShaderModule(VkDevice device, VkShaderModule m, const void* alloc) { (void)device; (void)alloc; (void)m; }

VkResult vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* info, const void* alloc, VkPipelineLayout* out)
{
    (void)device; (void)info; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkPipelineLayout* l = (NovaVkPipelineLayout*)kmalloc(sizeof(NovaVkPipelineLayout));
    if (!l) return VK_ERROR_OUT_OF_HOST_MEMORY;
    l->unused = 0;
    *out = l;
    return VK_SUCCESS;
}

void vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout l, const void* alloc) { (void)device; (void)alloc; (void)l; }

VkResult vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, u32 count,
                                   const VkGraphicsPipelineCreateInfo* infos,
                                   const void* alloc, VkPipeline* out)
{
    (void)device; (void)cache; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    for (u32 i = 0; i < count; ++i) {
        NovaVkPipeline* p = (NovaVkPipeline*)kmalloc(sizeof(NovaVkPipeline));
        if (!p) return VK_ERROR_OUT_OF_HOST_MEMORY;
        p->vertex_stride = 36;  // pos(3f) + normal(3f) + colour(3f)
        p->flags = 0;
        p->ui_mode = false;
        const VkGraphicsPipelineCreateInfo* ci = &infos[i];
        const VkPipelineVertexInputStateCreateInfo* vi = (const VkPipelineVertexInputStateCreateInfo*)ci->pVertexInputState;
        if (vi && vi->vertexBindingDescriptionCount > 0 && vi->pVertexBindingDescriptions) {
            u32 stride = vi->pVertexBindingDescriptions[0].stride;
            if (stride) p->vertex_stride = stride;
        }
        // egui's UI pipeline uses pos.xy + uv.xy + RGBA8: 20 bytes, textured,
        // blended, no depth.  Same stride can't be anything else.
        if (p->vertex_stride == 20) p->ui_mode = true;
        out[i] = p;
    }
    return VK_SUCCESS;
}

void vkDestroyPipeline(VkDevice device, VkPipeline p, const void* alloc) { (void)device; (void)alloc; (void)p; }

// ---------------------------------------------------------------------------
// Command buffers.
// ---------------------------------------------------------------------------
VkResult vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo* info, const void* alloc, VkCommandPool* out)
{
    (void)device; (void)info; (void)alloc;
    if (!out) return VK_ERROR_INITIALIZATION_FAILED;
    NovaVkCommandPool* p = (NovaVkCommandPool*)kmalloc(sizeof(NovaVkCommandPool));
    if (!p) return VK_ERROR_OUT_OF_HOST_MEMORY;
    p->unused = 0;
    *out = p;
    return VK_SUCCESS;
}

void vkDestroyCommandPool(VkDevice device, VkCommandPool pool, const void* alloc) { (void)device; (void)alloc; (void)pool; }

VkResult vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out)
{
    (void)device;
    if (!info || !out) return VK_ERROR_INITIALIZATION_FAILED;
    for (u32 i = 0; i < info->commandBufferCount; ++i) out[i] = &g_cmd;
    return VK_SUCCESS;
}

VkResult vkBeginCommandBuffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info)
{
    (void)info;
    if (!cmd) return VK_ERROR_INITIALIZATION_FAILED;
    cmd->recording = true;
    cmd->in_pass = false;
    cmd->pipeline = nullptr;
    cmd->vertex_buffer = nullptr;
    cmd->vertex_offset = 0;
    cmd->texture = nullptr;
    cmd->has_mvp = false;
    cmd->draw_count = 0;
    cmd->clear_w = 0;
    cmd->clear_h = 0;
    return VK_SUCCESS;
}

VkResult vkEndCommandBuffer(VkCommandBuffer cmd)
{
    if (!cmd) return VK_ERROR_INITIALIZATION_FAILED;
    cmd->recording = false;
    return VK_SUCCESS;
}

VkResult vkResetCommandBuffer(VkCommandBuffer cmd, u32 flags)
{
    (void)flags;
    if (cmd) { cmd->draw_count = 0; cmd->recording = false; cmd->in_pass = false; }
    return VK_SUCCESS;
}

void vkCmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, u32 contents)
{
    (void)contents;
    if (!cmd) return;
    cmd->in_pass = true;
    if (info && info->pClearValues) {
        cmd->clear_color[0] = info->pClearValues[0].color.float32[0];
        cmd->clear_color[1] = info->pClearValues[0].color.float32[1];
        cmd->clear_color[2] = info->pClearValues[0].color.float32[2];
        cmd->clear_color[3] = info->pClearValues[0].color.float32[3];
    } else {
        cmd->clear_color[0] = 0.02f;
        cmd->clear_color[1] = 0.03f;
        cmd->clear_color[2] = 0.05f;
        cmd->clear_color[3] = 1.0f;
    }
    if (info && info->framebuffer) {
        cmd->clear_w = (int)info->framebuffer->width;
        cmd->clear_h = (int)info->framebuffer->height;
    }
}

void vkCmdEndRenderPass(VkCommandBuffer cmd)
{
    if (cmd) cmd->in_pass = false;
}

void vkCmdBindPipeline(VkCommandBuffer cmd, u32 bind_point, VkPipeline pipeline)
{
    (void)bind_point;
    if (cmd) cmd->pipeline = pipeline;
}

void vkCmdBindVertexBuffers(VkCommandBuffer cmd, u32 first, u32 count,
                            const VkBuffer* buffers, const VkDeviceSize* offsets)
{
    if (!cmd || !buffers || count == 0) return;
    if (first != 0) return;
    cmd->vertex_buffer = buffers[0];
    cmd->vertex_offset = offsets ? offsets[0] : 0;
}

void vkCmdPushConstants(VkCommandBuffer cmd, VkPipelineLayout layout, u32 stages,
                        u32 offset, u32 size, const void* values)
{
    (void)layout; (void)stages;
    if (!cmd || !values) return;
    if (offset == 0 && size >= 64) {
        const float* m = (const float*)values;
        for (int i = 0; i < 16; ++i) cmd->mvp[i] = m[i];
        cmd->has_mvp = true;
    }
}

void vkCmdSetViewport(VkCommandBuffer cmd, u32 first, u32 count, const VkViewport* vp)
{
    (void)cmd; (void)first; (void)count; (void)vp;
}

void vkCmdSetScissor(VkCommandBuffer cmd, u32 first, u32 count, const VkRect2D* sc)
{
    (void)cmd; (void)first; (void)count; (void)sc;
}

void vkCmdPipelineBarrier(VkCommandBuffer cmd, u32 a, u32 b, u32 c,
                          u32 d, const void* e, u32 f, const void* g, u32 h, const void* i)
{
    (void)cmd; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i;
}

void vkCmdDraw(VkCommandBuffer cmd, u32 vertex_count, u32 instance_count,
               u32 first_vertex, u32 first_instance)
{
    (void)instance_count; (void)first_instance;
    if (!cmd || !cmd->vertex_buffer || cmd->draw_count >= 512) return;
    cmd->draws[cmd->draw_count].first = first_vertex;
    cmd->draws[cmd->draw_count].count = vertex_count;
    cmd->draws[cmd->draw_count].tex = cmd->texture;
    cmd->draw_count++;
}

// ---------------------------------------------------------------------------
// Submission: replay the recorded draws through the GL rasterizer.
// ---------------------------------------------------------------------------
VkResult vkQueueSubmit(VkQueue queue, u32 count, const VkSubmitInfo* submits, VkFence fence)
{
    (void)queue; (void)fence;
    NovaVkCommandBuffer& cmd = g_cmd;
    if (g_vk_win < 0) return VK_SUCCESS;

    GlBindWindow(g_vk_win);
    // The viewport must match the framebuffer/render-area size the app used
    // for its vertex coordinates and MVP, NOT the WM surface size (which
    // includes the title bar and border).  A mismatch rescales the whole
    // image by a fraction of a pixel, so glyph edges sample neighbouring
    // atlas texels and grow stray lines.  clear_w/clear_h come from the
    // render pass begin info (the framebuffer's real client size).
    {
        int sw = 0, sh = 0;
        if (WmAppSurface(g_vk_win, &sw, &sh) && sw > 0 && sh > 0) {
            g_vk_w = (u32)sw;
            g_vk_h = (u32)sh;
        }
    }
    int vp_w = cmd.clear_w > 0 ? cmd.clear_w : (int)g_vk_w;
    int vp_h = cmd.clear_h > 0 ? cmd.clear_h : (int)g_vk_h;
    glViewport(0, 0, vp_w, vp_h);
    glClearColor(cmd.clear_color[0], cmd.clear_color[1], cmd.clear_color[2], cmd.clear_color[3]);
    glClear(0x4000 | 0x0100);

    // Two pipelines share this submit path: the 3D one (depth-tested, lit,
    // winding-dependent) and the 2D UI one egui uses (painter's order, alpha
    // blended, textured).
    bool ui = cmd.pipeline && cmd.pipeline->ui_mode;
    if (ui) {
        glDisable(0x0B71);     // GL_DEPTH_TEST: egui issues back-to-front
        glDisable(0x0B44);     // GL_CULL_FACE
        glDisable(0x0B50);     // GL_LIGHTING
        glEnable(0x0DE1);      // GL_TEXTURE_2D
    } else {
        glEnable(0x0B71);
        glDisable(0x0B44);     // winding is up to the app
        glDisable(0x0DE1);
    }

    // The MVP arrives pre-multiplied, so load it as the modelview with an
    // identity projection.
    glMatrixMode(0x1701);
    glLoadIdentity();
    glMatrixMode(0x1700);
    if (cmd.has_mvp) {
        extern void glLoadMatrixf(const float*);
        GlSetWholeTransform(true);
        glLoadMatrixf(cmd.mvp);
    } else {
        GlSetWholeTransform(false);
        glLoadIdentity();
    }

    (void)count; (void)submits;

    if (cmd.vertex_buffer && cmd.vertex_buffer->mem) {
        const u8* base = (const u8*)cmd.vertex_buffer->mem + cmd.vertex_offset;
        u32 stride = cmd.pipeline ? cmd.pipeline->vertex_stride : 36;
        for (u32 d = 0; d < cmd.draw_count; ++d) {
            u32 first = cmd.draws[d].first;
            u32 n = cmd.draws[d].count;
            if (ui) {
                VkImage img = cmd.draws[d].tex;
                // Never let an unbound sampler reuse the previous draw's
                // texture: that smears stale texels into glyphs as stray
                // lines.  If there is no image for this mesh, draw it as a
                // flat-colour mesh instead (the vertex colour is already
                // premultiplied by egui).
                bool textured = img && img->gl_tex;
                if (textured) glBindTexture(0x0DE1, img->gl_tex);
                else          glDisable(0x0DE1);   // GL_TEXTURE_2D
                glBegin(0x0004);
                for (u32 i = 0; i < n; ++i) {
                    const u8* p = base + (usize)(first + i) * 20;
                    const float* f = (const float*)p;
                    if (textured) glTexCoord2f(f[2], f[3]);
                    glColor4f(p[16] / 255.0f, p[17] / 255.0f,
                              p[18] / 255.0f, p[19] / 255.0f);
                    glVertex3f(f[0], f[1], 0.0f);
                }
                glEnd();
                if (textured) glEnable(0x0DE1);
                continue;
            }
            glBegin(0x0004);   // GL_TRIANGLES
            for (u32 i = 0; i < n; ++i) {
                const float* v = (const float*)(base + (usize)(first + i) * stride);
                float px = v[0], py = v[1], pz = v[2];
                float r = 1.0f, g = 1.0f, b = 1.0f;
                if (stride >= 36) {
                    r = v[6]; g = v[7]; b = v[8];
                } else if (stride >= 24) {
                    r = v[3]; g = v[4]; b = v[5];
                }
                glColor4f(r, g, b, 1.0f);
                glVertex3f(px, py, pz);
            }
            glEnd();
        }
    }
    glFlush();
    GlSetWholeTransform(false);
    return VK_SUCCESS;
}

VkResult vkCreateSemaphore(VkDevice d, const void* i, const void* a, VkSemaphore* o) { (void)d;(void)i;(void)a; if(o)*o=(VkSemaphore)1; return VK_SUCCESS; }
VkResult vkCreateFence(VkDevice d, const void* i, const void* a, VkFence* o) { (void)d;(void)i;(void)a; if(o)*o=(VkFence)1; return VK_SUCCESS; }
VkResult vkWaitForFences(VkDevice d, u32 n, const VkFence* f, u32 all, u64 t) { (void)d;(void)n;(void)f;(void)all;(void)t; return VK_SUCCESS; }
VkResult vkResetFences(VkDevice d, u32 n, const VkFence* f) { (void)d;(void)n;(void)f; return VK_SUCCESS; }
void vkDestroySemaphore(VkDevice d, VkSemaphore s, const void* a) { (void)d;(void)s;(void)a; }
void vkDestroyFence(VkDevice d, VkFence f, const void* a) { (void)d;(void)f;(void)a; }

}  // extern "C"
