#pragma once
#include <cstdint>
#include <filesystem>
#include <span>

namespace lodlite {

// Read-only memory mapping of a whole file. Empty files map to an empty span.
class MappedFile {
public:
	MappedFile() = default;
	explicit MappedFile(const std::filesystem::path& path);
	~MappedFile();
	MappedFile(MappedFile&& o) noexcept;
	MappedFile& operator=(MappedFile&& o) noexcept;
	MappedFile(const MappedFile&) = delete;
	MappedFile& operator=(const MappedFile&) = delete;

	bool ok() const { return ok_; }
	std::span<const uint8_t> bytes() const { return {data_, size_}; }

private:
	void close();
	void* file_ = nullptr;
	void* map_ = nullptr;
	const uint8_t* data_ = nullptr;
	size_t size_ = 0;
	bool ok_ = false;
};

}
