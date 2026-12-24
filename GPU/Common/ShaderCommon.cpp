#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#include "Common/File/FileUtil.h"
#include "Common/GPU/Shader.h"
#include "GPU/Common/ShaderCommon.h"
#include "ext/xxhash.h"

// Rewrites the whole file rather than appending: content URIs can't be opened with "ab".
static bool AppendShaderCacheChecksum(const Path &filename) {
	std::string data;
	if (!File::ReadBinaryFileToString(filename, &data)) {
		return false;
	}
	const uint64_t checksum = XXH3_64bits(data.data(), data.size());
	data.append((const char *)&checksum, sizeof(checksum));
	FILE *f = File::OpenCFile(filename, "wb");
	if (!f) {
		return false;
	}
	const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
	return fclose(f) == 0 && ok;
}

FILE *BeginShaderCacheSave(const Path &filename, Path *tempFilename) {
	// The time and thread keep processes saving at once apart.
	const uint64_t unique = (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count() ^ (uint64_t)std::hash<std::thread::id>()(std::this_thread::get_id());
	char suffix[32];
	snprintf(suffix, sizeof(suffix), ".%016llx.tmp", (unsigned long long)unique);
	*tempFilename = filename.WithExtraExtension(suffix);
	return File::OpenCFile(*tempFilename, "wb");
}

bool FinishShaderCacheSave(FILE *f, bool ok, const Path &tempFilename, const Path &filename) {
	ok = fclose(f) == 0 && ok;
	ok = ok && AppendShaderCacheChecksum(tempFilename);
	// Rename doesn't replace an existing file on Windows or for content URIs.
	ok = ok && (File::Rename(tempFilename, filename) || (File::Delete(filename) && File::Rename(tempFilename, filename)));
	if (!ok) {
		File::Delete(tempFilename);
	}
	return ok;
}

bool VerifyShaderCacheChecksum(const Path &filename) {
	std::string data;
	if (!File::ReadBinaryFileToString(filename, &data) || data.size() < sizeof(uint64_t)) {
		return false;
	}
	const size_t size = data.size() - sizeof(uint64_t);
	uint64_t stored;
	memcpy(&stored, data.data() + size, sizeof(stored));
	return XXH3_64bits(data.data(), size) == stored;
}
