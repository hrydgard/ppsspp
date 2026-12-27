#include "ppsspp_config.h"
#include <algorithm>

#include "Common/StringUtils.h"

#include "GPU/Common/ShaderId.h"
#include "GPU/Common/ShaderCommon.h"
#include "GPU/Common/GPUStateUtils.h"
#include "Common/Data/Random/Rng.h"

#include "GPU/Vulkan/VulkanContext.h"

#include "GPU/Common/FragmentShaderGenerator.h"
#include "GPU/Common/VertexShaderGenerator.h"
#include "GPU/Common/ReinterpretFramebuffer.h"
#include "GPU/Common/StencilCommon.h"
#include "GPU/Common/DepalettizeShaderCommon.h"
#include "GPU/Common/PresentationCommon.h"

#include "UnitTest.h"

#if PPSSPP_PLATFORM(WINDOWS)
#include <wrl/client.h>
#include "GPU/D3D11/D3D11Util.h"
#include "GPU/D3D11/D3D11Loader.h"
#endif

static constexpr size_t CODE_BUFFER_SIZE = 32768;

bool GenerateFShader(FShaderID id, char *buffer, ShaderLanguage lang, Draw::Bugs bugs, std::string *errorString) {
	buffer[0] = '\0';

	FragmentShaderFlags flags;

	uint64_t uniformMask;
	switch (lang) {
	case ShaderLanguage::GLSL_VULKAN:
	{
		ShaderLanguageDesc compat(ShaderLanguage::GLSL_VULKAN);
		return GenerateFragmentShader(id, buffer, compat, bugs, &uniformMask, &flags, errorString);
	}
	case ShaderLanguage::GLSL_1xx:
	{
		ShaderLanguageDesc compat(ShaderLanguage::GLSL_1xx);
		return GenerateFragmentShader(id, buffer, compat, bugs, &uniformMask, &flags, errorString);
	}
	case ShaderLanguage::GLSL_3xx:
	{
		ShaderLanguageDesc compat(ShaderLanguage::GLSL_3xx);
		return GenerateFragmentShader(id, buffer, compat, bugs, &uniformMask, &flags, errorString);
	}
	case ShaderLanguage::HLSL_D3D11:
	{
		ShaderLanguageDesc compat(ShaderLanguage::HLSL_D3D11);
		return GenerateFragmentShader(id, buffer, compat, bugs, &uniformMask, &flags, errorString);
	}
	default:
		return false;
	}
}

bool GenerateVShader(VShaderID id, char *buffer, ShaderLanguage lang, Draw::Bugs bugs, std::string *errorString) {
	buffer[0] = '\0';

	VertexShaderFlags flags;

	uint32_t attrMask;
	uint64_t uniformMask;
	switch (lang) {
	case ShaderLanguage::GLSL_VULKAN:
	{
		ShaderLanguageDesc compat(ShaderLanguage::GLSL_VULKAN);
		return GenerateVertexShader(id, buffer, compat, bugs, &attrMask, &uniformMask, &flags, errorString);
	}
	case ShaderLanguage::GLSL_1xx:
	{
		ShaderLanguageDesc compat(ShaderLanguage::GLSL_1xx);
		return GenerateVertexShader(id, buffer, compat, bugs, &attrMask, &uniformMask, &flags, errorString);
	}
	case ShaderLanguage::GLSL_3xx:
	{
		ShaderLanguageDesc compat(ShaderLanguage::GLSL_3xx);
		return GenerateVertexShader(id, buffer, compat, bugs, &attrMask, &uniformMask, &flags, errorString);
	}
	case ShaderLanguage::HLSL_D3D11:
	{
		ShaderLanguageDesc compat(ShaderLanguage::HLSL_D3D11);
		return GenerateVertexShader(id, buffer, compat, bugs, &attrMask, &uniformMask, &flags, errorString);
	}
	default:
		return false;
	}
}

static VkShaderStageFlagBits StageToVulkan(ShaderStage stage) {
	switch (stage) {
	case ShaderStage::Vertex: return VK_SHADER_STAGE_VERTEX_BIT;
	case ShaderStage::Compute: return VK_SHADER_STAGE_COMPUTE_BIT;
	case ShaderStage::Fragment: return VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	return VK_SHADER_STAGE_FRAGMENT_BIT;
}

bool TestCompileShader(const char *buffer, ShaderLanguage lang, ShaderStage stage, std::string *errorMessage) {
	std::vector<uint32_t> spirv;
	switch (lang) {
#if PPSSPP_PLATFORM(WINDOWS)
	case ShaderLanguage::HLSL_D3D11:
	{
		const char *programType = nullptr;
		switch (stage) {
		case ShaderStage::Vertex: programType = "vs_4_0"; break;
		case ShaderStage::Fragment: programType = "ps_4_0"; break;
		default:
			*errorMessage = "Unknown shader stage";
			return false;
		}
		auto output = CompileShaderToBytecodeD3D11(buffer, strlen(buffer), programType, 0, errorMessage);
		if (output.empty() && errorMessage->empty()) {
			*errorMessage = "Error compiling HLSL shader: bytecode empty";
		}
		return !output.empty();
	}
#endif

	case ShaderLanguage::GLSL_VULKAN:
		return GLSLtoSPV(StageToVulkan(stage), buffer, GLSLVariant::VULKAN, spirv, errorMessage);
	case ShaderLanguage::GLSL_1xx:
		return GLSLtoSPV(StageToVulkan(stage), buffer, GLSLVariant::GL140, spirv, errorMessage);
	case ShaderLanguage::GLSL_3xx:
		return GLSLtoSPV(StageToVulkan(stage), buffer, GLSLVariant::GLES300, spirv, errorMessage);
	default:
		*errorMessage = "Unknown shader language";
		return false;
	}
}

void PrintDiff(const char *a, const char *b) {
	// Stupidest diff ever: Just print both lines, and a few around it, when we find a mismatch.
	std::vector<std::string> a_lines;
	std::vector<std::string> b_lines;
	SplitString(a, '\n', a_lines);
	SplitString(b, '\n', b_lines);
	for (size_t i = 0; i < a_lines.size() && i < b_lines.size(); i++) {
		if (a_lines[i] != b_lines[i]) {
			// Print some context
			for (size_t j = std::max((int)i - 4, 0); j < i; j++) {
				printf("%s\n", a_lines[j].c_str());
			}
			printf("DIFF found at line %d:\n", (int)i);
			printf("a: %s\n", a_lines[i].c_str());
			printf("b: %s\n", b_lines[i].c_str());
			printf("...continues...\n");
			for (size_t j = i + 1; j < i + 5 && j < a_lines.size() && j < b_lines.size(); j++) {
				printf("a: %s\n", a_lines[j].c_str());
				printf("b: %s\n", b_lines[j].c_str());
			}
			printf("==================\n");
			return;
		}
	}
}

const char *ShaderLanguageToString(ShaderLanguage lang) {
	switch (lang) {
	case HLSL_D3D11: return "HLSL_D3D11";
	case GLSL_VULKAN: return "GLSL_VULKAN";
	case GLSL_1xx: return "GLSL_1xx";
	case GLSL_3xx: return "GLSL_3xx";
	default: return "N/A";
	}
}

bool TestReinterpretShaders() {
	Draw::Bugs bugs;

	ShaderLanguage languages[] = {
#if PPSSPP_PLATFORM(WINDOWS)
		ShaderLanguage::HLSL_D3D11,
#endif
		ShaderLanguage::GLSL_VULKAN,
		ShaderLanguage::GLSL_3xx,
	};
	GEBufferFormat fmts[3] = {
		GE_FORMAT_565,
		GE_FORMAT_5551,
		GE_FORMAT_4444,
	};
	char *buffer = new char[65536];

	// Generate all despite failures - it's only 6.
	bool failed = false;

	for (int k = 0; k < ARRAY_SIZE(languages); k++) {
		if (g_testLog) {
			printf("=== %s ===\n\n", ShaderLanguageToString(languages[k]));
		}

		ShaderLanguageDesc desc(languages[k]);

		std::string errorMessage;

		for (int i = 0; i < 3; i++) {
			for (int j = 0; j < 3; j++) {
				if (i == j)
					continue;  // useless shader!
				ShaderWriter writer(buffer, desc, ShaderStage::Fragment);
				GenerateReinterpretFragmentShader(writer, fmts[i], fmts[j]);
				if (strlen(buffer) >= 8192) {
					printf("Reinterpret fragment shader %d exceeded buffer:\n\n%s\n", (int)j, LineNumberString(buffer).c_str());
					failed = true;
				}
				if (!TestCompileShader(buffer, languages[k], ShaderStage::Fragment, &errorMessage)) {
					printf("Error compiling reinterpret fragment shader %d:\n\n%s\n\n%s\n", (int)j, LineNumberString(buffer).c_str(), errorMessage.c_str());
					failed = true;
				} else {
					if (g_testLog) {
						printf("===\n%s\n===\n", buffer);
					}
				}
			}
		}
	}

	delete[] buffer;
	return !failed;
}

bool TestStencilShaders() {
	Draw::Bugs bugs;

	ShaderLanguage languages[] = {
#if PPSSPP_PLATFORM(WINDOWS)
		ShaderLanguage::HLSL_D3D11,
#endif
		ShaderLanguage::GLSL_VULKAN,
		ShaderLanguage::GLSL_3xx,
	};

	char *buffer = new char[65536];

	bool failed = false;

	for (int k = 0; k < ARRAY_SIZE(languages); k++) {
		if (g_testLog) {
			printf("=== %s ===\n\n", ShaderLanguageToString(languages[k]));
		}

		ShaderLanguageDesc desc(languages[k]);
		std::string errorMessage;

		// Generate all despite failures - it's only a few.
		// Only use export on Vulkan, because GLSL_3xx is ES which doesn't support stencil export.
		bool allowUseExport = languages[k] == ShaderLanguage::GLSL_VULKAN;
		for (int useExport = 0; useExport <= (allowUseExport ? 1 : 0); ++useExport) {
			GenerateStencilFs(buffer, desc, bugs, useExport == 1);
			if (strlen(buffer) >= 8192) {
				printf("Stencil fragment shader (useExport=%d) exceeded buffer:\n\n%s\n", useExport, LineNumberString(buffer).c_str());
				failed = true;
			}
			if (!TestCompileShader(buffer, languages[k], ShaderStage::Fragment, &errorMessage)) {
				printf("Error compiling stencil shader (useExport=%d):\n\n%s\n\n%s\n", useExport, LineNumberString(buffer).c_str(), errorMessage.c_str());
				failed = true;
			} else {
				if (g_testLog) {
					printf("===\n%s\n===\n", buffer);
				}
			}
		}

		GenerateStencilVs(buffer, desc);
		if (strlen(buffer) >= 8192) {
			printf("Stencil vertex shader exceeded buffer:\n\n%s\n", LineNumberString(buffer).c_str());
			failed = true;
		}
		if (!TestCompileShader(buffer, languages[k], ShaderStage::Vertex, &errorMessage)) {
			printf("Error compiling stencil shader:\n\n%s\n\n%s\n", LineNumberString(buffer).c_str(), errorMessage.c_str());
			failed = true;
		} else {
			if (g_testLog) {
				printf("===\n%s\n===\n", buffer);
			}
		}
	}

	delete[] buffer;
	return !failed;
}

bool TestDepalShaders() {
	Draw::Bugs bugs;

	ShaderLanguage languages[] = {
#if PPSSPP_PLATFORM(WINDOWS)
		ShaderLanguage::HLSL_D3D11,
#endif
		ShaderLanguage::GLSL_VULKAN,
		ShaderLanguage::GLSL_3xx,
		ShaderLanguage::GLSL_1xx,
	};

	char *buffer = new char[65536];

	for (int k = 0; k < ARRAY_SIZE(languages); k++) {
		if (g_testLog) {
			printf("=== %s ===\n\n", ShaderLanguageToString(languages[k]));
		}

		ShaderLanguageDesc desc(languages[k]);
		std::string errorMessage;

		// TODO: Try more configurations of the fragment shader.
		DepalConfig configs[2]{};
		configs[0].clutFormat = GE_CMODE_16BIT_ABGR4444;
		configs[0].shift = 8;
		configs[0].startPos = 64;
		configs[0].mask = 0xFF;
		configs[0].bufferFormat = GE_FORMAT_8888;
		configs[0].textureFormat = GE_TFMT_CLUT32;
		configs[0].depthUpperBits = 0;
		// A depth read through the X swizzle, stretched into 16-bit halves (Cars Race-O-Rama).
		configs[1].clutFormat = GE_CMODE_16BIT_BGR5650;
		configs[1].shift = 1;
		configs[1].mask = 0xFF;
		configs[1].bufferFormat = GE_FORMAT_DEPTH16;
		configs[1].textureFormat = GE_TFMT_CLUT16;
		configs[1].depthUpperBits = 2;
		configs[1].depthIntoHalves = true;

		for (const DepalConfig &config : configs) {
			ShaderWriter writer(buffer, desc, ShaderStage::Fragment);
			GenerateDepalFs(writer, config);
			if (strlen(buffer) >= 8192) {
				printf("Depal shader exceeded buffer:\n\n%s\n", LineNumberString(buffer).c_str());
				delete[] buffer;
				return false;
			}
			if (!TestCompileShader(buffer, languages[k], ShaderStage::Fragment, &errorMessage)) {
				printf("Error compiling depal shader:\n\n%s\n\n%s\n", LineNumberString(buffer).c_str(), errorMessage.c_str());
				delete[] buffer;
				return false;
			} else {
				if (g_testLog) {
					printf("===\n%s\n===\n", buffer);
				}
			}
		}
	}

	delete[] buffer;
	return true;
}

const ShaderLanguage languages[] = {
#if PPSSPP_PLATFORM(WINDOWS)
	ShaderLanguage::HLSL_D3D11,
#endif
	ShaderLanguage::GLSL_VULKAN,
	ShaderLanguage::GLSL_1xx,
	ShaderLanguage::GLSL_3xx,
};
const int numLanguages = ARRAY_SIZE(languages);

// vr: GPU_USE_VIRTUAL_REALITY is set, which only Vulkan uses.
bool TestVertexShaders(bool vr) {
	char *buffer[numLanguages];

	for (int i = 0; i < numLanguages; i++) {
		buffer[i] = new char[65536];
	}
	GMRng rng;
	int successes = 0;
	int count = 700;

	Draw::Bugs bugs;

	// Generate a bunch of random vertex shader IDs, try to generate shader source.
	// Then compile it and check that it's ok.
	for (int i = 0; i < count; i++) {
		uint64_t id64 = rng.R64();
		VShaderID id;
		id.FromUint64(id64);

		// The generated bits need some adjustment:

		// If mode is through, we won't do hardware transform.
		if (id.Bit(VS_BIT_IS_THROUGH)) {
			id.SetBit(VS_BIT_USE_HW_TRANSFORM, 0);
		}
		if (id.Bit(VS_BIT_VERTEX_RANGE_CULLING)) {
			continue;
		}

		bool generateSuccess[numLanguages]{};
		std::string genErrorString[numLanguages];

		for (int j = 0; j < numLanguages; j++) {
			if (vr && languages[j] != ShaderLanguage::GLSL_VULKAN) {
				buffer[j][0] = '\0';
				continue;
			}
			generateSuccess[j] = GenerateVShader(id, buffer[j], languages[j], bugs, &genErrorString[j]);
			if (!genErrorString[j].empty()) {
				if (g_testLog) {
					printf("%s\n", genErrorString[j].c_str());
				}
			}
		}

		for (int j = 0; j < numLanguages; j++) {
			if (strlen(buffer[j]) >= CODE_BUFFER_SIZE) {
				printf("Vertex shader exceeded buffer:\n\n%s\n", LineNumberString(buffer[j]).c_str());
				for (int i = 0; i < numLanguages; i++) {
					delete[] buffer[i];
				}
				return false;
			}
		}

		// Now that we have the strings ready for easy comparison (buffer,4 in the watch window),
		// let's try to compile them.
		for (int j = 0; j < numLanguages; j++) {
			if (generateSuccess[j]) {
				std::string errorMessage;
				if (!TestCompileShader(buffer[j], languages[j], ShaderStage::Vertex, &errorMessage)) {
					printf("Error compiling vertex shader %d:\n\n%s\n\nERROR: %s\n\n(end of error)\n\n", (int)j, LineNumberString(buffer[j]).c_str(), errorMessage.c_str());
					for (int i = 0; i < numLanguages; i++) {
						delete[] buffer[i];
					}
					return false;
				}
				successes++;
			}
		}
	}

	if (g_testLog) {
		printf("%d/%d vertex shaders generated (it's normal that it's not all, there are invalid bit combos)\n", successes, count * numLanguages);
	}

	for (int i = 0; i < numLanguages; i++) {
		delete[] buffer[i];
	}
	return true;
}

bool TestFragmentShaders() {
	char *buffer[numLanguages];

	for (int i = 0; i < numLanguages; i++) {
		buffer[i] = new char[65536];
	}
	GMRng rng;
	int successes = 0;
	int count = 300;

	Draw::Bugs bugs;

	// Generate a bunch of random fragment shader IDs, try to generate shader source.
	// Then compile it and check that it's ok.
	for (int i = 0; i < count; i++) {
		uint64_t id64 = rng.R64();
		FShaderID id;
		id.FromUint64(id64);

		// bits we don't need to test because they are irrelevant on d3d11
		id.SetBit(FS_BIT_NO_DEPTH_CANNOT_DISCARD_STENCIL, false);
		// CLUT8 depal always comes with the shader texture clamp, which it gets the texture size from.
		if ((ShaderDepalMode)id.Bits(FS_BIT_SHADER_DEPAL_MODE, 2) == ShaderDepalMode::CLUT8) {
			id.SetBit(FS_BIT_SHADER_TEX_CLAMP);
		}

		// DX9 disabling:
		if (static_cast<ReplaceAlphaType>(id.Bits(FS_BIT_STENCIL_TO_ALPHA, 2)) == ReplaceAlphaType::REPLACE_ALPHA_DUALSOURCE)
			continue;

		bool generateSuccess[numLanguages]{};
		std::string genErrorString[numLanguages];

		for (int j = 0; j < numLanguages; j++) {
			generateSuccess[j] = GenerateFShader(id, buffer[j], languages[j], bugs, &genErrorString[j]);
			if (!genErrorString[j].empty()) {
				if (g_testLog) {
					printf("%s\n", genErrorString[j].c_str());
				}
			}
			// We ignore the contents of the error string here, not even gonna try to compile if it errors.
		}

		for (int j = 0; j < numLanguages; j++) {
			if (strlen(buffer[j]) >= CODE_BUFFER_SIZE) {
				printf("Fragment shader exceeded buffer:\n\n%s\n", LineNumberString(buffer[j]).c_str());
				for (int i = 0; i < numLanguages; i++) {
					delete[] buffer[i];
				}
				return false;
			}
		}

		// Now that we have the strings ready for easy comparison (buffer,4 in the watch window),
		// let's try to compile them.
		for (int j = 0; j < numLanguages; j++) {
			if (generateSuccess[j]) {
				std::string errorMessage;
				if (!TestCompileShader(buffer[j], languages[j], ShaderStage::Fragment, &errorMessage)) {
					printf("Error compiling fragment shader %d:\n\n%s\n\nERROR: %s\n\n(end of error)\n\n", (int)j, LineNumberString(buffer[j]).c_str(), errorMessage.c_str());
					for (int i = 0; i < numLanguages; i++) {
						delete[] buffer[i];
					}
					return false;
				}
				successes++;
			}
		}
	}

	if (g_testLog) {
		printf("%d/%d fragment shaders generated (it's normal that it's not all, there are invalid bit combos)\n", successes, count * numLanguages);
	}

	for (int i = 0; i < numLanguages; i++) {
		delete[] buffer[i];
	}
	return true;
}

// Desktop GL 3.1 without GL_ARB_shader_bit_encoding, set up like thin3d_gl.cpp does: integers, but no float bit casts.
bool TestGL31Shaders() {
	ShaderLanguageDesc desc(ShaderLanguage::GLSL_1xx);
	desc.glslVersionNumber = 140;
	desc.fragColor0 = "fragColor0";
	desc.texture = "texture";
	desc.texture3D = "texture";
	desc.texelFetch = "texelFetch";
	desc.varying_vs = "out";
	desc.varying_fs = "in";
	desc.attribute = "in";
	desc.glslES30 = true;
	desc.bitwiseOps = true;

	std::vector<char> buffer(65536);
	Draw::Bugs bugs;
	GMRng rng;
	int compiled[2]{};
	for (int i = 0; i < 600; i++) {
		const ShaderStage stage = (i & 1) ? ShaderStage::Fragment : ShaderStage::Vertex;
		const uint64_t id64 = rng.R64();
		std::string errorMessage;
		uint64_t uniformMask;
		bool generated;
		buffer[0] = '\0';
		if (stage == ShaderStage::Vertex) {
			VShaderID id;
			id.FromUint64(id64);
			if (id.Bit(VS_BIT_IS_THROUGH)) {
				id.SetBit(VS_BIT_USE_HW_TRANSFORM, 0);
			}
			if (id.Bit(VS_BIT_VERTEX_RANGE_CULLING)) {
				continue;
			}
			uint32_t attrMask;
			VertexShaderFlags flags;
			generated = GenerateVertexShader(id, buffer.data(), desc, bugs, &attrMask, &uniformMask, &flags, &errorMessage);
		} else {
			FShaderID id;
			id.FromUint64(id64);
			id.SetBit(FS_BIT_NO_DEPTH_CANNOT_DISCARD_STENCIL, false);
			if ((ShaderDepalMode)id.Bits(FS_BIT_SHADER_DEPAL_MODE, 2) == ShaderDepalMode::CLUT8) {
				id.SetBit(FS_BIT_SHADER_TEX_CLAMP);
			}
			if (static_cast<ReplaceAlphaType>(id.Bits(FS_BIT_STENCIL_TO_ALPHA, 2)) == ReplaceAlphaType::REPLACE_ALPHA_DUALSOURCE) {
				continue;
			}
			FragmentShaderFlags flags;
			generated = GenerateFragmentShader(id, buffer.data(), desc, bugs, &uniformMask, &flags, &errorMessage);
		}
		if (!generated) {
			continue;
		}
		if (!TestCompileShader(buffer.data(), ShaderLanguage::GLSL_1xx, stage, &errorMessage)) {
			printf("Error compiling GL 3.1 %s shader:\n\n%s\n\nERROR: %s\n\n", ShaderStageAsString(stage), LineNumberString(buffer.data()).c_str(), errorMessage.c_str());
			return false;
		}
		compiled[i & 1]++;
	}
	EXPECT_TRUE(compiled[0] > 0);
	EXPECT_TRUE(compiled[1] > 0);

	DepalConfig config{};
	config.clutFormat = GE_CMODE_16BIT_ABGR4444;
	config.shift = 8;
	config.startPos = 64;
	config.mask = 0xFF;
	config.bufferFormat = GE_FORMAT_8888;
	config.textureFormat = GE_TFMT_CLUT32;
	ShaderWriter writer(buffer.data(), desc, ShaderStage::Fragment);
	GenerateDepalFs(writer, config);
	// Should be the integer version.
	EXPECT_TRUE(strstr(buffer.data(), "int index") != nullptr);
	std::string errorMessage;
	if (!TestCompileShader(buffer.data(), ShaderLanguage::GLSL_1xx, ShaderStage::Fragment, &errorMessage)) {
		printf("Error compiling GL 3.1 depal shader:\n\n%s\n\nERROR: %s\n\n", LineNumberString(buffer.data()).c_str(), errorMessage.c_str());
		return false;
	}
	return true;
}

bool TestInterleavedPresentationShaders() {
	init_glslang();
	for (bool swizzle : {false, true}) {
		char code[4096];
		ShaderLanguageDesc desc(GLSL_VULKAN);
		ShaderWriter writer(code, desc, ShaderStage::Fragment);
		GenerateInterleavedPresentationShader(writer, swizzle);
		std::string error;
		if (!TestCompileShader(code, GLSL_VULKAN, ShaderStage::Fragment, &error)) {
			printf("Interleaved presentation shader failed: %s\n%s\n", error.c_str(), code);
			return false;
		}
	}
	return true;
}

bool TestShaderGenerators() {
#if PPSSPP_PLATFORM(WINDOWS)
	LoadD3D11();
	init_glslang();
#else
	init_glslang();
#endif

	if (!TestStencilShaders()) {
		return false;
	}

	if (!TestReinterpretShaders()) {
		return false;
	}

	if (!TestDepalShaders()) {
		return false;
	}

	if (!TestFragmentShaders()) {
		return false;
	}

	if (!TestVertexShaders(false)) {
		return false;
	}

	if (!TestGL31Shaders()) {
		return false;
	}

	// Again with the VR uniforms and the per-eye view (with VS_BIT_SIMPLE_STEREO on Vulkan).
	const u32 oldFlags = gstate_c.GetUseFlags();
	gstate_c.SetUseFlags(oldFlags | GPU_USE_VIRTUAL_REALITY);
	const bool vrResult = TestVertexShaders(true);
	gstate_c.SetUseFlags(oldFlags);
	gstate_c.SetUseFlags(oldFlags | GPU_USE_SINGLE_PASS_STEREO | GPU_USE_SIMPLE_STEREO_PERSPECTIVE);
	const bool stereoResult = TestVertexShaders(true);
	gstate_c.SetUseFlags(oldFlags);
	if (!vrResult || !stereoResult) {
		return false;
	}

	// Again with screen-linear colors (ScreenLinearColors in compat.ini), which changes the varyings.
	gstate_c.SetUseFlags(oldFlags | GPU_USE_SCREEN_LINEAR_COLOR);
	const bool screenLinearResult = TestFragmentShaders() && TestVertexShaders(false);
	gstate_c.SetUseFlags(oldFlags);
	if (!screenLinearResult) {
		return false;
	}

	return true;
} 
