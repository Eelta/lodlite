#pragma once
// Headless Direct3D 11 device for offline rendering (tree views now, impostors later).
// D3D types stay behind Impl (GpuImpl.h), so users of the render module only see
// plain images.
#include <memory>
#include <string>

namespace lodlite::render {

class Gpu {
public:
	struct Impl;
	// Hardware adapter, WARP when none is usable. Throws when neither can be created.
	static std::unique_ptr<Gpu> create();
	~Gpu();
	Gpu(const Gpu&) = delete;
	Gpu& operator=(const Gpu&) = delete;

	const std::string& adapterName() const;
	Impl& impl() { return *impl_; }

private:
	explicit Gpu(std::unique_ptr<Impl> impl);
	std::unique_ptr<Impl> impl_;
};

}
