// Very thin API wrapper, suitable for porting UI code (like the native/ui framework) and similar but not real rendering.
// Does not involve context creation etc, that should be handled separately - only does drawing.

// The goals may change in the future though.
// MIT licensed, by Henrik Rydgård 2014.

#pragma once

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "Common/Common.h"
#include "Common/GPU/DataFormat.h"
#include "Common/GPU/Shader.h"
#include "Common/GPU/MiscTypes.h"
#include "Common/Data/Collections/Slice.h"
#include "Common/Data/Collections/FastVec.h"

namespace Lin {
class Matrix4x4;
}

namespace Draw {

// Useful in UBOs
typedef int bool32;

enum class Comparison : uint8_t {
	NEVER,
	LESS,
	EQUAL,
	LESS_EQUAL,
	GREATER,
	NOT_EQUAL,
	GREATER_EQUAL,
	ALWAYS,
};

// Had to prefix with LOGIC, too many clashes
enum class LogicOp : uint8_t {
	LOGIC_CLEAR,
	LOGIC_SET,
	LOGIC_COPY,
	LOGIC_COPY_INVERTED,
	LOGIC_NOOP,
	LOGIC_INVERT,
	LOGIC_AND,
	LOGIC_NAND,
	LOGIC_OR,
	LOGIC_NOR,
	LOGIC_XOR,
	LOGIC_EQUIV,
	LOGIC_AND_REVERSE,
	LOGIC_AND_INVERTED,
	LOGIC_OR_REVERSE,
	LOGIC_OR_INVERTED,
};

enum class BlendOp : uint8_t {
	ADD,
	SUBTRACT,
	REV_SUBTRACT,
	MIN,
	MAX,
};

enum class BlendFactor : uint8_t {
	ZERO,
	ONE,
	SRC_COLOR,
	ONE_MINUS_SRC_COLOR,
	DST_COLOR,
	ONE_MINUS_DST_COLOR,
	SRC_ALPHA,
	ONE_MINUS_SRC_ALPHA,
	DST_ALPHA,
	ONE_MINUS_DST_ALPHA,
	CONSTANT_COLOR,
	ONE_MINUS_CONSTANT_COLOR,
	CONSTANT_ALPHA,
	ONE_MINUS_CONSTANT_ALPHA,
	SRC1_COLOR,
	ONE_MINUS_SRC1_COLOR,
	SRC1_ALPHA,
	ONE_MINUS_SRC1_ALPHA,
};

enum class StencilOp : uint8_t {
	KEEP = 0,
	ZERO = 1,
	REPLACE = 2,
	INCREMENT_AND_CLAMP = 3,
	DECREMENT_AND_CLAMP = 4,
	INVERT = 5,
	INCREMENT_AND_WRAP = 6,
	DECREMENT_AND_WRAP = 7,
};

enum class TextureFilter : uint8_t {
	NEAREST = 0,
	LINEAR = 1,
};

enum BufferUsageFlag : int {
	VERTEXDATA = 1,
	INDEXDATA = 2,
	GENERIC = 4,
	UNIFORM = 8,

	DYNAMIC = 16,
};

enum Semantic : int {
	SEM_POSITION,
	SEM_COLOR0,
	SEM_COLOR1,
	SEM_TEXCOORD0,
	SEM_TEXCOORD1,
	SEM_NORMAL,
	SEM_TANGENT,
	SEM_BINORMAL,  // really BITANGENT
	SEM_MAX,
};

enum class Primitive {
	POINT_LIST,
	LINE_LIST,
	LINE_STRIP,
	TRIANGLE_LIST,
	TRIANGLE_STRIP,
	TRIANGLE_FAN,
	UNDEFINED,
	PRIMITIVE_TYPE_COUNT,
};

enum VertexShaderPreset : int {
	VS_COLOR_2D,
	VS_TEXTURE_COLOR_2D,
	VS_TEXTURE_COLOR_2D_NO_TINT,
	VS_MAX_PRESET,
};

enum FragmentShaderPreset : int {
	FS_COLOR_2D,
	FS_TEXTURE_COLOR_2D,
	FS_TEXTURE_COLOR_2D_RB_SWIZZLE,
	FS_TEXTURE_COLOR_2D_ALPHA_TO_GRAY,
	FS_MAX_PRESET,
};

enum class TextureType : uint8_t {
	UNKNOWN,
	LINEAR1D,
	LINEAR2D,
	LINEAR3D,
	CUBE,
	ARRAY1D,
	ARRAY2D,
};

enum class CullMode : uint8_t {
	NONE,
	FRONT,
	BACK,
	FRONT_AND_BACK,
};

enum class Facing {
	CCW,
	CW,
};

enum BorderColor {
	DONT_CARE,
	TRANSPARENT_BLACK,
	OPAQUE_BLACK,
	OPAQUE_WHITE,
};

enum {
	COLOR_MASK_R = 1,
	COLOR_MASK_G = 2,
	COLOR_MASK_B = 4,
	COLOR_MASK_A = 8,
};

enum class TextureAddressMode {
	REPEAT = 0,
	REPEAT_MIRROR,
	CLAMP_TO_EDGE,
	CLAMP_TO_BORDER,
};

enum FormatSupport {
	FMT_RENDERTARGET = 1,
	FMT_TEXTURE = 2,
	FMT_INPUTLAYOUT = 4,
	FMT_DEPTHSTENCIL = 8,
	FMT_AUTOGEN_MIPS = 16,
	FMT_BLIT = 32,
	FMT_STORAGE_IMAGE = 64,
};

enum class InfoField {
	APINAME,
	APIVERSION,
	VENDORSTRING,
	VENDOR,
	SHADELANGVERSION,
	DRIVER,
	DEVICE_API_VERSION,  // Vulkan-only
};

enum class GPUVendor {
	VENDOR_UNKNOWN,
	VENDOR_NVIDIA,
	VENDOR_INTEL,
	VENDOR_AMD,
	VENDOR_ARM,  // Mali
	VENDOR_QUALCOMM,
	VENDOR_IMGTEC,  // PowerVR
	VENDOR_BROADCOM,  // Raspberry
	VENDOR_VIVANTE,
	VENDOR_APPLE,
	VENDOR_MESA,
};

enum class NativeObject {
	CONTEXT,
	CONTEXT_EX,
	DEVICE,
	DEVICE_EX,
	BACKBUFFER_COLOR_VIEW,
	BACKBUFFER_DEPTH_VIEW,
	BACKBUFFER_COLOR_TEX,
	BACKBUFFER_DEPTH_TEX,
	FEATURE_LEVEL,
	INIT_COMMANDBUFFER,
	BOUND_TEXTURE0_IMAGEVIEW,  // Layer etc depends on how you bound it...
	BOUND_TEXTURE1_IMAGEVIEW,  // Layer etc depends on how you bound it...
	BOUND_FRAMEBUFFER_COLOR_IMAGEVIEW_ALL_LAYERS,
	BOUND_FRAMEBUFFER_COLOR_IMAGEVIEW_RT,
	RENDER_MANAGER,
	TEXTURE_VIEW,
	NULL_IMAGEVIEW,
	NULL_IMAGEVIEW_ARRAY,
	THIN3D_PIPELINE_LAYOUT,
	PUSH_POOL,
};

enum class Aspect {
	NO_BIT = 0,
	COLOR_BIT = 1,
	DEPTH_BIT = 2,
	STENCIL_BIT = 4,

	// Implementation specific
	VIEW_BIT = 64,     // Used in conjunction with the others in D3D11 to get shader resource views through get_api_texture
	FORMAT_BIT = 128,  // Actually retrieves the native format instead. D3D11 only.
};
ENUM_CLASS_BITOPS(Aspect);

enum FBInvalidationStage {
	FB_INVALIDATION_LOAD = 1,
	FB_INVALIDATION_STORE = 2,
};

enum FBBlitFilter {
	FB_BLIT_NEAREST = 0,
	FB_BLIT_LINEAR = 1,
};

enum UpdateBufferFlags {
	UPDATE_DISCARD = 1,
};

enum class Event {
	// These happen on D3D resize. Only the backbuffer needs to be resized.
	LOST_BACKBUFFER,
	GOT_BACKBUFFER,

	// These are a bit more serious...
	LOST_DEVICE,
	GOT_DEVICE,

	RESIZED,
	PRESENTED,
};

enum class ReadbackMode {
	BLOCK,
	OLD_DATA_OK,  // Lets the backend return old results that won't need any waiting to get.
};

constexpr uint32_t MAX_TEXTURE_SLOTS = 3;

struct FramebufferDesc {
	int width;
	int height;
	int depth;
	int numLayers;
	int multiSampleLevel;  // 0 = 1xaa, 1 = 2xaa, and so on.
	bool z_stencil;
	const char *tag;  // For graphics debuggers
};

// Binary compatible with D3D11 viewport.
struct Viewport {
	float TopLeftX;
	float TopLeftY;
	float Width;
	float Height;
	float MinDepth;
	float MaxDepth;
};

class Bugs {
public:
	bool Has(uint32_t bug) const {
		return (flags_ & (1 << bug)) != 0;
	}
	void Infest(uint32_t bug) {
		flags_ |= (1 << bug);
	}
	void Cure(uint32_t bug) {
		flags_ &= ~(1 << bug);
	}
	uint32_t MaxBugIndex() const {
		return (uint32_t)MAX_BUG;
	}
	static const char *GetBugName(uint32_t bug);

	enum : uint32_t {
		NO_DEPTH_CANNOT_DISCARD_STENCIL_ADRENO = 0,
		DUAL_SOURCE_BLENDING_BROKEN = 1,
		ANY_MAP_BUFFER_RANGE_SLOW = 2,
		PVR_GENMIPMAP_HEIGHT_GREATER = 3,
		BROKEN_NAN_IN_CONDITIONAL = 4,
		COLORWRITEMASK_BROKEN_WITH_DEPTHTEST = 5,
		BROKEN_FLAT_IN_SHADER = 6,
		EQUAL_WZ_CORRUPTS_DEPTH = 7,  // Dead: set, but nothing reads it since its workaround was removed (013fc094de).
		RASPBERRY_SHADER_COMP_HANG = 8,
		MALI_CONSTANT_LOAD_BUG = 9,
		SUBPASS_FEEDBACK_BROKEN = 10,  // Dead: set, but nothing reads it since subpass feedback was removed (6d8069dfd1).
		ADRENO_RESOURCE_DEADLOCK = 12,
		UNIFORM_INDEXING_BROKEN = 13,  // not a properly diagnosed issue, a workaround attempt: #17386
		PVR_BAD_16BIT_TEXFORMATS = 14,
		NO_DEPTH_CANNOT_DISCARD_STENCIL_MALI = 15,
		EMPTY_RENDERPASS_BROKEN_MALI = 16,  // Dead: set, but VulkanQueueRunner checks for the driver version itself.
		PVR_UNUSED_DYNAMIC_UBO_OVERRUN = 17,
		ADRENO_DISCARD_DEPTH_REJECTED = 18,
		RASTER_DEPTH_COPY_INEXACT = 19,
		EQUAL_DEPTH_TEST_BROKEN = 20,
		ADRENO_SAMPLE_SHADING_BROKEN = 21,
		PVR_MISSING_PASS_DEPENDENCY = 22,
		PVR_SHADER_COMPILE_RACE = 23,
		WINDOW_ALPHA_SHOWN = 24,  // Not the GPU: the system compositor blends our window with the backbuffer's alpha.
		ADRENO_PIPELINE_CREATE_RACE = 25,  // Only worked around in headless.
		ADRENO_PIPELINE_CACHE_RACE = 26,
		MAX_BUG,
	};

protected:
	uint32_t flags_ = 0;

	static_assert(sizeof(flags_) * 8 > MAX_BUG, "Ran out of space for bugs.");
};

// True where the system shows our window blended with the alpha in the backbuffer (Bugs::WINDOW_ALPHA_SHOWN).
bool WindowAlphaShown();

class RefCountedObject {
public:
	explicit RefCountedObject(const char *name) : name_(name) {
		refcount_ = 1;
	}
	RefCountedObject(const RefCountedObject &other) = delete;
	RefCountedObject& operator=(RefCountedObject const&) = delete;
	virtual ~RefCountedObject();

	void AddRef() { refcount_++; }
	bool Release();
	bool ReleaseAssertLast();

private:
	std::atomic<int> refcount_;
	const char * const name_;
};

template <typename T>
struct AutoRef {
	AutoRef() {}
	explicit AutoRef(T *p) {
		ptr = p;
		if (ptr)
			ptr->AddRef();
	}
	AutoRef(const AutoRef<T> &p) {
		*this = p.ptr;
	}
	~AutoRef() {
		if (ptr)
			ptr->Release();
	}

	T *operator =(T *p) {
		if (ptr)
			ptr->Release();
		ptr = p;
		if (ptr)
			ptr->AddRef();
		return ptr;
	}
	AutoRef<T> &operator =(const AutoRef<T> &p) {
		*this = p.ptr;
		return *this;
	}
	bool operator !=(const AutoRef<T> &p) const {
		return ptr != p.ptr;
	}

	T *operator->() const {
		return ptr;
	}
	operator T *() {
		return ptr;
	}
	operator bool() const {
		return ptr != nullptr;
	}

	// Takes over ownership over newItem, so we don't need to AddRef it, the number of owners didn't change.
	void reset(T *newItem) {
		if (ptr) {
			ptr->Release();
		}
		ptr = newItem;
	}

	T *ptr = nullptr;
};

class BlendState : public RefCountedObject {
public:
	BlendState() : RefCountedObject("BlendState") {}
};

class SamplerState : public RefCountedObject {
public:
	SamplerState() : RefCountedObject("SamplerState") {}
};

class DepthStencilState : public RefCountedObject {
public:
	DepthStencilState() : RefCountedObject("DepthStencilState") {}
};

class Framebuffer : public RefCountedObject {
public:
	Framebuffer() : RefCountedObject("Framebuffer") {}
	int Width() const { return width_; }
	int Height() const { return height_; }
	int Layers() const { return layers_; }
	int MultiSampleLevel() const { return multiSampleLevel_; }
	bool HasDepthStencil() const { return hasDepthStencil_; }

	virtual void UpdateTag(const char *tag) {}
	virtual const char *Tag() const { return "(no name)"; }
	virtual bool IsSwapchain() const { return false; }

protected:
	int width_ = -1, height_ = -1, layers_ = 1, multiSampleLevel_ = 0;
	bool hasDepthStencil_ = false;
};

// Something we present to other than the primary backbuffer, like a second window or an external display.
// Render to it and read it back like a Framebuffer, but don't texture or blit from it. Its size follows
// the surface (see ResizeSwapchain). Created and destroyed through the DrawContext.
class Swapchain : public Framebuffer {
public:
	bool IsSwapchain() const override { return true; }
};

// The backbuffer, which every DrawContext has. The backends keep its size.
class PrimarySwapchain : public Swapchain {
public:
	void SetSize(int width, int height) {
		width_ = width;
		height_ = height;
	}
	const char *Tag() const override { return "BackBuffer"; }
};

struct SwapchainDesc {
	WindowSystem winsys;
	void *data1;  // Like GraphicsContext::InitSurface. For WINDOWSYSTEM_METAL_EXT, the CAMetalLayer.
	void *data2;
	int width;  // In pixels.
	int height;
	const char *tag;
};

class Buffer : public RefCountedObject {
public:
	Buffer() : RefCountedObject("Buffer") {}
};

class Texture : public RefCountedObject {
public:
	Texture() : RefCountedObject("Texture") {}
	int Width() const { return width_; }
	int Height() const { return height_; }
	int Depth() const { return depth_; }
	DataFormat Format() const { return format_; }
	int DataSize() const {
		// Rough estimate, discounts padding etc.
		return width_ * height_ * (int)DataFormatSizeInBytes(format_);
	}

protected:
	int width_ = -1, height_ = -1, depth_ = -1;
	DataFormat format_ = DataFormat::UNDEFINED;
};

struct AttributeDesc {
	int location;  // corresponds to semantic
	DataFormat format;
	int offset;
};

struct InputLayoutDesc {
	int stride;
	std::vector<AttributeDesc> attributes;
};

class InputLayout : public RefCountedObject {
public:
	InputLayout() : RefCountedObject("InputLayout") {}
};

// Uniform types have moved to Shader.h.

class ShaderModule : public RefCountedObject {
public:
	ShaderModule() : RefCountedObject("ShaderModule") {}
	virtual ShaderStage GetStage() const = 0;
};

class Pipeline : public RefCountedObject {
public:
	Pipeline() : RefCountedObject("Pipeline") {}
};

class RasterState : public RefCountedObject {
public:
	RasterState() : RefCountedObject("RasterState") {}
};

struct StencilSetup {
	StencilOp failOp;
	StencilOp passOp;
	StencilOp depthFailOp;
	Comparison compareOp;
};

struct DepthStencilStateDesc {
	bool depthTestEnabled;
	bool depthWriteEnabled;
	Comparison depthCompare;
	bool stencilEnabled;
	StencilSetup stencil;
};

struct BlendStateDesc {
	bool enabled;
	int colorMask;
	BlendFactor srcCol;
	BlendFactor dstCol;
	BlendOp eqCol;
	BlendFactor srcAlpha;
	BlendFactor dstAlpha;
	BlendOp eqAlpha;
	bool logicEnabled;
	LogicOp logicOp;
};

struct SamplerStateDesc {
	TextureFilter magFilter;
	TextureFilter minFilter;
	TextureFilter mipFilter;
	float maxAniso;
	TextureAddressMode wrapU;
	TextureAddressMode wrapV;
	TextureAddressMode wrapW;
	bool shadowCompareEnabled;
	Comparison shadowCompareFunc;
	BorderColor borderColor;
};

struct RasterStateDesc {
	CullMode cull;
	Facing frontFace;
};

struct PipelineDesc {
	Primitive prim;
	std::vector<ShaderModule *> shaders;
	InputLayout *inputLayout;
	DepthStencilState *depthStencil;
	BlendState *blend;
	RasterState *raster;
	const UniformBufferDesc *uniformDesc;
	const Slice<SamplerDef> samplers;
};

// Not normally used as a bitfield, but useful as a capability flag.
enum class PresentMode {
	FIFO = 1,
	IMMEDIATE = 2,
	MAILBOX = 4,
};
ENUM_CLASS_BITOPS(PresentMode);

inline bool PresentationModeBlocks(PresentMode mode) {
	return mode & PresentMode::FIFO;
}

struct DeviceCaps {
	GPUVendor vendor;
	uint32_t deviceID;  // use caution!

	uint32_t maxTextureSize;  // largest side.

	// You can check these for > 0 to see if they're supported.
	uint32_t maxClipDistances;
	uint32_t maxCullDistances;

	CoordConvention coordConvention;
	DataFormat preferredDepthBufferFormat;
	DataFormat preferredShadowMapFormatLow;
	DataFormat preferredShadowMapFormatHigh;

	bool anisoSupported;
	bool depthRangeMinusOneToOne;  // OpenGL style depth
	bool dualSourceBlend;
	bool logicOpSupported;
	bool depthClampSupported;
	bool framebufferCopySupported;
	bool framebufferBlitSupported;
	bool framebufferDepthCopySupported;
	bool framebufferSeparateDepthCopySupported;
	bool framebufferSampleReadSupported = false;  // BindFramebufferSamplesAsTexture works.
	bool framebufferDepthBlitSupported;
	bool framebufferStencilBlitSupported;
	bool framebufferFetchSupported;
	bool texture3DSupported;
	bool fragmentShaderFullPrecisionFloat;  // Without this, our clip plane workaround doesn't work
	bool fragmentShaderInt32Supported;
	bool fragmentShaderDepthWriteSupported;
	bool fragmentShaderStencilWriteSupported;
	bool textureDepthSupported;
	bool blendMinMaxSupported;
	bool multiViewSupported;
	bool isTilingGPU;  // This means that it benefits from correct store-ops, msaa without backing memory, etc.
	bool sampleRateShadingSupported;
	bool setMaxFrameLatencySupported;
	bool textureSwizzleSupported;
	bool requiresHalfPixelOffset;
	bool provokingVertexLast;  // GL behavior, what the PSP does
	bool verySlowShaderCompiler;
	bool fullScreenExclusiveSupported;
	bool samplerLodControl;
	bool samplerLodBias = true;  // False if a sampler's LOD bias is ignored (MoltenVK, the portability subset's samplerMipLodBias).

	// Old style, for older GL or Direct3D 9.
	u32 clipPlanesSupported;

	// Presentation caps (simplified). Note: Vulkan supports more, we handle that separately now.
	int presentMaxInterval; // 1 on many backends
	bool presentInstantModeChange;
	PresentMode presentModesSupported;
	bool multipleSwapchains = false;  // CreateSwapchain works.

	u32 multiSampleLevelsMask;  // Bit n is set if (1 << n) is a valid multisample level. Bit 0 is always set.
	std::string deviceName;  // The device name to use when creating the thin3d context, to get the same one.
};

// Use to write data directly to texture memory.  initData is the pointer passed in TextureDesc.
// Important: only write to the provided pointer, don't read from it.
typedef std::function<bool(uint8_t *data, const uint8_t *initData, uint32_t w, uint32_t h, uint32_t d, uint32_t byteStride, uint32_t sliceByteStride)> TextureCallback;

enum class TextureSwizzle {
	DEFAULT,
	R8_AS_ALPHA,
	R8_AS_GRAYSCALE,
	R8_AS_PREMUL_ALPHA,
};

struct TextureDesc {
	TextureType type;
	DataFormat format;

	int width;
	int height;
	int depth;
	int mipLevels;
	bool generateMips;
	TextureSwizzle swizzle;
	// Optional, for tracking memory usage and graphcis debuggers.
	const char *tag;
	// Does not take ownership over pointed-to data.
	std::vector<const uint8_t *> initData;
	TextureCallback initDataCallback;
};

// A rectangular piece of a single mip level, for DrawContext::UpdateTextureRegions.
struct TextureRegionUpdate {
	int x;
	int y;
	int w;
	int h;
	// Points at the top left pixel of the region. Does not take ownership.
	const uint8_t *data;
	// Distance between rows in data, in bytes. 0 means tightly packed, that is w pixels.
	int byteStride;
};

enum class RPAction {
	KEEP = 0,
	CLEAR = 1,
	DONT_CARE = 2,
};

struct RenderPassInfo {
	RPAction color;
	RPAction depth;
	RPAction stencil;
	uint32_t clearColor;
	float clearDepth;
	uint8_t clearStencil;
	const char *tag;
};

const int ALL_LAYERS = -1;

enum class TextureBindFlags {
	NONE = 0,
	VULKAN_BIND_ARRAY = 1,
};
ENUM_CLASS_BITOPS(TextureBindFlags);

enum class DebugFlags {
	NONE = 0,
	PROFILE_TIMESTAMPS = 1,
	PROFILE_SCOPES = 2,
};
ENUM_CLASS_BITOPS(DebugFlags);

struct BackendState {
	u32 passes;
	bool valid;
};

struct ClippedDraw {
	int indexOffset;
	int indexCount;
	s16 clipx;
	s16 clipy;
	s16 clipw;
	s16 cliph;
	Draw::Texture *bindTexture;
	Draw::Framebuffer *bindFramebufferAsTex;
	void *bindNativeTexture;
	Draw::SamplerState *samplerState;
	Draw::Pipeline *pipeline;
	Draw::Aspect aspect;
};

class DrawContext {
public:
	DrawContext() : primarySwapchain_(new PrimarySwapchain()) {}
	virtual ~DrawContext() {
		primarySwapchain_->Release();
	}
	bool CreatePresets();
	void DestroyPresets();

	Bugs GetBugs() const { return bugs_; }
	// Headless --ignore-gpu-bugs: drop a workaround, to check whether a GPU still needs it.
	virtual void CureBug(uint32_t bug) { bugs_.Cure(bug); }

	virtual void Wait() {}

	virtual const DeviceCaps &GetDeviceCaps() const = 0;
	virtual uint32_t GetDataFormatSupport(DataFormat fmt) const = 0;
	virtual std::vector<std::string> GetFeatureList() const { return std::vector<std::string>(); }
	virtual std::vector<std::string> GetExtensionList(bool device, bool enabledOnly) const { return std::vector<std::string>(); }
	// Installed layers, including implicit ones from other software (overlays, capture tools). With activeOnly,
	// only those active in the instance; otherwise only the inactive ones.
	virtual std::vector<std::string> GetLayerList(bool activeOnly) const { return std::vector<std::string>(); }
	virtual std::vector<std::string> GetDeviceList() const { return std::vector<std::string>(); }
	virtual std::vector<std::string> GetPresentModeList(std::string_view currentMarkerString) const { return std::vector<std::string>(); }
	virtual std::vector<std::string> GetSurfaceFormatList() const { return std::vector<std::string>(); }

	virtual BackendState GetCurrentBackendState() const {
		return BackendState{};
	}

	// Describes the primary shader language that this implementation prefers.
	const ShaderLanguageDesc &GetShaderLanguageDesc() {
		return shaderLanguageDesc_;
	}

	virtual uint32_t GetSupportedShaderLanguages() const = 0;

	virtual void SetErrorCallback(ErrorCallbackFn callback, void *userdata) {}

	virtual void DebugAnnotate(const char *annotation) {}

	// Partial pipeline state, used to create pipelines. (in practice, in d3d11 they'll use the native state objects directly).
	// TODO: Possibly ditch these and just put the descs directly in PipelineDesc since only D3D11 benefits.
	virtual DepthStencilState *CreateDepthStencilState(const DepthStencilStateDesc &desc) = 0;
	virtual BlendState *CreateBlendState(const BlendStateDesc &desc) = 0;
	virtual SamplerState *CreateSamplerState(const SamplerStateDesc &desc) = 0;
	virtual RasterState *CreateRasterState(const RasterStateDesc &desc) = 0;
	virtual InputLayout *CreateInputLayout(const InputLayoutDesc &desc) = 0;
	virtual ShaderModule *CreateShaderModule(ShaderStage stage, ShaderLanguage language, const uint8_t *data, size_t dataSize, const char *tag = "thin3d") = 0;
	virtual Pipeline *CreateGraphicsPipeline(const PipelineDesc &desc, const char *tag) = 0;

	// Note that these DO NOT AddRef so you must not ->Release presets unless you manually AddRef them.
	ShaderModule *GetVshaderPreset(VertexShaderPreset preset) {
		ShaderModule *module = vsPresets_[preset];
		_dbg_assert_(module->GetStage() == ShaderStage::Vertex);
		return module;
	}
	ShaderModule *GetFshaderPreset(FragmentShaderPreset preset) {
		ShaderModule *module = fsPresets_[preset];
		_dbg_assert_(module->GetStage() == ShaderStage::Fragment);
		return module;
	}

	// Resources
	virtual Buffer *CreateBuffer(size_t size, uint32_t usageFlags) = 0;
	// Does not take ownership over pointed-to initData. After this returns, can dispose of it.
	virtual Texture *CreateTexture(const TextureDesc &desc) = 0;
	// On some hardware, you might get a 24-bit depth buffer even though you only wanted a 16-bit one.
	virtual Framebuffer *CreateFramebuffer(const FramebufferDesc &desc) = 0;

	// Copies data from the CPU over into the buffer, at a specific offset. This does not change the size of the buffer and cannot write outside it.
	virtual void UpdateBuffer(Buffer *buffer, const uint8_t *data, size_t offset, size_t size, UpdateBufferFlags flags) = 0;

	// Used to optimize DrawPixels by re-using previously allocated temp textures.
	// Do not try to update a texture that might be used by an in-flight command buffer! In OpenGL and D3D, this will cause stalls
	// while in Vulkan this might cause various strangeness like image corruption.
	virtual void UpdateTextureLevels(Texture *texture, const uint8_t **data, TextureCallback initDataCallback, int numLevels) = 0;

	// Replaces a set of rectangular regions of a single mip level, leaving the rest of the texture alone.
	// Same in-flight caveat as UpdateTextureLevels. The regions must not overlap each other.
	virtual void UpdateTextureRegions(Texture *texture, int level, const TextureRegionUpdate *regions, int numRegions) = 0;

	virtual void CopyFramebufferImage(Framebuffer *src, int level, int x, int y, int z, Framebuffer *dst, int dstLevel, int dstX, int dstY, int dstZ, int width, int height, int depth, Aspect aspects, const char *tag) = 0;
	virtual bool BlitFramebuffer(Framebuffer *src, int srcX1, int srcY1, int srcX2, int srcY2, Framebuffer *dst, int dstX1, int dstY1, int dstX2, int dstY2, Aspect aspects, FBBlitFilter filter, const char *tag) = 0;

	// If the backend doesn't support old data, it's "OK" to block.
	virtual bool CopyFramebufferToMemory(Framebuffer *src, Aspect aspect, int x, int y, int w, int h, Draw::DataFormat format, void *pixels, int pixelStride, ReadbackMode mode, const char *tag) {
		return false;
	}
	virtual DataFormat PreferredFramebufferReadbackFormat(Framebuffer *src) {
		return DataFormat::R8G8B8A8_UNORM;
	}

	// The backbuffer. Bind it, measure it and read it back like any other swapchain. Where a Framebuffer
	// is taken, nullptr also means the backbuffer.
	Swapchain *GetPrimarySwapchain() const { return primarySwapchain_; }

	// Additional swapchains, presented along with the backbuffer by Present(). Create and destroy them
	// between frames, on the thread that renders. Check caps.multipleSwapchains.
	virtual Swapchain *CreateSwapchain(const SwapchainDesc &desc, std::string *error) {
		*error = "Not supported";
		return nullptr;
	}
	virtual void DestroySwapchain(Swapchain *swapchain) {}
	virtual void ResizeSwapchain(Swapchain *swapchain, int width, int height) {}

	// These functions should be self explanatory.
	// A Swapchain (the backbuffer included) can be bound like a framebuffer, once per frame, and is presented
	// by Present().
	// If an fbo has two layers, we bind for stereo rendering ALWAYS. There's no rendering to one layer anymore.
	virtual void BindFramebufferAsRenderTarget(Framebuffer *fbo, const RenderPassInfo &rp, const char *tag) = 0;

	// binding must be < MAX_TEXTURE_SLOTS (0, 1 are okay if it's 2).
	virtual void BindFramebufferAsTexture(Framebuffer *fbo, int binding, Aspect aspect, int layer) = 0;
	// Binds a multisampled framebuffer's color samples, for texelFetch from a sampler with SamplerFlags::MULTISAMPLE.
	// Check framebufferSampleReadSupported.
	virtual void BindFramebufferSamplesAsTexture(Framebuffer *fbo, int binding, int layer) {}

	// Framebuffer fetch / input attachment support, needs to be explicit in Vulkan.
	virtual void BindCurrentFramebufferForColorInput() {}

	virtual void GetFramebufferDimensions(Framebuffer *fbo, int *w, int *h) = 0;

	// Could be useful in OpenGL ES to give hints about framebuffers on tiler GPUs
	// using glInvalidateFramebuffer, although drivers are known to botch that so we currently don't use it.
	// In Vulkan, this sets the LOAD_OP or the STORE_OP (depending on stage) of the current render pass instance to DONT_CARE.
	// channels is a bitwise combination of Aspect::COLOR, DEPTH and STENCIL.
	virtual void InvalidateFramebuffer(FBInvalidationStage stage, Aspect aspects) {}

	// Draws so far in the current render pass, or -1 if the backend doesn't know. Zero means starting another
	// pass here costs no store and reload of the current target on a tiled GPU.
	virtual int GetCurrentPassDrawCount() const { return -1; }

	// Makes the GPU finish the passes before the current one first. For Bugs::PVR_MISSING_PASS_DEPENDENCY.
	virtual void WaitForPreviousPasses() {}

	// Dynamic state
	virtual void SetScissorRect(int left, int top, int width, int height) = 0;
	virtual void SetViewport(const Viewport &viewport) = 0;
	virtual void SetBlendFactor(float color[4]) = 0;
	virtual void SetStencilParams(uint8_t refValue, uint8_t writeMask, uint8_t compareMask) = 0;

	virtual void BindSamplerStates(int start, int count, SamplerState **state) = 0;
	virtual void BindTextures(int start, int count, Texture **textures, TextureBindFlags flags = TextureBindFlags::NONE) = 0;
	virtual void BindVertexBuffer(Buffer *vertexBuffer, int offset) = 0;
	virtual void BindIndexBuffer(Buffer *indexBuffer, int offset) = 0;

	// Sometimes it's necessary to bind a texture not created by thin3d, and use with a thin3d pipeline.
	// Not pretty, and one way in the future could be to create all textures through thin3d.
	// Data types:
	// * Vulkan: VkImageView
	// * D3D11: ID3D11ShaderResourceView*
	// * OpenGL: GLRTexture
	virtual void BindNativeTexture(int sampler, void *nativeTexture) = 0;

	// Only supports a single dynamic uniform buffer, for maximum compatibility with the old APIs and ease of emulation.
	// More modern methods will be added later.
	virtual void UpdateDynamicUniformBuffer(const void *ub, size_t size) = 0;

	void BindTexture(int stage, Texture *texture) {
		Texture *textures[1] = { texture };
		BindTextures(stage, 1, textures);
	}  // from sampler 0 and upwards

	// Clear state cached within thin3d. Must be called after directly calling API functions.
	// Note that framebuffer state (which framebuffer is bounds) may not be cached.
	// Must not actually perform any API calls itself since this can be called when no framebuffer is bound for rendering.
	virtual void Invalidate(InvalidationFlags flags) = 0;

	virtual void BindPipeline(Pipeline *pipeline) = 0;

	virtual void Draw(int vertexCount, int offset) = 0;
	virtual void DrawIndexed(int vertexCount, int offset) = 0;  // Always 16-bit indices.
	virtual void DrawUP(const void *vdata, int vertexCount) = 0;
	virtual void DrawIndexedUP(const void *vdata, int vertexCount, const void *idata, int indexCount) = 0;
	// Intended for ImGui display lists, easier to do optimally this way.
	virtual void DrawIndexedClippedBatchUP(const void *vdata, int vertexCount, const void *idata, int indexCount, Slice<ClippedDraw> draws, const void *dynUniforms, size_t size) = 0;

	// Frame management (for the purposes of sync and resource management, necessary with modern APIs). Default implementations here.
	virtual void BeginFrame(DebugFlags debugFlags) = 0;
	virtual void EndFrame() = 0;

	// Some backends also can't change presentation mode immediately.
	virtual void Present(PresentMode presentMode) = 0;
	virtual PresentMode GetCurrentPresentMode() const = 0;

	// This should be avoided as much as possible, in favor of clearing when binding a render target, which is native
	// on Vulkan.
	virtual void Clear(Aspect aspects, uint32_t colorval, float depthVal, int stencilVal) = 0;

	// Necessary to correctly flip scissor rectangles etc for OpenGL.
	virtual void SetTargetSize(int w, int h) {
		targetWidth_ = w;
		targetHeight_ = h;
	}

	// In Vulkan, when changing things like MSAA mode, we can't have draw commands in flight (since we only support one at a time).
	virtual void StopThreads() {}
	virtual void StartThreads() {}

	virtual std::string GetInfoString(InfoField info) const = 0;
	virtual uint64_t GetNativeObject(NativeObject obj, void *srcObject = nullptr) = 0;  // Most uses don't need an srcObject.

	virtual void HandleEvent(Event ev, int width, int height, void *param1 = nullptr, void *param2 = nullptr) = 0;

	// Flush state like scissors etc so the caller can do its own custom drawing.
	virtual void FlushState() {}

	// This is called when we launch a new game, so any collected internal stats in the backends don't carry over.
	virtual void ResetStats() {}

	// Used by the DrawEngines to know when they have to re-apply some state.
	// Not very elegant, but more elegant than the old passId hack.
	virtual void SetInvalidationCallback(InvalidationCallback callback) = 0;

	// For backends that find out when presents were displayed (Vulkan with VK_GOOGLE_display_timing).
	virtual void SetPresentFeedbackFunc(PresentFeedbackFunc func) {}

	// Total amount of frames rendered. Unaffected by game pause, so more robust than gpuStats.totals.numFlips
	virtual int GetFrameCount() = 0;

	virtual std::string GetGpuProfileString() const {
		return "";
	}

	const HistoryBuffer<FrameTimeData, FRAME_TIME_HISTORY_LENGTH> &FrameTimeHistory() const {
		return frameTimeHistory_;
	}

protected:
	// The backends' backbuffer code goes by nullptr.
	Framebuffer *PrimaryToNull(Framebuffer *fb) const {
		return fb == primarySwapchain_ ? nullptr : fb;
	}

	PrimarySwapchain *primarySwapchain_;
	HistoryBuffer<FrameTimeData, FRAME_TIME_HISTORY_LENGTH> frameTimeHistory_;

	ShaderModule *vsPresets_[VS_MAX_PRESET]{};
	ShaderModule *fsPresets_[FS_MAX_PRESET]{};

	ShaderLanguageDesc shaderLanguageDesc_;

	int targetWidth_ = 0;
	int targetHeight_ = 0;

	Bugs bugs_;
};

extern const UniformBufferDesc UBPresetDesc;

// UBs for the preset shaders

struct VsTexColUB {
	float WorldViewProj[16];
	float tint;
	float saturation;
	float pad[2];
};
extern const UniformBufferDesc vsTexColBufDesc;
struct VsColUB {
	float WorldViewProj[16];
	float tint;
	float saturation;
	float pad[2];
};
extern const UniformBufferDesc vsColBufDesc;

// Useful utility for specifying a shader in multiple languages.

struct ShaderSource {
	ShaderLanguage lang;
	const char *src;
};

ShaderModule *CreateShader(DrawContext *draw, ShaderStage stage, const std::vector<ShaderSource> &sources);

const char *PresentModeToString(PresentMode presentMode);

}  // namespace Draw
