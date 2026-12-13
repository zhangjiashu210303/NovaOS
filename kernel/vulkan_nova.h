// Minimal Vulkan 1.0 declarations for NovaOS's software implementation.
//
// Field order matches vulkan_core.h so a program built against the real headers
// lays these out identically.  Types the kernel never inspects are represented
// as opaque blobs of the correct size.
#pragma once

#include "types.h"

typedef i32 VkResult;
typedef u32 VkFlags;
typedef u32 VkBool32;
typedef u64 VkDeviceSize;
typedef u32 VkStructureType;

#ifdef NOVA_VK_IMPL
typedef struct NovaVkInstance* VkInstance;
typedef struct NovaVkPhysicalDevice* VkPhysicalDevice;
typedef struct NovaVkDevice* VkDevice;
typedef struct NovaVkQueue* VkQueue;
typedef struct NovaVkBuffer* VkBuffer;
typedef struct NovaVkMemory* VkDeviceMemory;
typedef struct NovaVkImage* VkImage;
typedef struct NovaVkImageView* VkImageView;
typedef struct NovaVkRenderPass* VkRenderPass;
typedef struct NovaVkFramebuffer* VkFramebuffer;
typedef struct NovaVkShaderModule* VkShaderModule;
typedef struct NovaVkPipelineLayout* VkPipelineLayout;
typedef struct NovaVkPipeline* VkPipeline;
typedef struct NovaVkCommandPool* VkCommandPool;
typedef struct NovaVkCommandBuffer* VkCommandBuffer;
typedef struct NovaVkSemaphore* VkSemaphore;
typedef struct NovaVkFence* VkFence;
typedef struct NovaVkPipelineCache* VkPipelineCache;
typedef struct NovaVkDescriptorSetLayout* VkDescriptorSetLayout;
#else
typedef void* VkInstance;
typedef void* VkPhysicalDevice;
typedef void* VkDevice;
typedef void* VkQueue;
typedef void* VkBuffer;
typedef void* VkDeviceMemory;
typedef void* VkImage;
typedef void* VkImageView;
typedef void* VkRenderPass;
typedef void* VkFramebuffer;
typedef void* VkShaderModule;
typedef void* VkPipelineLayout;
typedef void* VkPipeline;
typedef void* VkCommandPool;
typedef void* VkCommandBuffer;
typedef void* VkSemaphore;
typedef void* VkFence;
typedef void* VkPipelineCache;
typedef void* VkDescriptorSetLayout;
#endif

#define VK_SUCCESS 0
#define VK_INCOMPLETE 5
#define VK_ERROR_INITIALIZATION_FAILED (-3)
#define VK_ERROR_OUT_OF_HOST_MEMORY (-1)
#define VK_ERROR_OUT_OF_DEVICE_MEMORY (-2)
#define VK_ERROR_MEMORY_MAP_FAILED (-7)

typedef struct VkExtent2D { u32 width, height; } VkExtent2D;
typedef struct VkExtent3D { u32 width, height, depth; } VkExtent3D;
typedef struct VkOffset2D { i32 x, y; } VkOffset2D;
typedef struct VkRect2D { VkOffset2D offset; VkExtent2D extent; } VkRect2D;
typedef struct VkViewport { float x, y, width, height, minDepth, maxDepth; } VkViewport;

typedef struct VkApplicationInfo {
    VkStructureType sType;
    const void* pNext;
    const char* pApplicationName;
    u32 applicationVersion;
    const char* pEngineName;
    u32 engineVersion;
    u32 apiVersion;
} VkApplicationInfo;

typedef struct VkInstanceCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    const VkApplicationInfo* pApplicationInfo;
    u32 enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    u32 enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
} VkInstanceCreateInfo;

typedef struct VkPhysicalDeviceLimits {
    u32 maxImageDimension1D;
    u32 maxImageDimension2D;
    u32 maxImageDimension3D;
    u32 maxImageDimensionCube;
    u32 maxImageArrayLayers;
    u32 maxTexelBufferElements;
    u32 maxUniformBufferRange;
    u32 maxStorageBufferRange;
    u32 maxPushConstantsSize;
    u32 maxMemoryAllocationCount;
    u32 maxSamplerAllocationCount;
    VkDeviceSize bufferImageGranularity;
    VkDeviceSize sparseAddressSpaceSize;
    u32 maxBoundDescriptorSets;
    u32 maxPerStageDescriptorSamplers;
    u32 maxPerStageDescriptorUniformBuffers;
    u32 maxPerStageDescriptorStorageBuffers;
    u32 maxPerStageDescriptorSampledImages;
    u32 maxPerStageDescriptorStorageImages;
    u32 maxPerStageDescriptorInputAttachments;
    u32 maxPerStageResources;
    u32 maxDescriptorSetSamplers;
    u32 maxDescriptorSetUniformBuffers;
    u32 maxDescriptorSetUniformBuffersDynamic;
    u32 maxDescriptorSetStorageBuffers;
    u32 maxDescriptorSetStorageBuffersDynamic;
    u32 maxDescriptorSetSampledImages;
    u32 maxDescriptorSetStorageImages;
    u32 maxDescriptorSetInputAttachments;
    u32 maxVertexInputAttributes;
    u32 maxVertexInputBindings;
    u32 maxVertexInputAttributeOffset;
    u32 maxVertexInputBindingStride;
    u32 maxVertexOutputComponents;
    u32 maxTessellationGenerationLevel;
    u32 maxTessellationPatchSize;
    u32 maxTessellationControlPerVertexInputComponents;
    u32 maxTessellationControlPerVertexOutputComponents;
    u32 maxTessellationControlPerPatchOutputComponents;
    u32 maxTessellationControlTotalOutputComponents;
    u32 maxTessellationEvaluationInputComponents;
    u32 maxTessellationEvaluationOutputComponents;
    u32 maxGeometryShaderInvocations;
    u32 maxGeometryInputComponents;
    u32 maxGeometryOutputComponents;
    u32 maxGeometryOutputVertices;
    u32 maxGeometryTotalOutputComponents;
    u32 maxFragmentInputComponents;
    u32 maxFragmentOutputAttachments;
    u32 maxFragmentDualSrcAttachments;
    u32 maxFragmentCombinedOutputResources;
    u32 maxComputeSharedMemorySize;
    u32 maxComputeWorkGroupCount[3];
    u32 maxComputeWorkGroupInvocations;
    u32 maxComputeWorkGroupSize[3];
    u32 subPixelPrecisionBits;
    u32 subTexelPrecisionBits;
    u32 mipmapPrecisionBits;
    u32 maxDrawIndexedIndexValue;
    u32 maxDrawIndirectCount;
    float maxSamplerLodBias;
    float maxSamplerAnisotropy;
    u32 maxViewports;
    u32 maxViewportDimensions[2];
    float viewportBoundsRange[2];
    u32 viewportSubPixelBits;
    usize minMemoryMapAlignment;
    VkDeviceSize minTexelBufferOffsetAlignment;
    VkDeviceSize minUniformBufferOffsetAlignment;
    VkDeviceSize minStorageBufferOffsetAlignment;
    i32 minTexelOffset;
    u32 maxTexelOffset;
    i32 minTexelGatherOffset;
    u32 maxTexelGatherOffset;
    float minInterpolationOffset;
    float maxInterpolationOffset;
    u32 subPixelInterpolationOffsetBits;
    u32 maxFramebufferWidth;
    u32 maxFramebufferHeight;
    u32 maxFramebufferLayers;
    VkFlags framebufferColorSampleCounts;
    VkFlags framebufferDepthSampleCounts;
    VkFlags framebufferStencilSampleCounts;
    VkFlags framebufferNoAttachmentsSampleCounts;
    u32 maxColorAttachments;
    VkFlags sampledImageColorSampleCounts;
    VkFlags sampledImageIntegerSampleCounts;
    VkFlags sampledImageDepthSampleCounts;
    VkFlags sampledImageStencilSampleCounts;
    VkFlags storageImageSampleCounts;
    u32 maxSampleMaskWords;
    VkBool32 timestampComputeAndGraphics;
    float timestampPeriod;
    u32 maxClipDistances;
    u32 maxCullDistances;
    u32 maxCombinedClipAndCullDistances;
    u32 discreteQueuePriorities;
    float pointSizeRange[2];
    float lineWidthRange[2];
    float pointSizeGranularity;
    float lineWidthGranularity;
    VkBool32 strictLines;
    VkBool32 standardSampleLocations;
    VkDeviceSize optimalBufferCopyOffsetAlignment;
    VkDeviceSize optimalBufferCopyRowPitchAlignment;
    VkDeviceSize nonCoherentAtomSize;
} VkPhysicalDeviceLimits;

typedef struct VkPhysicalDeviceSparseProperties {
    VkBool32 residencyStandard2DBlockShape;
    VkBool32 residencyStandard2DMultisampleBlockShape;
    VkBool32 residencyStandard3DBlockShape;
    VkBool32 residencyAlignedMipSize;
    VkBool32 residencyNonResidentStrict;
} VkPhysicalDeviceSparseProperties;

typedef struct VkPhysicalDeviceProperties {
    u32 apiVersion;
    u32 driverVersion;
    u32 vendorID;
    u32 deviceID;
    u32 deviceType;
    char deviceName[256];
    u8 pipelineCacheUUID[16];
    VkPhysicalDeviceLimits limits;
    VkPhysicalDeviceSparseProperties sparseProperties;
} VkPhysicalDeviceProperties;

typedef struct VkMemoryType { VkFlags propertyFlags; u32 heapIndex; } VkMemoryType;
typedef struct VkMemoryHeap { VkDeviceSize size; VkFlags flags; } VkMemoryHeap;

typedef struct VkPhysicalDeviceMemoryProperties {
    u32 memoryTypeCount;
    VkMemoryType memoryTypes[32];
    u32 memoryHeapCount;
    VkMemoryHeap memoryHeaps[16];
} VkPhysicalDeviceMemoryProperties;

typedef struct VkQueueFamilyProperties {
    VkFlags queueFlags;
    u32 queueCount;
    u32 timestampValidBits;
    VkExtent3D minImageTransferGranularity;
} VkQueueFamilyProperties;

typedef struct VkDeviceCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 queueCreateInfoCount;
    const void* pQueueCreateInfos;
    u32 enabledLayerCount;
    const char* const* ppEnabledLayerNames;
    u32 enabledExtensionCount;
    const char* const* ppEnabledExtensionNames;
    const void* pEnabledFeatures;
} VkDeviceCreateInfo;

typedef struct VkBufferCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    VkDeviceSize size;
    VkFlags usage;
    u32 sharingMode;
    u32 queueFamilyIndexCount;
    const u32* pQueueFamilyIndices;
} VkBufferCreateInfo;

typedef struct VkMemoryRequirements {
    VkDeviceSize size;
    VkDeviceSize alignment;
    u32 memoryTypeBits;
} VkMemoryRequirements;

typedef struct VkMemoryAllocateInfo {
    VkStructureType sType;
    const void* pNext;
    VkDeviceSize allocationSize;
    u32 memoryTypeIndex;
} VkMemoryAllocateInfo;

typedef struct VkImageCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 imageType;
    u32 format;
    VkExtent3D extent;
    u32 mipLevels;
    u32 arrayLayers;
    u32 samples;
    u32 tiling;
    VkFlags usage;
    u32 sharingMode;
    u32 queueFamilyIndexCount;
    const u32* pQueueFamilyIndices;
    u32 initialLayout;
} VkImageCreateInfo;

typedef struct VkImageViewCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    VkImage image;
    u32 viewType;
    u32 format;
    void* components;
    void* subresourceRange;
} VkImageViewCreateInfo;

typedef struct VkRenderPassCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 attachmentCount;
    const void* pAttachments;
    u32 subpassCount;
    const void* pSubpasses;
    u32 dependencyCount;
    const void* pDependencies;
} VkRenderPassCreateInfo;

typedef struct VkFramebufferCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    VkRenderPass renderPass;
    u32 attachmentCount;
    const VkImageView* pAttachments;
    u32 width;
    u32 height;
    u32 layers;
} VkFramebufferCreateInfo;

typedef struct VkShaderModuleCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    usize codeSize;
    const u32* pCode;
} VkShaderModuleCreateInfo;

typedef struct VkPipelineLayoutCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 setLayoutCount;
    const VkDescriptorSetLayout* pSetLayouts;
    u32 pushConstantRangeCount;
    const void* pPushConstantRanges;
} VkPipelineLayoutCreateInfo;

typedef struct VkVertexInputBindingDescription {
    u32 binding;
    u32 stride;
    u32 inputRate;
} VkVertexInputBindingDescription;

typedef struct VkVertexInputAttributeDescription {
    u32 location;
    u32 binding;
    u32 format;
    u32 offset;
} VkVertexInputAttributeDescription;

typedef struct VkPipelineVertexInputStateCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 vertexBindingDescriptionCount;
    const VkVertexInputBindingDescription* pVertexBindingDescriptions;
    u32 vertexAttributeDescriptionCount;
    const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
} VkPipelineVertexInputStateCreateInfo;

typedef struct VkGraphicsPipelineCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 stageCount;
    const void* pStages;
    const void* pVertexInputState;
    const void* pInputAssemblyState;
    const void* pTessellationState;
    const void* pViewportState;
    const void* pRasterizationState;
    const void* pMultisampleState;
    const void* pDepthStencilState;
    const void* pColorBlendState;
    const void* pDynamicState;
    VkPipelineLayout layout;
    VkRenderPass renderPass;
    u32 subpass;
    VkPipeline basePipelineHandle;
    i32 basePipelineIndex;
} VkGraphicsPipelineCreateInfo;

typedef struct VkCommandPoolCreateInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    u32 queueFamilyIndex;
} VkCommandPoolCreateInfo;

typedef struct VkCommandBufferAllocateInfo {
    VkStructureType sType;
    const void* pNext;
    VkCommandPool commandPool;
    u32 level;
    u32 commandBufferCount;
} VkCommandBufferAllocateInfo;

typedef struct VkCommandBufferBeginInfo {
    VkStructureType sType;
    const void* pNext;
    VkFlags flags;
    const void* pInheritanceInfo;
} VkCommandBufferBeginInfo;

typedef struct VkClearColorValue { float float32[4]; } VkClearColorValue;
typedef struct VkClearDepthStencilValue { float depth; u32 stencil; } VkClearDepthStencilValue;
typedef union VkClearValue {
    VkClearColorValue color;
    VkClearDepthStencilValue depthStencil;
} VkClearValue;

typedef struct VkRenderPassBeginInfo {
    VkStructureType sType;
    const void* pNext;
    VkRenderPass renderPass;
    VkFramebuffer framebuffer;
    VkRect2D renderArea;
    u32 clearValueCount;
    const VkClearValue* pClearValues;
} VkRenderPassBeginInfo;

typedef struct VkSubmitInfo {
    VkStructureType sType;
    const void* pNext;
    u32 waitSemaphoreCount;
    const VkSemaphore* pWaitSemaphores;
    const VkFlags* pWaitDstStageMask;
    u32 commandBufferCount;
    const VkCommandBuffer* pCommandBuffers;
    u32 signalSemaphoreCount;
    const VkSemaphore* pSignalSemaphores;
} VkSubmitInfo;

// Binds the window whose surface Vulkan renders into.
void VkBindWindow(int winId);
