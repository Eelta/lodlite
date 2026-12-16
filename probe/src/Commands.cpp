#include "Commands.h"

#include "Inspect.h"
#include "Screenshot.h"

namespace Probe
{
	namespace
	{
		std::vector<std::string> Split(const std::string& a_line)
		{
			std::vector<std::string> out;
			std::istringstream       in(a_line);
			for (std::string word; in >> word;) {
				out.push_back(word);
			}
			return out;
		}

		std::string Lower(std::string a_text)
		{
			std::ranges::transform(a_text, a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_text;
		}

		bool Contains(std::string_view a_text, const std::string& a_lowerNeedle)
		{
			return Lower(std::string(a_text)).find(a_lowerNeedle) != std::string::npos;
		}

		float Arg(const std::vector<std::string>& a_args, std::size_t a_index, float a_default)
		{
			return a_index < a_args.size() ? std::stof(a_args[a_index]) : a_default;
		}

		// Every reference in the loaded grid and in the worldspace's persistent cell (persistent refs of an
		// exterior live there, whatever cell they stand in).
		void ForEachLoadedRef(const std::function<void(RE::TESObjectREFR*)>& a_visit)
		{
			std::set<RE::TESObjectREFR*> seen;
			auto visitCell = [&](RE::TESObjectCELL* a_cell) {
				if (!a_cell) {
					return;
				}
				a_cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
					if (a_ref && seen.insert(a_ref).second) {
						a_visit(a_ref);
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			};
			auto* tes = RE::TES::GetSingleton();
			if (tes && tes->interiorCell) {
				visitCell(tes->interiorCell);
			}
			if (tes && tes->gridCells) {
				const auto n = tes->gridCells->length;
				for (std::uint32_t x = 0; x < n; ++x) {
					for (std::uint32_t y = 0; y < n; ++y) {
						visitCell(tes->gridCells->GetCell(x, y));
					}
				}
			}
			if (auto* world = RE::PlayerCharacter::GetSingleton()->GetWorldspace()) {
				visitCell(world->persistentCell);
			}
		}

		json Where()
		{
			json j;
			auto* player = RE::PlayerCharacter::GetSingleton();
			j["player"] = Point(player->GetPosition());
			j["playerAngleZ"] = player->GetAngleZ() * 180.0f / RE::NI_PI;
			if (auto* world = player->GetWorldspace()) {
				j["world"] = world->GetFormEditorID();
				j["worldId"] = Hex(world->GetFormID());
			}
			if (auto* cell = player->GetParentCell()) {
				j["cellId"] = Hex(cell->GetFormID());
				if (cell->IsExteriorCell()) {
					if (auto* xy = cell->GetCoordinates()) {
						j["cell"] = json::array({ xy->cellX, xy->cellY });
					}
				}
			}
			if (auto* tes = RE::TES::GetSingleton()) {
				j["gridCenter"] = json::array({ tes->currentGridX, tes->currentGridY });
				j["gridLength"] = tes->gridCells ? tes->gridCells->length : 0;
			}
			if (auto* camera = RE::PlayerCamera::GetSingleton(); camera && camera->cameraRoot) {
				const auto& world = camera->cameraRoot->world;
				j["camera"] = Point(world.translate);
				const RE::NiPoint3 forward = world.rotate * RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
				j["cameraForward"] = json::array({ forward.x, forward.y, forward.z });
				j["freeCamera"] = camera->IsInFreeCameraMode();
			}
			return j;
		}

		json Refs(const std::vector<std::string>& a_args)
		{
			const std::string plugin = a_args.size() > 1 ? Lower(a_args[1]) : "*";
			const float       radius = Arg(a_args, 2, 1.0e9f);
			const bool        geometry = a_args.size() > 3 && a_args[3] == "geo";
			const auto        origin = RE::PlayerCharacter::GetSingleton()->GetPosition();
			json              list = json::array();
			std::size_t       matched = 0;
			ForEachLoadedRef([&](RE::TESObjectREFR* a_ref) {
				const auto* file = a_ref->GetFile(0);
				if (plugin != "*" && (!file || Lower(std::string(file->GetFilename())) != plugin)) {
					return;
				}
				if (a_ref->GetPosition().GetDistance(origin) > radius) {
					return;
				}
				++matched;
				if (list.size() < 200) {
					list.push_back(DescribeRef(a_ref, geometry));
				}
			});
			return { { "matched", matched }, { "refs", std::move(list) } };
		}

		json Ref(const std::vector<std::string>& a_args)
		{
			if (a_args.size() < 2) {
				return { { "error", "usage: ref <formid hex>" } };
			}
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(static_cast<RE::FormID>(std::stoul(a_args[1], nullptr, 16)));
			if (!ref) {
				return { { "error", "no reference with that id" } };
			}
			return DescribeRef(ref, true);
		}

		json Pick()
		{
			json j;
			if (auto selected = RE::Console::GetSelectedRef()) {
				j["console"] = DescribeRef(selected.get(), true);
			}
			if (const auto* pick = RE::CrosshairPickData::GetSingleton()) {
				if (auto target = pick->target.get()) {
					j["crosshair"] = DescribeRef(target.get(), true);
				}
			}
			return j;
		}

		RE::NiAVObject* WorldRoot()
		{
			return RE::Main::WorldRootNode();
		}

		json Find(const std::vector<std::string>& a_args)
		{
			if (a_args.size() < 2) {
				return { { "error", "usage: find <name part> [max]" } };
			}
			const std::string needle = Lower(a_args[1]);
			const auto        max = static_cast<std::size_t>(Arg(a_args, 2, 40.0f));
			json              list = json::array();
			std::size_t       visited = 0, matched = 0;
			Walk(WorldRoot(), [&](RE::NiAVObject* a_object, int a_depth) {
				++visited;
				if (Contains(a_object->name.c_str(), needle)) {
					++matched;
					if (list.size() < max) {
						auto j = DescribeNode(a_object);
						j["depth"] = a_depth;
						j["parents"] = ParentChain(a_object);
						list.push_back(std::move(j));
					}
				}
				return visited < 2000000;
			});
			return { { "visited", visited }, { "matched", matched }, { "nodes", std::move(list) } };
		}

		json Tree(const std::vector<std::string>& a_args)
		{
			const std::string needle = a_args.size() > 1 ? Lower(a_args[1]) : "";
			const int         maxDepth = static_cast<int>(Arg(a_args, 2, 2.0f));
			RE::NiAVObject*   start = nullptr;
			if (needle.empty() || needle == "/") {
				start = WorldRoot();
			} else {
				Walk(WorldRoot(), [&](RE::NiAVObject* a_object, int) {
					if (!start && Contains(a_object->name.c_str(), needle)) {
						start = a_object;
					}
					return start == nullptr;
				});
			}
			if (!start) {
				return { { "error", "no node with that name" } };
			}
			json        list = json::array();
			std::size_t total = 0;
			Walk(start, [&](RE::NiAVObject* a_object, int a_depth) {
				++total;
				if (list.size() < 400) {
					auto j = DescribeNode(a_object);
					j["depth"] = a_depth;
					list.push_back(std::move(j));
				}
				return a_depth < maxDepth;
			});
			return { { "parents", ParentChain(start) }, { "shown", list.size() }, { "nodes", std::move(list) } };
		}

		json Console(const std::string& a_line)
		{
			const auto  space = a_line.find(' ');
			std::string command = space == std::string::npos ? "" : a_line.substr(space + 1);
			if (command.empty()) {
				return { { "error", "usage: console <command>" } };
			}
			auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::Script>();
			auto* script = factory ? factory->Create() : nullptr;
			if (!script) {
				return { { "error", "cannot create a script" } };
			}
			script->SetCommand(command);
			script->CompileAndRun(RE::Console::GetSelectedRef().get());
			delete script;
			return { { "ran", command } };
		}

		RE::FreeCameraState* FreeCamera()
		{
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!camera || !camera->IsInFreeCameraMode()) {
				return nullptr;
			}
			return static_cast<RE::FreeCameraState*>(camera->currentState.get());
		}

		// cam <x> <y> <z> [pitch yaw] in degrees; enters the free camera (tfc) first if needed.
		json Camera(const std::vector<std::string>& a_args)
		{
			auto* camera = RE::PlayerCamera::GetSingleton();
			if (!camera->IsInFreeCameraMode()) {
				camera->ToggleFreeCameraMode(false);
			}
			auto* state = FreeCamera();
			if (!state) {
				return { { "error", "not in free camera yet: send the command again next frame" } };
			}
			if (a_args.size() >= 4) {
				state->translation = { Arg(a_args, 1, 0), Arg(a_args, 2, 0), Arg(a_args, 3, 0) };
			}
			if (a_args.size() >= 6) {
				constexpr float rad = RE::NI_PI / 180.0f;
				state->rotation.x = Arg(a_args, 4, 0) * rad;
				state->rotation.y = Arg(a_args, 5, 0) * rad;
			}
			return { { "camera", Point(state->translation) },
				{ "pitch", state->rotation.x * 180.0f / RE::NI_PI },
				{ "yaw", state->rotation.y * 180.0f / RE::NI_PI } };
		}

		json Shot(const std::vector<std::string>& a_args, const Settings& a_settings)
		{
			const std::string name = a_args.size() > 1 ? a_args[1] : std::format("shot_{}", std::chrono::system_clock::now().time_since_epoch().count());
			std::filesystem::create_directories(a_settings.outputDir);
			const auto file = a_settings.outputDir / (name + ".png");
			if (!SaveBackBuffer(file)) {
				return { { "error", "screenshot failed (see LodProbe.log)" } };
			}
			return { { "file", file.string() } };
		}

		constexpr std::string_view kHelp =
			"where | refs <plugin|*> [radius] [geo] | ref <id> | pick | find <name part> [max] | tree <name part|/> [depth] | "
			"console <command> | cam [x y z [pitch yaw]] | shot [name]";
	}

	std::string RunCommand(const std::string& a_line, const Settings& a_settings)
	{
		const auto args = Split(a_line);
		if (args.empty()) {
			return json{ { "error", "empty command" } }.dump();
		}
		const std::string verb = Lower(args[0]);
		json              out;
		if (verb == "where") {
			out = Where();
		} else if (verb == "refs") {
			out = Refs(args);
		} else if (verb == "ref") {
			out = Ref(args);
		} else if (verb == "pick") {
			out = Pick();
		} else if (verb == "find") {
			out = Find(args);
		} else if (verb == "tree") {
			out = Tree(args);
		} else if (verb == "console") {
			out = Console(a_line);
		} else if (verb == "cam") {
			out = Camera(args);
		} else if (verb == "shot") {
			out = Shot(args, a_settings);
		} else {
			out = { { "error", "unknown command" }, { "help", kHelp } };
		}
		return out.dump();
	}
}
