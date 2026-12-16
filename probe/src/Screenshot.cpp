#include "Screenshot.h"

#include <d3d11.h>
#include <wincodec.h>

#include <directxtk/ScreenGrab.h>

namespace Probe
{
	namespace
	{
		DWORD g_renderThread = 0;
	}

	void BindRenderThread()
	{
		g_renderThread = GetCurrentThreadId();
	}

	bool SaveBackBuffer(const std::filesystem::path& a_file)
	{
		if (GetCurrentThreadId() != g_renderThread) {
			logger::warn("screenshot skipped: on thread {}, the render thread is {}", GetCurrentThreadId(), g_renderThread);
			return false;
		}
		auto* data = RE::BSGraphics::Renderer::GetRendererDataSingleton();
		if (!data || !data->context || !data->renderWindows[0].swapChain) {
			logger::error("screenshot: no renderer data");
			return false;
		}
		auto* swapChain = reinterpret_cast<IDXGISwapChain*>(data->renderWindows[0].swapChain);
		auto* context = reinterpret_cast<ID3D11DeviceContext*>(data->context);

		ID3D11Texture2D* backBuffer = nullptr;
		HRESULT hr = swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
		if (FAILED(hr) || !backBuffer) {
			logger::error("screenshot: GetBuffer failed {:08X}", static_cast<std::uint32_t>(hr));
			return false;
		}
		hr = DirectX::SaveWICTextureToFile(context, backBuffer, GUID_ContainerFormatPng, a_file.c_str(), &GUID_WICPixelFormat24bppBGR, nullptr, true);
		backBuffer->Release();
		if (FAILED(hr)) {
			logger::error("screenshot: save failed {:08X}", static_cast<std::uint32_t>(hr));
			return false;
		}
		return true;
	}
}
