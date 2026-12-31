#include "LodTextureBaker.h"

#include "ImageIo.h"
#include "ImageOps.h"
#include "ModelShapes.h"
#include "Nif.h"
#include "util/Files.h"
#include "util/Hash.h"
#include "util/Parallel.h"
#include "util/Text.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace lodlite::lod {

namespace fs = std::filesystem;

namespace {

	constexpr uint32_t kBakeAlgoVersion = 2;
	constexpr uint32_t kSlsf2DoubleSided = 0x0010;
	constexpr uint32_t kStatsMaxDim = 256;

	struct Vec3 {
		float x = 0, y = 0, z = 0;
	};
	struct Vec2 {
		float x = 0, y = 0;
	};

	Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
	Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
	Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
	float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
	float lenSq(Vec3 a) { return dot(a, a); }
	float len(Vec3 a) { return std::sqrt(lenSq(a)); }
	Vec3 normalize(Vec3 a)
	{
		const float l = len(a);
		return l > 1e-12f ? Vec3{a.x / l, a.y / l, a.z / l} : Vec3{0, 0, 1};
	}
	Vec3 toVec3(const std::array<float, 3>& a) { return {a[0], a[1], a[2]}; }

	struct Aabb {
		Vec3 lo{FLT_MAX, FLT_MAX, FLT_MAX};
		Vec3 hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
		bool valid() const { return lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z; }
		void grow(Vec3 p)
		{
			lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
			hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
		}
		void grow(const Aabb& b)
		{
			if (!b.valid()) return;
			grow(b.lo);
			grow(b.hi);
		}
		float diag() const { return valid() ? len(hi - lo) : 0.0f; }
	};

	Aabb meshesAabb(const std::vector<nif::Mesh>& meshes)
	{
		Aabb box;
		for (const auto& m : meshes)
			for (const auto& p : m.positions)
				box.grow(toVec3(p));
		return box;
	}

	bool boxesAligned(const Aabb& lodBox, const Aabb& fullBox)
	{
		if (!lodBox.valid() || !fullBox.valid())
			return false;
		const float ld = lodBox.diag(), fd = fullBox.diag();
		if (ld < 1.0f || fd < 1.0f)
			return false;
		const float ratio = std::max(ld, fd) / std::max(std::min(ld, fd), 1.0f);
		if (ratio > 3.5f)
			return false;
		const float pad = 0.25f * std::max(ld, fd);
		return !(lodBox.hi.x + pad < fullBox.lo.x || fullBox.hi.x + pad < lodBox.lo.x ||
			lodBox.hi.y + pad < fullBox.lo.y || fullBox.hi.y + pad < lodBox.lo.y ||
			lodBox.hi.z + pad < fullBox.lo.z || fullBox.hi.z + pad < lodBox.lo.z);
	}

	std::string meshesPath(const std::string& p)
	{
		const std::string n = vfs::normalizePath(p);
		return n.empty() || n.starts_with("meshes\\") ? n : "meshes\\" + n;
	}

	std::string normalOf(const std::string& diffuse)
	{
		if (diffuse.size() < 4 || !iequals(std::string_view(diffuse).substr(diffuse.size() - 4), ".dds"))
			return {};
		return diffuse.substr(0, diffuse.size() - 4) + "_n.dds";
	}

	std::string pbrCounterpart(const std::string& diffuse)
	{
		constexpr std::string_view kTex = "textures\\";
		if (!diffuse.starts_with(kTex))
			return {};
		return "textures\\pbr\\" + diffuse.substr(kTex.size());
	}

	std::string nonPbrPath(const std::string& path)
	{
		constexpr std::string_view kPbr = "textures\\pbr\\";
		if (path.starts_with(kPbr))
			return "textures\\" + path.substr(kPbr.size());
		return path;
	}

	int lodRankOf(std::string_view lodPath)
	{
		const std::string_view stem = fileStem(lodPath);
		if (stem.ends_with("_lod_0") || stem.ends_with("_lod0")) return 0;
		if (stem.ends_with("_lod")) return 1;
		if (stem.ends_with("_lod_1") || stem.ends_with("_lod1")) return 2;
		if (stem.ends_with("_lod_2") || stem.ends_with("_lod2")) return 3;
		return 4;
	}

	// --- CIE L*a*b* (D65) color space conversion for perceptual material transfer ---

	struct Lab {
		float L = 0, a = 0, b = 0;
	};

	float srgbToLin(float c)
	{
		return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
	}

	float linToSrgb(float c)
	{
		c = std::clamp(c, 0.0f, 1.0f);
		return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
	}

	float labF(float t)
	{
		constexpr float kDelta = 6.0f / 29.0f;
		constexpr float kDelta3 = kDelta * kDelta * kDelta;
		return t > kDelta3 ? std::cbrt(t) : t / (3.0f * kDelta * kDelta) + 4.0f / 29.0f;
	}

	float labInvF(float t)
	{
		constexpr float kDelta = 6.0f / 29.0f;
		return t > kDelta ? t * t * t : 3.0f * kDelta * kDelta * (t - 4.0f / 29.0f);
	}

	Lab rgbToLab(float r8, float g8, float b8)
	{
		const float r = srgbToLin(std::clamp(r8 / 255.0f, 0.0f, 1.0f));
		const float g = srgbToLin(std::clamp(g8 / 255.0f, 0.0f, 1.0f));
		const float b = srgbToLin(std::clamp(b8 / 255.0f, 0.0f, 1.0f));
		// sRGB to XYZ (D65 normalized by reference white Xn=0.95047, Yn=1.00000, Zn=1.08883)
		const float x = (0.4124564f * r + 0.3575761f * g + 0.1804375f * b) / 0.95047f;
		const float y = (0.2126729f * r + 0.7151522f * g + 0.0721750f * b);
		const float z = (0.0193339f * r + 0.1191920f * g + 0.9503041f * b) / 1.08883f;
		const float fx = labF(x), fy = labF(y), fz = labF(z);
		return {116.0f * fy - 16.0f, 500.0f * (fx - fy), 200.0f * (fy - fz)};
	}

	std::array<float, 3> labToRgb(Lab c)
	{
		const float fy = (c.L + 16.0f) / 116.0f;
		const float fx = fy + c.a / 500.0f;
		const float fz = fy - c.b / 200.0f;
		const float x = 0.95047f * labInvF(fx);
		const float y = labInvF(fy);
		const float z = 1.08883f * labInvF(fz);
		const float r = 3.2404542f * x - 1.5371385f * y - 0.4985314f * z;
		const float g = -0.9692660f * x + 1.8760108f * y + 0.0415560f * z;
		const float b = 0.0556434f * x - 0.2040259f * y + 1.0572252f * z;
		return {linToSrgb(r) * 255.0f, linToSrgb(g) * 255.0f, linToSrgb(b) * 255.0f};
	}

	struct LabStats {
		bool valid = false;
		Lab mean;
		Lab stddev;
	};

	LabStats computeLabStats(const render::Image& img, const std::array<uint8_t, 256>* pbrLut)
	{
		double sL = 0, sA = 0, sB = 0;
		double qL = 0, qA = 0, qB = 0;
		size_t n = 0;
		for (size_t i = 0; i < img.rgba.size(); i += 4) {
			if (img.rgba[i + 3] < 128)
				continue;
			const float r = pbrLut ? float((*pbrLut)[img.rgba[i]]) : float(img.rgba[i]);
			const float g = pbrLut ? float((*pbrLut)[img.rgba[i + 1]]) : float(img.rgba[i + 1]);
			const float b = pbrLut ? float((*pbrLut)[img.rgba[i + 2]]) : float(img.rgba[i + 2]);
			const Lab c = rgbToLab(r, g, b);
			sL += c.L; sA += c.a; sB += c.b;
			qL += double(c.L) * c.L; qA += double(c.a) * c.a; qB += double(c.b) * c.b;
			++n;
		}
		if (n == 0) {
			// Fallback when an image has all-zero alpha (e.g. non-alpha-tested texture with empty alpha channel).
			for (size_t i = 0; i < img.rgba.size(); i += 4) {
				const float r = pbrLut ? float((*pbrLut)[img.rgba[i]]) : float(img.rgba[i]);
				const float g = pbrLut ? float((*pbrLut)[img.rgba[i + 1]]) : float(img.rgba[i + 1]);
				const float b = pbrLut ? float((*pbrLut)[img.rgba[i + 2]]) : float(img.rgba[i + 2]);
				const Lab c = rgbToLab(r, g, b);
				sL += c.L; sA += c.a; sB += c.b;
				qL += double(c.L) * c.L; qA += double(c.a) * c.a; qB += double(c.b) * c.b;
				++n;
			}
		}
		LabStats st;
		if (n == 0)
			return st;
		const double inv = 1.0 / double(n);
		st.valid = true;
		st.mean = {float(sL * inv), float(sA * inv), float(sB * inv)};
		st.stddev = {
			float(std::sqrt(std::max(0.0, qL * inv - double(st.mean.L) * st.mean.L))),
			float(std::sqrt(std::max(0.0, qA * inv - double(st.mean.a) * st.mean.a))),
			float(std::sqrt(std::max(0.0, qB * inv - double(st.mean.b) * st.mean.b))),
		};
		return st;
	}

	struct MaterialTransfer {
		bool valid = false;
		bool identity = true;
		LabStats van;
		LabStats mod;
	};

	// Applies perceptual CIE Lab transfer from vanilla -> modded material while preserving pure
	// blacks, highlight headroom, and architectural detail.
	Lab applyTransfer(const MaterialTransfer& mt, Lab c)
	{
		if (!mt.valid || mt.identity)
			return c;
		// Luminance: monotonic black-preserving curve mapping van.mean.L -> mod.mean.L.
		const float vL = std::clamp(mt.van.mean.L, 4.0f, 96.0f);
		const float mL = std::clamp(mt.mod.mean.L, 2.0f, 98.0f);
		float outL = c.L;
		if (mL <= vL) {
			const float ratio = std::clamp(mL / vL, 0.22f, 1.0f);
			outL = c.L * ratio;
		} else {
			const float gamma = std::clamp(std::log(mL / 100.0f) / std::log(vL / 100.0f), 0.35f, 1.0f);
			outL = 100.0f * std::pow(std::clamp(c.L / 100.0f, 0.0f, 1.0f), gamma);
		}
		// Gentle contrast adjustment anchored at outL, faded near black so crevices stay dark.
		const float scaleL = std::clamp(mt.mod.stddev.L / std::max(mt.van.stddev.L, 6.0f), 0.72f, 1.35f);
		const float darkFade = std::clamp(c.L / 18.0f, 0.0f, 1.0f);
		const float deltaL = (outL - mL) * (scaleL - 1.0f) * darkFade;
		outL = std::clamp(outL + deltaL, 0.0f, 100.0f);

		// Chrominance transfer: shifts hue cleanly even for large color changes (e.g. thatch -> blue slate),
		// damped on near-black shadows/window slits so pure blacks stay neutral.
		const float scaleA = std::clamp(mt.mod.stddev.a / std::max(mt.van.stddev.a, 4.0f), 0.50f, 1.50f);
		const float scaleB = std::clamp(mt.mod.stddev.b / std::max(mt.van.stddev.b, 4.0f), 0.50f, 1.50f);
		const float chromaW = std::clamp(c.L / 14.0f, 0.0f, 1.0f);
		const float targetA = mt.mod.mean.a + (c.a - mt.van.mean.a) * scaleA;
		const float targetB = mt.mod.mean.b + (c.b - mt.van.mean.b) * scaleB;
		const float outA = c.a + (targetA - c.a) * chromaW;
		const float outB = c.b + (targetB - c.b) * chromaW;
		return {outL, outA, outB};
	}

	// Shared thread-safe cache of vanilla->modded MaterialTransfer entries keyed by moddedPath.
	class MaterialTransferCache {
	public:
		MaterialTransferCache(const vfs::AssetSource& assets, const std::array<uint8_t, 256>& pbrLut) : assets_(assets), pbrLut_(pbrLut) {}

		std::shared_ptr<const MaterialTransfer> get(const std::string& moddedPath)
		{
			if (moddedPath.empty())
				return nullptr;
			{
				std::lock_guard lock(mutex_);
				if (auto it = cache_.find(moddedPath); it != cache_.end())
					return it->second;
			}
			auto mt = std::make_shared<MaterialTransfer>();
			const bool isPbr = nif::isPbrTexture(moddedPath);
			const std::string vanPath = nonPbrPath(moddedPath);

			std::optional<std::vector<uint8_t>> modBytes = assets_.read(moddedPath);
			if (modBytes) {
				auto modImg = render::loadDds(*modBytes, kStatsMaxDim);
				if (modImg) {
					mt->mod = computeLabStats(*modImg, isPbr ? &pbrLut_ : nullptr);
				}
			}

			// Lowest-priority copy of vanPath is the vanilla / base-mod texture that the shipped
			// LOD sheet was originally authored from.
			std::vector<uint8_t> lowestBytes;
			size_t copies = 0;
			assets_.forEachCopy(vanPath, [&](const std::vector<uint8_t>& b) {
				lowestBytes = b;
				++copies;
			});

			if (!isPbr && copies <= 1 && mt->mod.valid) {
				// Single copy only and non-PBR: active texture IS the original texture.
				mt->van = mt->mod;
				mt->valid = true;
				mt->identity = true;
			} else if (mt->mod.valid && !lowestBytes.empty()) {
				if (!isPbr && modBytes && lowestBytes == *modBytes) {
					mt->van = mt->mod;
					mt->valid = true;
					mt->identity = true;
				} else if (auto vanImg = render::loadDds(lowestBytes, kStatsMaxDim)) {
					mt->van = computeLabStats(*vanImg, nullptr);
					if (mt->van.valid) {
						mt->valid = true;
						const float diff = std::abs(mt->mod.mean.L - mt->van.mean.L) +
							std::abs(mt->mod.mean.a - mt->van.mean.a) + std::abs(mt->mod.mean.b - mt->van.mean.b) +
							std::abs(mt->mod.stddev.L - mt->van.stddev.L);
						mt->identity = diff < 0.75f;
					}
				}
			} else if (mt->mod.valid && isPbr) {
				// PBR-only texture with no vanilla twin: cannot know vanilla baseline, keep shipped.
				mt->van = mt->mod;
				mt->valid = true;
				mt->identity = true;
			}

			std::lock_guard lock(mutex_);
			return cache_.try_emplace(moddedPath, std::move(mt)).first->second;
		}

	private:
		const vfs::AssetSource& assets_;
		std::array<uint8_t, 256> pbrLut_;
		std::mutex mutex_;
		std::unordered_map<std::string, std::shared_ptr<const MaterialTransfer>> cache_;
	};

	// --- Lightweight BVH over full model triangles (material ID classification only) ---

	struct FullTri {
		Vec3 p0, e1, e2;
		Vec3 geomN;
		uint32_t matIdx = 0;
		bool doubleSided = false;
		Aabb box;
		Vec3 centroid;
	};

	struct BvhNode {
		Aabb box;
		uint32_t left = 0;
		uint32_t count = 0;
	};

	struct FullMatBvh {
		std::vector<std::string> matPaths;  // unique non-LOD diffuse paths on this full model
		std::vector<FullTri> tris;
		std::vector<BvhNode> nodes;
		Aabb bounds;

		void build()
		{
			bounds = Aabb{};
			for (const auto& t : tris)
				bounds.grow(t.box);
			if (tris.empty())
				return;
			nodes.reserve(tris.size() * 2);
			nodes.push_back({});
			buildNode(0, 0, static_cast<uint32_t>(tris.size()));
		}

		struct Hit {
			bool valid = false;
			uint32_t matIdx = 0;
			float dist = FLT_MAX;
		};

		// Tight normal-aligned cage raycast: origin = P + N * R, dir = -N, t in [0, 2*R], centerT = R.
		Hit raycast(Vec3 origin, Vec3 dir, float tMax, float centerT, Vec3 refN) const
		{
			Hit best;
			if (nodes.empty())
				return best;
			const Vec3 invDir{
				std::abs(dir.x) > 1e-12f ? 1.0f / dir.x : (dir.x >= 0 ? 1e12f : -1e12f),
				std::abs(dir.y) > 1e-12f ? 1.0f / dir.y : (dir.y >= 0 ? 1e12f : -1e12f),
				std::abs(dir.z) > 1e-12f ? 1.0f / dir.z : (dir.z >= 0 ? 1e12f : -1e12f),
			};
			float bestMetric = FLT_MAX;
			uint32_t stack[64];
			int sp = 0;
			stack[sp++] = 0;
			while (sp > 0) {
				const BvhNode& node = nodes[stack[--sp]];
				if (!hitBox(node.box, origin, invDir, tMax))
					continue;
				if (node.count > 0) {
					for (uint32_t i = node.left; i < node.left + node.count; ++i) {
						const FullTri& tr = tris[i];
						const float rawDot = dot(tr.geomN, refN);
						const float nd = tr.doubleSided ? std::abs(rawDot) : rawDot;
						if (nd < 0.35f)
							continue;
						const Vec3 h = cross(dir, tr.e2);
						const float a = dot(tr.e1, h);
						if (std::abs(a) < 1e-10f)
							continue;
						const float f = 1.0f / a;
						const Vec3 s = origin - tr.p0;
						const float u = f * dot(s, h);
						if (u < -1e-4f || u > 1.0001f)
							continue;
						const Vec3 q = cross(s, tr.e1);
						const float v = f * dot(dir, q);
						if (v < -1e-4f || u + v > 1.0001f)
							continue;
						const float t = f * dot(tr.e2, q);
						if (t < 0.0f || t > tMax)
							continue;
						const float delta = t - centerT;
						const float metric = std::abs(delta) + (delta > 2.0f ? 2.0f : 0.0f);
						if (metric >= bestMetric)
							continue;
						bestMetric = metric;
						best = {true, tr.matIdx, std::abs(delta)};
					}
				} else {
					const uint32_t c0 = node.left, c1 = node.left + 1;
					if (sp + 2 <= 64) {
						stack[sp++] = c0;
						stack[sp++] = c1;
					}
				}
			}
			return best;
		}

	private:
		void buildNode(uint32_t nodeIdx, uint32_t start, uint32_t count)
		{
			Aabb box, cbox;
			for (uint32_t i = start; i < start + count; ++i) {
				box.grow(tris[i].box);
				cbox.grow(tris[i].centroid);
			}
			nodes[nodeIdx].box = box;
			if (count <= 4) {
				nodes[nodeIdx].left = start;
				nodes[nodeIdx].count = count;
				return;
			}
			const Vec3 ext = cbox.hi - cbox.lo;
			int axis = 0;
			if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
			else if (ext.z > ext.x && ext.z > ext.y) axis = 2;
			const float axisExt = axis == 0 ? ext.x : axis == 1 ? ext.y : ext.z;
			if (axisExt < 1e-6f) {
				nodes[nodeIdx].left = start;
				nodes[nodeIdx].count = count;
				return;
			}
			const float mid = (axis == 0 ? (cbox.lo.x + cbox.hi.x) : axis == 1 ? (cbox.lo.y + cbox.hi.y) : (cbox.lo.z + cbox.hi.z)) * 0.5f;
			auto it = std::partition(tris.begin() + start, tris.begin() + start + count, [&](const FullTri& t) {
				const float c = axis == 0 ? t.centroid.x : axis == 1 ? t.centroid.y : t.centroid.z;
				return c < mid;
			});
			uint32_t leftCount = static_cast<uint32_t>(it - (tris.begin() + start));
			if (leftCount == 0 || leftCount == count)
				leftCount = count / 2;
			const uint32_t leftChild = static_cast<uint32_t>(nodes.size());
			nodes[nodeIdx].left = leftChild;
			nodes[nodeIdx].count = 0;
			nodes.push_back({});
			nodes.push_back({});
			buildNode(leftChild, start, leftCount);
			buildNode(leftChild + 1, start + leftCount, count - leftCount);
		}

		static bool hitBox(const Aabb& b, Vec3 o, Vec3 invD, float tMax)
		{
			float t0 = 0.0f, t1 = tMax;
			const float lo[3] = {b.lo.x, b.lo.y, b.lo.z};
			const float hi[3] = {b.hi.x, b.hi.y, b.hi.z};
			const float org[3] = {o.x, o.y, o.z};
			const float inv[3] = {invD.x, invD.y, invD.z};
			for (int a = 0; a < 3; ++a) {
				float nearT = (lo[a] - org[a]) * inv[a];
				float farT = (hi[a] - org[a]) * inv[a];
				if (nearT > farT) std::swap(nearT, farT);
				t0 = std::max(t0, nearT);
				t1 = std::min(t1, farT);
				if (t1 < t0) return false;
			}
			return true;
		}
	};

	void applySwapsToFull(std::vector<nif::Mesh>& full, std::span<const TextureSwap> swaps, const vfs::AssetSource& assets)
	{
		if (swaps.empty())
			return;
		const bool fullIsPbr = std::ranges::any_of(full, [](const nif::Mesh& m) { return nif::isPbrTexture(m.material.textures[0]); });
		for (auto& m : full) {
			for (const auto& s : swaps) {
				if (s.diffuse.empty() || !iequals(s.shape, m.name))
					continue;
				std::string diff = s.diffuse;
				if (fullIsPbr && !nif::isPbrTexture(diff)) {
					const std::string pbr = pbrCounterpart(texturesPath(diff));
					if (!pbr.empty() && assets.stamp(pbr))
						diff = pbr;
				}
				m.material.textures[0] = std::move(diff);
				break;
			}
		}
	}

	std::optional<std::vector<nif::Mesh>> loadPreparedFull(const std::string& fullModel, std::span<const TextureSwap> swaps,
		const vfs::AssetSource& assets, const PbrPatcher* pbr)
	{
		auto bytes = assets.read(fullModel);
		if (!bytes)
			return std::nullopt;
		auto meshes = nif::readMeshes(*bytes);
		if (!meshes)
			return std::nullopt;
		keepSolidShapes(*meshes);
		dropGroundBlend(*meshes);
		if (meshes->empty())
			return std::nullopt;
		if (pbr)
			pbr->apply(*meshes, fullModel, &assets);
		applySwapsToFull(*meshes, swaps, assets);
		return meshes;
	}

	std::shared_ptr<FullMatBvh> buildFullMatBvh(const std::vector<nif::Mesh>& fullMeshes)
	{
		auto bvh = std::make_shared<FullMatBvh>();
		std::unordered_map<std::string, uint32_t> matIndex;
		for (const auto& m : fullMeshes) {
			if (m.positions.empty() || m.triangles.empty())
				continue;
			const std::string diffPath = texturesPath(m.material.textures[0]);
			// Skip LOD-proxy textures so only real full-res architecture/landscape/clutter textures vote.
			if (diffPath.empty() || isLodTexture(diffPath))
				continue;
			uint32_t matIdx = 0;
			if (auto it = matIndex.find(diffPath); it != matIndex.end()) {
				matIdx = it->second;
			} else {
				matIdx = static_cast<uint32_t>(bvh->matPaths.size());
				matIndex[diffPath] = matIdx;
				bvh->matPaths.push_back(diffPath);
			}
			const bool dbl = (m.material.flags2 & kSlsf2DoubleSided) != 0;
			for (const auto& tri : m.triangles) {
				if (tri[0] >= m.positions.size() || tri[1] >= m.positions.size() || tri[2] >= m.positions.size())
					continue;
				const Vec3 p0 = toVec3(m.positions[tri[0]]);
				const Vec3 p1 = toVec3(m.positions[tri[1]]);
				const Vec3 p2 = toVec3(m.positions[tri[2]]);
				const Vec3 e1 = p1 - p0, e2 = p2 - p0;
				const Vec3 cr = cross(e1, e2);
				if (lenSq(cr) < 1e-10f)
					continue;
				FullTri ft;
				ft.p0 = p0;
				ft.e1 = e1;
				ft.e2 = e2;
				ft.geomN = normalize(cr);
				ft.matIdx = matIdx;
				ft.doubleSided = dbl;
				ft.box.grow(p0);
				ft.box.grow(p1);
				ft.box.grow(p2);
				ft.centroid = (p0 + p1 + p2) * (1.0f / 3.0f);
				bvh->tris.push_back(ft);
			}
		}
		bvh->build();
		return bvh;
	}

	float edge2d(Vec2 a, Vec2 b, Vec2 p) { return (p.x - a.x) * (b.y - a.y) - (p.y - a.y) * (b.x - a.x); }

	// Fast separable box blur on a 2D float grid (radius r, 2 passes -> smooth Gaussian-like spatial prior).
	void blurGrid(std::vector<float>& grid, uint32_t W, uint32_t H, int radius)
	{
		if (radius <= 0 || W == 0 || H == 0)
			return;
		std::vector<float> tmp(grid.size(), 0.0f);
		for (int pass = 0; pass < 2; ++pass) {
			// Horizontal
			for (uint32_t y = 0; y < H; ++y) {
				const float* row = &grid[size_t(y) * W];
				float* out = &tmp[size_t(y) * W];
				double acc = 0;
				int cnt = 0;
				const int rMax = std::min(radius, int(W) - 1);
				for (int x = 0; x <= rMax; ++x) { acc += row[x]; ++cnt; }
				for (int x = 0; x < int(W); ++x) {
					out[x] = float(acc / std::max(cnt, 1));
					if (x - radius >= 0) { acc -= row[x - radius]; --cnt; }
					if (x + radius + 1 < int(W)) { acc += row[x + radius + 1]; ++cnt; }
				}
			}
			// Vertical
			for (uint32_t x = 0; x < W; ++x) {
				double acc = 0;
				int cnt = 0;
				const int rMax = std::min(radius, int(H) - 1);
				for (int y = 0; y <= rMax; ++y) { acc += tmp[size_t(y) * W + x]; ++cnt; }
				for (int y = 0; y < int(H); ++y) {
					grid[size_t(y) * W + x] = float(acc / std::max(cnt, 1));
					if (y - radius >= 0) { acc -= tmp[size_t(y - radius) * W + x]; --cnt; }
					if (y + radius + 1 < int(H)) { acc += tmp[size_t(y + radius + 1) * W + x]; ++cnt; }
				}
			}
		}
	}

	// Precomputes per-pixel Lab and 3x3 smoothed Lab of the shipped LOD texture (ignoring transparent cutout pixels).
	void computeShippedLab(const render::Image& img, std::vector<Lab>& rawLab, std::vector<Lab>& smoothLab)
	{
		const uint32_t W = img.width, H = img.height;
		rawLab.resize(size_t(W) * H);
		smoothLab.resize(size_t(W) * H);
		for (uint32_t y = 0; y < H; ++y)
			for (uint32_t x = 0; x < W; ++x) {
				const uint8_t* p = img.at(x, y);
				rawLab[size_t(y) * W + x] = rgbToLab(float(p[0]), float(p[1]), float(p[2]));
			}
		for (int y = 0; y < int(H); ++y) {
			for (int x = 0; x < int(W); ++x) {
				float sL = 0, sA = 0, sB = 0;
				int cnt = 0;
				for (int dy = -2; dy <= 2; ++dy) {
					const int ny = std::clamp(y + dy, 0, int(H) - 1);
					for (int dx = -2; dx <= 2; ++dx) {
						const int nx = std::clamp(x + dx, 0, int(W) - 1);
						if (img.at(uint32_t(nx), uint32_t(ny))[3] < 128)
							continue;
						const Lab& c = rawLab[size_t(ny) * W + nx];
						sL += c.L; sA += c.a; sB += c.b;
						++cnt;
					}
				}
				if (cnt > 0)
					smoothLab[size_t(y) * W + x] = {sL / cnt, sA / cnt, sB / cnt};
				else
					smoothLab[size_t(y) * W + x] = rawLab[size_t(y) * W + x];
			}
		}
	}

	float labColorDistSq(Lab a, const LabStats& van)
	{
		const float dL = a.L - van.mean.L;
		const float da = a.a - van.mean.a;
		const float db = a.b - van.mean.b;
		const float varL = van.stddev.L * van.stddev.L + 120.0f;
		const float varA = van.stddev.a * van.stddev.a + 45.0f;
		const float varB = van.stddev.b * van.stddev.b + 45.0f;
		return (dL * dL) / varL * 0.65f + (da * da) / varA + (db * db) / varB;
	}

	struct SheetVoteState {
		uint32_t W = 0, H = 0;
		const render::Image* shipped = nullptr;
		const std::vector<Lab>* smoothLab = nullptr;
		std::unordered_map<std::string, uint32_t> pathToId;
		std::vector<std::string> paths;
		std::vector<std::shared_ptr<const MaterialTransfer>> transfers;
		std::vector<double> totalHitWeight;
		std::vector<double> pairPresenceWeight;
		// Per-pixel top winning material vote (compact: avoids W*H*K memory before filtering K).
		std::vector<int32_t> bestMat;
		std::vector<float> bestWeight;

		SheetVoteState(uint32_t w, uint32_t h, const render::Image& sh, const std::vector<Lab>& sm) :
			W(w), H(h), shipped(&sh), smoothLab(&sm), bestMat(size_t(w) * h, -1), bestWeight(size_t(w) * h, 0.0f) {}

		uint32_t internMat(const std::string& path, MaterialTransferCache& mtCache)
		{
			if (auto it = pathToId.find(path); it != pathToId.end())
				return it->second;
			const uint32_t id = static_cast<uint32_t>(paths.size());
			pathToId[path] = id;
			paths.push_back(path);
			transfers.push_back(mtCache.get(path));
			totalHitWeight.push_back(0.0);
			pairPresenceWeight.push_back(0.0);
			return id;
		}
	};

	void accumulatePairVotes(SheetVoteState& state, const std::vector<nif::Mesh>& lodMeshes, std::string_view dest,
		const FullMatBvh& fullBvh, const Aabb& lodBox, int lodRank, MaterialTransferCache& mtCache)
	{
		// Intern all full materials on this aligned pair so even unhit regions of the sheet can
		// recognize their vanilla texture family via color affinity.
		std::vector<uint32_t> bvhToGlobal(fullBvh.matPaths.size());
		for (size_t i = 0; i < fullBvh.matPaths.size(); ++i) {
			const uint32_t gid = state.internMat(fullBvh.matPaths[i], mtCache);
			bvhToGlobal[i] = gid;
			state.pairPresenceWeight[gid] += 1.0;
		}

		const uint32_t W = state.W, H = state.H;
		const float fw = float(W), fh = float(H);
		const float rayRadius = std::clamp(0.10f * lodBox.diag(), 16.0f, 64.0f);
		const float rankWeight = lodRank == 0 ? 1.5f : lodRank == 1 ? 1.2f : 1.0f;

		auto wrapCoord = [](int v, int m) -> uint32_t {
			v %= m;
			return uint32_t(v < 0 ? v + m : v);
		};

		for (const auto& m : lodMeshes) {
			if (texturesPath(m.material.textures[0]) != dest || m.uvs.size() != m.positions.size() || m.triangles.empty())
				continue;
			const bool hasN = m.normals.size() == m.positions.size();
			const auto& uvScale = m.material.uvScale;
			const auto& uvOff = m.material.uvOffset;
			for (const auto& tri : m.triangles) {
				if (tri[0] >= m.positions.size() || tri[1] >= m.positions.size() || tri[2] >= m.positions.size())
					continue;
				const Vec3 p0 = toVec3(m.positions[tri[0]]);
				const Vec3 p1 = toVec3(m.positions[tri[1]]);
				const Vec3 p2 = toVec3(m.positions[tri[2]]);
				const Vec3 cr = cross(p1 - p0, p2 - p0);
				if (lenSq(cr) < 1e-10f)
					continue;
				const Vec3 geomN = normalize(cr);
				const Vec3 n0 = hasN ? normalize(toVec3(m.normals[tri[0]])) : geomN;
				const Vec3 n1 = hasN ? normalize(toVec3(m.normals[tri[1]])) : geomN;
				const Vec3 n2 = hasN ? normalize(toVec3(m.normals[tri[2]])) : geomN;

				const Vec2 uv0{m.uvs[tri[0]][0] * uvScale[0] + uvOff[0], m.uvs[tri[0]][1] * uvScale[1] + uvOff[1]};
				const Vec2 uv1{m.uvs[tri[1]][0] * uvScale[0] + uvOff[0], m.uvs[tri[1]][1] * uvScale[1] + uvOff[1]};
				const Vec2 uv2{m.uvs[tri[2]][0] * uvScale[0] + uvOff[0], m.uvs[tri[2]][1] * uvScale[1] + uvOff[1]};
				if (!std::isfinite(uv0.x) || !std::isfinite(uv0.y) || !std::isfinite(uv1.x) || !std::isfinite(uv1.y) || !std::isfinite(uv2.x) || !std::isfinite(uv2.y))
					continue;

				const Vec2 s0{uv0.x * fw, uv0.y * fh};
				const Vec2 s1{uv1.x * fw, uv1.y * fh};
				const Vec2 s2{uv2.x * fw, uv2.y * fh};
				const float area2 = edge2d(s0, s1, s2);
				if (std::abs(area2) * 0.5f < 0.25f)
					continue;

				const float minU = std::min({uv0.x, uv1.x, uv2.x}), maxU = std::max({uv0.x, uv1.x, uv2.x});
				const float minV = std::min({uv0.y, uv1.y, uv2.y}), maxV = std::max({uv0.y, uv1.y, uv2.y});
				if (maxU - minU > 4.2f || maxV - minV > 4.2f)
					continue;

				const int x0 = int(std::floor(std::min({s0.x, s1.x, s2.x})));
				const int x1 = int(std::ceil(std::max({s0.x, s1.x, s2.x})));
				const int y0 = int(std::floor(std::min({s0.y, s1.y, s2.y})));
				const int y1 = int(std::ceil(std::max({s0.y, s1.y, s2.y})));
				const float invArea = 1.0f / area2;

				// Step by 2px for large triangles (spatial prior is blurred at radius ~14px anyway).
				const int step = (x1 - x0 > 12 && y1 - y0 > 12) ? 2 : 1;
				for (int py = y0; py <= y1; py += step) {
					for (int px = x0; px <= x1; px += step) {
						const Vec2 pt{float(px) + 0.5f, float(py) + 0.5f};
						const float w0 = edge2d(s1, s2, pt) * invArea;
						const float w1 = edge2d(s2, s0, pt) * invArea;
						const float w2 = edge2d(s0, s1, pt) * invArea;
						if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
							continue;
						const uint32_t wx = wrapCoord(px, int(W));
						const uint32_t wy = wrapCoord(py, int(H));
						if (state.shipped->at(wx, wy)[3] < 128)
							continue;  // transparent cutout pixel

						const Vec3 P = p0 * w0 + p1 * w1 + p2 * w2;
						const Vec3 N = normalize(n0 * w0 + n1 * w1 + n2 * w2);
						const auto hit = fullBvh.raycast(P + N * rayRadius, N * -1.0f, rayRadius * 2.0f, rayRadius, N);
						if (!hit.valid)
							continue;
						const uint32_t gid = bvhToGlobal[hit.matIdx];
						const auto& mt = state.transfers[gid];
						if (!mt || !mt->valid)
							continue;
						const size_t idx = size_t(wy) * W + wx;
						// Consistency with shipped vanilla color filters out misaligned rays hitting wrong submeshes.
						const float colorFit = std::exp(-0.5f * labColorDistSq((*state.smoothLab)[idx], mt->van));
						const float vote = rankWeight * colorFit / (1.0f + hit.dist * 0.06f);
						state.totalHitWeight[gid] += double(vote);
						if (vote > state.bestWeight[idx]) {
							state.bestWeight[idx] = vote;
							state.bestMat[idx] = int32_t(gid);
						}
					}
				}
			}
		}
	}

	// Re-tones the shipped LOD texture using edge-aware spatial + vanilla-color-affinity material blending.
	// Returns true if any pixel was modified (false = all materials identical to vanilla or no valid material).
	bool recolorSheet(render::Image& img, const SheetVoteState& state, const std::vector<Lab>& rawLab, const std::vector<Lab>& smoothLab)
	{
		// Pick up to 12 strongest valid materials present on this sheet (combining ray hits + pair presence).
		struct ActiveMat {
			uint32_t gid = 0;
			const MaterialTransfer* mt = nullptr;
			double rank = 0;
			float globalPrior = 0;
		};
		std::vector<ActiveMat> active;
		double totalRank = 0;
		bool anyNonIdentity = false;
		// Deduplicate materials sharing the same vanilla base texture (e.g. a non-PBR copy and a
		// textures\pbr\ copy used by different variants of the same architecture set): keep the
		// non-identity (modded/PBR) winner so an unpatched variant does not dilute the PBR tone.
		std::unordered_map<std::string, size_t> byVanPath;
		for (uint32_t gid = 0; gid < state.paths.size(); ++gid) {
			const auto& mt = state.transfers[gid];
			if (!mt || !mt->valid)
				continue;
			const double r = state.totalHitWeight[gid] + 0.25 * state.pairPresenceWeight[gid];
			if (r <= 0.0)
				continue;
			const std::string vp = nonPbrPath(state.paths[gid]);
			if (auto it = byVanPath.find(vp); it != byVanPath.end()) {
				auto& cur = active[it->second];
				const bool curChanged = !cur.mt->identity, newChanged = !mt->identity;
				if ((newChanged && !curChanged) || (newChanged == curChanged && r > cur.rank)) {
					cur.gid = gid;
					cur.mt = mt.get();
				}
				cur.rank += r;
			} else {
				byVanPath[vp] = active.size();
				active.push_back({gid, mt.get(), r, 0.0f});
			}
		}
		if (active.empty())
			return false;
		std::ranges::sort(active, [](const ActiveMat& a, const ActiveMat& b) { return a.rank > b.rank; });
		if (active.size() > 12)
			active.resize(12);
		for (const auto& a : active) {
			totalRank += a.rank;
			if (!a.mt->identity)
				anyNonIdentity = true;
		}
		if (!anyNonIdentity)
			return false;  // every material on this sheet matches vanilla -> exact identity
		for (auto& a : active)
			a.globalPrior = float(a.rank / std::max(totalRank, 1e-6));

		const uint32_t W = img.width, H = img.height;
		const size_t N = size_t(W) * H;
		const size_t K = active.size();

		// Build smooth spatial prior grids for each active material (radius ~1/20 of sheet side).
		// Map every gid sharing the same vanilla base path to the deduplicated active slot so
		// spatial votes from both PBR and non-PBR variants reinforce the same UV region.
		std::unordered_map<std::string, size_t> vanToLocal;
		for (size_t k = 0; k < K; ++k)
			vanToLocal[nonPbrPath(state.paths[active[k].gid])] = k;
		std::unordered_map<uint32_t, size_t> gidToLocal;
		for (uint32_t gid = 0; gid < state.paths.size(); ++gid)
			if (auto it = vanToLocal.find(nonPbrPath(state.paths[gid])); it != vanToLocal.end())
				gidToLocal[gid] = it->second;

		std::vector<std::vector<float>> spatial(K, std::vector<float>(N, 0.0f));
		for (size_t i = 0; i < N; ++i) {
			if (state.bestMat[i] < 0)
				continue;
			if (auto it = gidToLocal.find(uint32_t(state.bestMat[i])); it != gidToLocal.end())
				spatial[it->second][i] = state.bestWeight[i];
		}
		const int blurR = std::clamp(int(std::max(W, H) / 18), 6, 24);
		for (size_t k = 0; k < K; ++k)
			blurGrid(spatial[k], W, H, blurR);

		// Re-tone every opaque pixel cleanly using soft spatial + vanilla-color-affinity weights.
		std::vector<float> weights(K);
		for (size_t i = 0; i < N; ++i) {
			uint8_t* p = &img.rgba[i * 4];
			if (p[3] < 128)
				continue;  // preserve transparent cutouts (e.g. stonewall01mixlod) verbatim
			float sumW = 0.0f;
			for (size_t k = 0; k < K; ++k) {
				const float distSq = labColorDistSq(smoothLab[i], active[k].mt->van);
				const float colorAffinity = std::exp(-0.55f * distSq);
				const float sp = spatial[k][i];
				const float w = (sp * 6.0f + 0.08f * active[k].globalPrior) * (colorAffinity + 0.02f);
				weights[k] = w;
				sumW += w;
			}
			if (sumW <= 1e-12f)
				continue;
			const float invW = 1.0f / sumW;
			Lab outLab{0, 0, 0};
			for (size_t k = 0; k < K; ++k) {
				const float wk = weights[k] * invW;
				if (wk < 1e-4f)
					continue;
				const Lab tr = applyTransfer(*active[k].mt, rawLab[i]);
				outLab.L += tr.L * wk;
				outLab.a += tr.a * wk;
				outLab.b += tr.b * wk;
			}
			const auto rgb = labToRgb(outLab);
			p[0] = static_cast<uint8_t>(std::clamp(std::lround(rgb[0]), 0l, 255l));
			p[1] = static_cast<uint8_t>(std::clamp(std::lround(rgb[1]), 0l, 255l));
			p[2] = static_cast<uint8_t>(std::clamp(std::lround(rgb[2]), 0l, 255l));
		}
		return true;
	}

	struct BakedManifest {
		std::string header;
		bool current = false;
		std::map<std::string, uint64_t> entries;
	};

	std::string bakedManifestHeader(const PbrLodTone& tone, uint32_t maxSize)
	{
		return std::format("baked {} max {} tone {}", kBakeAlgoVersion, maxSize, pbrLodToneTag(tone));
	}

	std::optional<BakedManifest> readBakedManifest(const fs::path& out, const std::string* expectedHeader = nullptr)
	{
		std::ifstream in(out / "lodlite" / "baked.manifest");
		std::string line;
		if (!std::getline(in, line) || !line.starts_with("baked "))
			return std::nullopt;
		BakedManifest m;
		m.header = line;
		m.current = !expectedHeader || line == *expectedHeader;
		while (std::getline(in, line)) {
			std::istringstream s(line);
			uint64_t key = 0;
			std::string dest;
			if (s >> std::hex >> key && std::getline(s >> std::ws, dest))
				m.entries[dest] = key;
		}
		return m;
	}

	void writeBakedManifest(const fs::path& out, const std::string& header, const std::map<std::string, uint64_t>& entries)
	{
		std::string text = header + "\n";
		for (const auto& [dest, key] : entries)
			std::format_to(std::back_inserter(text), "{:016x} {}\n", key, dest);
		replaceFile(out / "lodlite" / "baked.manifest", text);
	}

}

void BakedPairIndex::ensureBuilt(const world::WorldModel& model, const LodModelIndex& lodModels, const vfs::AssetSource& assets, unsigned threads)
{
	std::lock_guard lock(mutex_);
	if (built_)
		return;

	struct Candidate {
		std::string lodPath;
		std::string fullModel;
		std::vector<TextureSwap> swaps;
		uint64_t swapsHash = 0;
	};
	std::vector<std::pair<uint32_t, const world::BaseObject*>> bases;
	bases.reserve(model.bases.size());
	for (const auto& [id, b] : model.bases) {
		if (b.model.empty())
			continue;
		if (b.kind != world::BaseKind::Static && b.kind != world::BaseKind::MovableStatic &&
			b.kind != world::BaseKind::Activator && b.kind != world::BaseKind::Furniture)
			continue;
		bases.emplace_back(id, &b);
	}
	std::ranges::sort(bases, {}, [&](const auto& e) { return std::pair(model.formKeys.of(e.first), e.first); });

	std::vector<Candidate> candidates;
	std::set<std::string> uniqueLodPaths;
	std::set<std::tuple<std::string, std::string, uint64_t>> seenPairs;
	for (const auto& [_, b] : bases) {
		const std::string fullModel = meshesPath(b->model);
		if (fullModel.empty() || !assets.stamp(fullModel))
			continue;
		std::vector<std::string> lodPaths;
		auto addLod = [&](const std::string& raw) {
			if (raw.empty())
				return;
			const std::string lp = meshesPath(raw);
			if (!lp.empty() && assets.stamp(lp) && std::ranges::find(lodPaths, lp) == lodPaths.end())
				lodPaths.push_back(lp);
		};
		for (int l = 0; l < 4; ++l)
			addLod(b->lod[l]);
		for (int l = 0; l < 3; ++l)
			for (const auto& p : lodModels.findAll(b->model, l, assets))
				addLod(p);
		if (lodPaths.empty())
			continue;
		auto swaps = textureSwaps(model, *b);
		Fnv sh;
		for (const auto& s : swaps)
			sh.str(s.shape).str(s.diffuse).str(s.normal);
		const uint64_t sHash = swaps.empty() ? 0 : sh.h;
		for (const auto& lp : lodPaths) {
			if (!seenPairs.insert({lp, fullModel, sHash}).second)
				continue;
			uniqueLodPaths.insert(lp);
			candidates.push_back({lp, fullModel, swaps, sHash});
		}
	}

	const std::vector<std::string> lodList(uniqueLodPaths.begin(), uniqueLodPaths.end());
	std::vector<std::vector<std::string>> destsByLod(lodList.size());
	parallelFor(lodList.size(), threadCount(threads), [&](size_t i) {
		const auto bytes = assets.read(lodList[i]);
		if (!bytes)
			return;
		const auto meshes = nif::readMeshes(*bytes);
		if (!meshes)
			return;
		std::set<std::string> dests;
		for (const auto& m : *meshes) {
			if (m.uvs.empty() || m.triangles.empty())
				continue;
			const std::string d = texturesPath(m.material.textures[0]);
			if (isBakeableLodTexture(d))
				dests.insert(d);
		}
		destsByLod[i].assign(dests.begin(), dests.end());
	});
	std::unordered_map<std::string, size_t> lodIdx;
	lodIdx.reserve(lodList.size());
	for (size_t i = 0; i < lodList.size(); ++i)
		lodIdx[lodList[i]] = i;

	for (auto& c : candidates) {
		const auto it = lodIdx.find(c.lodPath);
		if (it == lodIdx.end())
			continue;
		const int rank = lodRankOf(c.lodPath);
		for (const std::string& dest : destsByLod[it->second])
			byDest_[dest].push_back({c.lodPath, c.fullModel, c.swaps, rank, c.swapsHash});
	}
	for (auto& [dest, vec] : byDest_) {
		std::ranges::sort(vec, [](const BakeSourcePair& a, const BakeSourcePair& b) {
			return std::tie(a.lodRank, a.lodPath, a.fullModel, a.swapsHash) < std::tie(b.lodRank, b.lodPath, b.fullModel, b.swapsHash);
		});
	}
	built_ = true;
}

const std::vector<BakeSourcePair>* BakedPairIndex::pairsFor(std::string_view dest) const
{
	const auto it = byDest_.find(dest);
	return it == byDest_.end() ? nullptr : &it->second;
}

bool bakedLodTexturesPresent(const fs::path& out, const PbrLodTone& tone, uint32_t maxSize)
{
	std::error_code ec;
	if (!fs::exists(out / "lodlite" / "baked.manifest", ec))
		return true;
	const std::string header = bakedManifestHeader(tone, maxSize);
	const auto m = readBakedManifest(out, &header);
	return m && m->current && std::ranges::all_of(m->entries, [&](const auto& e) {
		return fs::exists(pathBelow(out, bakedLodTexturePath(e.first)), ec);
	});
}

BakedLodTextureStats writeBakedLodTextures(const std::set<std::string>& wanted, const world::WorldModel& model, const LodModelIndex& lodModels,
	const vfs::AssetSource& assets, const PbrPatcher* pbr, const fs::path& out, render::Gpu* gpu, unsigned threads,
	const PbrLodTone& tone, BakedPairIndex* pairIndex, const vfs::AssetSource* untrackedAssets, uint32_t maxSize)
{
	BakedLodTextureStats st;
	const std::string header = bakedManifestHeader(tone, maxSize);
	const auto parsed = readBakedManifest(out, &header);
	const bool manifestCurrent = parsed && parsed->current;
	const auto& old = parsed ? parsed->entries : std::map<std::string, uint64_t>{};

	std::set<std::string> all = wanted;
	for (const auto& [dest, _] : old)
		all.insert(dest);
	if (all.empty())
		return st;

	const vfs::AssetSource& rawAssets = untrackedAssets ? *untrackedAssets : assets;
	BakedPairIndex localIndex;
	BakedPairIndex& index = pairIndex ? *pairIndex : localIndex;
	index.ensureBuilt(model, lodModels, rawAssets, threads);

	const std::array<uint8_t, 256> pbrLut = pbrLodLut(tone);
	const uint64_t pbrKey = pbr ? pbr->key() : uint64_t{0};

	std::mutex fullKeyMutex;
	std::map<std::tuple<std::string, uint64_t, bool>, uint64_t> fullKeyCache;
	auto fullModelInputKey = [&](const BakeSourcePair& pair, const vfs::AssetSource& srcAssets, bool track) -> uint64_t {
		const auto cacheKey = std::tuple{pair.fullModel, pair.swapsHash, track};
		{
			std::lock_guard lock(fullKeyMutex);
			if (auto it = fullKeyCache.find(cacheKey); it != fullKeyCache.end())
				return it->second;
		}
		Fnv h;
		h.str(pair.fullModel).add(srcAssets.stamp(pair.fullModel)).add(pair.swapsHash);
		if (auto full = loadPreparedFull(pair.fullModel, pair.swaps, srcAssets, pbr)) {
			for (const auto& m : *full) {
				const std::string d = texturesPath(m.material.textures[0]);
				if (d.empty() || isLodTexture(d))
					continue;
				h.str(d).add(srcAssets.stamp(d));
				const std::string vp = nonPbrPath(d);
				if (vp != d)
					h.str(vp).add(srcAssets.copiesStamp(vp));
				else
					h.add(srcAssets.copiesStamp(d));
			}
		}
		std::lock_guard lock(fullKeyMutex);
		return fullKeyCache.try_emplace(cacheKey, h.h).first->second;
	};

	MaterialTransferCache mtCache(rawAssets, pbrLut);
	std::mutex bvhMutex;
	std::map<std::pair<std::string, uint64_t>, std::shared_ptr<FullMatBvh>> bvhCache;
	auto getBvh = [&](const BakeSourcePair& pair) -> std::shared_ptr<FullMatBvh> {
		const auto cacheKey = std::pair{pair.fullModel, pair.swapsHash};
		{
			std::lock_guard lock(bvhMutex);
			if (auto it = bvhCache.find(cacheKey); it != bvhCache.end())
				return it->second;
		}
		std::shared_ptr<FullMatBvh> bvh;
		if (auto full = loadPreparedFull(pair.fullModel, pair.swaps, rawAssets, pbr))
			bvh = buildFullMatBvh(*full);
		std::lock_guard lock(bvhMutex);
		if (bvhCache.size() > 512)
			bvhCache.clear();
		return bvhCache.try_emplace(cacheKey, std::move(bvh)).first->second;
	};

	enum class Outcome { Gone, Unchanged, Written, Failed };
	struct Result {
		Outcome outcome = Outcome::Gone;
		uint64_t key = 0;
		bool ready = false;
		bool fallbackOnly = false;
	};

	const std::vector<std::string> list(all.begin(), all.end());
	std::vector<Result> results(list.size());
	const unsigned workers = std::min(threadCount(threads), 8u);

	parallelFor(list.size(), workers, [&](size_t i) {
		const std::string& dest = list[i];
		const bool isWanted = wanted.contains(dest);
		const vfs::AssetSource& srcAssets = isWanted ? assets : rawAssets;
		Result& res = results[i];
		const fs::path colorPath = pathBelow(out, bakedLodTexturePath(dest));
		std::error_code ec;

		const uint64_t destStamp = srcAssets.stamp(dest);
		if (!destStamp) {
			if (auto o = old.find(dest); o != old.end()) {
				res.key = o->second;
				res.ready = fs::exists(colorPath, ec);
			}
			return;
		}
		const auto* pairs = index.pairsFor(dest);

		Fnv h;
		h.add(kBakeAlgoVersion).str(dest).add(destStamp).add(pbrKey);
		if (pairs) {
			for (const auto& pair : *pairs)
				h.str(pair.lodPath).add(srcAssets.stamp(pair.lodPath)).add(fullModelInputKey(pair, srcAssets, isWanted));
		}
		res.key = h.h;

		if (manifestCurrent) {
			if (auto o = old.find(dest); o != old.end() && o->second == res.key && fs::exists(colorPath, ec)) {
				res.outcome = Outcome::Unchanged;
				res.ready = true;
				return;
			}
		}

		auto shippedBytes = srcAssets.read(dest);
		auto shippedDiff = shippedBytes ? render::loadDds(*shippedBytes, maxSize) : std::nullopt;
		if (!shippedDiff) {
			res.outcome = Outcome::Failed;
			if (auto o = old.find(dest); o != old.end()) {
				res.key = o->second;
				res.ready = fs::exists(colorPath, ec);
			}
			return;
		}
		uint32_t W = shippedDiff->width, H = shippedDiff->height;
		while (W > maxSize || H > maxSize) {
			W = std::max(1u, W / 2);
			H = std::max(1u, H / 2);
		}
		if (W != shippedDiff->width || H != shippedDiff->height)
			shippedDiff = render::resample(*shippedDiff, W, H);

		bool hasCutoutAlpha = false;
		for (size_t k = 3; k < shippedDiff->rgba.size(); k += 4) {
			if (shippedDiff->rgba[k] < 128) {
				hasCutoutAlpha = true;
				break;
			}
		}

		std::vector<Lab> rawLab, smoothLab;
		computeShippedLab(*shippedDiff, rawLab, smoothLab);
		SheetVoteState votes(W, H, *shippedDiff, smoothLab);

		if (pairs) {
			for (const auto& pair : *pairs) {
				const auto lodBytes = srcAssets.read(pair.lodPath);
				if (!lodBytes)
					continue;
				const auto lodMeshes = nif::readMeshes(*lodBytes);
				if (!lodMeshes || lodMeshes->empty())
					continue;
				const Aabb lodBox = meshesAabb(*lodMeshes);
				auto fullBvh = getBvh(pair);
				if (!fullBvh || fullBvh->tris.empty() || !boxesAligned(lodBox, fullBvh->bounds))
					continue;
				accumulatePairVotes(votes, *lodMeshes, dest, *fullBvh, lodBox, pair.lodRank, mtCache);
			}
		}

		const bool changed = recolorSheet(*shippedDiff, votes, rawLab, smoothLab);
		if (!changed)
			res.fallbackOnly = true;

		if (!hasCutoutAlpha) {
			for (size_t k = 3; k < shippedDiff->rgba.size(); k += 4)
				shippedDiff->rgba[k] = 255;
		}

		fs::create_directories(colorPath.parent_path(), ec);
		render::saveDds(*shippedDiff, colorPath, {render::DdsFormat::BC7, hasCutoutAlpha ? 0.5f : 0.0f, /*parallel=*/false}, gpu);
		res.outcome = Outcome::Written;
		res.ready = true;
	});

	std::map<std::string, uint64_t> now;
	for (size_t i = 0; i < list.size(); ++i) {
		const std::string& dest = list[i];
		const Result& r = results[i];
		if (r.ready)
			st.ready.insert(lower(bakedLodTexturePath(dest)));
		if (r.outcome == Outcome::Written) {
			++st.written;
			st.fallbackOnly += r.fallbackOnly ? 1 : 0;
			now[dest] = r.key;
		} else if (r.outcome == Outcome::Unchanged) {
			++st.unchanged;
			now[dest] = r.key;
		} else if (r.outcome == Outcome::Failed) {
			++st.failed;
			st.failedPaths.push_back(dest);
			if (auto o = old.find(dest); o != old.end())
				now[dest] = o->second;
		} else if (auto o = old.find(dest); o != old.end()) {
			now[dest] = o->second;
		}
	}
	writeBakedManifest(out, header, now);
	return st;
}

size_t removeUnusedBakedLodTextures(const fs::path& out, const std::set<std::string>& inUse)
{
	auto m = readBakedManifest(out);
	if (!m)
		return 0;
	const size_t n = std::erase_if(m->entries, [&](const auto& e) {
		if (inUse.contains(lower(bakedLodTexturePath(e.first))))
			return false;
		std::error_code ec;
		fs::remove(pathBelow(out, bakedLodTexturePath(e.first)), ec);
		// Also clean up any legacy _n.dds written by v1 if present.
		const std::string cp = bakedLodTexturePath(e.first);
		const size_t dot = cp.rfind('.');
		if (dot != std::string::npos)
			fs::remove(pathBelow(out, cp.substr(0, dot) + "_n.dds"), ec);
		return true;
	});
	if (n)
		writeBakedManifest(out, m->header, m->entries);
	return n;
}

}
