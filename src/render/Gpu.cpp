#include "GpuImpl.h"

#include <dxgi.h>

namespace lodlite::render {

namespace {
	std::string narrow(const wchar_t* w)
	{
		std::string s;
		for (; *w; ++w)
			s += *w < 128 ? static_cast<char>(*w) : '?';
		return s;
	}
}

Gpu::Gpu(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Gpu::~Gpu() = default;

const std::string& Gpu::adapterName() const { return impl_->adapter; }

std::unique_ptr<Gpu> Gpu::create()
{
	auto impl = std::make_unique<Impl>();
	const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
	HRESULT hr = E_FAIL;
	for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
		hr = D3D11CreateDevice(nullptr, type, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &impl->device, nullptr, &impl->context);
		if (SUCCEEDED(hr))
			break;
	}
	check(hr, "D3D11CreateDevice");
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	DXGI_ADAPTER_DESC desc{};
	if (SUCCEEDED(impl->device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc)))
		impl->adapter = narrow(desc.Description);
	return std::unique_ptr<Gpu>(new Gpu(std::move(impl)));
}

}
