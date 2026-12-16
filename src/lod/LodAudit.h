#pragma once
// Ground truth for object LOD. A loaded cell shows the full model of every reference; from
// afar, LOD should look like it. The audit checks every reference static LOD should show
// against its full model, independent of any other LOD tool's output:
//  - a visible object with no LOD model leaves a hole in the distance;
//  - a LOD model whose shape differs from the full model (made for another mesh, e.g. vanilla
//    LOD under a replaced mountain) is a different object in the distance and pops on load.
// Shapes are compared in model space: LOD models are authored in their full model's frame.
#include "LodModels.h"
#include "ObjectChunk.h"

#include <map>
#include <memory>

namespace lodlite::lod {

struct AuditConfig {
	int level = 4;                   // the LOD level whose model is checked
	float minVisibleSize = 512;      // world units (bounds diagonal x ref scale): smaller objects without LOD are not holes
	// LOD models are simplified shells: hidden parts (undersides, backs sunk into the ground) are
	// often left out, so the full model is only partly covered by a good LOD model. A LOD model
	// with shapes the full model does not have is the stronger sign of a wrong model.
	float minLodCovered = 0.6f;      // LOD surface near the full model below this: mismatch
	float onModel = 0.9f;            // LOD surface share above which the LOD is the model's own surface (never a mismatch)
	float minFullCovered = 0.35f;    // full surface near the LOD model below this: mismatch, or partial when the LOD is on the model
	float maxLift = 128;             // vertical offsets tried when fitting (world units)
};

// One full model against the LOD model chosen for it.
struct ModelCheck {
	std::string full;            // MODL, meshes-relative
	std::string lod;             // as chosen (empty: none)
	const char* source = "";     // LodModelChoice::source
	bool fullRead = false, lodRead = false;
	float fullSize = 0, lodSize = 0;  // bounds diagonals, model space
	float tolerance = 0;              // distance under which surfaces count as the same
	float fullCovered = 0;  // share of the full model's surface near the LOD model (low: LOD lacks parts)
	float lodCovered = 0;   // share of the LOD model's surface near the full model (low: LOD has shapes the model does not)
	float lift = 0;           // LOD model's vertical offset that fits best (road LOD is authored raised above the terrain)
	float boundsOverlap = 0;  // bounding boxes grown by the tolerance, intersection / union of volumes
	bool solid = false;       // the full model has lit, solid shapes (not only effects, water, sky, markers)
};

// Partial: the LOD model lies on the full model but covers little of it (road cards, LOD that
// leaves out a part); not a wrong model, but where it is visible it shows as a gap.
enum class AuditKind : uint8_t { Ok, Mismatch, Partial, NoLodModel, LodUnreadable, FullUnreadable, Small, NotSolid };
const char* auditKindName(AuditKind k);

// One full model against one LOD model (paths as in MODL / the LOD model choice); fills the
// measures and returns the verdict for a reference too large to skip.
AuditKind checkPair(ModelCheck& c, const vfs::AssetSource& assets, MeshCache& lodMeshes, const AuditConfig& cfg);

struct AuditRef {
	uint32_t id = 0;
	const world::Placement* ref = nullptr;
	const world::BaseObject* base = nullptr;
	const world::Worldspace* world = nullptr;
	AuditKind kind{};
	float size = 0;                     // full model bounds diagonal x ref scale
	const ModelCheck* check = nullptr;
};

struct AuditResult {
	std::vector<AuditRef> refs;                       // by FormID
	std::vector<std::unique_ptr<ModelCheck>> checks;  // one per (full model, LOD model)
	std::map<AuditKind, size_t> counts;
	size_t fullModels = 0;
	double seconds = 0;
};

// Every reference of the world (and its merged child worlds) that static object LOD should show:
// present in every game (Placement::alwaysPresent), a LOD candidate type, not a tree (trees are
// billboards), not a child-world twin of a parent ref.
AuditResult auditWorld(const world::WorldModel& model, uint32_t worldId, const LodModelIndex* lodModels,
	const vfs::AssetSource& assets, MeshCache& lodMeshes, const AuditConfig& cfg);

}
