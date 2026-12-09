/*
 * Savior AI - Atari 2600 (de)Remake of HERO
 * Copyright (C) 2026 Savior SDL Team
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "DataSerializer.hpp"
#include <algorithm>
#include <chrono>
#include <deque>
#include <array>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <filesystem>
#include <map>
#include <optional>
#include <queue>
#include <tuple>
#include <set>
#include <vector>
#include <sstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace hero {

// ---------------------------------------------------------------------------
// Async walls moved from MODEL to ROOM (2026-10-17). Mirrors
// tools/migrate_async_to_rooms.py so the editor and the CLI agree.
// ---------------------------------------------------------------------------
namespace {
constexpr int kPhaseTile = 10;
constexpr int kVcrunchTile = 11;
constexpr int kHcrunchTile = 12;
constexpr int kSolidWall = 1;
// kRoomWidth lives in LevelData.hpp (shared with the exit-span constants).

bool IsFeatureTile(int t) {
    return t == kPhaseTile || t == kVcrunchTile || t == kHcrunchTile;
}

// model id -> {patches, feature cells} harvested from the legacy fields.
struct LegacyAsync {
    std::vector<std::vector<int>> patches;
    std::vector<std::vector<int>> features;
};
}  // namespace

bool DataSerializer::MigrateAsyncToRooms(std::vector<ModelData>& models,
                                         const std::string& levelsDir,
                                         const std::string& modelsPath) {
    namespace fs = std::filesystem;
    std::map<int, LegacyAsync> legacy;
    for (const auto& m : models) {
        LegacyAsync a;
        a.patches = m.asym_patches;
        const int w = m.width > 0 ? m.width : kRoomWidth;
        for (size_t i = 0; i < m.tiles.size(); ++i) {
            if (IsFeatureTile(m.tiles[i])) {
                a.features.push_back({static_cast<int>(i) / w,
                                      static_cast<int>(i) % w, m.tiles[i]});
            }
        }
        if (!a.patches.empty() || !a.features.empty()) {
            legacy[m.id] = a;
        }
    }
    if (legacy.empty()) {
        return false;                       // already migrated (or no async)
    }

    bool changed = false;
    std::error_code ec;
    std::vector<fs::path> levels;
    if (fs::is_directory(levelsDir, ec)) {
        for (const auto& e : fs::directory_iterator(levelsDir, ec)) {
            const std::string name = e.path().filename().string();
            if (name.rfind("level_", 0) == 0 && e.path().extension() == ".json") {
                levels.push_back(e.path());
            }
        }
    }
    std::sort(levels.begin(), levels.end());
    for (const auto& path : levels) {
        LevelData level;
        if (!LoadLevelFromFile(level, path.string())) {
            std::cerr << "migrate: cannot load " << path << std::endl;
            continue;
        }
        bool touched = false;
        for (auto& room : level.rooms) {
            const auto it = legacy.find(room.model_id);
            if (it == legacy.end()) {
                continue;
            }
            if (!it->second.patches.empty() && room.asym_patches.empty()) {
                room.asym_patches = it->second.patches;
                touched = true;
            }
            if (!it->second.features.empty() && room.feature_cells.empty()) {
                room.feature_cells = it->second.features;
                touched = true;
            }
        }
        if (touched && SaveLevelToFile(level, path.string())) {
            std::cout << "migrate: " << path.filename()
                      << " async walls moved to rooms" << std::endl;
            changed = true;
        }
    }

    for (auto& m : models) {
        if (!m.asym_patches.empty()) {
            m.asym_patches.clear();
            changed = true;
        }
        const int w = m.width > 0 ? m.width : kRoomWidth;
        for (size_t i = 0; i < m.tiles.size(); ++i) {
            if (IsFeatureTile(m.tiles[i])) {
                m.tiles[i] = kSolidWall;    // same PF byte (feature = solid)
                changed = true;
            }
        }
    }
    if (changed && !modelsPath.empty()) {
        SaveModelsToFile(models, modelsPath);   // persist the cleared models
    }
    return changed;
}

bool DataSerializer::SaveLevelToFile(const LevelData& level, const std::string& filepath) {
    try {
        std::ofstream os(filepath);
        if (!os.is_open()) return false;
        cereal::JSONOutputArchive archive(os);
        archive(cereal::make_nvp("level", level));
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Failed to save level to " << filepath << ": " << e.what() << std::endl;
        return false;
    }
}

bool DataSerializer::LoadLevelFromFile(LevelData& level, const std::string& filepath) {
    try {
        std::ifstream is(filepath);
        if (!is.is_open()) return false;
        std::string json((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
        if (json.find("\"cereal_class_version\"") == std::string::npos) {
            const size_t levelName = json.find("\"level\"");
            const size_t objectStart = levelName == std::string::npos
                                           ? std::string::npos
                                           : json.find('{', levelName);
            if (objectStart != std::string::npos) {
                const auto version = json.find("\"miner_dir\"") == std::string::npos ? 0 : 1;
                json.insert(objectStart + 1,
                            "\n        \"cereal_class_version\": " +
                                std::to_string(version) + ",");
            }
        }
        std::istringstream input(json);
        cereal::JSONInputArchive archive(input);
        archive(cereal::make_nvp("level", level));
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Failed to load level from " << filepath << ": " << e.what() << std::endl;
        return false;
    }
}

bool DataSerializer::SaveModelsToFile(const std::vector<ModelData>& models, const std::string& filepath) {
    try {
        std::ofstream os(filepath);
        if (!os.is_open()) return false;
        cereal::JSONOutputArchive archive(os);
        ModelsFile mf;
        mf.models = models;
        archive(cereal::make_nvp("models_file", mf));
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Failed to save models to " << filepath << ": " << e.what() << std::endl;
        return false;
    }
}

bool DataSerializer::LoadModelsFromFile(std::vector<ModelData>& models, const std::string& filepath) {
    try {
        std::ifstream is(filepath);
        if (!is.is_open()) return false;
        cereal::JSONInputArchive archive(is);
        ModelsFile mf;
        archive(cereal::make_nvp("models_file", mf));
        models = mf.models;
        MigrateToFourBands(models, nullptr);   // N=4: 3-row files open 4-band
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Failed to load models from " << filepath << ": " << e.what() << std::endl;
        return false;
    }
}

// ---------------------------------------------------------------------------
// Unified stage file (E1 2026-10-20): models + every level in ONE json.
// ---------------------------------------------------------------------------
namespace {
// cereal's class-version mechanism throws when `cereal_class_version` is
// absent, so a hand-written or generator-emitted stage file would lose the
// optional level fields (miner_dir). Inject the key into every level object
// (elements of the top-level `levels` array) when the file has none.
std::string VersionStageLevels(const std::string& json) {
    if (json.find("\"cereal_class_version\"") != std::string::npos) {
        return json;
    }
    const size_t key = json.find("\"levels\"");
    if (key == std::string::npos) return json;
    const size_t start = json.find('[', key);
    if (start == std::string::npos) return json;

    std::vector<size_t> inserts;   // positions right after each level's '{'
    int depth = 0;
    bool inString = false;
    bool escape = false;
    for (size_t i = start + 1; i < json.size(); ++i) {
        const char c = json[i];
        if (inString) {
            if (escape) {
                escape = false;
            } else if (c == '\\') {
                escape = true;
            } else if (c == '"') {
                inString = false;
            }
            continue;
        }
        if (c == '"') {
            inString = true;
        } else if (c == '{') {
            if (depth == 0) inserts.push_back(i + 1);
            ++depth;
        } else if (c == '}') {
            --depth;
        } else if (c == ']' && depth == 0) {
            break;
        }
    }
    std::string out = json;
    // Back to front so the earlier offsets stay valid.
    for (auto it = inserts.rbegin(); it != inserts.rend(); ++it) {
        out.insert(*it, "\n\"cereal_class_version\": 1,");
    }
    return out;
}
}  // namespace

bool DataSerializer::SaveStageToFile(const std::vector<LevelData>& levels,
                                     const std::vector<ModelData>& models,
                                     const std::string& filepath) {
    try {
        std::ofstream os(filepath);
        if (!os.is_open()) return false;
        cereal::JSONOutputArchive archive(os);
        StageFile stage;
        stage.models = models;
        stage.levels = levels;
        archive(cereal::make_nvp("stage", stage));
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Failed to save stage to " << filepath << ": "
                  << e.what() << std::endl;
        return false;
    }
}

void DataSerializer::MigrateToFourBands(std::vector<ModelData>& models,
                                        std::vector<LevelData>* levels) {
    // 1. Collect, per model, the single M1 strip column that every room using
    //    it agrees on (-1 = rooms disagree / no strip). The strip is a
    //    WHOLE-CAVE latch (ENAM1), so its column must be wall-or-patched in
    //    EVERY band; the inserted AIR band would expose it.
    std::map<int, int> m1Col;
    std::map<int, int> gained;   // model id -> 1 when a band was inserted
    if (levels) {
        for (const auto& level : *levels) {
            for (const auto& room : level.rooms) {
                std::set<int> cols;
                for (const auto& p : room.asym_patches) {
                    if (p.size() == 4 && p[3] == 1) cols.insert(p[1]);
                }
                // A room with NO strip does not constrain the column: only the
                // rooms that paint one must agree (the extra wall it adds in
                // the new band is verified by the connectivity guard below).
                if (cols.empty()) continue;
                const int col = cols.size() == 1 ? *cols.begin() : -1;
                auto it = m1Col.find(room.model_id);
                if (it == m1Col.end()) m1Col[room.model_id] = col;
                else if (it->second != col) it->second = -1;
            }
        }
    }

    // 2. Pad every 3-row model to [row0, row1, AIR, row2].
    for (auto& m : models) {
        const int w = m.width > 0 ? m.width : kRoomWidth;
        if (m.height != 3 || (int)m.tiles.size() != w * 3) continue;
        std::vector<int> next(m.tiles.begin(), m.tiles.begin() + 2 * w);
        next.insert(next.end(), w, (int)TileType::AIR);
        next.insert(next.end(), m.tiles.begin() + 2 * w, m.tiles.end());
        m.tiles = std::move(next);
        m.height = 4;
        gained[m.id] = 1;
    }
    if (!levels || gained.empty()) return;

    // 3. Hide the strip in the inserted band when the authored model already
    //    has that column SOLID in every band the strip does not cross (the
    //    generator's side-gate door). Repeating the wall cannot seal a
    //    corridor: the column is solid above and below the door band already.
    //    A ladder-style strip (open above/below, e.g. the live stage's L1R2)
    //    is left alone — that is a per-room authoring call (patch or wall).
    for (auto& m : models) {
        auto it = m1Col.find(m.id);
        if (it == m1Col.end() || it->second < 0 || !gained.count(m.id)) {
            continue;
        }
        const int w = m.width > 0 ? m.width : kRoomWidth;
        const int col = it->second;
        if (col >= w || (int)m.tiles.size() != w * 4) continue;
        bool solidAround = true;
        for (int band : {0, 3}) {
            const int t = m.tiles[band * w + col];
            if (t == (int)TileType::AIR) { solidAround = false; break; }
        }
        if (solidAround) m.tiles[2 * w + col] = (int)TileType::SOLID_WALL;
    }

    // 4. Authored rows ride the model: the old bottom row is band 3 now.
    for (auto& level : *levels) {
        for (auto& room : level.rooms) {
            if (!gained.count(room.model_id)) continue;
            for (auto& p : room.asym_patches) {
                if (!p.empty() && p[0] == 2) p[0] = 3;
            }
            for (auto& f : room.feature_cells) {
                if (!f.empty() && f[0] == 2) f[0] = 3;
            }
        }
    }

    // 5. Anything the auto-hide could not decide is the author's call.
    for (auto& level : *levels) {
        for (auto& room : level.rooms) {
            if (!gained.count(room.model_id)) continue;
            auto it = m1Col.find(room.model_id);
            const bool hidden = it != m1Col.end() && it->second >= 0;
            if (!hidden) {
                for (const auto& p : room.asym_patches) {
                    if (p.size() == 4 && p[3] == 1) {
                        std::cerr << "migrate: model " << room.model_id
                                  << " (room " << room.room_id << "): the "
                                     "M1 strip is drawn in EVERY band, so "
                                     "band 2 col " << p[1] << " must be "
                                     "WALL or carry an M1 patch (otherwise "
                                     "a 1 px line shows in the new air "
                                     "band)" << std::endl;
                    }
                }
            }
        }
    }
}

bool DataSerializer::LoadStageFromFile(std::vector<LevelData>& levels,
                                       std::vector<ModelData>& models,
                                       const std::string& filepath) {
    std::string json;
    try {
        std::ifstream is(filepath);
        if (!is.is_open()) return false;
        json.assign((std::istreambuf_iterator<char>(is)),
                    std::istreambuf_iterator<char>());
    } catch (const std::exception& e) {
        std::cerr << "Failed to read stage " << filepath << ": " << e.what()
                  << std::endl;
        return false;
    }
    const std::string versioned = VersionStageLevels(json);
    // Canonical form first ({"stage": {...}}), then the bare form.
    try {
        std::istringstream input(versioned);
        cereal::JSONInputArchive archive(input);
        StageFile stage;
        archive(cereal::make_nvp("stage", stage));
        levels = stage.levels;
        models = stage.models;
        MigrateToFourBands(models, &levels);
        return true;
    } catch (const cereal::Exception&) {
        // fall through to the bare form
    } catch (const std::exception&) {
        // fall through too — the bare attempt reports the real error
    }
    try {
        std::istringstream input(versioned);
        cereal::JSONInputArchive archive(input);
        StageFile stage;
        archive(stage);
        levels = stage.levels;
        models = stage.models;
        MigrateToFourBands(models, &levels);
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Failed to load stage from " << filepath << ": "
                  << e.what() << std::endl;
        return false;
    }
}

// Atari 2600-inspired cave palettes per level (RGB), shared by generators
static const int kLevelPalettes[32][3] = {
    {180, 80, 0},    // L1: Red/Orange
    {0, 140, 180},   // L2: Cyan/Blue
    {40, 160, 40},   // L3: Green
    {192, 104, 72},  // L4: Rust (was gold: the door stripe is yellow)
    {160, 40, 160},  // L5: Purple
    {180, 60, 60},   // L6: Crimson
    {40, 180, 160},  // L7: Teal
    {140, 100, 40},  // L8: Ochre
    {60, 60, 180},   // L9: Deep Blue
    {180, 100, 140}, // L10: Pink/Rose
    {100, 140, 60},  // L11: Lime Green
    {200, 120, 40},  // L12: Amber
    {80, 160, 200},  // L13: Sky Blue
    {160, 80, 160},  // L14: Violet
    {104, 136, 204}, // L15: Cornflower (was olive)
    {200, 60, 100},  // L16: Magenta
    {60, 180, 80},   // L17: Emerald
    {140, 80, 200},  // L18: Purple Blue
    {200, 140, 80},  // L19: Copper
    {220, 220, 220}, // L20: Silver Gray
    {90, 200, 200},   // L21
    {208, 112, 112},  // L22: Salmon red (was yellow)
    {200, 80, 200},   // L23
    {80, 130, 220},   // L24
    {220, 100, 100},   // L25
    {130, 200, 70},   // L26
    {220, 140, 60},   // L27
    {170, 90, 220},   // L28
    {60, 200, 140},   // L29
    {140, 208, 140},   // L30: Light green (was pale gold)
    {200, 100, 60},   // L31
    {240, 240, 240}   // L32
};

// NO wall or band colour may be in the DOOR's yellow family (the locked-door stripe is TIA $1C,
// bright yellow: a yellow band made doors impossible to tell from the wall; user 2026-11-17).
// convert_level.door_like_color() defines "too close"; tools/test_generator.py rejects it.
// Row-1 band colour per level (user 2026-11-11: "increase the contrast of the band colors;
// orange+red, red+blue, pink+green... are all fine"). It used to be the level colour lifted
// by 40 (nearly the same hue); now a different hue on purpose, at a similar brightness so the
// sprites stay readable. Every pair lands on a distinct TIA hue (test_generator checks it).
static const int kLevelPalettes2[32][3] = {
    {40, 80, 220},   // L1:  orange + blue
    {220, 70, 30},   // L2:  cyan + red-orange
    {220, 80, 180},  // L3:  green + pink
    {90, 70, 220},   // L4:  gold + blue-violet
    {92, 156, 92},   // L5:  purple + green
    {40, 170, 190},  // L6:  crimson + cyan
    {210, 50, 60},   // L7:  teal + red
    {70, 120, 220},  // L8:  ochre + blue
    {220, 130, 40},  // L9:  deep blue + orange
    {60, 180, 90},   // L10: rose + green
    {150, 70, 200},  // L11: lime + violet
    {50, 100, 220},  // L12: amber + blue
    {210, 70, 70},   // L13: sky blue + red
    {110, 190, 60},  // L14: violet + green
    {140, 60, 200},  // L15: olive + purple
    {50, 190, 110},  // L16: magenta + green
    {210, 60, 80},   // L17: emerald + red
    {220, 150, 50},  // L18: purple-blue + orange
    {60, 110, 210},  // L19: copper + blue
    {240, 90, 90},   // L20: silver + red
    {220, 90, 60},   // L21
    {70, 90, 220},   // L22
    {80, 200, 90},   // L23
    {208, 128, 92},   // L24: orange-salmon (was gold)
    {60, 190, 170},   // L25
    {190, 70, 200},   // L26
    {60, 170, 220},   // L27
    {132, 180, 104},   // L28: green (was yellow)
    {220, 70, 120},   // L29
    {90, 100, 200},   // L30
    {70, 200, 200},   // L31
    {196, 156, 236}   // L32: silver + pale violet
};

// ---------------------------------------------------------------------------
// E2 (2026-10-20): the 20-LEVEL STAGE GENERATOR.
//
// Goal: level n has n rooms (1..20 = 210 rooms) at a ROM cost the C7 level-data
// split can hold. The cost lever is SHARED MODEL SHAPES: the converter emits
// one shape block per REFERENCED model id, so 210 rooms must resolve to a
// handful of shapes instead of one model per room (the retired
// GenerateAll20DefaultLevels built a fresh 60-tile model per room).
//
// SHAPE LIBRARY — keyed by the CARVED exits, three bits only:
//   SHAPE_N / SHAPE_S  room above / below  (every vertical pair is a corridor)
//   SHAPE_H            the mirrored horizontal opening (west AND east) is cut
// West and east share ONE bit on purpose: the playfield is REFLECTED, so cell 0
// (the room's outer edge) is drawn on both sides of the room and collision
// mirrors too (PlayerHitsMap maps display col >= 20 to 39-col). There is no
// way to cut only one side — and two models differing only in "which side"
// would be byte-identical anyway (the converter still counts them separately).
//
// LAYOUT — a 2-column serpentine, mirror-safe:
//   level n <= 10 : x=0, y=0..n-1                   (pure vertical corridor)
//   level n >  10 : x=0, y=0..9, the turn, then x=1, y=9 -> 10-m going UP
// Exits are DERIVED FROM ADJACENCY at run time (C1: bank2 ExitScanB2 scans the
// stored position column), so the carve MUST agree with the neighbour set:
//   * every vertically adjacent pair is carved on BOTH sides;
//   * horizontally, both columns are occupied on many rows, so every such pair
//     is WALLED (solid col 0 / row 1 in both models): the ROM still sees the
//     adjacency, but the player can never reach the edge to use it;
//   * the ONE carved horizontal pair is the turn, and both of its rooms carry
//     SHAPE_H — a one-sided carve would drop the player inside the neighbour's
//     wall (EnterRoom places him at x=4 = that room's col 0).
// The turn rooms also show a dead aperture on their far side (nobody there):
// the exit scan finds no room (bank2 ExitNoneB2) and the player stops at the
// edge. That is the only layout artefact, and it cannot tear a transition.
//
// Deterministic BY CONSTRUCTION: no RNG, no clock, no unordered container; the
// model ids are the ascending shape keys and rooms are emitted in walk order,
// so two runs are byte-identical (tools/test_generator.py asserts it).
// ---------------------------------------------------------------------------
namespace {

constexpr int kStageLevels = 32;     // 21-32 are coded (lattice, palettes, ramp) but the ROM has no room for them yet
// (level, room) pairs that hold a planned mandatory wall: doors, moths and snakes keep out of them
static std::set<std::pair<int, int>> g_gateRoomSet;
constexpr int kGridW = 5;            // layout lattice (positions are 4-bit)
constexpr int kGridH = 5;
// Exit bits + hazard bits (2026-10-20: the generated stage got its HERO-style
// variety — hot bands, a keyed gate, water goals with raft/tentacle).
enum ShapeBits {
    SHAPE_N = 1,
    SHAPE_S = 2,
    SHAPE_H = 4,
    SHAPE_START = 8,
    SHAPE_HOT = 16,      // row-1 walls hot (model mid_band_type = 1)
    SHAPE_GATE = 32,     // row-1 wall with ONE open gap (door / gate column)
    SHAPE_WATER = 64,    // row-2 open water (bottom band, raft/tentacle)
    SHAPE_2GAP = 128,    // TWO vertical gaps (cells 3 and 6) instead of the
                         // centre 8-9: the next room must repeat the pair
    SHAPE_CHANNEL = 256, // HERO-style water crossing: hot row-1 ceiling
                         // (cells 1..7), low channel over the water, raft
    // User rule 2026-10-21: no room may be a straight vertical fall. From
    // level 6 every LINK is NARROW (one corridor cell) or WIDE (both), and
    // consecutive links alternate, so each through-room has a different number
    // of exits at the top and the bottom and the player has to line up.
    SHAPE_N1 = 1 << 13,  // narrow TOP opening (cell vA only)
    SHAPE_S1 = 1 << 14,  // narrow BOTTOM opening
    // User rule 2026-10-25: a hcrunch room needs a gap of >= 2 tiles above
    // AND under (a one-tile hole cannot be lined up before the crush). These
    // widen the ceiling / floor to the four cells 3..6 when the link flavor
    // only offers single cells (two-gap or narrow links); the room below a
    // widened floor widens its ceiling too (upper floor must stay inside the
    // lower ceiling).
    SHAPE_WN = 1 << 15,
    SHAPE_WS = 1 << 16,
    // User rules 2026-11-10 (vertical rooms): a through room (N and S, no side
    // exit) gets an explicit PROFILE - the opening of band 1 and band 2 as two
    // runs chosen by VerticalProfiles() against the ceiling / floor gaps - so
    // the four bands never share one width and the ceiling and floor differ.
    // VHOT turns the band-1 walls hot: a hot band is a BARRIER with gaps that
    // differ from the passages above and below (HERO's hot walls), never a
    // plain tunnel painted red. PROFILE_V (2 bits) picks the variant.
    SHAPE_PROFILE = 1 << 17,
    SHAPE_VHOT = 1 << 18,
    kProfShift = 19,                 // bits 19-20: profile variant
    // The goal room only: it carries the miner's rest niche (band 2, cells
    // 4/5). Every other room used to carve it too - an unreachable hole the
    // generator then filled with an enemy (level 3 room 2).
    SHAPE_MINER = 1 << 21,
    // WIDE links (HERO's wide caverns): the ceiling / the floor of this room is
    // the open run of cells 2..9 instead of the 1-2 cell shaft. A link is wide
    // on BOTH of its rooms (Build20LevelStage pairs the bits), on every other
    // link of a stack so a room's top and bottom never have the same width.
    SHAPE_WIDE_N = 1 << 22,
    SHAPE_WIDE_S = 1 << 23,
    // User rule 2026-12-08 (offset-exit rooms): the BOTTOM link uses the OTHER
    // flavour than the top (plain 8-9 <-> two-gap 3/6), so a through room is
    // never a straight fall: the player walks band 1 between the two exits,
    // and a thin wall there is a real gate.
    SHAPE_FLIP = 1 << 24,
    // Stage A (docs/agents/generator_items_first.md): the room is a PLANNED bomb gate. Cell 7 is wall
    // in bands 0/2/3 and open in band 1 (roof and ground for the thin-wall strips at col 7 and col 12).
    SHAPE_GATEWALL = 1 << 25,
    // Stage A side-link gate room: cell 4 is wall in bands 0/2/3 and open in band 1 (the strip sits
    // there, M1 for a west link, ball for an east link); plain exits only, so the lobby is clean.
    SHAPE_GATEH = 1 << 26,
    // Levels 1-5 start room: the top lobby is only cells 2-4, so cells 5-7 are roofed and a thin wall
    // at cell 5 has ground on both sides (user rule 2026-12-08); the plain top lobby ran to cell 6.
    SHAPE_LOWTOP = 1 << 27
};
constexpr int kProfVariants = 2;
constexpr int kGateCol = 4;          // the gate/door cell in row 1
constexpr int kPhaseCell = 2;       // phase wall: solid above AND below
constexpr int kGapA = 3;             // 2-gap columns (model cells)
constexpr int kGapB = 6;
// Archetype interior (HERO-like variety for ordinary/hot rooms): 3 bits in
// the mask, applied AFTER the exits/hazards. Ids 1..5 = normal families,
// 6..8 = hot families. Only cells 1..7 are ever touched (0 = H exit, 8/9 =
// the vertical shaft), and the 2-gap cells are re-opened afterwards.
constexpr int kArchShift = 9;
constexpr int kArchMask = 15;   // 4 bits: hot archetypes use ids 8..14
// Shape budget: extra archetype variants are enabled ONLY while the library
// fits. The base schedule is 40 shapes (the current bank3 slot); after the
// two-slot split raises the shape slot, bump this (tools/bank3_data_sizes.py
// reports the headroom). With the budget at the current count the generator
// output is byte-identical to the pre-budget build.
// Shape budget = the 7-bit index cap (128, LAYOUT 8 2026-10-24: the shape
// index is b6-0 and the band flag moved to b7, so the old 6-bit/64 ceiling is
// gone). The maze layout multiplies the exit signatures (N/S/H x 2Gap x
// narrow-gap), so the archetype count is the knob that is spent first
// (Build20LevelStage picks the widest set that fits) — and the REAL limit is
// the bank3 shapes window (emit_spills hard-fails, test_generator gates a 64 B
// slack floor), not the index.
constexpr int kShapeBudget = 126;
// Shape-window guard for the widened hcrunch rooms (bank3 shapes slack floor).
constexpr int kCrunchShapeCap = 126;
const char* const kArch[8][3] = {
    {"..........", "..........", ".........."},          // 0 shaft
    {"..###.....", "..........", ".....###.."},          // 1 ledge ladder
    {"..........", "...#.#....", ".........."},          // 2 pillars
    {"...#......", "....#.....", ".........."},          // 3 steps
    {"......#...", "......##..", ".........."},          // 4 side pocket
    {"..##......", ".....#....", "......##.."},          // 5 zigzag
    // extra families (shape-budget mode only)
    {".#.#......", "..#..#....", "......#.#."},          // 6 spiral
    {"..#.......", "..#..#....", ".......#.."},          // 7 gallery
};
// Hot archetypes must SHAPE THE PATH (user 2026-10-21): every one blocks the
// centre (cells 8/9 = the vertical shaft) and forces a detour through an
// offset gap. Ids 8..14.
const char* const kArchHot[7] = {
    "#####.####",   // 8  gate: one gap at cell 5 (the shaft is hot)
    "###.##.###",   // 9  split: gaps at 3 and 6 (choose)
    "#.#.#.#.##",   // 10 comb: weave through 1/3/5/7
    "##.#######",   // 11 align (>level 10): single offset gap at cell 2
    "##.####.##",   // 12 twin gaps at 2 and 7 (budget)
    "#.####.###",   // 13 stairs: gaps at 1 and 6 (budget)
    "####.#####",   // 14 HOT START: the drop column (cell 4) stays open,
                    //    else the spawn lands on a hot wall (budget mode)
};
const int kArchHotGapX[7] = {10, 6, 10, 4, 4, 2, 8};   // cell*2
// The miner must STAND on a solid block (user rule 2026-10-21: a person to
// rescue does not swim/fly). miner_x is in CELL units: the converter turns it
// into display col `miner_x * 2` (8 px per cell), so cell 4 = px 32 and the
// mirrored cell (editor x 15) = px 120. The water-goal rock sits on cell 4 in
// the half-model, which the reflected playfield also draws on the right.
const int kMinerCell = 4;
const float kMinerX = (float)kMinerCell;      // display col 8  (px 32)
const float kMinerFarX = 15.0f;               // display col 30 (px 120)
const char* const kArchName[15] = {
    "", "Ladder", "Pillars", "Steps", "Pocket", "Zigzag", "Spiral",
    "Gallery", "HotGate", "HotSplit", "HotComb", "HotAlign", "HotTwin",
    "HotStair", "HotDrop"};
// Base choices vs budget-enabled choices (ids).
const int kNormalBase[5] = {1, 2, 3, 4, 5};
const int kNormalExtra[7] = {1, 2, 3, 4, 5, 6, 7};
const int kHotBase[3] = {8, 9, 10};
const int kHotLate[4] = {8, 9, 10, 11};
const int kHotExtra[6] = {8, 9, 10, 11, 12, 13};

// Grid cell of a room in the level (x = column, y = row; rooms at the same y
// in different columns are horizontally adjacent and therefore "connected"
// as far as the ROM is concerned).
struct GridPos {
    int x = 0;
    int y = 0;
};
bool HasRoomAt(const std::vector<GridPos>& walk, int x, int y);

// The CHANNEL room (water crossing from level 11): a hot row-1 ceiling forces
// the player down to the low channel, where the raft crosses the water to the
// side exit (HERO-like). It needs a room that runs LEFT-RIGHT (a side
// neighbour on each side), and it must not be the goal (the miner would stand
// in the water). With the maze layout the room is chosen by distance to the
// goal: the LAST room with both side neighbours.
// Rooms the finishability repair demoted from channel to a plain room: set by
// Build20LevelStage's outer loop (level, x, y), null outside a build.
const std::set<std::tuple<int, int, int>>* g_channelOff = nullptr;

bool IsChannelRoom(int level, const std::vector<GridPos>& walk,
                   const GridPos& pos) {
    if (level < 11 || walk.size() < 3) return false;
    if (g_channelOff && g_channelOff->count({level, pos.x, pos.y})) return false;
    const GridPos& goal = walk.back();
    if (pos.x == goal.x && pos.y == goal.y) return false;
    // User rule 2026-10-29: a water room has no exit or entry at its bottom (the
    // player flying up out of a room below arrives in the water and drowns).
    if (!HasRoomAt(walk, pos.x - 1, pos.y)
            || !HasRoomAt(walk, pos.x + 1, pos.y)
            || HasRoomAt(walk, pos.x, pos.y + 1)) {
        return false;
    }
    // Nearest to the goal wins (deterministic: the first in row-major order).
    const int want = std::abs(pos.x - goal.x) + std::abs(pos.y - goal.y);
    for (const GridPos& other : walk) {
        if (&other == &pos) continue;
        if (other.x == goal.x && other.y == goal.y) continue;
        if (g_channelOff && g_channelOff->count({level, other.x, other.y}))
            continue;                       // demoted by the reach repair
        if (!HasRoomAt(walk, other.x - 1, other.y)
                || !HasRoomAt(walk, other.x + 1, other.y)
                || HasRoomAt(walk, other.x, other.y + 1)) {
            continue;
        }
        const int d = std::abs(other.x - goal.x) + std::abs(other.y - goal.y);
        if (d < want || (d == want
                && (other.y < pos.y || (other.y == pos.y && other.x < pos.x)))) {
            return false;
        }
    }
    return true;
}

std::string ShapeName(int mask) {
    if (mask == 0) {
        return "Sealed";
    }
    std::string name;
    auto add = [&name](const char* part) {
        name += name.empty() ? part : std::string("+") + part;
    };
    if (mask & SHAPE_N) add((mask & SHAPE_N1) ? "n" : "N");
    if (mask & SHAPE_S) add((mask & SHAPE_S1) ? "s" : "S");
    if (mask & SHAPE_H) add("H");
    if (mask & SHAPE_START) add("Start");
    if (mask & SHAPE_GATE) add("Gate");
    if (mask & SHAPE_WATER) add("Water");
    if (mask & SHAPE_CHANNEL) add("Channel");
    if (mask & SHAPE_2GAP) add("2Gap");
    if (mask & SHAPE_FLIP) add("Offset");
    if (mask & SHAPE_WN) add("wideTop");
    if (mask & SHAPE_WS) add("wideBottom");
    const int arch = (mask >> kArchShift) & kArchMask;
    if (arch) add(kArchName[arch]);
    if (mask & SHAPE_PROFILE) {
        add((mask & SHAPE_VHOT) ? "HotBarrier" : "Profile");
        name += std::to_string((mask >> kProfShift) & 3);
    }
    if (mask & SHAPE_WIDE_N) add("wideCeil");
    if (mask & SHAPE_WIDE_S) add("wideFloor");
    if (mask & SHAPE_MINER) add("Miner");
    if (mask & SHAPE_LOWTOP) add("lowTop");
    return name;
}

// SIZE: the E2 stage generator still speaks THREE bands (its plans, exits and
// QA expectations are built around 3 bands / 3 rows). The editor grid and
// every loaded/saved model are 4 bands (kRoomHeight); a generated 3-row model
// is migrated to [r0, r1, AIR, r2] on load, exactly like any legacy file.
constexpr int kGenRows = 3;

// ---- VERTICAL PROFILES (user rules 2026-11-10) -----------------------------
// A through room's ceiling gap `top` and floor gap `bottom` are fixed by its two
// links (cells of the half model, the playfield mirrors them). Band 1 and band
// 2 are each ONE run of open cells [lo, hi]; this lists every (band-1 run,
// band-2 run) pair that
//   * keeps the room one connected passage (every top and bottom cell reaches
//     every other: flying up from the floor works as well as falling),
//   * does not give all four bands the same width (no straight tunnel),
//   * differs between the two bands (and, for a HOT band, from the passages
//     above and below it: a hot band is a barrier with a gap of its own, as in
//     HERO's hero_vtunnel_* / hero_score screens).
// Pure function of its arguments: the mask stores only the variant index.
using VProfile = std::array<int, 4>;           // m1lo, m1hi, m2lo, m2hi
std::vector<VProfile> VerticalProfiles(const std::set<int>& top,
                                       const std::set<int>& bottom, bool hot) {
    std::vector<VProfile> out;
    if (top.empty() || bottom.empty()) return out;
    auto runSet = [](int lo, int hi) {
        std::set<int> r;
        for (int c = lo; c <= hi; ++c) r.insert(c);
        return r;
    };
    for (int a = 1; a < kRoomWidth; ++a)
    for (int b = a; b < kRoomWidth; ++b)
    for (int c = 1; c < kRoomWidth; ++c)
    for (int d = c; d < kRoomWidth; ++d) {
        const int w1 = b - a + 1, w2 = d - c + 1;
        if (w1 == w2 && w1 == (int)top.size() && w1 == (int)bottom.size())
            continue;                                   // four equal widths
        const std::set<int> m1 = runSet(a, b), m2 = runSet(c, d);
        if (m1 == m2) continue;
        if (hot) {
            if (w1 > 3 || m1 == top || m1 == bottom) continue;
        } else {
            if (w1 < 2 || w2 < 2) continue;
            // a normal room hosts a bat / lamp in band 1: keep one cell that is
            // not on or beside an exit gap (a bat there is hit on the way in)
            bool clear = false;
            for (int x : m1) {
                bool near = false;
                for (int g : top) near = near || std::abs(g - x) <= 1;
                for (int g : bottom) near = near || std::abs(g - x) <= 1;
                clear = clear || !near;
            }
            if (!clear) continue;
        }
        // connectivity over the 4 band rows
        bool air[4][kRoomWidth] = {};
        for (int x : top) air[0][x] = true;
        for (int x : bottom) air[3][x] = true;
        for (int x : m1) air[1][x] = true;
        for (int x : m2) air[2][x] = true;
        bool seen[4][kRoomWidth] = {};
        std::vector<std::pair<int, int>> st{{0, *top.begin()}};
        seen[0][*top.begin()] = true;
        while (!st.empty()) {
            const auto [y, x] = st.back();
            st.pop_back();
            static const int dy[4] = {1, -1, 0, 0}, dx[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                const int ny = y + dy[k], nx = x + dx[k];
                if (ny < 0 || ny > 3 || nx < 0 || nx >= kRoomWidth) continue;
                if (!air[ny][nx] || seen[ny][nx]) continue;
                seen[ny][nx] = true;
                st.push_back({ny, nx});
            }
        }
        bool ok = true;
        for (int x : top) ok = ok && seen[0][x];
        for (int x : bottom) ok = ok && seen[3][x];
        if (ok) out.push_back({a, b, c, d});
    }
    return out;
}
// The variant `v` (0..kProfVariants-1) takes one of the best-scoring profiles.
// HOT: prefer a gap that leaves the centre cell 9 solid (the mirror then shows
// TWO narrow gaps around a hot pillar, like hero_score.png) and is 1-2 cells
// wide. PLAIN: prefer band 1 and band 2 of very different widths (a stepped
// cave, not a shifted tube).
bool PickVerticalProfile(const std::set<int>& top, const std::set<int>& bottom,
                         bool hot, int v, VProfile& pick) {
    auto list = VerticalProfiles(top, bottom, hot);
    if (list.empty()) return false;
    auto key = [&](const VProfile& p) {
        const int w1 = p[1] - p[0] + 1, w2 = p[3] - p[2] + 1;
        if (hot) return (p[1] >= 9 ? 100 : 0) + std::abs(w1 - 2) * 10
                        + (9 - p[2] > 0 ? 0 : 0) - std::min(w2, 6);
        return -std::abs(w1 - w2) * 10 - std::abs(p[0] - p[2]);
    };
    std::stable_sort(list.begin(), list.end(),
                     [&](const VProfile& a, const VProfile& b) {
                         return key(a) < key(b);
                     });
    std::vector<VProfile> best;
    for (const VProfile& p : list) {
        bool dup = false;
        for (const VProfile& q : best)
            dup = dup || ((q[1] - q[0]) == (p[1] - p[0]) && q[0] == p[0]);
        if (!dup) best.push_back(p);
        if ((int)best.size() == kProfVariants) break;
    }
    pick = best[(size_t)(v % (int)best.size())];
    return true;
}

ModelData MakeShapeModel(int modelId, int mask) {
    ModelData model;
    model.id = modelId;
    model.name = "Shape " + ShapeName(mask);
    model.width = kRoomWidth;
    model.height = kGenRows;
    model.tiles.assign(kRoomWidth * kGenRows, (int)TileType::AIR);
    // Border walls: rows 0 and 2 are full bands (a floor/ceiling row), and the
    // middle band's only wall is COL 0 — the mirrored OUTER edge. Col 9 is the
    // centre seam, NOT a boundary: a solid cell there would split the middle
    // band into two chambers and choke the vertical shaft (the live rooms keep
    // it open too: row 1 = "#.........").
    for (int x = 0; x < kRoomWidth; ++x) {
        model.tiles[x] = (int)TileType::SOLID_WALL;                    // row 0
        model.tiles[(kGenRows - 1) * kRoomWidth + x] =
            (int)TileType::SOLID_WALL;                                 // row 2
    }
    for (int y = 0; y < kGenRows; ++y) {
        model.tiles[y * kRoomWidth] = (int)TileType::SOLID_WALL;        // col 0
    }

    if (mask & SHAPE_N) {
        for (int x = kVertExitA; x <= kVertExitB; ++x)
            model.tiles[x] = (int)TileType::AIR;
    }
    if (mask & SHAPE_S) {
        for (int x = kVertExitA; x <= kVertExitB; ++x)
            model.tiles[(kGenRows - 1) * kRoomWidth + x] =
                (int)TileType::AIR;
    }
    if (mask & SHAPE_H) {
        // N=4: open the side in every WALKABLE band (row 1..height-2);
        // a 3-row plan model only has band 1 there.
        for (int y = kHorizExitA;
             y <= std::min(kHorizExitB, kGenRows - 2); ++y)
            model.tiles[y * kRoomWidth + kHorizExitCol] = (int)TileType::AIR;
    }
    if (mask & SHAPE_START) {
        // Level start rooms: the kernel drops the player in at LevelStartX/Y =
        // RoomX 39 (lit span px 32-39), RoomY 24 = display col 8 = CELL 4 of the TOP band, and DropStep
        // bypasses collision — a solid band there would drop him INSIDE a wall.
        // Open cells 2..6 (the drop slot); 7..9 stay solid so an async block
        // can sit at row 1 col 7 (the M1 column must be walled in the other
        // bands, 2026-10-21).
        for (int x = 2; x <= ((mask & SHAPE_LOWTOP) ? 4 : 6); ++x)
            model.tiles[x] = (int)TileType::AIR;
        // He spawns at RoomY 24 (box 24-45), so the drop column must be open in
        // band 1 as well: a wall at cell 4 there killed him on every spawn
        // (level 13, found by tools/playbot.py 2026-10-28).
        model.tiles[1 * kRoomWidth + 4] = (int)TileType::AIR;
    }
    if (mask & SHAPE_HOT) {
        // HERO-style hot band: two symmetric wall blocks narrow the middle
        // band, the shaft keeps cells 1/4/5/8/9. mid_band_type = 1 makes
        // convert promote every row-1 wall to H (solid + lethal touch).
        for (int x : {2, 3, 6, 7}) {
            model.tiles[1 * kRoomWidth + x] = (int)TileType::SOLID_WALL;
        }
        model.mid_band_type = 1;
    }
    if (mask & SHAPE_GATE) {
        // Keyed gate: row 1 is a wall except the room's VERTICAL CORRIDOR,
        // which is where the door patches sit. A gap anywhere else is
        // unreachable — the player descends through the corridor cells, and a
        // door at cell 4 while the exits are 8/9 (or 3/6) soft-locked the
        // level (user report 2026-10-21: level 13 room 4 could not be passed).
        for (int x = 1; x < kRoomWidth; ++x) {
            model.tiles[1 * kRoomWidth + x] = (int)TileType::SOLID_WALL;
        }
        // ONE door cell: the M1 patch strip allows a single column per side,
        // and the door must be the only way down (the other corridor cell
        // stays a wall, a dead-end niche from band 0/2).
        const int doorCell = (mask & SHAPE_2GAP) ? kGapA : kVertExitA;
        model.tiles[1 * kRoomWidth + doorCell] = (int)TileType::AIR;
    }
    const bool gapT = (mask & SHAPE_2GAP) != 0;
    const bool gapS = (mask & SHAPE_FLIP) ? !gapT : gapT;
    if (gapT || gapS) {
        // Two vertical gaps: the pair is repeated in the ceiling and the
        // floor, so a room below inherits BOTH openings. START rooms keep
        // their drop opening in the top band (the drop is not an exit).
        if ((mask & SHAPE_N) && gapT) {
            for (int x = 0; x < kRoomWidth; ++x) model.tiles[x] =
                (int)TileType::SOLID_WALL;
            model.tiles[kGapA] = model.tiles[kGapB] = (int)TileType::AIR;
            if ((mask & SHAPE_GATE) && (mask & SHAPE_2GAP)) {
            // A two-gap ceiling reaches the door through band 0: the top
            // corridor is a lobby, so an entry arriving at the OTHER gap still
            // finds the door. (The south edge keeps only the two carved cells
            // — widening it would drop the player into the next room's wall.)
            for (int x = kGapA; x <= kGapB; ++x) {
                model.tiles[x] = (int)TileType::AIR;
            }
        }
        if (mask & SHAPE_START) {
                for (int x = 2; x <= ((mask & SHAPE_LOWTOP) ? 4 : 6); ++x)
                    model.tiles[x] = (int)TileType::AIR;
            }
        }
        if ((mask & SHAPE_S) && gapS) {
            const int base = (kGenRows - 1) * kRoomWidth;
            for (int x = 0; x < kRoomWidth; ++x) model.tiles[base + x] =
                (int)TileType::SOLID_WALL;
            model.tiles[base + kGapA] = model.tiles[base + kGapB] =
                (int)TileType::AIR;
        }
    }
    if (mask & SHAPE_CHANNEL) {
        // Hot ceiling cells 1..7; cells 8/9 stay the N shaft, cell 0 is the
        // H exit. The floor is open water: crossing low on the raft is the
        // only safe route (row 1 is lethal wall).
        // RAFT RUN-OUT (user 2026-11-10): the water has a thin ledge at cell 0, so a
        // player leaving the raft at the water's edge flies up from cell 1 only. The hot
        // ceiling starts at cell 3: cells 1 and 2 are two free columns above the raft's
        // reach on each side (the inertia needs them to stop before the hot wall).
        for (int x = 3; x <= ((mask & SHAPE_N) ? 7 : kRoomWidth - 1); ++x) {
            model.tiles[1 * kRoomWidth + x] = (int)TileType::SOLID_WALL;
        }
        model.mid_band_type = 1;
        if ((mask & SHAPE_2GAP) && (mask & SHAPE_N)) {
            // The 2-gap ceiling above must drop INTO the channel, not onto a
            // hot cell: open the same two cells in the hot row. (Without a
            // ceiling opening they would be two dead-end shafts out of the
            // water: level 14 room 9.)
            model.tiles[1 * kRoomWidth + kGapA] = (int)TileType::AIR;
            model.tiles[1 * kRoomWidth + kGapB] = (int)TileType::AIR;
        }
        for (int x = 1; x < kRoomWidth; ++x) {
            model.tiles[(kGenRows - 1) * kRoomWidth + x] =
                (int)TileType::AIR;
        }
    }
    if (mask & SHAPE_WATER) {
        // Water goal: the bottom band is open, so the water strip shows and
        // kills; the miner waits on row 1 STANDING ON A ROCK (user rule
        // 2026-10-21 — a person to rescue does not swim or fly), and the raft
        // floats on another open cell so it never spawns inside the rock.
        for (int x = 1; x < kRoomWidth; ++x) {
            model.tiles[(kGenRows - 1) * kRoomWidth + x] =
                (int)TileType::AIR;
        }
        model.tiles[(kGenRows - 1) * kRoomWidth + kMinerCell] =
            (int)TileType::SOLID_WALL;
    }
    // Archetype interior (HERO-like normality): cells 1..7 only, applied
    // AFTER the functional carving, then the 2-gap corridor is re-opened.
    //
    // BAND-2 ARCHETYPES (user item 3, 2026-10-24): in a PLAIN room the
    // archetype's third row is drawn into band 2 by the 4-band expansion below
    // instead of into the floor band, so the room reads as a cave with ledges
    // rather than an aisle over a solid slab. Hazard rooms (gate / hot /
    // channel / water) keep the slab: their band 1 is the only way through, so
    // an open band 2 would let the player fly around a locked door or a hot
    // ceiling.
    const int arch = (mask >> kArchShift) & kArchMask;
    const bool bandArt = arch >= 1 && arch <= 7
            && !(mask & (SHAPE_GATE | SHAPE_CHANNEL | SHAPE_WATER | SHAPE_HOT));
    if (arch >= 1 && arch <= 7) {
        for (int row = 0; row < kGenRows; ++row) {
            if (row == 2 && bandArt) continue;   // → band 2, see the expansion
            for (int x = 0; x < kRoomWidth; ++x) {
                if (kArch[arch][row][x] == '#') {
                    model.tiles[row * kRoomWidth + x] =
                        (int)TileType::SOLID_WALL;
                }
            }
        }
    } else if (arch >= 8 && arch <= 14) {
        const char* pat = kArchHot[arch - 8];
        for (int x = 0; x < kRoomWidth; ++x) {
            if (pat[x] == '#') {
                model.tiles[1 * kRoomWidth + x] = (int)TileType::SOLID_WALL;
            }
        }
        model.mid_band_type = 1;
    }
    // --- EXIT GEOMETRY + CONNECTIVITY (user rules 2026-10-21) -------------
    // PF walls are one pattern per 48-line band, so an entry only works if
    // band 1 is open on the same column. The generator now:
    //   * forces the carved edge cells (WIDE = both corridor cells, NARROW =
    //     one), which is what makes consecutive links alternate;
    //   * opens band 1 across the span between the top and bottom cells, so
    //     the player can LINE UP (the "space in the middle band" a dogleg
    //     room needs) — never a straight empty fall;
    //   * gives a horizontal room its aisle from cell 0;
    //   * lets a gate keep only the door column open in band 1.
    {
        const int vA = gapT ? kGapA : kVertExitA;
        const int vB = gapT ? kGapB : kVertExitB;
        const int sA = gapS ? kGapA : kVertExitA;
        const int sB = gapS ? kGapB : kVertExitB;
        std::vector<int> nCells, sCells;
        if (mask & SHAPE_N) {
            model.tiles[vA] = (int)TileType::AIR;
            nCells.push_back(vA);
            if (mask & SHAPE_N1) {
                model.tiles[vB] = (int)TileType::SOLID_WALL;
            } else {
                model.tiles[vB] = (int)TileType::AIR;
                nCells.push_back(vB);
            }
        }
        if (mask & SHAPE_S) {
            const int base = (kGenRows - 1) * kRoomWidth;
            model.tiles[base + sA] = (int)TileType::AIR;
            sCells.push_back(sA);
            if (mask & SHAPE_S1) {
                model.tiles[base + sB] = (int)TileType::SOLID_WALL;
            } else {
                model.tiles[base + sB] = (int)TileType::AIR;
                sCells.push_back(sB);
            }
        }
        if (mask & SHAPE_WN) {
            for (int x = kGapA; x <= kGapB; ++x)
                model.tiles[x] = (int)TileType::AIR;
        }
        if (mask & SHAPE_WS) {
            const int base = (kGenRows - 1) * kRoomWidth;
            for (int x = kGapA; x <= kGapB; ++x)
                model.tiles[base + x] = (int)TileType::AIR;
        }
        int lo = kRoomWidth, hi = -1;
        for (int c : nCells) { if (c < lo) lo = c; if (c > hi) hi = c; }
        for (int c : sCells) { if (c < lo) lo = c; if (c > hi) hi = c; }
        if (mask & SHAPE_GATE) {
            // The keyed door is the ONLY passage: band 1 keeps just the first
            // corridor cell (the door column).
            hi = lo;
        }
        if (mask & SHAPE_CHANNEL) {
            // The hot ceiling stays: band 1 opens only at the shaft cells (and
            // the side aperture, cell 0). The player crosses LOW, in band 2.
            for (int c : nCells) model.tiles[1 * kRoomWidth + c] = (int)TileType::AIR;
        } else if (hi >= lo) {
            for (int x = lo; x <= hi; ++x) {
                model.tiles[1 * kRoomWidth + x] = (int)TileType::AIR;
            }
        }
        if ((mask & SHAPE_H) && !(mask & SHAPE_CHANNEL)) {
            const int near = (hi >= lo) ? lo : 0;
            for (int x = 0; x <= near; ++x) {
                model.tiles[1 * kRoomWidth + x] = (int)TileType::AIR;
            }
        }
        if ((mask & SHAPE_GATE) && (mask & SHAPE_2GAP)) {
            // Top lobby: an entry arriving at the other gap still finds the
            // door (the south edge keeps the carved cells; widening it would
            // drop the player into the next room's wall).
            for (int x = kGapA; x <= kGapB; ++x) {
                model.tiles[x] = (int)TileType::AIR;
            }
        }
        if (mask & SHAPE_START) {
            for (int x = 2; x <= ((mask & SHAPE_HOT) || arch == 14 ? vA : std::min(vA, (mask & SHAPE_LOWTOP) ? 4 : 6)); ++x) model.tiles[x] = (int)TileType::AIR;   // cell 7 stays a wall (the start gate's column) unless a hot band needs the top lobby
        }
    }
    if (arch && (mask & SHAPE_2GAP)) {
        model.tiles[1 * kRoomWidth + kGapA] = (int)TileType::AIR;
        model.tiles[1 * kRoomWidth + kGapB] = (int)TileType::AIR;
        if ((mask & SHAPE_N) && gapT) {
            model.tiles[kGapA] = (int)TileType::AIR;
            if (!(mask & SHAPE_N1)) model.tiles[kGapB] = (int)TileType::AIR;
        }
        if ((mask & SHAPE_S) && gapS) {      // offset rooms (FLIP): the bottom keeps its OWN flavour
            const int base = (kGenRows - 1) * kRoomWidth;
            model.tiles[base + kGapA] = (int)TileType::AIR;
            if (!(mask & SHAPE_S1)) {
                model.tiles[base + kGapB] = (int)TileType::AIR;
            }
        }
    }
    if (mask & SHAPE_WIDE_N) {
        for (int x = 2; x < kRoomWidth; ++x) model.tiles[x] = (int)TileType::AIR;
    }
    if (mask & SHAPE_WIDE_S) {
        for (int x = 2; x < kRoomWidth; ++x)
            model.tiles[(kGenRows - 1) * kRoomWidth + x] = (int)TileType::AIR;
    }
    // --- NO DEAD AIR POCKETS (user rule 2026-10-21) -----------------------
    // A band-1 air cell that cannot be reached from any band-0/2 opening (or
    // from the horizontal exit) is decoration the player can never use — the
    // HotComb leftover at cells 7/8 was the reported "nothing to do here"
    // room. Close every such component; the corridor and the aisle always
    // anchor to an edge, so they are never touched.
    {
        bool ink[3][kRoomWidth] = {};
        for (int b = 0; b < kGenRows; ++b)
            for (int x = 0; x < kRoomWidth; ++x)
                ink[b][x] = model.tiles[b * kRoomWidth + x]
                                == (int)TileType::AIR;
        bool seen[3][kRoomWidth] = {};
        for (int x = 0; x < kRoomWidth; ++x) {
            for (int b : {1}) {
                if (!ink[b][x] || seen[b][x]) continue;
                bool anchored = false;
                std::vector<std::pair<int, int>> comp, stack{{b, x}};
                seen[b][x] = true;
                while (!stack.empty()) {
                    auto [y, c] = stack.back();
                    stack.pop_back();
                    comp.push_back({y, c});
                    if ((y == 1 && c == 0 && (mask & SHAPE_H)) ||
                        (y > 0 && ink[y - 1][c]) ||
                        (y < kGenRows - 1 && ink[y + 1][c])) {
                        anchored = true;
                    }
                    for (int dy : {-1, 0, 1}) {
                        for (int dx : {-1, 0, 1}) {
                            if (std::abs(dx) + std::abs(dy) != 1) continue;
                            const int ny = y + dy, nx = c + dx;
                            if (ny < 0 || ny >= kGenRows || nx < 0
                                    || nx >= kRoomWidth) continue;
                            if (!ink[ny][nx] || seen[ny][nx]) continue;
                            seen[ny][nx] = true;
                            stack.push_back({ny, nx});
                        }
                    }
                }
                if (!anchored) {
                    for (auto [y, c] : comp) {
                        model.tiles[y * kRoomWidth + c] =
                            (int)TileType::SOLID_WALL;
                    }
                }
            }
        }
    }

    // --- THIN WALLS (user rule 2026-10-21) --------------------------------
    // The bomb punch removes a THIN wall — a solid cell with air on both
    // sides — so a decorative 1-cell pillar is a pointless bomb target. A
    // generated wall must be a RUN: an isolated cell is thickened on a side
    // that carries no path (vertical corridor / horizontal aisle / start
    // drop); if both sides carry the path, the decoration is removed. The
    // intentional bombable blocks live on ROOMS (asym patches), never here.
    {
        const int pa = gapT ? kGapA : kVertExitA;
        const int pb = gapT ? kGapB : kVertExitB;
        const int qa = gapS ? kGapA : kVertExitA;
        const int qb = gapS ? kGapB : kVertExitB;
        const int near = std::min(std::min(pa, pb), std::min(qa, qb));
        const bool start = (mask & SHAPE_START) != 0;
        const int startNear = (mask & SHAPE_2GAP) ? kGapA : kVertExitA;
        // Is this cell part of a path the room needs (and so may not become
        // a wall)? The corridor spans every band; the horizontal aisle only
        // band 1; the spawn drop only bands 0/1.
        auto keep = [&](int band, int x) {
            if (x == pa || x == pb || x == qa || x == qb) return true;   // vertical corridor
            if ((mask & SHAPE_H) && band == 1 && x <= near) return true;
            if (start && band == 0 && x >= 2 && x <= ((mask & SHAPE_HOT) || arch == 14 ? startNear : std::min(startNear, (mask & SHAPE_LOWTOP) ? 4 : 6))) return true;
            if (start && band == 1 && x == 4) return true;  // HotDrop column
            return false;
        };
        auto solid = [&](int band, int x) {
            return model.tiles[band * kRoomWidth + x]
                       != (int)TileType::AIR;
        };
        // BAND 1 ONLY (user report 2026-10-24, screenshot stuck_002.png): the
        // ceiling and floor rows are the VERTICAL APERTURES. Opening an
        // isolated cell there invents a hole the room below/above need not
        // have — the player fell through a 4/5 hole the neighbour's ceiling
        // walls, landed inside it and stopped falling. Decoration lives in the
        // walkable band, which is also the only one a bomb punch can reach.
        for (int band = 1; band < 2; ++band) {
            for (int x = 1; x < kRoomWidth - 1; ++x) {
                if (!solid(band, x) || solid(band, x - 1)
                        || solid(band, x + 1)) {
                    continue;                     // part of a run
                }
                const bool leftFree = !keep(band, x - 1);
                const bool rightFree = !keep(band, x + 1);
                int cand = -1;
                if (leftFree && !rightFree) cand = x - 1;
                else if (rightFree && !leftFree) cand = x + 1;
                else if (leftFree && rightFree) cand = (x < 5) ? x - 1 : x + 1;
                if (cand >= 0) {
                    model.tiles[band * kRoomWidth + cand] =
                        model.tiles[band * kRoomWidth + x];
                } else {
                    model.tiles[band * kRoomWidth + x] = (int)TileType::AIR;
                }
            }
        }
    }
    // N=4 (2026-10-24): one row per drawn band. The plan is built in three
    // rows (0 ceiling / 1 shaft / 2 floor+water); band 2 is DERIVED as the
    // vertical route's continuation — open only at the room's exit columns
    // (3/6 for a two-gap shape, 8/9 otherwise), walls everywhere else. So the
    // cave has two real walkable bands with no inserted AIR pad, and every
    // other band-1 column stays WALLED in band 2: that wall is exactly what
    // the whole-cave M1 strip needs (a locked door / async block paints one
    // band and requires the others walled at its column), which is why band 2
    // is NOT a copy of band 1 — a copy left the block scan with no legal cell
    // and level 7 lost its async room entirely.
    // Every planned shape takes this path, including the SHAPE_GATE ones: with
    // locked doors disabled (PlanFor: p.gate = false) the only gate shapes are
    // the PHASE corridors, whose blink is a band-1 PF cell on the corridor
    // column — the same column band 2 keeps open — so the blink still gates the
    // whole passage and no M1 strip is involved. A real LOCKED DOOR would have
    // to come back here: its strip may only be painted on band 1 (2-patch cap)
    // while band 2 must stay open for the descent, which needs the landing
    // design (enter one side, cross the door, descend on the other).
    {
        const int routeA = gapT ? kGapA : kVertExitA;
        const int routeB = gapT ? kGapB : kVertExitB;
        const int routeC = gapS ? kGapA : kVertExitA;
        const int routeD = gapS ? kGapB : kVertExitB;
        std::vector<int> three = model.tiles;   // rows 0,1,2
        model.tiles.assign(kRoomWidth * 4, (int)TileType::AIR);
        for (int x = 0; x < kRoomWidth; ++x) {
            model.tiles[0 * kRoomWidth + x] = three[0 * kRoomWidth + x];
            model.tiles[1 * kRoomWidth + x] = three[1 * kRoomWidth + x];
            // CHANNEL: band 2 is the open LOW CHANNEL under the hot ceiling, from
            // the side aperture to the other side. The N=4 rewrite made band 2
            // route-only, which sealed the side entry of every channel room
            // with no ceiling shaft (level 12 room 6, level 14 room 9: the
            // player entered at band 1, cell 0 and could go nowhere).
            const bool flipRoom = (mask & SHAPE_FLIP) != 0;   // offset room: band 2 opens under the BOTTOM exits only
            const bool route = (((!flipRoom && (x == routeA || x == routeB)) || x == routeC || x == routeD)
                    && three[1 * kRoomWidth + x] == (int)TileType::AIR)
                    || (mask & SHAPE_CHANNEL);
            if (bandArt) {
                // The lower chamber: open, with the archetype's third row as
                // its ledges. Cells 0/1/7 stay SOLID on purpose — the outer
                // edge is a wall in every band (the H side link lives in band
                // 1 only) and the async block / door scan needs a column where
                // band 2 is solid (a strip paints ONE band; every band it does
                // not paint must be walled at its column, 2026-10-24).
                // A WATER shape keeps a NICHE above the miner's rock: the
                // miner stands on the floor band's top edge (y = 96 px for a
                // 4-band room), which is the LAST 12 lines of band 2 — with the
                // slab solid there the PF (priority) hid him inside the wall
                // ("the miner is inside the ground", user 2026-10-24, level 5
                // room 5). Cell +1 too: his 8-px sprite starts at px 39, so it
                // straddles two cells.
                // EVERY shape keeps the niche: the miner's room is not always
                // a water room (level 1's goal is a plain shape), and the gate
                // in convert now refuses any model where his body cell is
                // solid. Two cells because his 8-px sprite straddles them.
                const bool minerNiche = (mask & SHAPE_MINER)
                        && (x == kMinerCell || x == kMinerCell + 1);
                const bool pillar = (x == 0 || x == 1 || x == 7);
                const bool archWall = kArch[arch][2][x] == '#';
                model.tiles[2 * kRoomWidth + x] = (route || minerNiche
                        || (!pillar && !archWall))
                        ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
            } else {
                // Water rooms take this path (bandArt is off for them), so the
                // miner niche has to be carved here.
                model.tiles[2 * kRoomWidth + x] = (route
                        || ((mask & SHAPE_MINER)
                            && (x == kMinerCell || x == kMinerCell + 1)))
                        ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
            }
            model.tiles[3 * kRoomWidth + x] = three[2 * kRoomWidth + x];
        }
        // wideBottom is a crunch room's ESCAPE below band 2: its floor is
        // band 3 (index 2), not only the cave floor (band 4) — a 2-cell hole
        // there was a death trap (user rule 2026-10-26: >= 4 cells).
        if (mask & SHAPE_WS) {
            for (int x = kGapA; x <= kGapB; ++x) {
                model.tiles[2 * kRoomWidth + x] = (int)TileType::AIR;
            }
        }
        model.height = 4;
    }
    if (mask & SHAPE_PROFILE) {
        std::set<int> top, bottom;
        for (int x = 0; x < kRoomWidth; ++x) {
            if (model.tiles[x] == (int)TileType::AIR) top.insert(x);
            if (model.tiles[3 * kRoomWidth + x] == (int)TileType::AIR)
                bottom.insert(x);
        }
        VProfile pr;
        if (PickVerticalProfile(top, bottom, (mask & SHAPE_VHOT) != 0,
                                (mask >> kProfShift) & 3, pr)) {
            for (int x = 0; x < kRoomWidth; ++x) {
                model.tiles[1 * kRoomWidth + x] = (x >= pr[0] && x <= pr[1])
                        ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
                model.tiles[2 * kRoomWidth + x] = (x >= pr[2] && x <= pr[3])
                        ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
            }
            model.mid_band_type = (mask & SHAPE_VHOT) ? 1 : 0;
        }
    }
    if ((mask & SHAPE_GATEH) && model.height == 4) {
        model.tiles[0 * kRoomWidth + 4] = (int)TileType::SOLID_WALL;
        model.tiles[2 * kRoomWidth + 4] = (int)TileType::SOLID_WALL;
        model.tiles[3 * kRoomWidth + 4] = (int)TileType::SOLID_WALL;
        model.tiles[1 * kRoomWidth + 4] = (int)TileType::AIR;
    }
    if ((mask & SHAPE_GATEWALL) && model.height == 4) {
        model.tiles[0 * kRoomWidth + 7] = (int)TileType::SOLID_WALL;
        model.tiles[2 * kRoomWidth + 7] = (int)TileType::SOLID_WALL;
        model.tiles[3 * kRoomWidth + 7] = (int)TileType::SOLID_WALL;
        model.tiles[1 * kRoomWidth + 7] = (int)TileType::AIR;
    }
    // HOT WALLS NEED RUN-OUT (user 2026-11-10, level 14 room 9): a player who enters a
    // hot band from the side arrives with inertia and cannot stop within one tile, so
    // the first two cells of the hot row at the side aperture stay open.
    if ((mask & SHAPE_H) && model.height == 4 && model.mid_band_type == 1
            && model.tiles[1 * kRoomWidth + 0] == (int)TileType::AIR) {
        model.tiles[1 * kRoomWidth + 1] = (int)TileType::AIR;
    }
    // THE SIDE LINK LIVES IN BAND 1 ONLY (user report 2026-11-17, level 32: "a
    // horizontal link with a different number of rows for the gap, the player
    // gets stuck inside a wall"). The room exit fires at the screen edge in ANY
    // open band and never tests the neighbour, so every room must open the SAME
    // bands at cell 0. The channel's low band 2 ran edge to edge (cell 0
    // included), so a player walking out at band 2 landed in the band-1-only
    // neighbour's wall. Band 2 keeps cell 0 solid: the room is entered at band
    // 1 and dropped into the channel from cells 1/2 (the hot ceiling starts at
    // cell 3).
    if ((mask & SHAPE_H) && model.height == 4)
        model.tiles[2 * kRoomWidth + 0] = (int)TileType::SOLID_WALL;
    // SEALED AIR (user 2026-11-10: enemies inside holes the player never
    // reaches): air that no opening of the room connects to is decoration at
    // best and an unfightable enemy cage at worst. Wall it up - except the
    // goal room's miner niche, which the rescue needs.
    if (model.height == 4) {
        bool seen[4][kRoomWidth] = {};
        std::vector<std::pair<int, int>> st;
        auto seed = [&](int y, int x) {
            if (model.tiles[y * kRoomWidth + x] == (int)TileType::AIR
                    && !seen[y][x]) {
                seen[y][x] = true;
                st.push_back({y, x});
            }
        };
        for (int x = 0; x < kRoomWidth; ++x) { seed(0, x); seed(3, x); }
        for (int y = 0; y < 4; ++y) seed(y, 0);          // side aperture
        while (!st.empty()) {
            const auto [y, x] = st.back();
            st.pop_back();
            static const int dy[4] = {1, -1, 0, 0}, dx[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                const int ny = y + dy[k], nx = x + dx[k];
                if (ny >= 0 && ny < 4 && nx >= 0 && nx < kRoomWidth)
                    seed(ny, nx);
            }
        }
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < kRoomWidth; ++x) {
                const bool niche = (mask & SHAPE_MINER) && y == 2
                        && (x == kMinerCell || x == kMinerCell + 1);
                if (model.tiles[y * kRoomWidth + x] == (int)TileType::AIR
                        && !seen[y][x] && !niche)
                    model.tiles[y * kRoomWidth + x] = (int)TileType::SOLID_WALL;
            }
    }
    return model;
}

// Deterministic integer mix: the layout's only source of (reproducible)
// variation. No RNG, no clock — two runs must be byte-identical.
unsigned LayoutMix(unsigned a, unsigned b) {
    unsigned h = a * 2654435761u ^ (b + 0x9E3779B9u);
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return h;
}

// LAYOUT (user rule 2026-10-24): the room GRID comes first, the exits follow
// from ADJACENCY (RoomShapeMask). A connected set of `rooms` cells is grown on
// a 5x5 lattice, then the GOAL room is moved to the end of the walk: it is the
// LEAF farthest from the start, because the miner stands there and the level
// ends by touching him — a goal room continues nowhere.
//
// Complexity RAMPS with the level (user rule 2026-10-24: the multi-block maze
// is a level-15+ shape of level; early levels stay corridors):
//   maxTouch 1 (levels < 6)  : a new cell may touch ONE placed cell -> corridor
//   maxTouch 2 (levels < 15) : a second touch is allowed -> one loop/branch
//   maxTouch 3 (levels 15+)  : free growth -> the drawn maze, where the
//                              approach to the goal can be reached two ways
std::vector<GridPos> LevelLayoutSalt(int level, int rooms, unsigned salt,
                                     bool* waterLeaf) {
    const int n = rooms < 2 ? 2 : rooms;
    const int maxTouch = level < 6 ? 1 : (level < 15 ? 2 : 3);
    // Levels 1-20 keep the 5x5 lattice (their layouts must not move); 21-32 get 7x7 so up
    // to 32 rooms fit (positions are 4-bit).
    const int kGridW = level > 20 ? 7 : 5;
    const int kGridH = kGridW;
    bool used[7][7] = {};
    std::vector<GridPos> walk;
    walk.reserve(n);
    used[0][0] = true;                  // the start room (top-left)
    walk.push_back(GridPos{0, 0});
    auto touch = [&](int x, int y) {
        int t = 0;
        if (x > 0 && used[y][x - 1]) ++t;
        if (x + 1 < kGridW && used[y][x + 1]) ++t;
        if (y > 0 && used[y - 1][x]) ++t;
        if (y + 1 < kGridH && used[y + 1][x]) ++t;
        return t;
    };
    for (int step = 1; step < n; ++step) {
        if (level < 6) {
            // Levels 1-5 are a straight vertical corridor (the ramp the
            // user asked for): the stem just keeps going down, which also
            // guarantees the hazard roles have a vertical room to host.
            const GridPos last = walk.back();
            const GridPos down{last.x, last.y + 1};
            if (down.y < kGridH) {
                used[down.y][down.x] = true;
                walk.push_back(down);
                continue;
            }
        }
        std::vector<GridPos> cand;
        for (int y = 0; y < kGridH; ++y) {
            for (int x = 0; x < kGridW; ++x) {
                if (used[y][x]) continue;
                const int t = touch(x, y);
                if (t == 0 || t > maxTouch) continue;
                cand.push_back(GridPos{x, y});
            }
        }
        if (cand.empty()) {             // ramp too tight: relax to any touch
            for (int y = 0; y < kGridH; ++y) {
                for (int x = 0; x < kGridW; ++x) {
                    if (!used[y][x] && touch(x, y) > 0) {
                        cand.push_back(GridPos{x, y});
                    }
                }
            }
        }
        if (cand.empty()) break;        // lattice full (cannot happen <= 20)
        GridPos p;
        const GridPos stem{0, 1};
        bool stemmed = false;
        if (step == 1) {
            // The start room always opens DOWNWARD (a stem) before the layout
            // fans out: the drawn layouts start with `S` above a single room,
            // and it also guarantees a VERTICAL room early on, which the
            // hazard roles (hot band, phase blink) need to exist at all.
            for (const GridPos& c : cand) {
                if (c.x == stem.x && c.y == stem.y) { p = c; stemmed = true; }
            }
        }
        if (!stemmed) {
            p = cand[LayoutMix((unsigned)level + salt * 977u, (unsigned)step) % cand.size()];
        }
        used[p.y][p.x] = true;
        walk.push_back(p);
    }
    // Goal = the leaf (exactly one neighbour) farthest from the start.
    auto degree = [&](const GridPos& p) {
        int d = 0;
        if (p.x > 0 && used[p.y][p.x - 1]) ++d;
        if (p.x + 1 < kGridW && used[p.y][p.x + 1]) ++d;
        if (p.y > 0 && used[p.y - 1][p.x]) ++d;
        if (p.y + 1 < kGridH && used[p.y + 1][p.x]) ++d;
        return d;
    };
    auto dist = [&](const GridPos& p) {
        return std::abs(p.x) + std::abs(p.y);   // start is (0,0)
    };
    int best = -1;
    int bestD = -1;
    // User rule 2026-10-29: a water room has no entry at its bottom, so from
    // level 4 (water goals) the goal is a leaf whose one neighbour is NOT below.
    for (int pass = 0; pass < 2 && best < 0; ++pass) {
        for (int i = 1; i < (int)walk.size(); ++i) {
            if (degree(walk[i]) != 1) continue; // leaves only: the goal never
            if (pass == 0 && level >= 4 && walk[i].y + 1 < kGridH
                    && used[walk[i].y + 1][walk[i].x]) continue;
            const int d = dist(walk[i]);        // continues anywhere
            if (d > bestD) { bestD = d; best = i; }
        }
    }
    if (best > 0) {
        std::swap(walk[best], walk.back());     // the goal room is the LAST room
    }
    if (waterLeaf) {
        *waterLeaf = best > 0 && !(walk.back().y + 1 < kGridH
                                   && used[walk.back().y + 1][walk.back().x]);
    }
    return walk;
}

bool HasRoomAt(const std::vector<GridPos>& walk, int x, int y);

// Rooms (not the start, not the goal) with a vertical link and NO side link: the only rooms that
// can be hot (user rule 2026-11-16: a hot room has no side exit).
int VerticalOnlyRooms(const std::vector<GridPos>& walk) {
    int n = 0;
    for (int i = 1; i + 1 < (int)walk.size(); ++i) {
        const GridPos& p = walk[i];
        const bool v = HasRoomAt(walk, p.x, p.y - 1) || HasRoomAt(walk, p.x, p.y + 1);
        const bool h = HasRoomAt(walk, p.x - 1, p.y) || HasRoomAt(walk, p.x + 1, p.y);
        if (v && !h) ++n;
    }
    return n;
}

// First salt whose goal has nothing below it (salt 0 = the old layout) AND that offers a vertical-only
// room (from level 5, for the hot role). When no salt offers one, the one with the most (and a valid goal)
// wins.
int GateCapacity(int level, const std::vector<GridPos>& walk, int* freeCorridors = nullptr, int* crunchHosts = nullptr,
                 std::vector<int>* sigs = nullptr);   // PlanGates' mandatory walls (below)
inline int kBombsRule(int level);

// The k-th best layout of a level (k = g_layoutPick[level]): when the finished level has a problem a layout cannot
// avoid (no host for a cell, too few enemy kinds), the outer loop asks for the next candidate.
static int g_layoutPick[64];
static int g_layoutRetries = 0;
static int g_repairPasses = 0;    // stage rebuilds forced by the repair loop (Stage C aims at 0)   // levels rebuilt on their next layout (Stage B aims at 0)

std::vector<GridPos> LevelLayout(int level, int rooms) {
    struct Cand { bool sat; int score; int novel; unsigned salt; std::vector<GridPos> walk; std::vector<int> sigs; };
    static std::map<std::pair<int, int>, std::vector<Cand>> cache;   // the salt search is deterministic
    static std::set<int> usedSigs;                 // room signatures of the levels laid out so far
    auto pickFrom = [&](std::vector<Cand>& c) {
        const int k = (level >= 0 && level < 64) ? g_layoutPick[level] : 0;
        return c[std::min<size_t>(k, c.size() - 1)].walk;
    };
    if (const auto hit = cache.find({level, rooms}); hit != cache.end()) return pickFrom(hit->second);
    const auto t0 = std::chrono::steady_clock::now();
    struct Tm { std::chrono::steady_clock::time_point t; int lv; ~Tm() { if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "layout search L%d: %lld ms\n", lv, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count()); } } tm{t0, level};
    // ONE vertical-only room from level 5 (a hot role needs it). Asking for one per hot role (up to 3)
    // swapped 14+ layouts for longer winding ones and level 19 needed a second power cell it could not
    // place; one keeps salt 0 (the old layout) for every level that already has such a room.
    const int hotWant = level >= 5 ? 1 : 0;
    std::vector<GridPos> walk;
    std::vector<Cand> cands;
    int bestPure = -1;
    std::vector<GridPos> bestOld;
    int satFound = 0;
    const unsigned maxSalt = level >= 6 ? (std::getenv("SAVIOR_SALTS") ? (unsigned)std::atoi(std::getenv("SAVIOR_SALTS")) : 12000u) : 200u;
    // Fast pass: only layouts whose plan holds the rule's walls are examined in full; when none does, a
    // second (slow) pass scores them all so the best of the rest is chosen.
    for (int pass = 0; pass < 2; ++pass) {
    if (pass == 1 && (level < 6 || !cands.empty())) break;
    satFound = 0;
    for (unsigned salt = 0; salt < maxSalt; ++salt) {
        bool ok = true;
        walk = LevelLayoutSalt(level, rooms, salt, &ok);
        if (level < 4) { cands.push_back({true, 0, 0, salt, walk, {}}); break; }
        if (!ok) continue;
        const int pure = VerticalOnlyRooms(walk);
        if (level >= 6) {
            if (pass == 0 && GateCapacity(level, walk) < kBombsRule(level)) continue;
            int freeH = 0, crunchH = 0;
            std::vector<int> sigs;
            const int cap = std::min(GateCapacity(level, walk, &freeH, &crunchH, &sigs), kBombsRule(level));
            int novel = 0;
            for (int sg : std::set<int>(sigs.begin(), sigs.end())) if (!usedSigs.count(sg)) ++novel;
            // a side-link room left over for the phase wall (phase walls sit in corridors, from level 6),
            // the locked doors (level 15+), a moth, a snake, a cell and a miner (level 12+), and from
            // level 14 a through room for the crunch
            const bool crunchOk = level < 14 || crunchH >= 1;
            const int needFree = (level >= 26 ? 4 : level >= 21 ? 3 : level >= 15 ? 2 : 1) + (level >= 12 ? 4 : 0);
            const bool sat = pure >= hotWant && cap >= kBombsRule(level) && freeH >= needFree && crunchOk;
            const int score = (pure >= hotWant ? 100 : 0) + cap + (freeH >= needFree ? 50 : 0) + (crunchOk ? 50 : 0);
            cands.push_back({sat, score, novel, salt, walk, sigs});
            if (sat && ++satFound >= 120) break;   // plenty to choose from (and to fall back on)
            continue;
        }
        if (pure >= hotWant) { cands.push_back({true, 0, 0, salt, walk, {}}); break; }
        if (pure > bestPure) { bestPure = pure; bestOld = walk; }
    }
    }
    if (cands.empty()) cands.push_back({true, 0, 0, 0, bestOld.empty() ? walk : bestOld, {}});
    // layouts that meet the target first, fewest NEW shapes first (the shape library has 126 slots), then salt;
    // when none meets it, the best score. Only the first 24 are kept.
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.sat != b.sat) return a.sat;
        if (!a.sat && a.score != b.score) return a.score > b.score;
        return a.novel < b.novel;
    });
    if (cands.size() > 24) cands.resize(24);
    if (level >= 6) usedSigs.insert(cands[0].sigs.begin(), cands[0].sigs.end());
    auto& slot = cache[{level, rooms}];
    slot = cands;
    return pickFrom(slot);
}

bool HasRoomAt(const std::vector<GridPos>& walk, int x, int y) {
    for (const GridPos& pos : walk) {
        if (pos.x == x && pos.y == y) {
            return true;
        }
    }
    return false;
}

// How the player FIRST enters room `i` of a level: BFS over the room grid from
// the start room (index 0). 1 = from the room ABOVE (he is going down), 2 =
// from the room BELOW (going up), 0 = from the side (or the start room).
// A tie between equally short routes prefers a vertical parent.
// User rule 2026-10-28: a hcrunch sits on band 3 where he arrives falling (time
// to react) and on band 2 where he arrives climbing; a room first entered from
// the side never hosts one.
int FirstEntry(const std::vector<GridPos>& walk, int i) {
    const int n = (int)walk.size();
    std::vector<int> dist(n, -1);
    std::vector<int> queue{0};
    dist[0] = 0;
    auto indexAt = [&](int x, int y) {
        for (int k = 0; k < n; ++k) {
            if (walk[k].x == x && walk[k].y == y) return k;
        }
        return -1;
    };
    static const int kDx[4] = {0, 0, -1, 1};
    static const int kDy[4] = {-1, 1, 0, 0};      // above, below, left, right
    for (size_t h = 0; h < queue.size(); ++h) {
        const GridPos& g = walk[queue[h]];
        for (int d = 0; d < 4; ++d) {
            const int k = indexAt(g.x + kDx[d], g.y + kDy[d]);
            if (k >= 0 && dist[k] < 0) {
                dist[k] = dist[queue[h]] + 1;
                queue.push_back(k);
            }
        }
    }
    if (i == 0 || dist[i] < 0) return 0;
    for (int d = 0; d < 2; ++d) {                  // vertical parent first
        const int k = indexAt(walk[i].x + kDx[d], walk[i].y + kDy[d]);
        if (k >= 0 && dist[k] == dist[i] - 1) return d == 0 ? 1 : 2;
    }
    return 0;
}

// --- 2026-10-20: per-room ROLE (the HERO-style variety) ---------------------
// The generated stage used to be one shape with a bat; a level now alternates
// hazard rooms and normal rooms, and the last room can be a WATER goal
// (raft/tentacle + miner). Thresholds grow with the level number.
enum class Role { Normal, Hot, Gate, WaterGoal, Phase, Hcrunch };

struct LevelPlan {
    bool hot = false;       // hot row-1 bands
    bool gate = false;      // keyed gate room
    bool water = false;     // water goal (last room)
    bool tentacle = false;  // water goal hazard (otherwise a raft)
    bool extra = false;     // second enemy in normal rooms
    bool phase = false;     // blinking gate (timing room)
    bool hcrunch = false;   // horizontal crunch band (object-free room)
    bool patch = false;     // solid async block in normal rooms (a ledge)
    bool patch2 = false;    // a second block, opposite side (same room)
    bool twogap = false;    // two-gap vertical links (route choice)
};

LevelPlan PlanFor(int level) {
    LevelPlan p;
    p.hot = level >= 5;       // user rule 2026-11-10: hot walls only from level 5
    p.water = level >= 4;
    // Locked doors are DISABLED (user report 2026-10-21: level 13 could not
    // be completed). The door is an M1 column stripe, so it may only sit on a
    // column walled in bands 0/2 — i.e. NOT on a vertical corridor — and the
    // corridor is the only vertical passage. A true locked door needs
    // per-PAIR exit columns (a redesign); until then the gate role is played
    // by the blinking PHASE corridor, which does gate the corridor legally.
    p.gate = false;
    p.tentacle = level >= 7;
    p.extra = level >= 9;
    p.phase = level >= 6;       // timing gate on the corridor (was >= 11)
    p.hcrunch = level >= 14;    // crunch band sweeps the row-1 prefix
    p.patch = level >= 7;       // async block, now and then in normal rooms
    p.patch2 = level >= 12;     // two blocks (one per side) in that room
    // Exit-count variety (user rule 2026-10-21): from level 6 alternate the
    // vertical link scheme. A two-gap level has TWO separate exits at the top
    // and at the bottom (cells 3 and 6); a plain level has ONE wide exit
    // (cells 8-9). Same shape library, so the 6-bit shape index still fits.
    p.twogap = level >= 6 && level % 2 == 0;   // 6, 8, 10, ... 20
    return p;
}

std::vector<Role> HazardCycle(const LevelPlan& p) {
    std::vector<Role> h;
    if (p.hot) h.push_back(Role::Hot);
    if (p.gate) h.push_back(Role::Gate);
    if (p.phase) h.push_back(Role::Phase);
    if (p.hcrunch) h.push_back(Role::Hcrunch);
    return h;
}

Role RoleForRoom(int roomIndex, int roomCount, const LevelPlan& p) {
    if (roomIndex == roomCount - 1) {
        return p.water ? Role::WaterGoal : Role::Normal;
    }
    if (roomIndex == 0 || roomIndex % 2 == 0) {
        return Role::Normal;              // hazards alternate with breathers
    }
    const std::vector<Role> h = HazardCycle(p);
    if (h.empty()) return Role::Normal;
    return h[((roomIndex - 1) / 2) % h.size()];
}

// Exit mask a room's SHAPE must carry (see the layout notes above).
int RoomShapeMask(int levelNumber, const std::vector<GridPos>& walk,
                  const GridPos& pos, int roomIndex, Role role,
                  bool twogap, bool goal = false, int gateKind = 0,
                  const std::map<std::pair<int, int>, int>* links = nullptr) {
    int mask = 0;
    if (gateKind == 1) mask |= SHAPE_GATEWALL | SHAPE_S1;   // narrow bottom exit: the cells beside the pocket wall stay solid
    if (gateKind == 2) mask |= SHAPE_GATEH;
    if (goal) mask |= SHAPE_MINER;
    // Level 6+ (user rule 2026-12-08): the link flavour alternates with the grid
    // row, and a through room's bottom takes the OTHER flavour than its top
    // (SHAPE_FLIP), so no room is a straight fall. VerticalAperture pairing
    // repairs whatever hazard / start rooms break.
    const bool offsetLevel = levelNumber >= 6;
    const bool linkN = HasRoomAt(walk, pos.x, pos.y - 1), linkS = HasRoomAt(walk, pos.x, pos.y + 1);
    // Stage A: the plan may fix the flavour of single links (plain where a gate needs it, two-gap to
    // enclose a pocket); every other link keeps the row-parity default.
    auto defGap = [&](int yUp) { return ((yUp + 1 + (twogap ? 1 : 0)) & 1) != 0; };
    auto gapOf = [&](int yUp) {
        if (links) {
            const auto it = links->find({pos.x, yUp});
            if (it != links->end()) return it->second != 0;
        }
        return defGap(yUp);
    };
    bool gTop = offsetLevel ? (linkN ? gapOf(pos.y - 1) : defGap(pos.y - 1)) : twogap;
    // a room with no link above (the start room) follows a flavour the plan fixed below it
    if (offsetLevel && !linkN && linkS && links && links->count({pos.x, pos.y})) gTop = gapOf(pos.y);
    const bool gBot = offsetLevel && linkS ? gapOf(pos.y) : gTop;
    if (gTop) mask |= SHAPE_2GAP;
    if (HasRoomAt(walk, pos.x, pos.y - 1)) mask |= SHAPE_N;
    if (HasRoomAt(walk, pos.x, pos.y + 1)) mask |= SHAPE_S;
    // Link `i` joins walk[i] -> walk[i+1]; a room's TOP uses link i-1 and its
    // BOTTOM uses link i, so alternating the width per link makes every
    // through-room's top/bottom differ (user rule 2026-10-21).
    // The width is a property of the LINK, so both rooms must derive it from the
    // same thing: the grid row of the upper room (user report 2026-10-29, level 18
    // room 5: the walk-index parity used before disagreed across links the walk
    // does not follow, leaving a hole in a ceiling with nothing above it). In a
    // vertical stack the links alternate wide/narrow, so top != bottom still.
    // User rule 2026-11-10: from EVERY level (it used to start at level 6), so
    // no through room has the same gap at the top and at the bottom.
    {
        if ((mask & SHAPE_N) && (pos.y - 1) % 2 == 0) mask |= SHAPE_N1;
        if ((mask & SHAPE_S) && pos.y % 2 == 0) mask |= SHAPE_S1;
    }
    // Side openings come from ADJACENCY (user rule 2026-10-24). ONE bit covers
    // both sides: the playfield is reflected, cell 0 is drawn on both edges, so
    // a room with a single horizontal neighbour also shows a dead aperture on
    // its far side (the exit scan finds no room there and the player stops at
    // the edge — it cannot tear a transition).
    if (HasRoomAt(walk, pos.x - 1, pos.y)
            || HasRoomAt(walk, pos.x + 1, pos.y)) {
        mask |= SHAPE_H;
    }
    if (roomIndex == 0) mask |= SHAPE_START;   // the level's spawn room
    if (roomIndex == 0 && levelNumber < 6) mask |= SHAPE_LOWTOP;
    if (IsChannelRoom(levelNumber, walk, pos)) {
        mask |= SHAPE_CHANNEL;
    } else {
        // Phase keeps the plain corridor (band 2 open edge to edge); only the
        // keyed gate walls band 2 off.
        if (role == Role::Gate) mask |= SHAPE_GATE;
        if (role == Role::WaterGoal) mask |= SHAPE_WATER;
    }
    if (offsetLevel && (mask & SHAPE_S) && gBot != gTop
            && !(mask & (SHAPE_START | SHAPE_GATE | SHAPE_CHANNEL | SHAPE_WATER | SHAPE_GATEH)))
        mask |= SHAPE_FLIP;
    if (mask & SHAPE_GATEH) mask &= ~(SHAPE_2GAP | SHAPE_FLIP);   // plain exits only: the lobby is clean
    return mask;
}

// One room's objects. The editor's caps are the contract: <= 2 objects per
// room (enemies + lamps + miner) and <= 1 element per tile row (MapCanvas
// kMaxRoomElements / ElementInRow, verify_build repeats the 2-object cap).
// Row = y/4 (rows 0/1/2), the same conversion convert uses.
void AddEnemy(RoomData& room, EnemyType type, float x, float y, float speed,
              float rangeMax, int dir = 1) {
    EnemyData e;
    e.type = (int)type;
    e.x = x;
    e.y = y;
    e.range_min = 0.0f;
    e.range_max = rangeMax;
    e.speed = speed;
    e.dir = dir;
    if (type == EnemyType::SPIDER && SpiderForcedDir(y) != 0)
        e.dir = SpiderForcedDir(y);     // never sweep out of the cave
    room.enemies.push_back(e);
}

int RowOf(float y) { return (int)y / 4; }

bool RowOccupied(const RoomData& room, int row) {
    for (const EnemyData& e : room.enemies) {
        if (RowOf(e.y) == row) return true;
    }
    for (const LampData& l : room.lamps) {
        if (RowOf(l.y) == row) return true;
    }
    return false;
}

int ObjectCount(const RoomData& room) {
    return (int)(room.enemies.size() + room.lamps.size());
}

// ---- placement primitives (user rules 2026-10-21) -------------------------
// A shape's tiles: 0 = air, non-zero = wall (a hot row-1 wall is still solid).
// Enemies and lamps must never sit inside a wall — the SNAKE is the documented
// exception (it lives in the wall and needs open air on the side it faces).
bool CellAir(const ModelData& m, int band, int cell) {
    return cell >= 0 && cell < kRoomWidth
        && m.tiles[band * kRoomWidth + cell] == 0;
}

// Length of the horizontal air run through `cell` of `band` on the MIRRORED
// 20-column row (cell c and 19-c are the same air). A bat in a 1- or 2-cell
// notch can never be met by a player flying the room (user report 2026-11-11,
// level 3 room 2: a bat inside a one-cell pocket of the shaft wall).
int AirRun(const ModelData& m, int band, int cell) {
    auto air = [&](int f) {          // f = 0..19 on the full row
        const int c = f < kRoomWidth ? f : 2 * kRoomWidth - 1 - f;
        return CellAir(m, band, c);
    };
    if (!air(cell)) return 0;
    int lo = cell, hi = cell;
    while (lo > 0 && air(lo - 1)) --lo;
    while (hi < 2 * kRoomWidth - 1 && air(hi + 1)) ++hi;
    return hi - lo + 1;
}
constexpr int kMinEnemyRun = 4;      // a moving creature needs room to move
// No creature or pickup in the first / last two columns of a room (user 2026-12-09: a bat one column from
// the side left the player no room to enter and stand still; a bomb pack on the first column was taken
// without being noticed). Cells are mirrored to the right half. EXCEPTION (user): the SECOND column is fine
// when the first one is a wall in that band.
constexpr int kEdgeCols = 2;

// Nearest AIR cell of `band` to `prefer` (search outward), or -1 if the band is
// fully solid.
bool EdgeOk(const ModelData& m, int band, int c) {
    if (c >= kEdgeCols) return true;
    return c == 1 && band >= 0 && band < m.height && m.tiles[band * m.width] != (int)TileType::AIR;
}

int NearestAir(const ModelData& m, int band, int prefer) {
    if (prefer < 0) prefer = 0;
    if (prefer >= kRoomWidth) prefer = kRoomWidth - 1;
    if (EdgeOk(m, band, prefer) && CellAir(m, band, prefer)) return prefer;
    for (int d = 1; d < kRoomWidth; ++d) {
        if (prefer - d >= 0 && EdgeOk(m, band, prefer - d) && CellAir(m, band, prefer - d)) return prefer - d;
        if (EdgeOk(m, band, prefer + d) && CellAir(m, band, prefer + d)) return prefer + d;
    }
    return -1;
}

// A normal-room BAT hangs at the TOP of band 1 (row 4 = px 48, drawn 48..60 with its
// 2 px bob): a player standing on that band's floor (feet at px 72) has his beam there,
// so he can shoot it. Row 5 (px 60..72) sat ON the floor, 10 px under the beam: nobody
// could hit it (user report 2026-11-06, level 20 room 11: the playbot stood under it
// holding fire until the time ran out). It used to alternate 4/5 by level parity.
constexpr float kBatRow = 4.0f;

// Columns of the EXIT GAPS of a shape: the air cells of a ceiling/floor row that has at
// most 4 of them (a sparse row's own air cells ARE the vertical opening).
std::vector<int> ExitGapCells(const ModelData& m) {
    std::vector<int> gaps;
    for (const int row : {0, m.height - 1}) {
        int n = 0;
        for (int c = 0; c < kRoomWidth; ++c) n += m.tiles[row * kRoomWidth + c] == 0 ? 1 : 0;
        if (n > 4) continue;
        for (int c = 0; c < kRoomWidth; ++c)
            if (m.tiles[row * kRoomWidth + c] == 0) gaps.push_back(c);
    }
    return gaps;
}
// True when cell `c` is on or next to an exit gap.
bool NearExitGap(const ModelData& m, int c) {
    for (int g : ExitGapCells(m)) if (std::abs(g - c) <= 1) return true;
    return false;
}

// SPIDER sweep (user report 2026-11-06, level 20 room 3): a spider whose column is rock
// both above and below sweeps through the wall either way. Slide it along its band to
// the nearest column with a free sweep (not on an exit gap, 3 columns off the room's
// other objects), else drop it.
void FixSpiderSweeps(RoomData& room, const ModelData& sm) {
    const int rowsPerBand = std::max(1, 12 / std::max(1, sm.height));
    auto& es = room.enemies;
    for (size_t k = 0; k < es.size();) {
        EnemyData& e = es[k];
        const int col = (int)std::lround(e.x);
        if (e.type != (int)EnemyType::SPIDER || SpiderSweepFreeIn(sm, e.y, col)) {
            ++k;
            continue;
        }
        const int band = std::min(sm.height - 1, std::max(0, (int)e.y / rowsPerBand));
        bool moved = false;
        for (int d = 2; d <= 18 && !moved; d += 2) {
            for (int sign : {-1, 1}) {
                const int cand = col + sign * d;
                if (cand < 0 || cand > 18 || (cand & 1)) continue;
                if (sm.tiles[band * sm.width + cand / 2] != (int)TileType::AIR) continue;
                if (!SpiderSweepFreeIn(sm, e.y, cand) || NearExitGap(sm, cand / 2)) continue;
                bool clash = false;
                for (size_t q = 0; q < es.size(); ++q)
                    if (q != k && std::abs((int)std::lround(es[q].x) - cand) < 3) clash = true;
                if (clash) continue;
                e.x = (float)cand;
                moved = true;
                break;
            }
        }
        if (moved) ++k; else es.erase(es.begin() + (long)k);
    }
}

// User rule 2026-12-09 (see kEdgeCols): creatures, lamps, keys, power cells and bomb packs keep off the
// first / last two columns (the second one is allowed behind a wall). Creatures sit on model cells
// (x = cell * 2); a snake's x is a column. Move an offender to the nearest fitting cell of its band,
// else drop it.
int BandOfY(const ModelData& sm, float y) {
    const int rowsPerBand = std::max(1, 12 / std::max(1, sm.height));
    return std::min(sm.height - 1, std::max(0, (int)y / rowsPerBand));
}

bool GuardedType(int t) {
    return t == (int)EnemyType::BAT || t == (int)EnemyType::SPIDER || t == (int)EnemyType::GIANT_MOTH
        || t == (int)EnemyType::SNAKE || t == (int)EnemyType::KEY || t == (int)EnemyType::POWER_CELL;
}

int EdgeCellOf(const EnemyData& e) {
    const int x = (int)std::lround(e.x);
    return e.type == (int)EnemyType::SNAKE ? x : x / 2;
}

bool OnEdgeColumns(const EnemyData& e, const ModelData& sm) {
    if (!GuardedType(e.type)) return false;
    return !EdgeOk(sm, BandOfY(sm, e.y), EdgeCellOf(e));
}

void FixEdgeColumns(RoomData& room, const ModelData& sm) {
    auto& es = room.enemies;
    for (size_t k = 0; k < es.size();) {
        if (!OnEdgeColumns(es[k], sm)) { ++k; continue; }
        EnemyData& e = es[k];
        const int band = BandOfY(sm, e.y);
        const bool snake = e.type == (int)EnemyType::SNAKE;
        const bool pickup = e.type == (int)EnemyType::KEY || e.type == (int)EnemyType::POWER_CELL;
        bool moved = false;
        for (int c = 1; c < kRoomWidth - 1 && !moved; ++c) {
            if (!EdgeOk(sm, band, c) || sm.tiles[band * sm.width + c] != (int)TileType::AIR) continue;
            if (pickup ? (band + 1 >= sm.height || CellAir(sm, band + 1, c)) : AirRun(sm, band, c) < kMinEnemyRun) continue;
            const int nx = snake ? c : c * 2;
            bool clash = false;
            for (size_t q = 0; q < es.size(); ++q)
                if (q != k && std::abs((int)std::lround(es[q].x) - nx) < 3) clash = true;
            for (const LampData& lp : room.lamps)
                if (std::abs((int)std::lround(lp.x) - nx) < 3) clash = true;
            if (clash || (e.type == (int)EnemyType::SPIDER && !SpiderSweepFreeIn(sm, e.y, nx))) continue;
            e.x = (float)nx;
            moved = true;
        }
        if (moved) ++k; else es.erase(es.begin() + (long)k);
    }
    for (size_t k = 0; k < room.lamps.size();) {
        if (EdgeOk(sm, BandOfY(sm, room.lamps[k].y), (int)std::lround(room.lamps[k].x) / 2)) ++k;
        else room.lamps.erase(room.lamps.begin() + (long)k);
    }
}

// User rule 2026-10-29 (no forced life loss): an enemy must not sit on the
// player's way through a vertical opening. A ceiling/floor row with only a few
// air cells is an EXIT GAP; a bat at the foot of the gap that drops in (or
// at its head, from below) is hit before the player can aim (the laser is
// horizontal) - found by the playbot on level 2 room 2 (bat under the gap).
// Prefer the nearest air cell at least 2 cells away from every exit gap of the
// rows (a sparse ceiling/floor row's own air cells ARE the gap); -1 if none.
int NearestAirClear(const ModelData& m, int band, int prefer) {
    const int h = m.height;
    auto airCount = [&](int row) {
        int n = 0;
        for (int c = 0; c < kRoomWidth; ++c) n += CellAir(m, row, c) ? 1 : 0;
        return n;
    };
    std::vector<int> gaps;
    if (airCount(0) <= 4) {
        for (int c = 0; c < kRoomWidth; ++c) if (CellAir(m, 0, c)) gaps.push_back(c);
    }
    if (airCount(h - 1) <= 4) {
        for (int c = 0; c < kRoomWidth; ++c) if (CellAir(m, h - 1, c)) gaps.push_back(c);
    }
    auto clear = [&](int c) {
        if (!EdgeOk(m, band, c) || !CellAir(m, band, c) || AirRun(m, band, c) < kMinEnemyRun) return false;
        for (int g : gaps) if (std::abs(g - c) <= 1) return false;
        return true;
    };
    if (prefer < 0) prefer = 0;
    if (prefer >= kRoomWidth) prefer = kRoomWidth - 1;
    if (clear(prefer)) return prefer;
    for (int d = 1; d < kRoomWidth; ++d) {
        if (prefer - d >= 0 && clear(prefer - d)) return prefer - d;
        if (prefer + d < kRoomWidth && clear(prefer + d)) return prefer + d;
    }
    return -1;                          // every air cell of this band is on a gap
}

// N=4 (2026-10-24): the PLANS speak three rows (0 ceiling / 1 shaft / 2 floor)
// but a generated model carries one row per drawn band, band 2 being the
// vertical route's continuation. Placement code that means "the floor / water
// row" must ask for this band, never use the literal 2 (a literal 2 now lands
// in the route shaft, where the cell is usually a wall).
int FloorBand(const ModelData& m) { return m.height > 3 ? m.height - 1 : 2; }
// Object y lives in DISPLAY ROW units of 12 px over the 144-px cave, so a band
// spans 12/height units (4 for a 3-row model, 3 for a 4-row one).
int BandUnits(const ModelData& m) { return m.height > 0 ? 12 / m.height : 4; }
// Where the raft waits (user 2026-10-28, level 11 room 8 / level 14 room 9: it
// sat beside the shaft, so the player dropped past it and it only led to a
// wall). The ferry starts moving RIGHT when ridden (the record has no dir), so
// it belongs in the LEFT half, under the column the player drops through: the
// first cell open from the ceiling down to the water, else the first open
// above the water, else any open water cell. -1 = no open water.
int RaftCell(const ModelData& m) {
    const int w = m.width, last = m.height - 1;
    auto air = [&](int b, int c) {
        return m.tiles[b * w + c] == (int)TileType::AIR;
    };
    for (int c = 1; c < w; ++c) {
        bool open = true;
        for (int b = 0; b <= last && open; ++b) open = air(b, c);
        if (open) return c;
    }
    for (int c = 1; c < w; ++c)
        if (air(last, c) && air(last - 1, c)) return c;
    for (int c = 1; c < w; ++c)
        if (air(last, c)) return c;
    return -1;
}
// The raft's authored y: the kernel floats it on the water surface (line 132,
// plank top 131), so author it there - the editor and the stage then show it
// where the game draws it, not a tile inside the water band.
constexpr float kRaftY = 131.0f / 12.0f;

// An object (cell, bomb pack) stands ON the ground: the cell (full column f) of band b+1
// is solid (and not the water band). User report 2026-12-08: power cells floated.
bool HasFloor(const ModelData& m, const RoomData& room, int band, int f) {
    if (m.width <= 0) return false;
    const int h = (int)m.tiles.size() / m.width;
    if (band + 1 >= h) return false;
    if (room.bottom_band && band + 1 == h - 1) return false;       // water, not ground
    const int mc = f < 10 ? f : 19 - f;
    return m.tiles[(band + 1) * m.width + mc] != 0;
}

// Top y (stage units) of a sprite of `rows` pixel rows that rests on the floor of `band`:
// its last row is the band's last scanline (the extra miner's 8.25 is the same rule).
float GroundY(const ModelData& m, int band, int rows) {
    return (float)((band + 1) * BandUnits(m)) - (float)rows / 12.0f;
}

float BandY(const ModelData& m, int band) {
    const int u = BandUnits(m);
    return (float)(band * u + (band == 0 ? 1 : u / 2));
}

// A lamp hangs in a GAP, on the side next to a wall (user rule 2026-10-21):
// an air cell whose left or right neighbour is a REAL wall. The screen edge
// and the reflected centre seam are open space, not walls, so the test is
// explicit about the cell range (a lamp at cell 9 against the mirror is
// floating — user report: "between the tiles"). Returns cell or -1.
int LampCell(const ModelData& m, int band, int prefer) {
    if (prefer < 0) prefer = 0;
    if (prefer >= kRoomWidth) prefer = kRoomWidth - 1;
    auto wallAt = [&](int c) {
        return c >= 0 && c < kRoomWidth && !CellAir(m, band, c);
    };
    for (int d = 0; d < kRoomWidth; ++d) {
        for (int s = 0; s < 2; ++s) {
            const int c = prefer + (s ? d : -d);
            if (!CellAir(m, band, c)) continue;
            if (wallAt(c - 1) || wallAt(c + 1)) return c;
        }
    }
    return -1;
}

// --- completability guard (user 2026-10-21) --------------------------------
// A generated room must let the player THROUGH: every way in (top edge, and
// the row-1 cell 0 horizontal edge) must reach a way out (bottom edge / the
// horizontal edge) through air. PF walls span the full 48-line band, so a
// band-1 wall that misses the vertical corridor seals the room — exactly the
// family that soft-locked level 13. Phase/hcrunch cells are gated at run time
// and therefore count as passable; a LOCKED door never sits on the generator's
// models (the door is a room patch).
// Returns an empty string when the room is fine, else a short description.
std::string RoomConnectivityProblem(const ModelData& m) {
    // No geometric assumptions (user 2026-11-10): flood the real 20-column
    // mirrored map. Every side the model opens (top row, bottom row, the
    // side aperture at cell 0 / mirrored cell 19) must reach another opened
    // side through air. Gated (phase / crunch) cells are air to CellAir.
    const int bands = (m.width > 0)
        ? (int)m.tiles.size() / m.width : 0;
    if (bands < 3) return "";
    const int last = bands - 1;
    const int W = kRoomWidth * 2;
    auto air = [&](int b, int f) {
        return CellAir(m, b, f < kRoomWidth ? f : W - 1 - f);
    };
    struct Side { const char* name; std::vector<std::pair<int, int>> cells; };
    std::vector<Side> sides(4);
    sides[0].name = "top";    sides[1].name = "bottom";
    sides[2].name = "left";   sides[3].name = "right";
    for (int f = 0; f < W; ++f) {
        if (air(0, f)) sides[0].cells.push_back({0, f});
        if (air(last, f)) sides[1].cells.push_back({last, f});
    }
    for (int b = 1; b <= 2 && b < last; ++b) {
        if (air(b, 0)) sides[2].cells.push_back({b, 0});
        if (air(b, W - 1)) sides[3].cells.push_back({b, W - 1});
    }
    int live = 0;
    for (const Side& s : sides) live += s.cells.empty() ? 0 : 1;
    if (live < 2) return "";                       // sentinel / dead end
    for (size_t i = 0; i < sides.size(); ++i) {
        if (sides[i].cells.empty()) continue;
        std::vector<std::vector<char>> seen(bands, std::vector<char>(W, 0));
        std::vector<std::pair<int, int>> stack;
        for (const auto& c : sides[i].cells) {
            seen[c.first][c.second] = 1;
            stack.push_back(c);
        }
        while (!stack.empty()) {
            auto [y, x] = stack.back();
            stack.pop_back();
            static const int dy[4] = {1, -1, 0, 0};
            static const int dx[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                const int ny = y + dy[k], nx = x + dx[k];
                if (ny < 0 || ny >= bands || nx < 0 || nx >= W) continue;
                if (seen[ny][nx] || !air(ny, nx)) continue;
                seen[ny][nx] = 1;
                stack.push_back({ny, nx});
            }
        }
        bool reaches = false;
        for (size_t j = 0; j < sides.size() && !reaches; ++j) {
            if (j == i) continue;
            for (const auto& c : sides[j].cells) {
                if (seen[c.first][c.second]) { reaches = true; break; }
            }
        }
        if (!reaches) {
            return std::string("the ") + sides[i].name
                 + " opening reaches no other opening";
        }
    }
    return "";
}


// --- REAL room check on the placed stage (user 2026-11-10: "the generator should
// always check if the room can be passed through, not make geometrical
// assumptions"). Floods the 20-column mirrored map of a PLACED room from the
// sides its neighbours actually use; returns the cells the player can reach and
// whether every used side reaches another used side.
struct RoomFlood {
    int bands = 0;
    std::vector<std::vector<char>> reach;   // [band][0..19] reachable from any live side
    std::string problem;                    // empty = every live side crosses
};

RoomFlood FloodRoom(const LevelData& lvl, const RoomData& room,
                    const ModelData& m) {
    RoomFlood out;
    const int W = kRoomWidth * 2;
    out.bands = m.width > 0 ? (int)m.tiles.size() / m.width : 0;
    const int nb = out.bands;
    out.reach.assign(nb, std::vector<char>(W, 0));
    if (nb < 3) return out;
    auto has = [&](int dx, int dy) {
        for (const RoomData& o : lvl.rooms) {
            if (o.room_x == room.room_x + dx && o.room_y == room.room_y + dy)
                return true;
        }
        return false;
    };
    auto air = [&](int b, int f) {
        return CellAir(m, b, f < kRoomWidth ? f : W - 1 - f);
    };
    std::vector<std::vector<std::pair<int, int>>> sides(4);
    if (has(-1, 0)) for (int b = 1; b <= 2; ++b) sides[0].push_back({b, 0});
    if (has(1, 0))  for (int b = 1; b <= 2; ++b) sides[1].push_back({b, W - 1});
    if (has(0, -1)) for (int f = 0; f < W; ++f) sides[2].push_back({0, f});
    if (has(0, 1))  for (int f = 0; f < W; ++f) sides[3].push_back({nb - 1, f});
    static const char* const names[4] = {"west", "east", "north", "south"};
    int live = 0;
    for (auto& s : sides) live += s.empty() ? 0 : 1;
    // A room with no neighbour at all (single-room level): every opening counts.
    if (live == 0) {
        for (int f = 0; f < W; ++f) {
            sides[2].push_back({0, f});
            sides[3].push_back({nb - 1, f});
        }
    }
    auto flood = [&](const std::vector<std::pair<int, int>>& from) {
        std::vector<std::vector<char>> seen(nb, std::vector<char>(W, 0));
        std::vector<std::pair<int, int>> st;
        for (auto& c : from) {
            if (air(c.first, c.second) && !seen[c.first][c.second]) {
                seen[c.first][c.second] = 1;
                st.push_back(c);
            }
        }
        while (!st.empty()) {
            auto [y, x] = st.back();
            st.pop_back();
            static const int dy[4] = {1, -1, 0, 0};
            static const int dx[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                const int ny = y + dy[k], nx = x + dx[k];
                if (ny < 0 || ny >= nb || nx < 0 || nx >= W) continue;
                if (seen[ny][nx] || !air(ny, nx)) continue;
                seen[ny][nx] = 1;
                st.push_back({ny, nx});
            }
        }
        return seen;
    };
    for (int i = 0; i < 4; ++i) {
        if (sides[i].empty()) continue;
        const auto seen = flood(sides[i]);
        for (int b = 0; b < nb; ++b)
            for (int f = 0; f < W; ++f)
                if (seen[b][f]) out.reach[b][f] = 1;
        if (live >= 2 && out.problem.empty()) {
            bool ok = false;
            for (int j = 0; j < 4 && !ok; ++j) {
                if (j == i) continue;
                for (auto& c : sides[j])
                    if (seen[c.first][c.second]) { ok = true; break; }
            }
            if (!ok) {
                out.problem = std::string("the ") + names[i]
                            + " entry reaches no other exit";
            }
        }
    }
    return out;
}

// The cell the player squeezes through in a hot room: the profile / archetype's
// band-1 gap (the cell of the open run nearest the shaft), else the legacy table.
int HotGapCell(const ModelData& m, int arch) {
    if (arch >= 8 && arch <= 14) return kArchHotGapX[arch - 8] / 2;
    int best = -1;
    for (int c = 1; c < kRoomWidth; ++c) {
        if (m.tiles[1 * kRoomWidth + c] == 0) {
            if (best < 0 || std::abs(c - 6) < std::abs(best - 6)) best = c;
        }
    }
    return best < 0 ? 5 : best;
}

void FillRoomObjects(int levelNumber, int roomIndex, int roomCount, Role role,
                     const LevelPlan& plan, RoomData& room,
                     const ModelData& shape,
                     bool roomIsKeyHost = false, int arch = 0) {
    if (roomIndex == roomCount - 1) {
        if (role == Role::WaterGoal) {
            // Water goal: the miner waits above the water; the raft ferries
            // (early levels) or a tentacle guards the surface (level 7+).
            room.bottom_band = true;
            room.bottom_r = 24;
            room.bottom_g = 88;
            room.bottom_b = 208;
            if (plan.tentacle) {
                // On open water: the row may carry the miner rock / two-gap
                // walls, so snap to the nearest air cell (the water band).
                const int tcell = NearestAir(shape, FloorBand(shape), 5);
                if (tcell >= 0) {
                    AddEnemy(room, EnemyType::TENTACLE, (float)(tcell * 2),
                             BandY(shape, FloorBand(shape)), 1.0f, 0.0f);
                }
            }
            // No RAFT here (user report 2026-10-24: "the raft is useless"): the
            // player has a jetpack, so open water in a goal room is always
            // flyable and the ferry is pure decoration. The raft only earns its
            // slot where the ceiling forces a LOW crossing — the CHANNEL rooms
            // (hot row 1), which keep theirs.
        } else if (roomCount > 1 && levelNumber >= 2) {
            // Goal room: the miner sits at x=4, so an enemy past it (the old
            // wall snake at cell 0) was never fought (user rule 2026-10-21).
            // From level 2 one bat guards the APPROACH corridor (cell 8),
            // which also keeps the 2-room levels distinct (L1 is clean).
            int cell = NearestAirClear(shape, 1, 8);
            if (cell >= 0) {
                AddEnemy(room, EnemyType::BAT, (float)(cell * 2),
                         kBatRow,
                         1.25f + 0.25f * (levelNumber % 4), 13.0f);
            }
        }
        return;
    }
    if (roomIndex == 0) {
        // Start room: NO enemies (user rule 2026-10-21) — the player spawns
        // here and an enemy behind spawn is never met. Hot walls are allowed
        // on advanced levels (see the archetype pick in Build20LevelStage),
        // and async blocks sit near the exit gap.
        return;
    }
    if (role == Role::Gate || role == Role::Phase) {
        // Gate/phase cell = row 1 (band 1). A bat in band 0 sits on the fall
        // line: crossing cost two lives, the gate crush and then the bat
        // (screenshots/bugs/enemy_double_kill). So the generator PREFERS the
        // floor band, leaving band 2 empty between the gate and the enemy
        // (user ruling 2026-10-26), on a column away from the gate's own.
        // Fallback: band 0, then nothing. Hand-authored rooms are not blocked.
        const int fb = FloorBand(shape);
        int cell = -1;
        int band = fb;
        // Floor band first; its own holes are exit gaps (a bat in one is hit by
        // the player dropping through it), so step up band by band.
        for (int b = fb; b >= 0 && cell < 0; --b) {
            if (b == 1 || (b == 2 && b != fb)) continue;   // gate band + the empty one below
            cell = NearestAirClear(shape, b, 8);
            band = b;
        }
        // none clear: leave the room empty rather than block an exit gap
        if (cell >= 0) {
            AddEnemy(room, EnemyType::BAT, (float)(cell * 2),
                     BandY(shape, band),
                     1.25f + 0.25f * (levelNumber % 4), 13.0f);
        }
        return;
    }
    if (role == Role::Hcrunch) {
        // Convert rule: an hcrunch room has NO objects (the band owns the
        // sprite slot), so this room is empty on purpose.
        return;
    }
    if (role == Role::Hot) {
        // HOT rooms: NO middle-band objects (user rule 2026-10-21) — the
        // other two bands may each carry one. The gap archetypes block the
        // CENTRE (row 1), so the guards go on the OPEN cells of bands 0/2
        // near that gap — never inside the band-0/2 walls (user report
        // 2026-10-21: a bat inside the wall at level 3 room 2).
        const int gapCell = HotGapCell(shape, arch);
        int bcell = NearestAirClear(shape, 0, gapCell);
        if (bcell < 0) bcell = NearestAir(shape, 0, gapCell);
        if (bcell >= 0) {
            AddEnemy(room, EnemyType::BAT, (float)(bcell * 2),
                     BandY(shape, 0),
                     1.25f + 0.25f * (levelNumber % 4), 13.0f);
        }
        if (levelNumber >= 5) {
            const int scell = NearestAir(shape, FloorBand(shape),
                                         gapCell == 3 ? 6 : 3);
            if (scell >= 0) {
                AddEnemy(room, EnemyType::SPIDER, (float)(scell * 2),
                         BandY(shape, FloorBand(shape)),
                         1.0f + 0.25f * (levelNumber % 4), 8.0f);
            }
        }
        return;
    }
    // Normal room: bat/lamp. A LAMP only matters where the dark mask reaches
    // (rooms 0-7), so deeper rooms get a bat.
    // Normal rooms: one object in the middle band (the shaft, cell 8) and, from
    // level 5, a second on ANOTHER band (top corridor, cell 8) — 2 objects per
    // room, one per band, as the user asked (2026-10-21). Flicker is the
    // kernel's job (one sprite), not a reason to starve the rooms.
    if (roomIndex % 2 == 1 || roomIndex >= 8) {
        int cell = NearestAirClear(shape, 1, 8);
        if (cell >= 0) {
            AddEnemy(room, EnemyType::BAT, (float)(cell * 2),
                     kBatRow,
                     1.25f + 0.25f * (levelNumber % 4), 13.0f);
        }
    } else {
        // A lamp hangs in a gap next to a wall (user rule 2026-10-21): a lamp
        // floating in open air reads as "between the tiles" (level 4 room 3).
        // The lamp must hang in a gap NEXT TO A WALL (user rule 2026-10-21):
        // a lamp floating in the open reads as "between the tiles". The maze
        // layout has rooms whose band 1 is one wide aisle, so if no legal cell
        // exists in band 1 try band 0 and otherwise SKIP the lamp — the old
        // NearestAir fallback put it in the open.
        int cell = LampCell(shape, 1, 8);
        int lampBand = 1;
        if (cell < 0) {
            cell = LampCell(shape, 0, 8);
            lampBand = 0;
        }
        if (cell >= 0) {
            LampData lamp;
            lamp.x = (float)(cell * 2);
            lamp.y = BandY(shape, lampBand);
            lamp.lit = true;
            room.lamps.push_back(lamp);
        }
    }
    // From level 5 a second object on another band. Skip the room right
    // before a gate: it is the key host (the key needs a free slot, and a key
    // in the START room would break the clean-spawn rule).
    //
    // Pick the first band that ACTUALLY has air (2026-10-24): the maze shapes
    // have solid ceilings/ledges, so "row 0 is free" no longer implies an air
    // cell there — the old if/else chain then placed nothing at all.
    if (levelNumber >= 5 && !roomIsKeyHost) {
        for (const int band : {0, FloorBand(shape), 2}) {
            if (RowOccupied(room, band)) continue;
            const int cell = NearestAir(shape, band, 8);
            if (cell < 0) continue;
            AddEnemy(room, EnemyType::SPIDER, (float)(cell * 2),
                     BandY(shape, band),
                     1.0f + 0.25f * (levelNumber % 4), 8.0f);
            break;
        }
    }
}


bool ProtoRoomHot(const ModelData& m) { return m.mid_band_type == 1; }

const ModelData* ShapeOf(const std::vector<ModelData>& models, int id) {
    for (const ModelData& m : models) if (m.id == id) return &m;
    return nullptr;
}

// A ball (right) strip is bombed back from its OUTER side on the return trip, which
// needs 3 free columns there (user report 2026-12-08, level 7 room 1: a strip at full
// column 18 left one). The wanted cell is the mirror of the M1 block; when that is past
// pt[1] = 6 the strip moves left to the nearest cell whose band 1 is open. -1: none.
// USER RULE 2026-12-08: EVERY thin wall has solid ground on BOTH sides, so it can be blasted from
// either side with room to get clear (flying or not). Band-1 strip at patch `cell` of `side`
// (1 = M1, full col = cell; 0 = ball, full col = 10 + cell): the 3 columns on its OUTER side
// (toward the map edge) and the 2 on its CENTRE side must be air in band 1 with a wall under them
// (band 2) - no hole, no exit shaft, no other opening beside the wall.
bool ThinWallOk(const ModelData& m, int side, int cell) {
    if (m.width != kRoomWidth || (int)m.tiles.size() / m.width < 3) return false;
    const int col = side == 1 ? cell : 10 + cell;
    auto cellOf = [](int f) { return f <= 9 ? f : 19 - f; };
    auto stand = [&](int f) {
        if (f < 0 || f > 19) return false;
        const int c = cellOf(f);
        return m.tiles[1 * kRoomWidth + c] == 0 && m.tiles[2 * kRoomWidth + c] != 0;
    };
    const int out = side == 1 ? -1 : 1;
    for (int d = 1; d <= 3; ++d) if (!stand(col + out * d)) return false;
    for (int d = 1; d <= 2; ++d) if (!stand(col - out * d)) return false;
    return true;
}

int BallStripCell(const ModelData& sm, int want) {
    if (want < 0 || want > 9) return -1;
    // p is the patch cell; the model cell it hides is 9 - p. User 2026-12-08: the bands above AND
    // below the strip must be walls there, or the player flies round it and the wall is useless.
    for (int c = std::min(want, 6); c >= 0; --c) {
        const int mc = 9 - c;
        if (sm.tiles[1 * kRoomWidth + mc] == 0 && sm.tiles[0 * kRoomWidth + mc] != 0
                && sm.tiles[2 * kRoomWidth + mc] != 0 && ThinWallOk(sm, 0, c)) return c;
    }
    return -1;
}

// ---- LOCKED DOORS + the KEY (level 15+) ------------------------------------
// User rule 2026-11-13: doors and keys start at level 15. The old Gate role put
// the door on the VERTICAL corridor, which an M1 column strip cannot gate (it spans every
// band, so the descent through that column stayed open or blocked wrongly: level 13
// could not be finished, 2026-10-21). The door now sits in a HORIZONTAL doorway: a
// room the walk crosses sideways (link in on one side, out on the other) at a column
// whose bands 0, 2 and 3 are wall and whose band 1 is air — the strip fills exactly that
// gap and every other band hides it behind rock. The key goes in an EARLIER room of the
// walk, so it is always reachable first (KeyHeld survives room changes; one key opens
// every door of the level, each door is destroyed on touch).
int DoorColumn(const ModelData& m) {
    if (m.height < 4) return -1;
    for (int d = 0; d < kRoomWidth; ++d) {
        for (int sgn : {1, -1}) {
            const int c = 4 + sgn * d;
            if (c < 1 || c > 8) continue;
            if (m.tiles[1 * kRoomWidth + c] == 0
                    && m.tiles[0 * kRoomWidth + c] != 0
                    && m.tiles[2 * kRoomWidth + c] != 0
                    && m.tiles[3 * kRoomWidth + c] != 0) return c;
        }
    }
    return -1;
}

// ---- GIANT MOTHS (every level) and SNAKES (level 4+) -----------------------
// User rule 2026-11-13: "all elements should be used": moths from level 1, snakes
// from level 4, at least one of each in EVERY level from there, more as the
// levels grow. Both go in AFTER the extra miners and power cells (those need a
// free slot first); when a level has no free slot a bat is swapped for one.
//
// MOTH: patrols 32 px (8 columns) to one side, so the spot needs 8 free columns
// on the side it faces (LevelData.hpp MothForcedDirIn is the same scan).
int MothDirAt(const ModelData& m, float y, int col) {
    const int top = (int)std::lround(y * 12.0f);
    const int bandPx = 144 / std::max(1, m.height);
    const int half = m.width * 2, cols = m.width * 4;
    const int b0 = std::max(0, std::min(143, top - 6)) / bandPx;
    const int b1 = std::max(0, std::min(143, top + 13 + 6)) / bandPx;
    auto wallAt = [&](int c) {
        if (c < 0 || c > cols - 1) return true;
        const int cell = (c < half ? c : cols - 1 - c) >> 1;
        for (int b = b0; b <= b1 && b < m.height; ++b)
            if (TileIsWall(m.tiles[b * m.width + cell])) return true;
        return false;
    };
    bool right = false, left = false;
    for (int k = 1; k <= 8; ++k) {
        if (wallAt(col + 1 + k)) right = true;
        if (wallAt(col - k)) left = true;
    }
    if (!right) return 1;
    if (!left) return -1;
    return 0;                          // walled in on both sides: no moth here
}

// The room can take a moth/snake: not the start room, no crunch/phase feature
// (the band owns the slot), not hot (no middle-band objects), no locked door.
bool CreatureRoomOk(const RoomData& room, const ModelData& m, int index) {
    if (index == 0 || !room.feature_cells.empty() || ProtoRoomHot(m)) return false;
    for (const auto& p : room.asym_patches)
        if (p.size() >= 3 && p[2] == (int)TileType::LOCKED_DOOR) return false;
    return true;
}

// convert_level's rule: ONE object per band (int(y) / units-per-band), the miner included.
bool BandUsed(const RoomData& r, const ModelData& m, int band, float minerY) {
    const int u = std::max(1, BandUnits(m));
    for (const EnemyData& e : r.enemies) if ((int)e.y / u == band) return true;
    for (const LampData& l : r.lamps) if ((int)l.y / u == band) return true;
    return minerY >= 0.0f && (int)minerY / u == band;
}

// A free spot for a moth in band 1 (else the floor band): air cell 2..7 whose
// moth box is clear and that keeps >= 3 display columns from every other object.
// Returns the cell (dir in *dir, band in *band) or -1.
int MothSpot(const RoomData& room, const ModelData& m, int* dir, int* band, float minerY) {
    for (const int b : {1, FloorBand(m)}) {
        const float y = BandY(m, b);
        if (BandUsed(room, m, b, minerY)) continue;
        for (int d = 0; d < kRoomWidth; ++d) {
            for (int sgn : {1, -1}) {
                const int c = 5 + sgn * d;
                if (c < 2 || c > 7 || !CellAir(m, b, c)) continue;
                if (AirRun(m, b, c) < kMinEnemyRun) continue;
                const int f = MothDirAt(m, y, c * 2);
                if (f == 0) continue;
                bool clash = false;
                for (const EnemyData& e : room.enemies)
                    if (std::abs((int)std::lround(e.x) - c * 2) < 3) clash = true;
                for (const LampData& l : room.lamps)
                    if (std::abs((int)std::lround(l.x) - c * 2) < 3) clash = true;
                if (clash) continue;
                *dir = f;
                *band = b;
                return c;
            }
        }
    }
    return -1;
}

// A free spot for a snake: a WALL cell 0..8 of band 1 (else the floor band, then
// band 2) with AIR on one side. The snake is placed ONE COLUMN INSIDE the wall
// (the wall column next to the open side) and faces the open side (user
// 2026-11-13). Returns the x column (dir in *dir, band in *band) or -1.
// The snake must sit where the player has a reason to go (user rule 2026-11-16, level 4
// room 2: a snake in a dead-end hole nobody enters): `onPath(band, aircell)` is true when
// the route passes that band within a few cells of the snake's mouth, or a pickup (key,
// power cell, extra miner) lies in the same band right there. Empty = no restriction.
using PathTest = std::function<bool(int band, int airCell)>;

int SnakeSpot(const RoomData& room, const ModelData& m, int* dir, int* band, float minerY,
              const PathTest& onPath = nullptr) {
    for (const int b : {1, FloorBand(m), 2}) {
        const float y = BandY(m, b);
        if (BandUsed(room, m, b, minerY)) continue;
        for (int d = 0; d < kRoomWidth; ++d) {
            for (int sgn : {1, -1}) {
                const int c = 5 + sgn * d;
                if (c < 0 || c > 8 || CellAir(m, b, c)) continue;
                const bool airR = CellAir(m, b, c + 1);
                const bool airL = c > 0 && CellAir(m, b, c - 1);
                if (!airR && !airL) continue;
                const int dr = airR ? 1 : -1;
                if (onPath && !onPath(b, c + dr)) {
                    if (std::getenv("SAVIOR_SNAKE_DEBUG")) std::fprintf(stderr, "snake: room x%d y%d band %d cell %d off the route\n", room.room_x, room.room_y, b, c);
                    continue;
                }
                const int x = dr > 0 ? 2 * c + 1 : 2 * c;   // wall column beside the air
                bool clash = false;
                for (const EnemyData& e : room.enemies)
                    if (std::abs((int)std::lround(e.x) - x) < 3) clash = true;
                for (const LampData& l : room.lamps)
                    if (std::abs((int)std::lround(l.x) - x) < 3) clash = true;   // convert: one GRP1, >= 3 display columns apart
                if (clash) continue;
                *dir = dr;
                *band = b;
                return x;
            }
        }
    }
    return -1;
}

// Enemy kinds the stage audit counts (moth, bat, snake, spider, tentacle) and how many a level needs.
int NeedEnemyKinds(int l) { return l >= 12 ? 4 : l >= 8 ? 3 : l >= 4 ? 2 : 0; }
int DistinctEnemyKinds(const LevelData& lv) {
    std::set<int> kinds;
    for (const RoomData& r : lv.rooms)
        for (const EnemyData& e : r.enemies)
            if (e.type == (int)EnemyType::GIANT_MOTH || e.type == (int)EnemyType::BAT || e.type == (int)EnemyType::SNAKE
                || e.type == (int)EnemyType::SPIDER || e.type == (int)EnemyType::TENTACLE) kinds.insert(e.type);
    return (int)kinds.size();
}

int CountType(const LevelData& lv, EnemyType t) {
    int n = 0;
    for (const RoomData& r : lv.rooms)
        for (const EnemyData& e : r.enemies) n += e.type == (int)t;
    return n;
}

// Returns <0 when a quota cannot be met.
int PlaceMothsAndSnakes(LevelData& lv, const std::vector<ModelData>& models, int l,
                        const std::set<std::tuple<int, int, int>>& route = {}) {
    const int n = (int)lv.rooms.size();
    const int mothWant = 1 + (l - 1) / 6;                     // 1..4
    const int snakeWant = l >= 4 ? 1 + (l - 4) / 6 : 0;       // 1..3
    int rc = 0;
    for (int kind = 0; kind < 2; ++kind) {            // 0 = moth, 1 = snake
        const int want = kind == 0 ? mothWant : snakeWant;
        const EnemyType type = kind == 0 ? EnemyType::GIANT_MOTH : EnemyType::SNAKE;
        for (int radius : {3}) {
        // pass A: a free slot; pass B: swap a bat; pass C: swap a spider
        for (int pass = 0; pass < 3 && CountType(lv, type) < want; ++pass) {
            for (int k = 0; k < n && CountType(lv, type) < want; ++k) {
                const int i = 1 + (k + l * 3) % std::max(1, n - 1);
                if (i >= n) continue;
                RoomData& room = lv.rooms[i];
                const ModelData* m = ShapeOf(models, room.model_id);
                if (std::getenv("SAVIOR_GEN_DEBUG2") && pass == 0) std::fprintf(stderr, "creaturewhy L%d kind %d room %d ok %d gate %d objs %d\n", l, kind, i + 1, (int)(m && CreatureRoomOk(room, *m, i)), (int)g_gateRoomSet.count({l, i}), ObjectCount(room));
                // Variety fallback (level 12+ needs 4 creature types): when the level has none of this kind and no
                // ordinary room can host it, a HOT room may swap a bat / spider for it, outside the hot band.
                bool hotHost = false;
                if (m && pass >= 1 && l >= 12 && CountType(lv, type) == 0 && ProtoRoomHot(*m) && !CreatureRoomOk(room, *m, i)) {
                    hotHost = i != 0 && room.feature_cells.empty();
                    for (const auto& p : room.asym_patches)
                        if (p.size() >= 3 && p[2] == (int)TileType::LOCKED_DOOR) hotHost = false;
                }
                if (!m || (!CreatureRoomOk(room, *m, i) && !hotHost)) continue;
                if (g_gateRoomSet.count({l, i})) continue;   // a planned mandatory-wall room stays creature-free
                // Frame budget (2026-11-14, test_frame_all_rooms): a moth walk AND a snake patrol in a room that
                // also carries two async strips (M1 + ball overlay tests every collision walk) leave no
                // overscan slack - the laser-kill frame wobbles. Never both creatures in a two-strip room.
                if (room.asym_patches.size() >= 2) {
                    bool other = false;
                    for (const EnemyData& e : room.enemies)
                        if (e.type == (int)(kind == 0 ? EnemyType::SNAKE : EnemyType::GIANT_MOTH)) other = true;
                    if (other) continue;
                }
                // snakes only where the route passes (or a pickup waits): see SnakeSpot
                PathTest path;
                if (kind == 1 && !route.empty()) {
                    path = [&, i, radius](int band, int airCell) {
                        // user rule 2026-11-16 (level 6 room 6): the player must pass NEAR it - a route
                        // node of the same band within 3 cells of the snake's mouth (a fall through the
                        // room touches it, the miner's own band counts: the miner is a route node)
                        // the miner's own room: the player ends there, so the whole room is on his way
                        const int reach = (i == lv.miner_room) ? 3 * radius : radius;
                        for (const int col : {airCell, 2 * kRoomWidth - 1 - airCell})
                            for (int d = -reach; d <= reach; ++d)
                                if (route.count({i, band, col + d})) return true;
                        for (const EnemyData& e : room.enemies) {
                            if (e.type != (int)EnemyType::KEY && e.type != (int)EnemyType::POWER_CELL
                                && e.type != (int)EnemyType::EXTRA_MINER) continue;
                            if ((int)e.y / std::max(1, BandUnits(*m)) != band) continue;
                            const int col = (int)std::lround(e.x) / 2;
                            if (std::abs(col - airCell) <= 4 || std::abs(col - (19 - airCell)) <= 4) return true;
                        }
                        return false;
                    };
                }
                if (pass == 0) {
                    if (ObjectCount(room) + (lv.miner_room == i ? 1 : 0) >= 2) continue;
                } else {
                    const int victim = pass == 1 ? (int)EnemyType::BAT : (int)EnemyType::SPIDER;
                    // user 2026-11-16: a snake may take any bat or spider; only the level that INTRODUCES
                    // the victim (bat 2, spider 5) keeps its last one (the stage audit wants it there)
                    if (CountType(lv, (EnemyType)victim) < 2) {
                        if (l <= (pass == 1 ? 2 : 5)) continue;
                        // later levels: taking the LAST bat / spider must leave the level its enemy
                        // variety (the stage audit wants 4 types from level 12; with fewer hot rooms,
                        // which each carried a bat and a spider, level 31 lost its last bat to a moth)
                        if (DistinctEnemyKinds(lv) - 1 + (CountType(lv, type) == 0 ? 1 : 0) < NeedEnemyKinds(l)) continue;
                    }
                    int vi = -1;
                    for (size_t q = 0; q < room.enemies.size(); ++q)
                        if (room.enemies[q].type == victim) vi = (int)q;
                    if (vi < 0) continue;
                    EnemyData saved = room.enemies[vi];
                    room.enemies.erase(room.enemies.begin() + vi);
                    int dir = 1, band = 1;
                    if (hotHost) {   // a stand-in object holds the hot band (and its columns) free of the new creature
                        EnemyData block = saved;
                        block.y = BandY(*m, 1);
                        room.enemies.push_back(block);
                    }
                    const int spot = kind == 0 ? MothSpot(room, *m, &dir, &band, lv.miner_room == i ? lv.miner_y : -1.0f)
                                               : SnakeSpot(room, *m, &dir, &band, lv.miner_room == i ? lv.miner_y : -1.0f, path);
                    if (hotHost) room.enemies.pop_back();
                    if (std::getenv("SAVIOR_GEN_DEBUG2")) std::fprintf(stderr, "hothost L%d kind %d room %d pass %d spot %d\n", l, kind, i + 1, pass, spot);
                    if (spot < 0) { room.enemies.insert(room.enemies.begin() + vi, saved); continue; }
                    if (kind == 0) AddEnemy(room, type, (float)(spot * 2), BandY(*m, band), 1.0f + 0.25f * (l % 4), 13.0f, dir);
                    else AddEnemy(room, type, (float)spot, BandY(*m, band), 1.0f, 0.0f, dir);
                    continue;
                }
                int dir = 1, band = 1;
                const int spot = kind == 0 ? MothSpot(room, *m, &dir, &band, lv.miner_room == i ? lv.miner_y : -1.0f)
                                           : SnakeSpot(room, *m, &dir, &band, lv.miner_room == i ? lv.miner_y : -1.0f, path);
                if (spot < 0) continue;
                if (kind == 0) AddEnemy(room, type, (float)(spot * 2), BandY(*m, band), 1.0f + 0.25f * (l % 4), 13.0f, dir);
                else AddEnemy(room, type, (float)spot, BandY(*m, band), 1.0f, 0.0f, dir);
            }
        }
        }
        // The quota is best effort (the small hot levels have no free slot); the level
        // that INTRODUCES the creature must have one (moth: 1, snake: 4).
        if (CountType(lv, type) < want) {
            if (CountType(lv, type) == 0 && l == (kind == 0 ? 1 : 4)) rc = -1;
            if (std::getenv("SAVIOR_GEN_DEBUG"))
                std::fprintf(stderr, "L%d: %s %d/%d\n", l, kind == 0 ? "moth" : "snake",
                             CountType(lv, type), want);
        }
    }
    return rc;
}

// ---- stage REACHABILITY (user report 2026-10-25: "level 8 looks impossible") --
// The playfield is MIRRORED, so a room is two chambers (the left half and its
// mirror) that only join where the centre seam is open across a whole band.
// Exits keep the side: a westward move lands in the neighbour's RIGHT chamber,
// an eastward one in its LEFT, and a vertical link keeps the chamber. A level
// whose rooms all have a centre wall in the bands the player can use therefore
// splits into parallel universes and the miner is simply unreachable — the
// per-room check (RoomConnectivityProblem) cannot see that, it only ever looks
// at one half. This walks the whole level on the 20-column FULL map:
//   * air = model cell 0 (a hot/solid cell is a wall); a 3-row model is padded
//     with the open band 2 exactly like convert_room.band_map();
//   * a solid async patch (M1 left strip -> full col c, ball right strip ->
//     full col 10+c) costs ONE BOMB to cross; locked-door / phase / crunch
//     cells are gated at run time and count as passable;
//   * vertical links need the same full column open on both sides; side links
//     need the same band open on the edge column (0 <-> 19);
//   * the drop-in is the START room, band 0, display col 8 (full col 4).
// Returns the cheapest number of bombs to reach the miner's room (-1 = never)
// and the rooms in order of discovery (for the generator's repair loop).
constexpr int kMaxBombsPerLevel = 1;    // the player carries BOMBS_MAX (5); the
                                        // start room's block (user rule
                                        // 2026-10-21) is the one bomb a level
                                        // may ask for

// A SPIDER hangs at a fixed x and bobs 24 px down (then dwells at the top), so
// the columns it covers are a timing hazard the player cannot steer around when
// they are the passage itself: level 8 room 3 parked one beside the only shaft
// (user report 2026-10-25: "the only way I can continue is dying by the enemy
// below the path"). Its danger zone is every full-map cell a colliding player
// can occupy: CheckEnemyHit overlaps when RoomX - EX is in [-6, 7], i.e. the
// lit span [EX-13, EX+6], plus 2 px of margin, over the bands the bob sweeps.
// The route search charges kDangerCost per such cell so it avoids them when
// it can and reports the rooms it had to cross.
constexpr int kDangerCost = 1000;
// Items stand where the player can go with the bombs the level asks for (past its mandatory walls),
// not only where no bomb is needed: set around the item planners.
static int g_reachBombs = 0;
struct ReachBombScope {
    int saved;
    explicit ReachBombScope(int b) : saved(g_reachBombs) { g_reachBombs = b; }
    ~ReachBombScope() { g_reachBombs = saved; }
};

static bool g_dbgPath = false;
static bool g_dbgStrips = std::getenv("SAVIOR_GEN_DEBUG3") != nullptr;
struct ReachResult {
    int bombs = -1;
    std::vector<int> dangerRooms;   // room INDEXES whose spider the route crosses
    std::vector<int> order;     // room INDEXES, nearest first
    std::vector<int> crossed;   // room INDEXES of the patches on the cheapest route
    // Power-cell planning (2026-10-26): the cheapest route in ESTIMATED PLAY
    // TIME (see kRoute* below), start -> miner, one node per step. `cost` is
    // the cumulative estimate at that node.
    struct RouteNode { int room, band, col, cost; };
    std::vector<RouteNode> route;
    // Every (room, band, full col) the player can stand in with no bomb and no
    // spider on the way (extra miners must sit in one of these).
    std::set<std::tuple<int, int, int>> reach;
    // Rooms whose SOLID strip cannot be bombed (nowhere to stand on its centre
    // side, see the strip loop): the grid treats it as a wall.
    std::vector<int> deadStrips;
    // Every strip the player CAN bomb (room, band, full col): the bomb demand of the level.
    std::vector<std::array<int, 3>> liveStrips;
    // Worst stretch between timer refills when a power cell is TAKEN the first time the route touches it
    // (the player cannot decline a pickup; tools/stage_reach.py route_segments CELLS_FORCED), or -1.
    long forcedWorst = -1;
};
static bool g_wantForced = false;

// Route time model (heuristic - the timer is 120 steps of 60 frames = 120 s and
// nothing in the generator can play the level, so it estimates). One full-map
// column is 8 px at 1 px/frame, one band about 30 frames of jet/fall, and a
// human needs roughly kRouteHuman x the ideal time plus a look-around at every
// room. Units are frames. tools/stage_reach.py route_segments() carries the
// same constants as the independent guard; tune them in BOTH.
constexpr int kRouteHuman = 3;
constexpr int kRouteStepH = 8 * kRouteHuman;
constexpr int kRouteStepV = 30 * kRouteHuman;
constexpr int kRouteRoom = 240;             // 4 s per room entered
constexpr int kCellBudget = 85 * 60;        // refill before a segment passes 85 s (tools/stage_reach.py guards 90 s; PlanPowerCells verifies it with the first-touch rule)
constexpr int kCellLead = 80 * 60;          // ... aiming for ~80 s after the last (latest host keeps cells few)
constexpr int kBarSeconds = 120;
// An extra miner stands with his feet exactly on the ground: his 9 art rows end
// on the band's last line, so his top is 9 px above the band edge - for the floor
// band (2) that is 99 px = stage y 8.25 (the editor snaps to y = 3 * band + 2.25).
inline float ExtraMinerY() { return 8.25f; }

ReachResult AnalyseReach(const LevelData& lv,
                         const std::vector<ModelData>& models) {
    ReachResult out;
    const int n = (int)lv.rooms.size();
    if (n == 0) return out;
    auto modelOf = [&](int id) -> const ModelData* {
        for (const auto& m : models) {
            if (m.id == id) return &m;
        }
        return nullptr;
    };
    struct Grid {
        std::vector<std::vector<char>> air;     // [band][full col]
        std::set<std::pair<int, int>> bomb;     // (band, full col)
        std::set<std::pair<int, int>> danger;   // spider footprint
        int bands = 0;
    };
    std::vector<Grid> grids(n);
    std::map<std::pair<int, int>, int> at;
    for (int i = 0; i < n; ++i) {
        const RoomData& r = lv.rooms[i];
        at[{r.room_x, r.room_y}] = i;
        const ModelData* m = modelOf(r.model_id);
        if (!m || m->width <= 0) return out;
        std::vector<int> rows;                  // band -> model row (-1 = pad)
        const int h = (int)m->tiles.size() / m->width;
        if (h == 3) rows = {0, 1, -1, 2}; else for (int b = 0; b < h; ++b) rows.push_back(b);
        Grid& g = grids[i];
        g.bands = (int)rows.size();
        g.air.assign(g.bands, std::vector<char>(20, 0));
        for (int b = 0; b < g.bands; ++b) {
            for (int f = 0; f < 20; ++f) {
                const int c = f < 10 ? f : 19 - f;
                g.air[b][f] = rows[b] < 0
                    || m->tiles[rows[b] * m->width + c] == (int)TileType::AIR;
            }
        }
        for (const EnemyData& e : r.enemies) {
            if (e.type != (int)EnemyType::SPIDER) continue;
            const int c4 = (int)std::lround(e.x) * 4;
            const int ex = c4 + (c4 < 11 ? 4 : 7);           // enemy_x_px
            const int top = (int)std::lround(e.y * 12.0f);
            // dir < 0 sweeps UP from y (kernel DeriveEnemyY), else down
            const int up = e.dir < 0 ? 24 : 0;
            const int b0 = std::max(0, std::min(g.bands - 1, (top - up) / 36));
            const int b1 = std::max(0, std::min(g.bands - 1,
                                                (top + 24 - up + 14) / 36));
            const int f0 = std::max(0, (ex - 15) / 8);
            const int f1 = std::min(19, (ex + 8) / 8);
            for (int b = b0; b <= b1; ++b) {
                for (int f = f0; f <= f1; ++f) g.danger.insert({b, f});
            }
        }
    }
    // Bomb strips (second loop: it needs every room position). Three kinds are a
    // plain WALL: the dead-side PLUG (left M1 strip at col 0 / right ball strip at
    // col 9) with no room behind it (bank1 gate, 2026-10-26), and a strip nobody can
    // BOMB. The blast window is centred 7 px LEFT of the player (BombX = RoomX,
    // visible left = BombX - 7, +-2 display columns), so a player on the OUTER side
    // of a strip is always 2 columns short - measured on the real ROM (level 18, the
    // start room's block: RoomX 49 left of it never sets the strip's dead bit, RoomX
    // 66 right of it does). A strip can only be bombed from its CENTRE side: the
    // left (M1) strip at cell l from cells l+1/l+2, the right (ball) strip at full
    // column F from F-1/F-2, standing on a solid cell, in a cell the player reaches
    // without crossing any strip. Interior strips that pass this stay bombable.
    struct Strip { int room, band, col, side; };
    std::vector<Strip> strips;
    for (int i = 0; i < n; ++i) {
        const RoomData& r = lv.rooms[i];
        Grid& g = grids[i];
        const ModelData* m = modelOf(r.model_id);
        const int h = (int)m->tiles.size() / m->width;
        const bool west = at.count({r.room_x - 1, r.room_y}) > 0;
        const bool east = at.count({r.room_x + 1, r.room_y}) > 0;
        for (const auto& pt : r.asym_patches) {
            if ((int)pt.size() < 3) continue;
            if (pt[2] != (int)TileType::SOLID_WALL) continue;   // door: gated
            const int side = pt.size() > 3 ? pt[3] : 0;
            int band = pt[0];
            if (h == 3 && band >= 2) ++band;
            const int col = side == 1 ? pt[1] : 10 + pt[1];
            const bool edge = pt[1] == (side == 1 ? 0 : 9);   // the dead-side plug cell
            if (edge && !(side == 1 ? west : east)) {
                if (band >= 0 && band < g.bands) g.air[band][col] = 0;
                continue;
            }
            strips.push_back({i, band, col, side});
        }
    }
    {
        // reach with EVERY strip a wall (no spider zones, no bombs)
        for (const Strip& st : strips) grids[st.room].air[st.band][st.col] = 0;
        auto flood = [&]() {
        std::set<std::tuple<int, int, int>> seen;
        std::vector<std::tuple<int, int, int>> stack;
        const int s0 = std::max(0, std::min(n - 1, lv.start_room));
        int f0 = 4;
        for (int f : {4, 3, 5, 2, 6, 7, 8, 9}) {
            if (grids[s0].air[0][f]) { f0 = f; break; }
        }
        seen.insert({s0, 0, f0});
        stack.push_back({s0, 0, f0});
        while (!stack.empty()) {
            const auto [ri, b, f] = stack.back();
            stack.pop_back();
            const RoomData& r = lv.rooms[ri];
            const Grid& g = grids[ri];
            auto go = [&](int nr, int nb, int nf) {
                const Grid& ng = grids[nr];
                if (nb < 0 || nb >= ng.bands || nf < 0 || nf > 19) return;
                if (!ng.air[nb][nf] || ng.danger.count({nb, nf})) return;
                if (seen.insert({nr, nb, nf}).second) stack.push_back({nr, nb, nf});
            };
            go(ri, b + 1, f); go(ri, b - 1, f); go(ri, b, f + 1); go(ri, b, f - 1);
            if (b == g.bands - 1) {
                const auto o = at.find({r.room_x, r.room_y + 1});
                if (o != at.end()) go(o->second, 0, f);
            }
            if (b == 0) {
                const auto o = at.find({r.room_x, r.room_y - 1});
                if (o != at.end()) go(o->second, grids[o->second].bands - 1, f);
            }
            if (b == 1 || b == 2) {
                if (f == 19) {
                    const auto o = at.find({r.room_x + 1, r.room_y});
                    if (o != at.end()) go(o->second, b, 0);
                }
                if (f == 0) {
                    const auto o = at.find({r.room_x - 1, r.room_y});
                    if (o != at.end()) go(o->second, b, 19);
                }
            }
        }
        return seen;
        };
        auto seen = flood();
        std::vector<char> accepted(strips.size(), 0);
        // Fixpoint: a strip behind another bombable strip is bombable too (the player blasts the
        // first, walks on, blasts the next), so each accepted strip opens more of the level.
        for (bool changed = true; changed;) {
        changed = false;
        for (size_t si = 0; si < strips.size(); ++si) {
            if (accepted[si]) continue;
            const Strip& st = strips[si];
            const Grid& g = grids[st.room];
            bool ok = false;
            // USER RULE 2026-12-08: ground on BOTH sides (3 outer columns, 2 centre columns, no hole)
            bool geo = true;
            {
                const int outDir = st.side == 1 ? -1 : 1;
                auto groundAt = [&](int f) {
                    return f >= 0 && f <= 19 && st.band + 1 < g.bands
                        && g.air[st.band][f] && !g.air[st.band + 1][f];
                };
                for (int d = 1; d <= 3; ++d) geo = geo && groundAt(st.col + outDir * d);
                for (int d = 1; d <= 2; ++d) geo = geo && groundAt(st.col - outDir * d);
            }
            // centre side: 1-2 columns from the strip. OUTER side: the ADJACENT column (ROM-verified with the
            // playbot 2026-12-09: the blast window reaches the strip from there, not from 3 away); the 3
            // free outer columns (user 2026-12-08) are the room to get clear of the kill area.
            for (int d = -1; d <= 2 && !ok; ++d) {
                if (d == 0) continue;
                const int f = st.side == 1 ? st.col + d : st.col - d;
                if (f < 0 || f > 19) continue;
                // the player stands in the STRIP'S OWN band, on ground (user 2026-12-08, level 12 room 2: a
                // wall with no ground beside it in its band was accepted because band 2 had floor there)
                const int b = st.band;
                if (b + 1 < g.bands && g.air[b][f] && !g.air[b + 1][f]
                        && seen.count({st.room, b, f})) ok = true;
            }
            if (!geo) ok = false;
            // Return trip (user report 2026-12-08, level 7 room 1): the rooms behind a
            // strip are a dead end when no other route reaches them, and the player must
            // come back through the SAME strip from its outer side. A bomb there needs 3
            // free columns (plant + get clear of the blast); with fewer it is a toll
            // (death). Fine when another route reaches the outer side (level 8), else the
            // strip is dropped/rebuilt like a dead strip.
            if (ok) {
                const int outerFree = st.side == 1 ? st.col : 19 - st.col;
                bool alt = false;
                if (outerFree < 3) {
                    // another route to the outer side may itself cross a bombable strip
                    std::vector<int> saved;
                    for (const Strip& o : strips) {
                        saved.push_back(grids[o.room].air[o.band][o.col]);
                        grids[o.room].air[o.band][o.col] = &o == &st ? 0 : 1;
                    }
                    const auto s2 = flood();
                    for (size_t k = 0; k < strips.size(); ++k)
                        grids[strips[k].room].air[strips[k].band][strips[k].col] = saved[k];
                    for (int b = 0; b < g.bands && !alt; ++b) {
                        for (int d = 1; d <= 3 && !alt; ++d) {
                            const int f = st.side == 1 ? st.col - d : st.col + d;
                            if (f >= 0 && f <= 19 && s2.count({st.room, b, f})) alt = true;
                        }
                    }
                }
                if (!alt && outerFree < 3) ok = false;
            }
            if (ok) {
                accepted[si] = 1;
                changed = true;
                grids[st.room].air[st.band][st.col] = 1;
                grids[st.room].bomb.insert({st.band, st.col});
                out.liveStrips.push_back({st.room, st.band, st.col});
                seen = flood();
            }
        }
        }
        if (g_dbgStrips && std::any_of(accepted.begin(), accepted.end(), [](char a) { return !a; })) {
            std::set<int> rr;
            for (const auto& t : seen) rr.insert(std::get<0>(t));
            std::fprintf(stderr, "reached rooms:");
            for (int r : rr) std::fprintf(stderr, " %d", r + 1);
            std::fprintf(stderr, "\n");
            for (int r = 0; r < n; ++r) {
                std::fprintf(stderr, "danger room %d:", r + 1);
                for (const auto& d : grids[r].danger) std::fprintf(stderr, " (%d,%d)", d.first, d.second);
                std::fprintf(stderr, "\n");
            }
        }
        for (size_t si = 0; si < strips.size(); ++si)
            if (!accepted[si]) {
                out.deadStrips.push_back(strips[si].room);
                if (g_dbgStrips) {
                    const Strip& st = strips[si];
                    const Grid& g = grids[st.room];
                    std::fprintf(stderr, "deadstrip room %d band %d col %d side %d outerFree %d:", st.room + 1, st.band, st.col, st.side, st.side == 1 ? st.col : 19 - st.col);
                    for (int d = -3; d <= 2; ++d) {
                        if (d == 0 || d == -1 || d == -2) continue;
                        const int f = st.side == 1 ? st.col + d : st.col - d;
                        if (f < 0 || f > 19) continue;
                        const int b = st.band;
                        std::fprintf(stderr, " [d%d f%d air%d floor%d seen%d]", d, f, (int)g.air[b][f], b + 1 < g.bands ? (int)!g.air[b + 1][f] : -1, (int)seen.count({st.room, b, f}));
                    }
                    std::fprintf(stderr, "\n");
                }
            }
    }
    // Dijkstra over (room, band, full col); crossing a patch cell costs 1.
    using Node = std::tuple<int, int, int>;
    using Item = std::pair<int, Node>;
    std::map<Node, int> best;
    std::map<Node, Node> parent;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
    const int s = std::max(0, std::min(n - 1, lv.start_room));
    int sf = 4;
    for (int f : {4, 3, 5, 2, 6, 7, 8, 9}) {
        if (grids[s].air[0][f]) { sf = f; break; }
    }
    best[{s, 0, sf}] = 0;
    pq.push({0, {s, 0, sf}});
    std::vector<char> seenRoom(n, 0);
    int goal = std::max(0, std::min(n - 1, lv.miner_room));
    // The route ends at the MINER, not at his room's door (user 2026-12-08: a thin wall in the
    // miner room, between the entrance and him, is a gate): band + full column of his cell.
    int goalBand = -1, goalCol = -1;
    {
        const int gb = grids[goal].bands;
        const int mb = std::max(0, std::min(gb - 1, (int)std::lround(lv.miner_y * 12.0f) / 36));
        const int mc = std::max(0, std::min(19, (int)std::lround(lv.miner_x)));
        if (grids[goal].air[mb][mc]) { goalBand = mb; goalCol = mc; }
    }
    auto atGoal = [&](int ri, int b, int f) {
        if (ri != goal) return false;
        return goalBand < 0 || (b == goalBand && std::abs(f - goalCol) <= 1);
    };
    while (!pq.empty()) {
        const auto [cost, node] = pq.top();
        pq.pop();
        const auto it = best.find(node);
        if (it == best.end() || it->second < cost) continue;
        const auto [ri, b, f] = node;
        if (!seenRoom[ri]) { seenRoom[ri] = 1; out.order.push_back(ri); }
        if (cost < kDangerCost && cost <= g_reachBombs) out.reach.insert(node);
        if (atGoal(ri, b, f) && out.bombs < 0) {
            out.bombs = cost % kDangerCost;
            Node cur = node;
            while (true) {
                const auto [cr, cb, cf] = cur;
                if (grids[cr].bomb.count({cb, cf})) out.crossed.push_back(cr);
                if (g_dbgPath) std::fprintf(stderr, " <r%d b%d c%d%s>", cr + 1, cb, cf, grids[cr].bomb.count({cb, cf}) ? "*" : "");
                if (grids[cr].danger.count({cb, cf})) out.dangerRooms.push_back(cr);
                const auto pi = parent.find(cur);
                if (pi == parent.end()) break;
                cur = pi->second;
            }
        }
        const RoomData& r = lv.rooms[ri];
        auto go = [&](int nr, int nb, int nf) {
            const Grid& g = grids[nr];
            if (nb < 0 || nb >= g.bands || nf < 0 || nf > 19) return;
            if (!g.air[nb][nf]) return;
            const int c = cost + (g.bomb.count({nb, nf}) ? 1 : 0)
                               + (g.danger.count({nb, nf}) ? kDangerCost : 0);
            const Node nn{nr, nb, nf};
            const auto bi = best.find(nn);
            if (bi != best.end() && bi->second <= c) return;
            best[nn] = c;
            parent[nn] = node;
            pq.push({c, nn});
        };
        const Grid& g = grids[ri];
        go(ri, b + 1, f); go(ri, b - 1, f); go(ri, b, f + 1); go(ri, b, f - 1);
        if (b == g.bands - 1) {
            const auto o = at.find({r.room_x, r.room_y + 1});
            if (o != at.end()) go(o->second, 0, f);
        }
        if (b == 0) {
            const auto o = at.find({r.room_x, r.room_y - 1});
            if (o != at.end()) go(o->second, grids[o->second].bands - 1, f);
        }
        if (b == 1 || b == 2) {
            if (f == 19) {
                const auto o = at.find({r.room_x + 1, r.room_y});
                if (o != at.end()) go(o->second, b, 0);
            }
            if (f == 0) {
                const auto o = at.find({r.room_x - 1, r.room_y});
                if (o != at.end()) go(o->second, b, 19);
            }
        }
    }
    // Second pass: the same graph weighed in estimated play time (above). The
    // route visits every EXTRA MINER first (nearest first), then the goal. Spider
    // zones are walled off here (the first pass already reports them); a bomb
    // patch costs a few seconds.
    if (out.bombs >= 0) {
        std::vector<Node> pending;                  // extra miners: stand cells
        for (int i = 0; i < n; ++i) {
            for (const EnemyData& e : lv.rooms[i].enemies) {
                if (e.type != (int)EnemyType::EXTRA_MINER) continue;
                const int vis = (int)std::lround(e.x) * 4;    // visible left edge
                const int band = std::max(0, std::min(grids[i].bands - 1,
                                              (int)std::lround(e.y * 12.0f) / 36));
                pending.push_back({i, band, std::min(19, (vis + 3) / 8)});
            }
        }
        Node cur{s, 0, sf};
        long base = 0;
        std::vector<ReachResult::RouteNode> route{{s, 0, sf, 0}};
        bool ok = true;
        while (ok) {
            const bool finalLeg = pending.empty();
            std::map<Node, long> tbest;
            std::map<Node, Node> tparent;
            using TItem = std::pair<long, Node>;
            std::priority_queue<TItem, std::vector<TItem>, std::greater<TItem>> tq;
            tbest[cur] = base;
            tq.push({base, cur});
            std::optional<Node> reached;
            while (!tq.empty() && !reached) {
                const auto [cost, node] = tq.top();
                tq.pop();
                const auto ti = tbest.find(node);
                if (ti == tbest.end() || ti->second < cost) continue;
                const auto [ri, b, f] = node;
                if (finalLeg ? atGoal(ri, b, f)
                             : std::find(pending.begin(), pending.end(), node)
                                   != pending.end()) {
                    reached = node;
                    break;
                }
                const RoomData& r = lv.rooms[ri];
                auto go = [&](int nr, int nb, int nf, int w) {
                    const Grid& g = grids[nr];
                    if (nb < 0 || nb >= g.bands || nf < 0 || nf > 19) return;
                    if (!g.air[nb][nf] || g.danger.count({nb, nf})) return;
                    const long c = cost + w + (g.bomb.count({nb, nf}) ? 600 : 0);
                    const Node nn{nr, nb, nf};
                    const auto bi = tbest.find(nn);
                    if (bi != tbest.end() && bi->second <= c) return;
                    tbest[nn] = c;
                    tparent[nn] = node;
                    tq.push({c, nn});
                };
                const Grid& g = grids[ri];
                go(ri, b + 1, f, kRouteStepV); go(ri, b - 1, f, kRouteStepV);
                go(ri, b, f + 1, kRouteStepH); go(ri, b, f - 1, kRouteStepH);
                if (b == g.bands - 1) {
                    const auto o = at.find({r.room_x, r.room_y + 1});
                    if (o != at.end()) go(o->second, 0, f, kRouteRoom);
                }
                if (b == 0) {
                    const auto o = at.find({r.room_x, r.room_y - 1});
                    if (o != at.end()) go(o->second, grids[o->second].bands - 1, f, kRouteRoom);
                }
                if (b == 1 || b == 2) {
                    if (f == 19) {
                        const auto o = at.find({r.room_x + 1, r.room_y});
                        if (o != at.end()) go(o->second, b, 0, kRouteRoom);
                    }
                    if (f == 0) {
                        const auto o = at.find({r.room_x - 1, r.room_y});
                        if (o != at.end()) go(o->second, b, 19, kRouteRoom);
                    }
                }
            }
            if (!reached) { ok = false; break; }
            std::vector<ReachResult::RouteNode> leg;
            Node walk = *reached;
            while (!(walk == cur)) {
                const auto [cr, cb, cf] = walk;
                leg.push_back({cr, cb, cf, (int)tbest[walk]});
                walk = tparent[walk];
            }
            std::reverse(leg.begin(), leg.end());
            route.insert(route.end(), leg.begin(), leg.end());
            if (finalLeg) break;
            cur = *reached;
            base = tbest[cur];
            pending.erase(std::find(pending.begin(), pending.end(), cur));
        }
        if (ok) out.route = route;
    }
    if (g_wantForced && out.bombs >= 0) {
        // port of tools/stage_reach.py route_segments(): label-correcting search on (node, miners taken,
        // cells used) minimising (worst stretch, current stretch, total)
        using FNode = std::tuple<int, int, int, int, int>;   // room, band, col, miners taken, cells used
        std::map<std::tuple<int, int, int>, int> cellIx, extraIx;
        for (int i = 0; i < n; ++i) {
            const ModelData* mm = nullptr;
            for (const auto& m : models) if (m.id == lv.rooms[i].model_id) mm = &m;
            const int u = std::max(1, mm ? BandUnits(*mm) : 3);
            for (const EnemyData& e : lv.rooms[i].enemies) {
                if (e.type == (int)EnemyType::POWER_CELL && e.dir >= 0) {
                    const int b = std::min(grids[i].bands - 1, (int)e.y / u);
                    const int k = (int)cellIx.size();
                    cellIx[{i, b, (int)std::lround(e.x) / 2}] = k;
                } else if (e.type == (int)EnemyType::EXTRA_MINER) {
                    const int vis = (int)std::lround(e.x) * 4;
                    const int band = std::max(0, std::min(grids[i].bands - 1, (int)std::lround(e.y * 12.0f) / 36));
                    const int k = (int)extraIx.size();
                    extraIx[{i, band, std::min(19, (vis + 3) / 8)}] = k;
                }
            }
        }
        const int goalRoom = std::max(0, std::min(n - 1, lv.miner_room));
        const int full = (1 << extraIx.size()) - 1;
        const int s0 = std::max(0, std::min(n - 1, lv.start_room));
        int sf0 = 4;
        for (int f : {4, 3, 5, 2, 6, 7, 8, 9}) if (grids[s0].air[0][f]) { sf0 = f; break; }
        using Lab = std::array<long, 3>;   // worst, stretch, total
        std::map<FNode, std::vector<Lab>> best;
        using QItem = std::tuple<long, long, long, FNode>;   // worst, total, stretch, node
        std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> q;
        const FNode start{s0, 0, sf0, 0, 0};
        best[start] = {Lab{0, 0, 0}};
        q.push({0, 0, 0, start});
        long result = -1;
        long guardSteps = 0;
        while (!q.empty() && ++guardSteps < 4000000) {
            const auto [worst, total, stretch, node] = q.top();
            q.pop();
            const auto& have0 = best[node];
            if (std::find(have0.begin(), have0.end(), Lab{worst, stretch, total}) == have0.end()) continue;
            const auto [ri, b, f, got, used] = node;
            if (ri == goalRoom && got == full) { result = worst; break; }   // pops in (worst, total): the first goal state is the minimum
            const RoomData& r = lv.rooms[ri];
            const Grid& g = grids[ri];
            struct Out { int nr, nb, nf, w; };
            std::vector<Out> outs{{ri, b + 1, f, kRouteStepV}, {ri, b - 1, f, kRouteStepV}, {ri, b, f + 1, kRouteStepH}, {ri, b, f - 1, kRouteStepH}};
            if (b == g.bands - 1) { const auto o = at.find({r.room_x, r.room_y + 1}); if (o != at.end()) outs.push_back({o->second, 0, f, kRouteRoom}); }
            if (b == 0) { const auto o = at.find({r.room_x, r.room_y - 1}); if (o != at.end()) outs.push_back({o->second, grids[o->second].bands - 1, f, kRouteRoom}); }
            if (b == 1 || b == 2) {
                if (f == 19) { const auto o = at.find({r.room_x + 1, r.room_y}); if (o != at.end()) outs.push_back({o->second, b, 0, kRouteRoom}); }
                if (f == 0) { const auto o = at.find({r.room_x - 1, r.room_y}); if (o != at.end()) outs.push_back({o->second, b, 19, kRouteRoom}); }
            }
            for (const Out& ot : outs) {
                const Grid& ng = grids[ot.nr];
                if (ot.nb < 0 || ot.nb >= ng.bands || ot.nf < 0 || ot.nf > 19 || !ng.air[ot.nb][ot.nf]) continue;
                if (ng.danger.count({ot.nb, ot.nf})) continue;
                const long w = ot.w + (ng.bomb.count({ot.nb, ot.nf}) ? 600 : 0);
                const long nw = std::max(worst, stretch + w), ns = stretch + w, nt = total + w;
                const auto ei = extraIx.find({ot.nr, ot.nb, ot.nf});
                const int ng2 = got | (ei != extraIx.end() ? 1 << ei->second : 0);
                long ow = nw, os = ns, ou = used;
                const auto ci = cellIx.find({ot.nr, ot.nb, ot.nf});
                if (ci != cellIx.end() && !((used >> ci->second) & 1)) { os = 0; ou = used | (1 << ci->second); }
                const FNode nn{ot.nr, ot.nb, ot.nf, ng2, (int)ou};
                auto& have = best[nn];
                bool dominated = false;
                for (const Lab& h : have) if (h[0] <= ow && h[1] <= os && h[2] <= nt) { dominated = true; break; }
                if (dominated) continue;
                have.erase(std::remove_if(have.begin(), have.end(), [&](const Lab& h) { return ow <= h[0] && os <= h[1] && nt <= h[2]; }), have.end());
                have.push_back(Lab{ow, os, nt});
                q.push({ow, nt, os, nn});
            }
        }
        out.forcedWorst = result;
    }
    return out;
}

// ---- BOMB GATES + BOMB PACKS (user rules 2026-12-08) --------------------------------------
// Level n needs exactly kBombsRequired(n) bombs on its cheapest route: 1 from level 1, one
// more every 5 levels. Level 1's gate sits in the START room (the HERO-style lesson). The
// player carries BOMBS_MAX (5), so levels that need more, and the optional strips, are
// restocked by BOMB PACKS (+2, capped at 5): a power-cell record with its dir bit set.
inline int kBombsRule(int level) { return 1 + (level - 1) / 5; }
// USER DECISION 2026-12-08: a level needs the rule's count, capped by what its layout can hold
// (the planner's best cut count, at least 1): shallow levels cannot hold one mandatory wall per bomb.
static int g_bombCap[64];
inline int kBombsRequired(int level) {
    const int cap = (level >= 0 && level < 64 && g_bombCap[level] > 0) ? g_bombCap[level] : 99;
    return std::min(kBombsRule(level), cap);
}
constexpr int kBombCarry = 5;

// A new home for a PHASE wall that made way for a thin wall (user 2026-12-08: thin walls have
// priority over phase / crush walls; the phase wall need not sit on the route). The host is a
// room with a side link, a plain band-1 corridor, no feature of its own and no strip on the
// blink's column; the cell is the first of 4, 3, 2 with wall above and below (as at generation).
bool FindPhaseHost(const LevelData& lv, const std::vector<ModelData>& models, int skip,
                   const std::set<int>& avoid, int* hostRoom, int* hostCol) {
    std::set<std::pair<int, int>> at;
    for (const RoomData& r : lv.rooms) at.insert({r.room_x, r.room_y});
    for (int i = 0; i < (int)lv.rooms.size(); ++i) {
        if (i == skip || i == lv.start_room || i == lv.miner_room || avoid.count(i)) continue;
        const RoomData& r = lv.rooms[i];
        if (!r.feature_cells.empty() || r.bottom_band) continue;
        if (!at.count({r.room_x - 1, r.room_y}) && !at.count({r.room_x + 1, r.room_y})) continue;
        const ModelData* m = nullptr;
        for (const auto& mm : models) if (mm.id == r.model_id) { m = &mm; break; }
        if (!m || m->width != kRoomWidth || (int)m->tiles.size() / m->width != 4 || m->mid_band_type == 1) continue;
        bool corridor = true;
        for (int c = 0; c < kRoomWidth; ++c) if (m->tiles[1 * kRoomWidth + c] != 0) corridor = false;
        if (!corridor) continue;
        bool door = false;
        for (const auto& pt : r.asym_patches)
            if ((int)pt.size() >= 3 && pt[2] == (int)TileType::LOCKED_DOOR) door = true;
        if (door) continue;
        bool thin = false;      // a thin wall's ground rule: no phase wall in the same room
        for (const auto& pt : r.asym_patches)
            if ((int)pt.size() >= 3 && pt[2] == (int)TileType::SOLID_WALL && pt[1] != 0 && pt[1] != 9) thin = true;
        if (thin) continue;
        for (int c : {4, 3, 2}) {
            if (m->tiles[0 * kRoomWidth + c] == 0 || m->tiles[2 * kRoomWidth + c] == 0) continue;
            bool clash = false;
            for (const auto& pt : r.asym_patches) {
                const int side = (int)pt.size() > 3 ? pt[3] : 0;
                const int pc = side == 1 ? pt[1] : 9 - pt[1];     // the model cell the strip hides
                if (pc == c) clash = true;
            }
            if (clash) continue;
            // an enemy already standing beyond the blinking wall would sit in air the flood never reaches
            for (const EnemyData& e : r.enemies) {
                const int eb = (int)e.y * 4 / 12;
                if (e.type != (int)EnemyType::KEY && e.type != (int)EnemyType::POWER_CELL && (eb == 1 || eb == 2)) clash = true;   // a phase room keeps bands 1 and 2 clear
                const int ec = (int)e.x / 2;
                if ((ec < 10 ? ec : 19 - ec) >= c) clash = true;
            }
            if (clash) continue;
            *hostRoom = i; *hostCol = c;
            return true;
        }
    }
    return false;
}

// PRIORITY RULE (user 2026-12-08): power cells, bomb packs, doors and keys come before phase walls
// and crunches. A room whose only features are those two may be taken: its phase wall moves to
// another corridor room (FindPhaseHost) or is dropped, its crunch is dropped.
// The level's LAST crunch never yields: levels from 14 keep one (tools/test_generator.py).
bool FeaturesYield(const RoomData& r, const LevelData& lv) {
    if (r.feature_cells.empty()) return false;
    int crunchRooms = 0;
    bool mine = false;
    for (const RoomData& q : lv.rooms)
        for (const auto& ft : q.feature_cells)
            if ((int)ft.size() >= 3 && ft[2] == (int)TileType::HCRUNCH) {
                ++crunchRooms;
                if (&q == &r) mine = true;
                break;
            }
    if (mine && crunchRooms <= 1) return false;
    for (const auto& ft : r.feature_cells)
        if ((int)ft.size() < 3 || (ft[2] != (int)TileType::PHASE && ft[2] != (int)TileType::HCRUNCH)) return false;
    return true;
}
void YieldFeatures(LevelData& lv, const std::vector<ModelData>& models, int ri) {
    RoomData& r = lv.rooms[ri];
    bool phase = false;
    for (const auto& ft : r.feature_cells) if ((int)ft.size() >= 3 && ft[2] == (int)TileType::PHASE) phase = true;
    r.feature_cells.clear();
    int hostRoom = -1, hostCol = -1;
    if (phase && FindPhaseHost(lv, models, ri, {}, &hostRoom, &hostCol))
        lv.rooms[hostRoom].feature_cells.push_back({1, hostCol, (int)TileType::PHASE});
}

// Gates: strips ACROSS the cheapest route (an M1 strip needs the other bands walled at its column, a
// ball strip only band 1 open). A level with loops has parallel corridors, so one strip only
// diverts the route: strips go on the route again and again (the route moves to the next-cheapest
// way round) until EVERY way is cut and the cheapest route costs one bomb more. The extra strips are
// optional side bombing; the packs (below) cover their demand.
int PlanBombGates(LevelData& lv, const std::vector<ModelData>& models, int level) {
    const int req = kBombsRequired(level);
    auto modelOf = [&](int id) -> const ModelData* {
        for (const auto& m : models) if (m.id == id) return &m;
        return nullptr;
    };
    int strips = 0, prep = 0;
    for (int iter = 0; iter < 60; ++iter) {
        const ReachResult rr = AnalyseReach(lv, models);
        if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "gateiter L%d iter %d bombs %d req %d\n", level, iter, rr.bombs, req);
        if (rr.bombs < 0) return -1;
        if (rr.bombs == req) return strips;
        if (rr.bombs > req) return -1;
        // route nodes in band 1, in route order (level 1: the start room first)
        std::vector<std::array<int, 3>> nodes;
        for (const auto& nd : rr.route)
            if (nd.band == 1) nodes.push_back({nd.room, nd.band, nd.col});
        if (level == 1)
            std::stable_partition(nodes.begin(), nodes.end(), [&](const std::array<int, 3>& n) { return n[0] == lv.start_room; });
        // User 2026-12-08: a wall on an ALTERNATE route to the miner counts too (a level-12 room
        // 4 / 5 case). After the cheapest route's own cells, every reachable room is a candidate
        // (centre columns first); such a preparatory wall may not raise the cheapest cost yet
        // (the other route is still open), so a few are allowed per level.
        const size_t nRoute = nodes.size();
        for (int ri : rr.order) {
            if (ri == lv.start_room) continue;
            for (int c : {7, 12, 6, 13, 5, 14, 4, 15, 3, 16, 2, 1, 10, 11})
                nodes.push_back({ri, 1, c});
        }
        bool done = false;
        for (size_t ni = 0; ni < nodes.size(); ++ni) {
            const auto& n = nodes[ni];
            const bool extra = ni >= nRoute;
            if (done) break;
            const int ri = n[0], col = n[2];
            RoomData& room = lv.rooms[ri];
            const ModelData* m = modelOf(room.model_id);
            if (!m || m->width <= 0 || (int)m->tiles.size() / m->width != 4) continue;
            if (m->mid_band_type == 1 || room.bottom_band) continue;
            // a phase corridor may carry a wall too (user 2026-12-08), never on the blink's column
            bool phaseCol[kRoomWidth] = {};
            bool otherFeature = false, hasPhase = false;
            for (const auto& ft : room.feature_cells) {
                if ((int)ft.size() >= 3 && ft[2] == (int)TileType::PHASE) hasPhase = true;
                else otherFeature = true;
            }
            if (otherFeature) continue;
            int hostRoom = -1, hostCol = -1;
            if (hasPhase) {
                // the thin wall wins the room: the phase wall moves to another room first
                if (!FindPhaseHost(lv, models, ri, {}, &hostRoom, &hostCol)) continue;
            }
            const int w = kRoomWidth;
            int side = -1, cell = -1;
            bool busyM1 = false, busyBall = false;
            // a side's decorative block (not the dead-side plug, not a door) makes way for a gate
            for (const auto& pt : room.asym_patches) {
                const bool m1 = (int)pt.size() > 3 && pt[3] == 1;
                const bool movable = (int)pt.size() >= 3 && pt[2] == (int)TileType::SOLID_WALL
                                     && pt[1] != (m1 ? 0 : 9);
                if (m1 && !movable) busyM1 = true;
                if (!m1 && !movable) busyBall = true;
            }
            if (col >= 1 && col <= 7 && !busyM1 && !phaseCol[col] && m->tiles[1 * w + col] == 0 && m->tiles[0 * w + col] != 0
                    && m->tiles[2 * w + col] != 0 && m->tiles[3 * w + col] != 0) { side = 1; cell = col; }
            else if (col >= 10 && col <= 16 && !busyBall && !phaseCol[19 - col] && m->tiles[1 * w + (19 - col)] == 0
                     && m->tiles[0 * w + (19 - col)] != 0 && m->tiles[2 * w + (19 - col)] != 0) { side = 0; cell = col - 10; }
            if (side < 0) {
                if (std::getenv("SAVIOR_GEN_DEBUG2")) { std::fprintf(stderr, "gatepatches L%d room %d:", level, ri); for (const auto& pt : room.asym_patches) { std::fprintf(stderr, " ["); for (int v : pt) std::fprintf(stderr, "%d ", v); std::fprintf(stderr, "]"); } std::fprintf(stderr, "\n"); }
                if (std::getenv("SAVIOR_GEN_DEBUG2")) { std::fprintf(stderr, "gatepatches L%d room %d:", level, ri); for (const auto& pt : room.asym_patches) { std::fprintf(stderr, " ["); for (int v : pt) std::fprintf(stderr, "%d ", v); std::fprintf(stderr, "]"); } std::fprintf(stderr, "\n"); }
                if (std::getenv("SAVIOR_GEN_DEBUG2")) std::fprintf(stderr, "gateskip L%d room %d col %d model %s busyM1 %d busyBall %d t0 %d t1 %d t2 %d t3 %d\n", level, ri, col, m->name.c_str(), busyM1, busyBall, col<=9?m->tiles[0*w+col]:m->tiles[0*w+19-col], col<=9?m->tiles[1*w+col]:m->tiles[1*w+19-col], col<=9?m->tiles[2*w+col]:m->tiles[2*w+19-col], col<=9?m->tiles[3*w+col]:m->tiles[3*w+19-col]);
                continue;
            }
            const auto savedPatches = room.asym_patches;
            const auto savedFeatures = room.feature_cells;
            room.feature_cells.clear();
            {
                std::vector<std::vector<int>> keep;
                for (const auto& pt : room.asym_patches) {
                    const int ps = (int)pt.size() > 3 ? pt[3] : 0;
                    const bool movable = (int)pt.size() >= 3 && pt[2] == (int)TileType::SOLID_WALL
                                         && pt[1] != (ps == 1 ? 0 : 9);
                    if (!(movable && ps == side)) keep.push_back(pt);
                }
                room.asym_patches = keep;
            }
            room.asym_patches.push_back({1, cell, (int)TileType::SOLID_WALL, side});
            const ReachResult r2 = AnalyseReach(lv, models);
            const bool dead = std::find(r2.deadStrips.begin(), r2.deadStrips.end(), ri) != r2.deadStrips.end();
            if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "gate L%d room %d side %d cell %d: bombs %d->%d dead %d danger %zu\n", level, ri, side, cell, rr.bombs, r2.bombs, (int)dead, r2.dangerRooms.size());
            if (!dead && r2.dangerRooms.empty() && r2.bombs >= rr.bombs && r2.bombs <= req
                    && (!extra || r2.bombs > rr.bombs || prep < 6)) {
                if (extra && r2.bombs == rr.bombs) ++prep;
                if (hasPhase) lv.rooms[hostRoom].feature_cells.push_back({1, hostCol, (int)TileType::PHASE});
                done = true; ++strips; break;
            }
            room.asym_patches = savedPatches;
            room.feature_cells = savedFeatures;
        }
        if (!done) {
            if (std::getenv("SAVIOR_GEN_DEBUG")) {
                std::fprintf(stderr, "gatefail L%d bombs %d req %d nodes %zu:", level, rr.bombs, req, nodes.size());
                std::set<int> seenRooms;
                for (const auto& n : nodes) {
                    if (!seenRooms.insert(n[0]).second) continue;
                    const RoomData& rm = lv.rooms[n[0]];
                    const ModelData* mm = modelOf(rm.model_id);
                    std::fprintf(stderr, " [r%d h%d hot%d bot%d feat%zu patches%zu]", n[0], mm ? mm->height : -1, mm ? mm->mid_band_type : -1, (int)rm.bottom_band, rm.feature_cells.size(), rm.asym_patches.size());
                }
                std::fprintf(stderr, "\n");
            }
            return -1;
        }
    }
    return -1;
}

// Packs: the bomb DEMAND is every strip the player can bomb (he may explore all of them); the
// supply is kBombCarry plus 2 per pack. Packs stand in the FREE-reach region (no bomb needed), so a
// player who ran dry walks back and takes one when it helps (the cap is 5, never waste one). A pack
// shares the cells' latch bits (room index mod 4), so a level holds at most 4 cells + packs.
// When the bits or the hosts run out, OPTIONAL strips (not on the route) are dropped instead.
int PlanBombPacks(LevelData& lv, const std::vector<ModelData>& models, int level) {
    ReachBombScope reachScope(kBombsRequired(level));
    auto modelOf = [&](int id) -> const ModelData* {
        for (const auto& m : models) if (m.id == id) return &m;
        return nullptr;
    };
    for (int guard = 0; guard < 40; ++guard) {
        const ReachResult rr = AnalyseReach(lv, models);
        if (rr.bombs < 0) return -1;
        std::set<int> bits;
        int packs = 0;
        for (int i = 0; i < (int)lv.rooms.size(); ++i)
            for (const EnemyData& e : lv.rooms[i].enemies)
                if (e.type == (int)EnemyType::POWER_CELL && e.dir < 0) ++packs;   // a pack uses no latch bit
        const int demand = (int)rr.liveStrips.size();
        // a pack shows again whenever the player holds <= 2 bombs (no latch), so a few are plenty
        if (kBombCarry + 2 * packs >= demand || packs >= 3) return packs;
        // one more pack: a free-reach room on (or near) the route, nearest the start first
        bool placed = false;
        std::vector<int> hosts;
        for (const auto& nd : rr.route)
            if (rr.reach.count({nd.room, nd.band, nd.col})
                    && std::find(hosts.begin(), hosts.end(), nd.room) == hosts.end()) hosts.push_back(nd.room);
        for (const auto& t : rr.reach) {
            const int r0 = std::get<0>(t);
            if (std::find(hosts.begin(), hosts.end(), r0) == hosts.end()) hosts.push_back(r0);
        }
        // A pack shows only while the player holds <= 2 bombs (EBLCellCheck), i.e. after the carry is
        // spent on the route: the host nearest the strip where he runs dry (the (carry-2)th crossed strip,
        // then every 2 more) keeps the detour short - a pack on the far side of the map cost a whole play
        // 60 s of walking (playbot level 27, 2026-12-09).
        if (!rr.crossed.empty()) {
            const size_t k = std::min(rr.crossed.size() - 1,
                                      (size_t)std::max(0, kBombCarry - 3 + 2 * packs));
            const RoomData& an = lv.rooms[rr.crossed[k]];
            auto dist = [&](int ri) {
                return std::abs(lv.rooms[ri].room_x - an.room_x) + std::abs(lv.rooms[ri].room_y - an.room_y);
            };
            std::stable_sort(hosts.begin(), hosts.end(),
                             [&](int x, int y) { return dist(x) < dist(y); });
        }
        for (int ri : hosts) {
            if (placed) break;
            if (ri == lv.start_room || ri == lv.miner_room) continue;
            RoomData& room = lv.rooms[ri];
            const ModelData* m = modelOf(room.model_id);
            if (!m || m->width <= 0 || (int)m->tiles.size() / m->width != 4) continue;
            bool bad = false;
            for (const auto& pt : room.asym_patches)
                if ((int)pt.size() >= 3 && pt[2] == (int)TileType::LOCKED_DOOR) bad = true;
            if (!room.feature_cells.empty() && !FeaturesYield(room, lv)) bad = true;
            if (bad) continue;
            // cells and packs have PRIORITY over other objects (user 2026-12-08): a full room, or one
            // whose enemy blocks the cell, gives up a plain bat / spider / snake / moth for the pack
            for (int pass = 0; pass < 2 && !placed; ++pass) {
                for (const auto& t : rr.reach) {
                    const auto [r0, b, f] = t;
                    if (r0 != ri) continue;
                    if (m->mid_band_type == 1 && b == 1) continue;
                    if (!HasFloor(*m, room, b, f) || !EdgeOk(*m, b, f)) continue;
                    int evict = -1;
                    auto blocks = [&](int skip) {
                        int cnt = 0;
                        for (int k = 0; k < (int)room.enemies.size(); ++k) {
                            if (k == skip) continue;
                            const EnemyData& e = room.enemies[k];
                            ++cnt;
                            if ((int)e.y / 3 == b || std::abs((int)std::lround(e.x) - f * 2) < 3) return true;
                        }
                        for (const LampData& l : room.lamps) {
                            ++cnt;
                            if ((int)l.y / 3 == b || std::abs((int)std::lround(l.x) - f * 2) < 3) return true;
                        }
                        return cnt >= 2;
                    };
                    if (blocks(-1)) {
                        if (pass == 0) continue;
                        for (int k = 0; k < (int)room.enemies.size() && evict < 0; ++k) {
                            const int ty = room.enemies[k].type;
                            if ((ty == (int)EnemyType::BAT || ty == (int)EnemyType::SPIDER
                                 || ty == (int)EnemyType::SNAKE || ty == (int)EnemyType::GIANT_MOTH)
                                    && !blocks(k)) evict = k;
                        }
                        if (evict < 0) continue;
                        room.enemies.erase(room.enemies.begin() + evict);
                    }
                    if (!room.feature_cells.empty()) YieldFeatures(lv, models, ri);   // packs outrank phase / crunch
                    AddEnemy(room, EnemyType::POWER_CELL, (float)(f * 2), GroundY(*m, b, 8), 0.0f, 0.0f, -1);
                    placed = true;
                    break;
                }
            }
        }
        if (placed) continue;
        // no host / no latch bit left: drop one OPTIONAL strip (a room the route does not cross)
        std::set<int> gateRooms(rr.crossed.begin(), rr.crossed.end());
        bool dropped = false;
        for (auto it = rr.liveStrips.rbegin(); it != rr.liveStrips.rend() && !dropped; ++it) {
            const int ri = (*it)[0];
            if (gateRooms.count(ri)) continue;
            auto& pts = lv.rooms[ri].asym_patches;
            for (size_t k = 0; k < pts.size(); ++k) {
                const auto& pt = pts[k];
                if ((int)pt.size() < 3 || pt[2] != (int)TileType::SOLID_WALL) continue;
                const int side = (int)pt.size() > 3 ? pt[3] : 0;
                const int col = side == 1 ? pt[1] : 10 + pt[1];
                if (col != (*it)[2]) continue;
                pts.erase(pts.begin() + k);
                dropped = true;
                break;
            }
        }
        if (!dropped) return -1;
    }
    return -1;
}

// ---- LOCKED DOORS + the KEY, placed with the real reach analysis -----------
// A door is a sideways doorway (see DoorColumn). To judge it the level is analysed twice:
// with the door as a WALL (no key yet) and normally. The door must make a difference when
// one exists (the miner needs more bombs / is cut off without it), and the key goes
// in a cell the player reaches with every door CLOSED, so the key is always found first.
// The door's patch record for the doorway cell `c` (model cell, left half): the M1 (left) strip
// when the room's M1 side is free, else the ball (right) strip, whose full column 10+p is
// the mirror of model cell 9-p. A room carries at most one strip per side.
bool DoorPatchFor(const RoomData& r, int c, std::vector<int>* out) {
    (void)r;        // a ball-side door mixes with an M1 plug in convert (single M1 x): never used
    *out = {1, c, (int)TileType::LOCKED_DOOR, 1};
    return true;
}

// The room's M1 (left) PILLARS make way for the door (they are ledges, not the level's route).
void DropM1Pillars(RoomData& r) {
    std::vector<std::vector<int>> keep;
    for (const auto& pt : r.asym_patches)
        if (!((int)pt.size() >= 4 && pt[3] == 1 && pt[2] == (int)TileType::SOLID_WALL)) keep.push_back(pt);
    r.asym_patches = keep;
}

// A room whose M1 strip is the dead-side PLUG (col 0, side 1: the room has an opening with no
// neighbour behind it) cannot also carry a door: convert allows one M1 column per room.
bool HasM1Plug(const RoomData& r) {
    for (const auto& pt : r.asym_patches)
        if ((int)pt.size() >= 4 && pt[3] == 1 && pt[1] == 0) return true;
    return false;
}

LevelData DoorsAsWalls(const LevelData& lv) {
    LevelData t = lv;
    for (RoomData& r : t.rooms)
        for (auto& pt : r.asym_patches)
            if ((int)pt.size() >= 3 && pt[2] == (int)TileType::LOCKED_DOOR)
                pt[2] = (int)TileType::SOLID_WALL;
    return t;
}

bool HasPatch(const RoomData& r, int tile) {
    for (const auto& pt : r.asym_patches)
        if ((int)pt.size() >= 3 && pt[2] == tile) return true;
    return false;
}

// The scan order of the rooms: i = (k * step + l) % n visits EVERY room only when gcd(step, n) = 1
// (step 7 with 28 rooms visited four rooms, so level 28 never found a door room; step 3 with 18
// rooms visited six). Every level uses the first coprime step.
int ScanStep(int step, int n, int level) {
    (void)level;
    auto gcd = [](int a, int b) { while (b) { const int t = a % b; a = b; b = t; } return a; };
    while (gcd(step, n) != 1) ++step;
    return step;
}

// Returns the number of doors placed (<0 when the level got none or no key host).
int PlaceDoorsAndKeyN(LevelData& lv, const std::vector<ModelData>& models, int l, int want) {
    if (l < 15) return 0;
    const ReachBombScope bombScope(std::min(1, kBombsRequired(l)));   // the key may stand behind ONE wall: a whole play (key, miners) re-crosses walls (they close again on re-entry) and the bombs must last (tools/stage_reach.py bomb_demand)
    const int n = (int)lv.rooms.size();
    std::set<std::pair<int, int>> at;
    for (const RoomData& r : lv.rooms) at.insert({r.room_x, r.room_y});
    const int base = AnalyseReach(lv, models).bombs;
    std::vector<int> gating, loose;
    int rej[8] = {0};
    for (int k = 0; k < n; ++k) {
        const int i = (k * ScanStep(7, n, l) + l) % n;
        RoomData& r = lv.rooms[i];
        const ModelData* m = ShapeOf(models, r.model_id);
        if (i == 0 || !m || m->height < 4 || ProtoRoomHot(*m) || g_gateRoomSet.count({l, i})) { ++rej[0]; continue; }
        if ((!r.feature_cells.empty() && !FeaturesYield(r, lv)) || r.bottom_band || HasPatch(r, (int)TileType::LOCKED_DOOR) || HasM1Plug(r)) { ++rej[1]; continue; }
        // convert: a door room has at most ONE enemy, no key / power cell / extra miner, no lamp, no miner
        // (surplus lamps / bats / spiders are trimmed when the door is placed)
        if (lv.miner_room == i) { ++rej[2]; continue; }
        bool pickup = false;
        for (const EnemyData& e : r.enemies)
            if (e.type == (int)EnemyType::KEY || e.type == (int)EnemyType::POWER_CELL || e.type == 15) pickup = true;
        if (pickup) { ++rej[3]; continue; }
        if (!at.count({r.room_x - 1, r.room_y}) && !at.count({r.room_x + 1, r.room_y})) { ++rej[4]; continue; }
        const int c = DoorColumn(*m);
        if (c < 0) { ++rej[5]; continue; }
        std::vector<int> door;
        if (!DoorPatchFor(r, c, &door)) { ++rej[6]; continue; }
        const auto savedPatches = r.asym_patches;
        DropM1Pillars(r);
        r.asym_patches.push_back(door);
        const int closed = AnalyseReach(DoorsAsWalls(lv), models).bombs;
        r.asym_patches = savedPatches;
        (closed != base ? gating : loose).push_back(i);
    }
    std::vector<int> doors;
    for (const std::vector<int>* pool : {&gating, &loose}) {
        for (int i : *pool) {
            if ((int)doors.size() >= want) break;
            bool near = false;
            for (int d : doors) if (std::abs(d - i) < 2) near = true;
            if (!near) doors.push_back(i);
        }
    }
    // Fallback (big levels fill their rooms with pillars): an M1 PILLAR already sits in a
    // doorway column (band 1 open, every other band wall), so it can be swapped for the door
    // with no new geometry. Levels that found a normal door room never come here.
    const LevelData beforeSwap = lv;
    std::set<int> swappedRooms;
    if (doors.empty()) {
        for (int k = 0; k < n && (int)doors.size() < want; ++k) {
            const int i = (k * ScanStep(7, n, l) + l) % n;
            RoomData& r = lv.rooms[i];
            const ModelData* m = ShapeOf(models, r.model_id);
            if (i == 0 || !m || m->height < 4 || ProtoRoomHot(*m) || !r.feature_cells.empty()
                    || r.bottom_band || lv.miner_room == i || g_gateRoomSet.count({l, i})) continue;
            if (!at.count({r.room_x - 1, r.room_y}) && !at.count({r.room_x + 1, r.room_y})) continue;
            bool pickup = false;
            for (const EnemyData& e : r.enemies)
                if (e.type == (int)EnemyType::KEY || e.type == (int)EnemyType::POWER_CELL || e.type == 15) pickup = true;
            if (pickup) continue;
            for (auto& pt : r.asym_patches) {
                if ((int)pt.size() < 4 || pt[2] != (int)TileType::SOLID_WALL || pt[3] != 1) continue;
                const int c = pt[1];
                if (c < 1 || c > 8 || m->tiles[1 * kRoomWidth + c] != 0 || m->tiles[0 * kRoomWidth + c] == 0
                        || m->tiles[2 * kRoomWidth + c] == 0 || m->tiles[3 * kRoomWidth + c] == 0) continue;
                bool near = false;
                for (int d : doors) if (std::abs(d - i) < 2) near = true;
                if (near) continue;
                pt[2] = (int)TileType::LOCKED_DOOR;
                r.lamps.clear();
                {   // a door room: one enemy at most, outside bands 1 / 2
                    const int u = std::max(1, BandUnits(*m));
                    std::vector<EnemyData> keep;
                    for (const EnemyData& e : r.enemies)
                        if ((int)e.y / u != 1 && (int)e.y / u != 2 && keep.empty()) keep.push_back(e);
                    r.enemies = keep;
                }
                doors.push_back(i);
                break;
            }
        }
        for (int d : doors) swappedRooms.insert(d);
        if (!doors.empty() && AnalyseReach(lv, models).bombs < 0) {   // a door only REMOVES a bomb
            lv = beforeSwap; doors.clear(); swappedRooms.clear();
        }
    }
    if (doors.empty()) {
        if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "L%d: no door room (gating %zu loose %zu) rejects start/hot %d feat/patch/water %d miner %d pickup %d noside %d nodoorway %d patchside %d\n", l, gating.size(), loose.size(), rej[0], rej[1], rej[2], rej[3], rej[4], rej[5], rej[6]);
        return -1;
    }
    const LevelData before = swappedRooms.empty() ? lv : beforeSwap;   // restored when the key finds no host
    for (int i : doors) {
        RoomData& r = lv.rooms[i];
        if (swappedRooms.count(i)) continue;       // the pillar already became the door
        if (!r.feature_cells.empty()) YieldFeatures(lv, models, i);   // doors outrank phase / crunch (user 2026-12-08)
        r.lamps.clear();                           // a door room: <= 1 enemy, no lamp
        {   // the door is in band 1: its one enemy keeps to the outer bands (never band 1 / 2)
            const int u = std::max(1, BandUnits(*ShapeOf(models, r.model_id)));
            std::vector<EnemyData> keep;
            for (const EnemyData& e : r.enemies)
                if ((int)e.y / u != 1 && (int)e.y / u != 2 && keep.empty()) keep.push_back(e);
            r.enemies = keep;
        }
        std::vector<int> door;
        DoorPatchFor(r, DoorColumn(*ShapeOf(models, r.model_id)), &door);
        DropM1Pillars(r);
        r.asym_patches.push_back(door);
    }
    // the miner must stay reachable with the doors open (a door only ever REMOVES a bomb)
    const int after = AnalyseReach(lv, models).bombs;
    if (base >= 0 && (after < 0 || after > base)) {   // (base < 0: this level's repair is not ours to judge)
        if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "L%d: doors change the bomb count (base %d, after %d, doors %zu)\n", l, base, after, doors.size());
        lv = before;
        return -1;
    }
    const ReachResult closed = AnalyseReach(DoorsAsWalls(lv), models);
    // pass A (j < 2n): a room with a free slot; pass B (j >= 2n): swap out one creature of a kind
    // the level has twice, so a crowded level still gets its key
    for (int j = 0; j < 3 * n; ++j) {
        const bool swapPass = j >= 2 * n;
        const int jj = ((j % n) * ScanStep(3, n, l) + l) % n;
        if (jj == 0) continue;                // the start room is the clean spawn (test_generator: no objects there) - never a key host
        RoomData& r = lv.rooms[jj];
        const ModelData* m = ShapeOf(models, r.model_id);
        if (!m || (!r.feature_cells.empty() && !FeaturesYield(r, lv)) || HasPatch(r, (int)TileType::LOCKED_DOOR)) continue;
        if (ProtoRoomHot(*m)) continue;                        // no objects in a hot middle band
        EnemyData victim;
        int victimAt = -1;
        if (ObjectCount(r) + (lv.miner_room == jj ? 1 : 0) >= 2) {
            if (!swapPass) continue;
            for (size_t q = 0; q < r.enemies.size() && victimAt < 0; ++q) {
                const int t = r.enemies[q].type;
                if ((t == (int)EnemyType::BAT || t == (int)EnemyType::SPIDER || t == (int)EnemyType::SNAKE
                        || t == (int)EnemyType::GIANT_MOTH) && CountType(lv, (EnemyType)t) >= 2)
                    victimAt = (int)q;
            }
            if (victimAt < 0) continue;
            victim = r.enemies[victimAt];
            r.enemies.erase(r.enemies.begin() + victimAt);
        } else if (swapPass) {
            continue;
        }
        const size_t keyBefore = r.enemies.size();
        std::vector<std::vector<std::vector<int>>> featSnap;   // priority rule: the key room's phase / crunch yields
        if (!r.feature_cells.empty()) {
            for (const RoomData& rm : lv.rooms) featSnap.push_back(rm.feature_cells);
            YieldFeatures(lv, models, jj);
        }
        if (std::getenv("SAVIOR_GEN_DEBUG") && l == 18)
            std::fprintf(stderr, "  key try room %d pass %s objs %d\n", jj + 1, swapPass ? "swap" : "free", (int)ObjectCount(r));
        // never band 0 (the arrival band); a cell with GROUND under it first (the key rests
        // there), any air cell of bands 1/2/floor only when the room has none
        // keys rest ON THE GROUND like power cells and bomb packs (user 2026-12-09): no pass for a floating key
        for (int pass = 0; pass < 1; ++pass)
        for (const int b : {1, 2, FloorBand(*m)}) {
            if (pass == 0 && b == FloorBand(*m)) continue;
            const float y = GroundY(*m, b, 12);
            if (BandUsed(r, *m, b, lv.miner_room == jj ? lv.miner_y : -1.0f)) continue;
            int c = -1;
            for (int d = 0; d < kRoomWidth && c < 0; ++d)
                for (int sgn : {1, -1}) {
                    const int q = 5 + sgn * d;
                    if (q < 1 || q > 8 || !EdgeOk(*m, b, q) || !CellAir(*m, b, q)) continue;
                    if (b + 1 >= m->height || CellAir(*m, b + 1, q)) continue;
                    c = q;
                    break;
                }
            if (c < 0 || !closed.reach.count({jj, b, c})) continue;
            bool clash = false;
            for (const EnemyData& e : r.enemies)
                if (std::abs((int)std::lround(e.x) - c * 2) < 3) clash = true;
            for (const LampData& lp : r.lamps)
                if (std::abs((int)std::lround(lp.x) - c * 2) < 3) clash = true;
            if (clash) continue;
            AddEnemy(r, EnemyType::KEY, (float)(c * 2), y, 1.0f, 0.0f);
            return (int)doors.size();
        }
        if (!featSnap.empty())
            for (size_t q = 0; q < lv.rooms.size(); ++q) lv.rooms[q].feature_cells = featSnap[q];
        if (victimAt >= 0 && r.enemies.size() == keyBefore) r.enemies.insert(r.enemies.begin() + victimAt, victim);
    }
    if (std::getenv("SAVIOR_GEN_DEBUG")) {
        std::set<int> rr;
        for (const auto& t : closed.reach) rr.insert(std::get<0>(t));
        std::string rs;
        for (int q : rr) rs += " " + std::to_string(q + 1);
        std::string ds;
        for (int d : doors) ds += " " + std::to_string(d + 1);
        std::fprintf(stderr, "L%d: no key host; doors in rooms%s; rooms reachable with the doors closed:%s\n", l, ds.c_str(), rs.c_str());
    }
    lv = before;                                          // no host: ship no locked level
    return -1;
}

// Two doors from level 18 (three from 26); when the key finds no host with that many (every extra door
// closes more of the level before the key), fewer doors are tried, never fewer than one.
int PlaceDoorsAndKey(LevelData& lv, const std::vector<ModelData>& models, int l) {
    if (l < 15) return 0;
    const int want = l >= 26 ? 3 : l >= 18 ? 2 : 1;
    const int fewest = l >= 21 ? 2 : 1;      // levels 21+ always carry at least two doors (user 2026-11-13)
    for (int w = want; w >= fewest; --w) {
        const LevelData saved = lv;
        const int r = PlaceDoorsAndKeyN(lv, models, l, w);
        if (r >= 0) return r;
        lv = saved;
    }
    return -1;
}



// EXTRA MINERS (user request 2026-10-26: up to three to rescue, the level ends
// once all are taken). Ramp: levels 7-13 carry one extra miner, 14-20 two; the
// level's own miner (the goal room) is the last. An extra miner is an enemy
// record of type 15 standing on the floor band like the level's own miner: the
// cells he occupies are air at band 2, the cell under his feet is solid, he is
// reachable without a bomb or a spider zone, and at most two exist per level in
// rooms of DIFFERENT index parity (the kernel keeps one "still to rescue" bit
// per parity). Rooms are spread along the route (1/3 and 2/3 of the order the
// search first visits them). Returns the miners placed (0 = no host room: the
// level keeps only its own miner; tools/test_generator.py counts the shortfalls).
// Which way a room's extra miner faces: toward the entrance side (the side with
// a neighbouring room); both sides or none (vertical rooms): toward the centre.
// dir 1 = right, -1 = left (record b7 = faces left).
int MinerFaceDir(const LevelData& lv, int roomIdx, int dcol) {
    const RoomData& r = lv.rooms[roomIdx];
    bool nl = false, nr = false;
    for (const RoomData& o : lv.rooms) {
        if (o.room_y != r.room_y) continue;
        if (o.room_x == r.room_x - 1) nl = true;
        if (o.room_x == r.room_x + 1) nr = true;
    }
    if (nl != nr) return nl ? -1 : 1;
    return dcol < 18 ? 1 : -1;
}

int PlaceExtraMiners(LevelData& lv, const std::vector<ModelData>& models,
                     int levelNumber) {
    ReachBombScope reachScope(kBombsRequired(levelNumber));
    const int want = levelNumber >= 14 ? 2 : (levelNumber >= 7 ? 1 : 0);
    if (want == 0) return 0;
    const ReachResult rr = AnalyseReach(lv, models);
    if (rr.bombs < 0) return -1;
    auto modelOf = [&](int id) -> const ModelData* {
        for (const auto& m : models) {
            if (m.id == id) return &m;
        }
        return nullptr;
    };
    struct Spot { int room, col, evict; };
    // The best stand cell of a room, or room = -1. A full room (2 objects, most
    // rooms from level 7) gives up one plain enemy to host the miner.
    auto spotIn = [&](int ri) -> Spot {
        if (ri == lv.start_room || ri == lv.miner_room) return {-1, 0, -1};
        RoomData& room = lv.rooms[ri];
        const ModelData* m = modelOf(room.model_id);
        if (!m || m->width <= 0) return {-1, 0, -1};
        const int h = (int)m->tiles.size() / m->width;
        if (h != 4 || room.bottom_band) return {-1, 0, -1};    // (a hot room is fine: bands 0/2)
        for (const auto& pt : room.asym_patches) {
            if ((int)pt.size() >= 3 && pt[2] == (int)TileType::LOCKED_DOOR)
                return {-1, 0, -1};
        }
        if (!room.feature_cells.empty()) return {-1, 0, -1};   // phase / hcrunch
        auto air = [&](int band, int f) {
            const int c = f < 10 ? f : 19 - f;
            return m->tiles[band * m->width + c] == (int)TileType::AIR;
        };
        auto bandOf = [&](float y) { return std::min(h - 1, (int)y / (12 / h)); };
        // Prefer the middle of the room: spread the candidates from column 18
        // outwards so the miner is not wedged against an exit.
        for (int d = 0; d < 40; ++d) {
            for (int sgn : {1, -1}) {
                const int dcol = 18 + sgn * d;              // display column
                if (dcol < 3 || dcol > 36) continue;
                const int xpx = dcol * 4;                   // visible left edge
                const int fa = std::min(19, xpx / 8), fb = std::min(19, (xpx + 7) / 8);
                const int mid = std::min(19, (xpx + 3) / 8);
                if (!air(2, fa) || !air(2, fb) || air(3, mid)) continue;
                if (!rr.reach.count({ri, 2, mid})) continue;
                auto clear = [&](int skip) {
                    int cnt = 0;
                    for (int i = 0; i < (int)room.enemies.size(); ++i) {
                        if (i == skip) continue;
                        const EnemyData& e = room.enemies[i];
                        ++cnt;
                        if (bandOf(e.y) == 2
                                || std::abs((int)std::lround(e.x) - dcol) < 6)       // 24 px: the pickup window + a spider's reach
                            return false;
                    }
                    for (const LampData& l : room.lamps) {
                        ++cnt;
                        if (bandOf(l.y) == 2
                                || std::abs((int)std::lround(l.x) - dcol) < 3)
                            return false;
                    }
                    return cnt < 2;
                };
                if (clear(-1)) return {ri, dcol, -1};
                for (int i = 0; i < (int)room.enemies.size(); ++i) {
                    const int t = room.enemies[i].type;
                    if (t != (int)EnemyType::BAT && t != (int)EnemyType::SPIDER
                            && t != (int)EnemyType::SNAKE
                            && t != (int)EnemyType::GIANT_MOTH) continue;
                    if (clear(i)) return {ri, dcol, i};
                }
            }
        }
        return {-1, 0, -1};
    };
    if (std::getenv("SAVIOR_GEN_DEBUG2")) {
        std::fprintf(stderr, "xminer L%d bombs %d reach nodes %zu order", levelNumber, rr.bombs, rr.reach.size());
        for (int ri : rr.order) std::fprintf(stderr, " %d", ri + 1);
        std::fprintf(stderr, " | band2 reach rooms:");
        std::set<int> b2; for (const auto& t : rr.reach) if (std::get<1>(t) == 2) b2.insert(std::get<0>(t));
        for (int r : b2) std::fprintf(stderr, " %d", r + 1);
        std::fprintf(stderr, "\n");
    }
    // The order the search first visits the rooms spreads the miners out.
    std::vector<int> order;
    for (int ri : rr.order) {
        if (ri != lv.start_room && ri != lv.miner_room) order.push_back(ri);
    }
    // Every room that can host a miner, in route order, with its spot.
    struct Host { int idx; Spot sp; };
    std::vector<Host> hosts;
    for (int i = 0; i < (int)order.size(); ++i) {
        const Spot sp = spotIn(order[i]);
        if (sp.room >= 0) hosts.push_back({i, sp});
    }
    const int n = (int)order.size();
    std::vector<int> pick;                          // indices into hosts
    if (want == 1) {
        int bestCost = 1 << 30;
        for (int i = 0; i < (int)hosts.size(); ++i) {
            const int cost = std::abs(hosts[i].idx - n / 2);
            if (cost < bestCost) { bestCost = cost; pick = {i}; }
        }
    } else {
        int bestCost = 1 << 30;
        for (int i = 0; i < (int)hosts.size(); ++i) {
            for (int j = 0; j < (int)hosts.size(); ++j) {
                if (i == j || (hosts[i].sp.room & 1) == (hosts[j].sp.room & 1)) continue;
                if (hosts[i].idx >= hosts[j].idx) continue;
                const int cost = std::abs(hosts[i].idx - n / 3)
                               + std::abs(hosts[j].idx - 2 * n / 3);
                if (cost < bestCost) { bestCost = cost; pick = {i, j}; }
            }
        }
    }
    if (want == 2 && pick.empty() && !hosts.empty()) {
        pick = {0};                                 // one host: place one miner
    }
    if (pick.empty()) {
        return 0;               // no host room in this level: it keeps its one miner
    }
    int placed = 0;
    for (int hi : pick) {
        const Spot& sp = hosts[hi].sp;
        RoomData& room = lv.rooms[sp.room];
        if (sp.evict >= 0) room.enemies.erase(room.enemies.begin() + sp.evict);
        // He faces the room's entrance side (user 2026-11-11): the side that
        // has a neighbour room; with both or neither, toward the room centre.
        AddEnemy(room, EnemyType::EXTRA_MINER, (float)sp.col, ExtraMinerY(),
                 0.0f, 0.0f, MinerFaceDir(lv, sp.room, sp.col));
        ++placed;
    }
    return placed;
}

// POWER CELLS (user request 2026-10-26): the timer is 120 s, so a level whose
// estimated play time (the route model above) exceeds kCellBudget gets cells on
// its route. Each cell refills the bar once (the kernel latches bit (room
// index & 3) of LevelStartRoom, so cells sit in rooms that differ mod 4) and the
// plan keeps every stretch between refills under kCellBudget, aiming for
// kCellLead after the previous one. Returns the cells placed, or -1 when no
// eligible route cell exists for a stretch (test_generator then fails loudly).
static std::vector<int> g_cellOrder;   // when set: the j-th cell of a level must take latch slot g_cellOrder[j]
static int PlanPowerCellsAt(LevelData& lv, const std::vector<ModelData>& models, int level, int frac20) {
    ReachBombScope reachScope(kBombsRequired(level));
    const ReachResult rr = AnalyseReach(lv, models);
    if (rr.route.empty()) return 0;
    if (const char* dbg = std::getenv("SAVIOR_GEN_ROUTE"); dbg && std::atoi(dbg) == level) {
        int lr = -1;
        for (const auto& q : rr.route) { if (q.room != lr) { lr = q.room; std::fprintf(stderr, "route L%d: room %d at %d band %d col %d\n", level, q.room + 1, q.cost, q.band, q.col); } }
    }
    // Levels 21+ (user 2026-11-13: "2+ power cells per level"): the budget shrinks with the route so the
    // level always carries at least two cells (four is the cap: one latch bit per room index mod 4).
    int budget = kCellBudget;
    if (level >= 21) {
        budget = std::clamp(rr.route.back().cost * frac20 / 20, 10 * 60, kCellBudget);   // two cells, a third at most (4 latch bits)
    }
    const int lead = std::max(budget - 10 * 60, budget / 2);
    if (rr.route.back().cost <= budget) return 0;
    auto modelOf = [&](int id) -> const ModelData* {
        for (const auto& m : models) {
            if (m.id == id) return &m;
        }
        return nullptr;
    };
    std::set<int> bits;
    for (int i = 0; i < (int)lv.rooms.size(); ++i) {
        for (const EnemyData& e : lv.rooms[i].enemies) {
            if (e.type == (int)EnemyType::POWER_CELL && e.dir >= 0) bits.insert(i & 3);   // packs have no latch bit
        }
    }
    // Cells compete with the generator's own objects for the 2 slots per room
    // (from level 9 most route rooms are full): when no free host exists, a
    // plain enemy of a route room is evicted in favour of the cell
    // (evict >= 0 on return). Keys, rafts and tentacles are never evicted.
    // Cells compete with the generator's own objects for the 2 slots per room
    // (from level 9 most route rooms are full): the cell goes on the free air
    // cell NEAREST to the route node (band and column are free: the player walks
    // a few steps to it), and when the room is full a plain enemy is evicted in
    // favour of the cell (evict >= 0 on return). Keys, rafts, tentacles and
    // miners are never evicted.
    int cBand = 0, cCol = 0;
    int why = 0;
    int placedSoFar = 0;
    int lastCost = 0;   // the previous cell's route cost
    // A cell is taken the FIRST time the route touches it (tools/stage_reach.py CELLS_FORCED): one the route
    // already crossed before the previous cell would be used up early, so it is no host.
    int cTouch = 0;     // the cost of that first touch (set by firstTouchOk)
    auto firstTouchOk = [&](int room, int band, int col, int offRouteFrom = -1) {
        if (offRouteFrom >= 0) { cTouch = rr.route[offRouteFrom].cost + 600; return true; }   // a detour to a neighbour room: ~10 s
        for (const auto& q : rr.route)
            if (q.room == room && q.band == band && q.col == col) { cTouch = q.cost; return q.cost > lastCost; }
        cTouch = -1;      // off the route: the planned node's cost applies
        return true;
    };
    auto eligible = [&](size_t k, bool replace, int& evict, int hostOverride = -1) {
        evict = -1;
        const auto& nd = rr.route[k];
        if (k < 1 || k + 1 >= rr.route.size()) { why = 1; return false; }
        // hostOverride: an OFF-route room next to the route (user 2026-12-08), reached by a short detour
        const int hr = hostOverride >= 0 ? hostOverride : nd.room;
        if (hostOverride < 0 && (rr.route[k - 1].room != nd.room || rr.route[k + 1].room != nd.room))
            { why = 2; return false; }                   // not a room's arrival/exit cell
        if (hr == lv.start_room || hr == lv.miner_room) { why = 3; return false; }
        if (bits.count(hr & 3) || (placedSoFar < (int)g_cellOrder.size() && (hr & 3) != g_cellOrder[placedSoFar])) { why = 4; return false; }
        RoomData& room = lv.rooms[hr];
        const ModelData* m = modelOf(room.model_id);
        if (!m || m->width <= 0) { why = 5; return false; }
        const int h = (int)m->tiles.size() / m->width;
        if (h != 4) { why = 6; return false; }           // legacy 3-row shapes: skip
        for (const auto& pt : room.asym_patches) {
            if ((int)pt.size() >= 3 && pt[2] == (int)TileType::LOCKED_DOOR)
                { why = 7; return false; }               // door rooms allow one non-key enemy
        }
        // a crunch / phase room is NOT a reason to refuse (user 2026-12-08: cells outrank them);
        // it yields when the cell is placed. Other features still refuse.
        if (!room.feature_cells.empty() && !FeaturesYield(room, lv)) { why = 8; return false; }
        auto bandOf = [&](float y) { return std::min(h - 1, (int)y / (12 / h)); };
        // free air cells of the room, nearest to the route node first
        std::vector<std::tuple<int, int, int>> cand;       // (dist, band, col)
        for (const auto& nodeT : rr.reach) {
            const auto [rr_, b, f] = nodeT;
            if (rr_ != hr) continue;
            if (m->mid_band_type == 1 && b == 1) continue; // hot band: no objects
            if (room.bottom_band && b == h - 1) continue;  // the water
            if (!HasFloor(*m, room, b, f)) continue;       // the cell stands ON the ground
            if (room.feature_cells.size() == 1 && room.feature_cells[0].size() >= 3 && room.feature_cells[0][2] == (int)TileType::PHASE
                    && (b == 1 || (f < 10 ? f : 19 - f) >= room.feature_cells[0][1]))
                continue;   // (band 1 of a phase room holds no object)   // beyond the blinking wall: it would have to move (a level keeps one phase wall)
            cand.push_back({std::abs(b - nd.band) * 4 + std::abs(f - nd.col), b, f});
        }
        std::sort(cand.begin(), cand.end());
        auto clear = [&](int skip, int band, int dcol) {
            int cnt = 0;
            for (int i = 0; i < (int)room.enemies.size(); ++i) {
                if (i == skip) continue;
                const EnemyData& e = room.enemies[i];
                ++cnt;
                if (bandOf(e.y) == band
                        || std::abs((int)std::lround(e.x) - dcol) < 3) return false;
            }
            for (const LampData& l : room.lamps) {
                ++cnt;
                if (bandOf(l.y) == band
                        || std::abs((int)std::lround(l.x) - dcol) < 3) return false;
            }
            return cnt < 2;
        };
        for (const auto& [dist, b, f] : cand) {
            (void)dist;
            if (EdgeOk(*modelOf(lv.rooms[hr].model_id), b, f) && firstTouchOk(hr, b, f, hostOverride >= 0 ? (int)k : -1) && clear(-1, b, f * 2)) { cBand = b; cCol = f; return true; }
        }
        if (!replace) { why = 9; return false; }
        for (const auto& [dist, b, f] : cand) {
            (void)dist;
            for (int i = 0; i < (int)room.enemies.size(); ++i) {
                const int t = room.enemies[i].type;
                if (t != (int)EnemyType::BAT && t != (int)EnemyType::SPIDER
                        && t != (int)EnemyType::SNAKE
                        && t != (int)EnemyType::GIANT_MOTH) continue;
                if (EdgeOk(*modelOf(lv.rooms[hr].model_id), b, f) && firstTouchOk(hr, b, f, hostOverride >= 0 ? (int)k : -1) && clear(i, b, f * 2)) { evict = i; cBand = b; cCol = f; return true; }
            }
        }
        why = 91; return false;
    };
    int placed = 0;
    int last = 0;
    const int total = rr.route.back().cost;
    while (total - last > budget) {
        int pick = -1, pickEvict = -1, ev = -1, pickBand = 0, pickCol = 0;
        int pickTouch = 0;
        // Preference: a free host in the lead window, then a free host anywhere
        // that leaves 10 s of slack, then the same two windows with eviction.
        for (int pass = 0; pass < 6 && pick < 0; ++pass) {
            // passes 0-3: the lead window (free host, then with eviction); 4/5: as late as the budget allows
            const int limit = last + (pass < 4 ? lead : budget);
            const bool evict = pass == 2 || pass == 3 || pass == 5;
            for (size_t k = 0; k < rr.route.size(); ++k) {
                if (rr.route[k].cost <= last) continue;
                if (rr.route[k].cost > limit) break;
                if (eligible(k, evict, ev) && (cTouch < 0 || cTouch <= limit)) {
                    pick = (int)k; pickEvict = ev; pickBand = cBand; pickCol = cCol; pickTouch = cTouch < 0 ? rr.route[k].cost : cTouch;
                }
            }
        }
        int hostRoom = -1;
        if (pick < 0) {
            // fallback: a room ONE STEP off the route (grid neighbour of a route room), tried in route order
            for (int pass = 0; pass < 6 && pick < 0; ++pass) {
                const int limit = last + (pass < 4 ? lead : budget);
                const bool evict = pass == 2 || pass == 3 || pass == 5;
                // like the route planner: the LATEST eligible spot in the window wins, so a cell is
                // never placed right after the previous one (it would refill a full timer)
                for (size_t k = 1; k + 1 < rr.route.size(); ++k) {
                    if (rr.route[k].cost <= last) continue;
                    if (rr.route[k].cost > limit) break;
                    const RoomData& here = lv.rooms[rr.route[k].room];
                    for (int ri = 0; ri < (int)lv.rooms.size(); ++ri) {
                        const RoomData& o = lv.rooms[ri];
                        if (std::abs(o.room_x - here.room_x) + std::abs(o.room_y - here.room_y) != 1) continue;
                        if (eligible(k, evict, ev, ri) && (cTouch < 0 || cTouch <= limit)) {
                            pick = (int)k; pickEvict = ev; pickBand = cBand; pickCol = cCol; hostRoom = ri;
                            pickTouch = cTouch < 0 ? rr.route[k].cost : cTouch;
                            break;
                        }
                    }
                }
            }
        }
        if (pick < 0) {
            if (std::getenv("SAVIOR_GEN_DEBUG")) {
                std::fprintf(stderr, "cells: level %d no host: last=%d total=%d budget=%d bits=%zu placed=%d\n",
                             level, last, total, budget, bits.size(), placed);
                if (std::getenv("SAVIOR_GEN_DEBUG2")) {
                    std::string bs; for (int b : bits) bs += std::to_string(b) + " ";
                    std::fprintf(stderr, "cellwhy L%d bits used: %s\n", level, bs.c_str());
                    std::set<int> seenR;
                    for (size_t k = 0; k < rr.route.size(); ++k) {
                        const auto& q = rr.route[k];
                        if (q.cost <= last || q.cost > last + budget || !seenR.insert(q.room).second) continue;
                        { std::set<int> ws; for (size_t kk = 1; kk + 1 < rr.route.size(); ++kk) { if (rr.route[kk].room != q.room) continue; int ev2 = -1; const bool e1 = eligible(kk, true, ev2); ws.insert(e1 ? 0 : why); }
                          std::string wsS; for (int w : ws) wsS += std::to_string(w) + " ";
                          std::fprintf(stderr, "cellwhy L%d room %d whys: %s\n", level, q.room + 1, wsS.c_str()); }
                        const RoomData& hr0 = lv.rooms[q.room];
                        std::fprintf(stderr, "cellwhy L%d window room %d slot %d cost %d objs %d feat %zu\n", level, q.room + 1, q.room & 3, q.cost, ObjectCount(hr0), hr0.feature_cells.size());
                    }
                }
            }
            return -1;
        }
        const auto& nd = rr.route[pick];
        const int hostIdx = hostRoom >= 0 ? hostRoom : nd.room;
        RoomData& room = lv.rooms[hostIdx];
        const ModelData* m = modelOf(room.model_id);
        if (pickEvict >= 0) room.enemies.erase(room.enemies.begin() + pickEvict);
        AddEnemy(room, EnemyType::POWER_CELL, (float)(pickCol * 2),
                 GroundY(*m, pickBand, 4), 0.0f, 0.0f);
        if (std::getenv("SAVIOR_GEN_DEBUG")) {
            std::fprintf(stderr, "cell: level %d room %d band %d col %d at cost %d of %d (budget %d)\n",
                         level, nd.room, pickBand, pickCol, nd.cost, total, budget);
        }
        // a blinking wall BEYOND the cell's column stays: the cell is reached before it (the flood starts at column 0)
        bool keepPhase = false;
        if (room.feature_cells.size() == 1 && room.feature_cells[0].size() >= 3 && room.feature_cells[0][2] == (int)TileType::PHASE)
            keepPhase = (pickCol < 10 ? pickCol : 19 - pickCol) < room.feature_cells[0][1];
        if (!room.feature_cells.empty() && !keepPhase) YieldFeatures(lv, models, hostIdx);
        bits.insert(hostIdx & 3);
        last = pickTouch;
        lastCost = pickTouch;
        ++placed;
        ++placedSoFar;
    }
    return placed;
}

// Levels 21+ carry at least two cells (user 2026-11-13). The budget is a fraction of the route; when the
// first fraction finds no host for some stretch, a longer budget (fewer cells) is tried, but the level must end
// with two or more cells.
// LAMPS belong on the player's path (user rule 2026-11-16, level 4 room 3: the lamp hung
// away from the route). The lamp goes to ONE SIDE (pseudo-random per level and room) of the
// gap the player enters the room through: the left or right edge cell of the air run he
// arrives in, which has a real wall beside it. A 1-tile gap (or a run with no wall
// beside its edges, such as a whole open band) keeps the lamp where the room builder put it.
void RelocateLamps(LevelData& lv, const std::vector<ModelData>& models, int level, const ReachResult& rr) {
    for (int i = 0; i < (int)lv.rooms.size(); ++i) {
        RoomData& room = lv.rooms[i];
        if (room.lamps.size() != 1) continue;
        const ModelData* m = ShapeOf(models, room.model_id);
        if (!m || m->width != kRoomWidth) continue;
        int eb = -1, ec = -1;                       // the arrival node of the route
        for (size_t k = 1; k < rr.route.size(); ++k)
            if (rr.route[k].room == i && rr.route[k - 1].room != i) {
                eb = rr.route[k].band; ec = rr.route[k].col; break;
            }
        if (eb < 0 || eb >= (int)m->tiles.size() / m->width) continue;
        auto air = [&](int b, int f) {              // the mirrored 20-column map
            return f >= 0 && f < 2 * kRoomWidth && CellAir(*m, b, f < kRoomWidth ? f : 2 * kRoomWidth - 1 - f);
        };
        if (!air(eb, ec)) continue;
        int lo = ec, hi = ec;
        while (air(eb, lo - 1)) --lo;
        while (air(eb, hi + 1)) ++hi;
        if (hi - lo + 1 < 2) continue;              // a 1-tile gap: keep the lamp
        // lamps live in the LEFT half (model cells 0-9, the mirror draws the other side): a gap that
        // straddles the centre seam only offers its left edge
        std::vector<int> edges;
        if (lo > 0 && !air(eb, lo - 1) && lo < kRoomWidth) edges.push_back(lo);
        if (hi < 2 * kRoomWidth - 1 && !air(eb, hi + 1) && hi < kRoomWidth) edges.push_back(hi);
        if (edges.empty()) continue;
        const int col = edges[((level * 7 + i * 13 + 5) >> 1) % edges.size()];
        const float x = (float)(col * 2);
        const int u = std::max(1, BandUnits(*m));
        bool clash = false;
        for (const EnemyData& e : room.enemies)
            if (((int)e.y / u == eb) || std::abs((int)std::lround(e.x) - (int)x) < 3) clash = true;
        if (clash) continue;
        room.lamps[0].x = x;
        room.lamps[0].y = BandY(*m, eb);
    }
}

int PlanPowerCells(LevelData& lv, const std::vector<ModelData>& models, int level) {
    auto cellsIn = [](const LevelData& d) {
        int n = 0;
        for (const RoomData& r : d.rooms)
            for (const EnemyData& e : r.enemies)
                if (e.type == (int)EnemyType::POWER_CELL) ++n;
        return n;
    };
    struct OrderReset { ~OrderReset() { g_cellOrder.clear(); } } orderReset;
    const LevelData saved = lv;
    const std::vector<int> fracs = level < 21 ? std::vector<int>{0} : std::vector<int>{9, 10, 11, 12};
    // The first try is free; when a stretch finds no host because the latch slots (room index mod 4) went
    // to earlier cells, every ORDER of the four slots is tried (the j-th cell takes the j-th slot).
    std::vector<std::vector<int>> orders{{}};
    {
        std::vector<int> perm{0, 1, 2, 3};
        do orders.push_back(perm); while (std::next_permutation(perm.begin(), perm.end()));
    }
    for (const auto& order : orders) {
        g_cellOrder = order;
        for (int frac : fracs) {
            lv = saved;
            const int r = PlanPowerCellsAt(lv, models, level, frac);
            if (r >= 0 && (level < 21 || cellsIn(lv) >= 2)) {
                // the independent guard (tools/stage_reach.py) takes a cell the first time the route touches it
                g_wantForced = true;
                const long worst = AnalyseReach(lv, models).forcedWorst;
                g_wantForced = false;
                if (worst < 0 || worst <= 90 * 60) return r;
            }
        }
    }
    lv = saved;
    return -1;
}

// Moves the room's spider (same band) to the nearest column where the level is
// finishable without crossing a spider zone. Keeps the placement rules the
// generator already enforces: an AIR cell, >= 3 display columns from the other
// objects, off the side-entry edge columns when a neighbour exists. Returns
// false when no column works (the caller then removes the spider).
bool RelocateSpider(LevelData& lv, int ri, const std::vector<ModelData>& models) {
    RoomData& room = lv.rooms[ri];
    const ModelData* sm = nullptr;
    for (const auto& m : models) {
        if (m.id == room.model_id) sm = &m;
    }
    if (!sm || sm->width <= 0) return false;
    int si = -1;
    for (int k = 0; k < (int)room.enemies.size(); ++k) {
        if (room.enemies[k].type == (int)EnemyType::SPIDER) si = k;
    }
    if (si < 0) return false;
    const int bandRows = std::max(1, 12 / std::max(1, sm->height));
    auto bandOf = [&](float y) {
        return std::min(sm->height - 1, std::max(0, (int)y / bandRows));
    };
    const int curBand = bandOf(room.enemies[si].y);
    bool westN = false, eastN = false;
    for (const RoomData& q : lv.rooms) {
        westN = westN || (q.room_x == room.room_x - 1 && q.room_y == room.room_y);
        eastN = eastN || (q.room_x == room.room_x + 1 && q.room_y == room.room_y);
    }
    const int lo = westN ? 2 : 0, hi = eastN ? 17 : 19;
    const int cur = (int)std::lround(room.enemies[si].x);
    // Same band first, then the other walkable bands (never band 0: the
    // arrival band; never a hot middle band: an object there is unkillable).
    std::vector<int> bands{curBand};
    for (int bnd = 1; bnd < sm->height; ++bnd) {
        if (bnd == curBand) continue;
        if (bnd == 1 && sm->mid_band_type == 1) continue;
        bands.push_back(bnd);
    }
    std::vector<int> order;
    for (int d = 0; d < 20; ++d) {
        order.push_back(cur + d);
        if (d) order.push_back(cur - d);
    }
    for (int band : bands) {
        if (band == 0) continue;
        for (int cand : order) {
            if (cand < lo || cand > hi) continue;
            if (cand & 1) continue;   // 8 px sprite = one whole cell (2 columns)
            if (sm->tiles[band * sm->width + cand / 2] != (int)TileType::AIR)
                continue;
            bool clash = false;
            for (int k = 0; k < (int)room.enemies.size(); ++k) {
                if (k == si) continue;
                if (bandOf(room.enemies[k].y) == band
                        || std::abs((int)std::lround(room.enemies[k].x) - cand) < 3)
                    clash = true;
            }
            for (const LampData& l : room.lamps) {
                if (bandOf(l.y) == band
                        || std::abs((int)std::lround(l.x) - cand) < 3)
                    clash = true;
            }
            if (clash) continue;
            const float oldX = room.enemies[si].x, oldY = room.enemies[si].y;
            room.enemies[si].x = (float)cand;
            room.enemies[si].y = BandY(*sm, band);
            const ReachResult rr = AnalyseReach(lv, models);
            if (rr.bombs >= 0 && rr.dangerRooms.empty()) return true;
            room.enemies[si].x = oldX;
            room.enemies[si].y = oldY;
        }
    }
    return false;
}

}  // namespace

// Stage-level LINK check (user rule 2026-10-24). See the header for the rule:
// the runtime exit fires when the player reaches the screen edge and never
// tests the neighbour's wall, so a half-carved link or a band mismatch drops
// him inside a wall on the room change. This mirrors
// tools/convert_level.check_stage_connections (the build gate).
std::vector<std::string> DataSerializer::StageConnectionProblems(
        const std::vector<LevelData>& levels,
        const std::vector<ModelData>& models) {
    std::vector<std::string> out;
    auto findModel = [&](int id) -> const ModelData* {
        for (const auto& m : models) {
            if (m.id == id) return &m;
        }
        return nullptr;
    };
    auto sideBands = [](const ModelData& m) {
        std::vector<int> v;
        for (int band = 1; band <= 2; ++band) {
            if (CellAir(m, band, 0)) v.push_back(band);
        }
        return v;
    };
    int level_n = 0;
    for (const auto& level : levels) {
        ++level_n;
        auto findRoom = [&](int x, int y) -> const RoomData* {
            for (const auto& r : level.rooms) {
                if (r.room_x == x && r.room_y == y) return &r;
            }
            return nullptr;
        };
        for (const auto& room : level.rooms) {
            const ModelData* a = findModel(room.model_id);
            if (!a || a->width <= 0) continue;
            const int bands = (int)a->tiles.size() / a->width;
            if (bands < 3) continue;
            if (const RoomData* east = findRoom(room.room_x + 1, room.room_y)) {
                const ModelData* b = findModel(east->model_id);
                if (!b) continue;
                // EXACT match (user report 2026-11-17, level 32): the exit
                // fires at the screen edge in ANY open band and never tests
                // the neighbour, so a band open on one side only lands the
                // player inside the wall of the room he enters.
                const std::vector<int> sa = sideBands(*a), sb = sideBands(*b);
                if (sa != sb) {
                    out.push_back(
                        "level " + std::to_string(level_n) + ": rooms "
                        + std::to_string(room.room_id) + " and "
                        + std::to_string(east->room_id)
                        + " are side by side but open in different bands "
                        "(landing inside a wall)");
                }
            }
            // NO OPENING WITHOUT A NEIGHBOUR (user rule 2026-10-24): the
            // playfield is reflected, so a side link opens BOTH edges and the
            // end room of a horizontal run shows a dead aperture on its far
            // side. It must be plugged with a solid async patch there (ball /
            // M1 cell, indestructible — no bomb reaches an object patch).
            {
                const std::vector<int> open = sideBands(*a);
                if (!open.empty()) {
                    struct Side { const char* name; bool has; int col; int sid; };
                    const Side sides[2] = {
                        {"west", findRoom(room.room_x - 1, room.room_y) != nullptr,
                         0, 1},
                        {"east", findRoom(room.room_x + 1, room.room_y) != nullptr,
                         9, 0},
                    };
                    for (const Side& sd : sides) {
                        if (sd.has) continue;
                        std::vector<int> plugged;
                        for (const auto& pt : room.asym_patches) {
                            // [row, col, tile] defaults to side 0
                            // (right/ball), the 4-element form is explicit.
                            if ((int)pt.size() >= 3 && pt[1] == sd.col
                                    && (pt.size() > 3 ? pt[3] : 0)
                                           == sd.sid) {
                                plugged.push_back(pt[0]);
                            }
                        }
                        for (int band : open) {
                            bool has_plug = false;
                            for (int b : plugged) has_plug = has_plug || b == band;
                            if (has_plug) continue;
                            out.push_back(
                                "level " + std::to_string(level_n) + ": room "
                                + std::to_string(room.room_id)
                                + " has an opening on its " + sd.name
                                + " edge but no room that way and no plug"
                                  " (band " + std::to_string(band) + ")");
                        }
                    }
                }
            }
            if (const RoomData* south = findRoom(room.room_x, room.room_y + 1)) {
                const ModelData* b = findModel(south->model_id);
                if (!b || b->width <= 0) continue;
                if ((int)b->tiles.size() / b->width < 1) continue;
                // EXACT match: the player keeps his X through the link in both
                // directions (a water room's open floor is no exit).
                bool differ = false;
                if (!room.bottom_band) {
                    for (int x = 0; x < kRoomWidth; ++x) {
                        differ = differ || (CellAir(*a, bands - 1, x)
                                            != CellAir(*b, 0, x));
                    }
                }
                if (differ) {
                    out.push_back(
                        "level " + std::to_string(level_n) + ": rooms "
                        + std::to_string(room.room_id) + " (above) and "
                        + std::to_string(south->room_id)
                        + " (below) open different columns (landing inside "
                        "a wall)");
                }
            }
        }
    }
    return out;
}


namespace {
// Repair state shared by the outer retry loop and the single build pass it
// drives (see Build20LevelStage): rooms whose archetype is flattened, and what
// the last pass found wrong.
struct StageRepair {
    std::set<std::pair<int, int>> flat;         // (level, room index)
    std::set<std::pair<int, int>> noPatch;      // ledge block dropped there
    std::set<std::pair<int, int>> noSpider;     // spider removed from there
    std::vector<std::pair<int, int>> nextNoSpider;
    std::vector<std::pair<int, int>> nextNoPatch;
    std::set<std::tuple<int, int, int>> chanOff;  // (level, x, y) demoted
    std::vector<std::tuple<int, int, int>> nextChan;
    std::vector<std::pair<int, int>> next;      // rooms to flatten next
    std::vector<std::string> problems;          // unfixable findings
};
StageRepair* g_stageRepair = nullptr;
}  // namespace

std::function<void(int, int)> DataSerializer::progress;
namespace { int g_pass = 0; }

// ---- STAGE AUDIT: NOTHING may be unused (user rule 2026-11-13) --------------
// The generator audits its own stage and refuses to finish when an element is unused
// or starts at the wrong level. All the usage rules live HERE (tools/test_generator.py
// repeats them as the independent guard):
//   * every element below must appear in the stage, and its FIRST level may not be
//     later than the one in the table;
//   * the elements the user dated (moth 1, snake 4, door 15, key 15) must start EXACTLY
//     there (not earlier);
//   * creature variety per level: >= 2 enemy types from level 4, >= 3 from level 8,
//     >= 4 from level 12 (spider, bat, snake, tentacle, giant moth).
struct ElementRule { const char* name; int level; bool exact; };

void AuditStage(const std::vector<LevelData>& levels,
                const std::vector<ModelData>& models,
                std::vector<std::string>& problems, bool print = true) {
    static const ElementRule rules[] = {
        {"giant moth", 1, true},  {"bat", 2, false},       {"snake", 4, true},
        {"lamp", 4, false},       {"water room", 4, false}, {"spider", 5, false},
        {"hot band", 5, false},   {"phase wall", 6, false}, {"tentacle", 7, false},
        {"extra miner", 7, false}, {"solid pillar", 7, false}, {"power cell", 9, false},
        {"raft", 11, false},      {"hcrunch", 14, false},  {"locked door", 15, true},
        {"key", 15, true},
    };
    constexpr int kN = (int)(sizeof(rules) / sizeof(rules[0]));
    int first[kN];
    for (int& f : first) f = 0;
    int total[kN], nLevels[kN], lastLevel[kN];
    for (int i = 0; i < kN; ++i) { total[i] = 0; nLevels[i] = 0; lastLevel[i] = 0; }
    std::vector<int> typesPerLevel;
    auto note = [&](int idx, int level) {
        if (!first[idx]) first[idx] = level;
        ++total[idx];
        if (lastLevel[idx] != level) { lastLevel[idx] = level; ++nLevels[idx]; }
    };
    for (int l = 1; l <= (int)levels.size(); ++l) {
        const LevelData& lv = levels[l - 1];
        std::set<int> kinds;
        for (const RoomData& r : lv.rooms) {
            const ModelData* m = ShapeOf(models, r.model_id);
            for (const EnemyData& e : r.enemies) {
                switch (e.type) {
                    case (int)EnemyType::GIANT_MOTH: note(0, l); kinds.insert(e.type); break;
                    case (int)EnemyType::BAT: note(1, l); kinds.insert(e.type); break;
                    case (int)EnemyType::SNAKE: note(2, l); kinds.insert(e.type); break;
                    case (int)EnemyType::SPIDER: note(5, l); kinds.insert(e.type); break;
                    case (int)EnemyType::TENTACLE: note(8, l); kinds.insert(e.type); break;
                    case (int)EnemyType::RAFT: note(12, l); break;
                    case (int)EnemyType::POWER_CELL: note(11, l); break;
                    case (int)EnemyType::KEY: note(15, l); break;
                    case 15: note(9, l); break;
                    default: break;
                }
            }
            if (!r.lamps.empty()) note(3, l);
            if (r.bottom_band) note(4, l);
            if (m && m->mid_band_type == 1) note(6, l);
            for (const auto& f : r.feature_cells) {
                if ((int)f.size() < 3) continue;
                if (f[2] == (int)TileType::PHASE) note(7, l);
                if (f[2] == (int)TileType::HCRUNCH) note(13, l);
            }
            for (const auto& pt : r.asym_patches) {
                if ((int)pt.size() < 3) continue;
                if (pt[2] == (int)TileType::SOLID_WALL) note(10, l);
                if (pt[2] == (int)TileType::LOCKED_DOOR) note(14, l);
            }
        }
        typesPerLevel.push_back((int)kinds.size());
        const int need = l >= 12 ? 4 : l >= 8 ? 3 : l >= 4 ? 2 : 0;
        if ((int)kinds.size() < need) {
            problems.push_back("level " + std::to_string(l) + " has only "
                               + std::to_string(kinds.size()) + " enemy types (needs "
                               + std::to_string(need) + "; has " + [&]{ std::string k; for (int t : kinds) k += std::to_string(t) + " "; return k; }() + ")");
        }
    }
    // The usage table: what the stage really contains, printed on every generation.
    if (print) {
    std::fprintf(stdout, "\nSTAGE AUDIT (generator): element usage\n"
                         "  %-14s %6s %9s %8s %s\n", "element", "total", "must be", "first", "levels using it");
    for (int i = 0; i < kN; ++i) {
        std::fprintf(stdout, "  %-14s %6d %6s%2d %8d %d of %d   %s\n", rules[i].name, total[i],
                     rules[i].exact ? "from" : "from", rules[i].level, first[i], nLevels[i],
                     (int)levels.size(),
                     !first[i] ? "UNUSED" : first[i] > rules[i].level ? "STARTS TOO LATE"
                     : (rules[i].exact && first[i] < rules[i].level) ? "STARTS TOO EARLY" : "ok");
    }
    std::fprintf(stdout, "  enemy types per level:");
    for (int t : typesPerLevel) std::fprintf(stdout, " %d", t);
    std::fprintf(stdout, "   (>=2 from L4, >=3 from L8, >=4 from L12)\n");
    }
    // nothing on the first / last two columns of a room (user 2026-12-09; 2nd column ok behind a wall)
    for (size_t li = 0; li < levels.size(); ++li)
        for (size_t ri = 0; ri < levels[li].rooms.size(); ++ri) {
            const RoomData& r = levels[li].rooms[ri];
            const ModelData* sm = ShapeOf(models, r.model_id);
            if (!sm) continue;
            for (const EnemyData& e : r.enemies)
                if (OnEdgeColumns(e, *sm))
                    problems.push_back("level " + std::to_string(li + 1) + " room " + std::to_string(ri + 1)
                                       + ": object type " + std::to_string(e.type) + " on an edge column (x "
                                       + std::to_string((int)std::lround(e.x)) + ")");
            for (const LampData& lp : r.lamps)
                if (!EdgeOk(*sm, BandOfY(*sm, lp.y), (int)std::lround(lp.x) / 2))
                    problems.push_back("level " + std::to_string(li + 1) + " room " + std::to_string(ri + 1)
                                       + ": lamp on an edge column");
        }
    // every level from 6 keeps a phase wall (a level whose corridors are all taken takes its next layout)
    for (size_t li = 5; li < levels.size(); ++li) {
        bool has = false;
        for (const RoomData& r : levels[li].rooms)
            for (const auto& f : r.feature_cells) has = has || (f.size() >= 3 && f[2] == (int)TileType::PHASE);
        if (!has) problems.push_back("level " + std::to_string(li + 1) + " has no phase wall");
    }
    for (int i = 0; i < kN; ++i) {
        if (!first[i]) {
            problems.push_back(std::string("audit: ") + rules[i].name + " is UNUSED in the stage");
        } else if (first[i] > rules[i].level) {
            problems.push_back(std::string("audit: ") + rules[i].name + " first appears in level "
                               + std::to_string(first[i]) + ", must be from level "
                               + std::to_string(rules[i].level));
        } else if (rules[i].exact && first[i] < rules[i].level) {
            problems.push_back(std::string("audit: ") + rules[i].name + " appears already in level "
                               + std::to_string(first[i]) + ", must START at level "
                               + std::to_string(rules[i].level));
        }
    }
}

// STAGE A (docs/agents/generator_items_first.md): plan the bomb gates from the LAYOUT, before any shape
// exists. Every start->goal path crosses every BFS depth layer, so gating ALL the links between layers
// c and c+1 puts one bomb on every route. A link is gated INSIDE one of its two rooms:
//   * vertical link (plain flavour only): a POCKET gate - thin walls at col 7 and col 12 enclose the
//     plain exit cells 8..11, so everything through that exit crosses a wall (kind V, bit 1);
//   * side link: a LOBBY gate - one strip at cell 4 on the side facing the link (M1 on the west
//     edge, ball on the east edge), in a room with plain exits only (kind H, bits 2 = west, 4 = east).
// Returns room -> flag bits. The narrowest cuts win; chosen cuts are at least two apart when possible.
struct GatePlanData {
    std::map<int, int> rooms;                       // room -> flag bits (1 V, 2 HW, 4 HE)
    std::map<std::pair<int, int>, int> link;        // (x, upper y) of a vertical link -> 0 plain, 1 two-gap
    int bombs = 0;                                  // planned mandatory walls (one per chosen cut)
};
GatePlanData PlanGates(int level, const std::vector<GridPos>& walk, bool twogap) {
    GatePlanData result;
    std::map<int, int>& out = result.rooms;
    const int n = (int)walk.size();
    if (level < 6 || n < 4) return result;
    auto adjacent = [&](int a, int b) {
        return std::abs(walk[a].x - walk[b].x) + std::abs(walk[a].y - walk[b].y) == 1;
    };
    std::vector<char> alive(n, 1);
    for (bool ch = true; ch;) {
        ch = false;
        for (int i = 1; i + 1 < n; ++i) {
            if (!alive[i]) continue;
            int deg = 0;
            for (int j = 0; j < n; ++j) if (j != i && alive[j] && adjacent(i, j)) ++deg;
            if (deg <= 1) { alive[i] = 0; ch = true; }
        }
    }
    std::vector<int> dist(n, -1);
    std::vector<int> queue{0};
    dist[0] = 0;
    for (size_t h = 0; h < queue.size(); ++h) {
        const int u = queue[h];
        for (int v = 0; v < n; ++v)
            if (alive[v] && dist[v] < 0 && adjacent(u, v)) { dist[v] = dist[u] + 1; queue.push_back(v); }
    }
    const int D = dist[n - 1];
    if (D < 2) return result;
    auto defaultGap = [&](int xUp, int yUp) { (void)xUp; return ((yUp + 1 + (twogap ? 1 : 0)) & 1) != 0; };
    auto hasN = [&](int i) { return HasRoomAt(walk, walk[i].x, walk[i].y - 1); };
    auto hasS = [&](int i) { return HasRoomAt(walk, walk[i].x, walk[i].y + 1); };
    auto hasW = [&](int i) { return HasRoomAt(walk, walk[i].x - 1, walk[i].y); };
    auto hasE = [&](int i) { return HasRoomAt(walk, walk[i].x + 1, walk[i].y); };
    auto plain = [&](int i) {
        return i > 0 && i < n - 1 && !IsChannelRoom(level, walk, walk[i]);
    };
    using LinkMap = std::map<std::pair<int, int>, int>;
    struct Opt { int room, flag; std::vector<std::array<int, 3>> wants; };   // wants: (x, yUp, gap)
    // every way ONE link can be gated: the lobby room (either end of a side link, or the dead-end drop above
    // a vertical link), the flag it takes (2 strip west / 4 strip east) and the link flavours it needs
    auto optionsOf = [&](int u, int v) {
        std::vector<Opt> res;
        const bool horiz = walk[u].y == walk[v].y;
        if (horiz) {
            const int west = walk[u].x < walk[v].x ? u : v, east = west == u ? v : u;
            for (int r : {east, west}) {
                if (!plain(r)) { if (std::getenv("SAVIOR_GEN_DEBUG2")) std::fprintf(stderr, "gatewhy L%d link %d-%d room %d not plain (start/goal/channel)\n", level, u, v, r); continue; }
                Opt o{r, r == east ? 2 : 4, {}};
                if (hasN(r)) o.wants.push_back({walk[r].x, walk[r].y - 1, 0});   // plain exits only
                if (hasS(r)) o.wants.push_back({walk[r].x, walk[r].y, 0});
                res.push_back(o);
            }
            return res;
        }
        const int up = walk[u].y < walk[v].y ? u : v;
        const int x = walk[up].x, yUp = walk[up].y;
        // A vertical link is gated from the room ABOVE it when that room is a dead-end drop: entered from
        // one side only (no link above, one side link), so every path to the drop crosses the side
        // lobby's wall (the same lobby as a side-link gate: plain exits, strip at cell 4/5).
        // (A pocket wall at the TOP of the lower room cannot have ground on both sides - the exit holes sit
        // beside it - so vertical links take no other mandatory wall.)
        if (plain(up) && !hasN(up) && (hasW(up) != hasE(up)))
            res.push_back({up, hasW(up) ? 2 : 4, {{x, yUp, 0}}});
        return res;
    };
    struct Cut { int width, c; std::map<int, int> rooms; LinkMap link; };
    std::vector<Cut> cuts;
    std::string info;
    for (int c = 0; c < D; ++c) {
        int width = 0;
        bool ok = true;
        std::vector<Cut> variants{Cut{0, c, {}, {}}};
        for (int u = 0; u < n && ok; ++u) {
            if (!alive[u] || dist[u] != c) continue;
            for (int v = 0; v < n && ok; ++v) {
                if (!alive[v] || dist[v] != c + 1 || !adjacent(u, v)) continue;
                ++width;
                const std::vector<Opt> opts = optionsOf(u, v);
                std::vector<Cut> next;
                for (const Cut& base : variants) {
                    for (const Opt& o : opts) {
                        Cut t = base;
                        bool good = true;
                        for (const auto& w : o.wants) {
                            const auto it = t.link.find({w[0], w[1]});
                            if (it != t.link.end()) { if (it->second != w[2]) good = false; }
                            else t.link[{w[0], w[1]}] = w[2];
                        }
                        int& cur = t.rooms[o.room];
                        if ((cur & o.flag) || (cur & 1)) good = false;   // one wall per side of a room
                        if (!good) continue;
                        cur |= o.flag;
                        next.push_back(t);
                        if (next.size() >= 8) break;
                    }
                    if (next.size() >= 8) break;
                }
                variants = next;
                if (variants.empty()) {
                    if (std::getenv("SAVIOR_GEN_DEBUG2")) std::fprintf(stderr, "gatewhy L%d cut %d link %d(%d,%d)-%d(%d,%d): no gate room\n", level, c, u, walk[u].x, walk[u].y, v, walk[v].x, walk[v].y);
                    ok = false;
                }
            }
        }
        info += "c" + std::to_string(c) + ":" + std::to_string(width) + (ok ? "ok " : "x ");
        if (ok && width > 0) for (Cut& t : variants) { t.width = width; cuts.push_back(t); }
    }
    std::stable_sort(cuts.begin(), cuts.end(), [](const Cut& a, const Cut& b) {
        return a.width != b.width ? a.width < b.width : a.c < b.c;
    });
    // Pick the largest set of cuts whose wall rooms and link flavours do not clash (one wall per room),
    // up to the rule; ties prefer cuts that are not adjacent, then the narrower cuts. (A greedy pass left
    // levels 26-32 one or two walls short of what their layouts hold.)
    std::vector<int> chosen;
    {
        const int want = kBombsRule(level);
        const int nc = (int)cuts.size();
        std::vector<int> bestSet;
        long bestKey = -1;
        std::vector<int> cur;
        long steps = 0;
        std::function<void(int)> dfs = [&](int from) {
            if (++steps > 3000) return;   // the layout search calls this thousands of times
            long adj = 0, width = 0;
            for (size_t a = 0; a < cur.size(); ++a) {
                width += cuts[cur[a]].width;
                for (size_t b = a + 1; b < cur.size(); ++b)
                    if (std::abs(cuts[cur[a]].c - cuts[cur[b]].c) < 2) ++adj;
            }
            const long key = (long)cur.size() * 1000000 - adj * 1000 - width;
            if (key > bestKey) { bestKey = key; bestSet = cur; }
            if ((int)cur.size() >= want) return;
            for (int k = from; k < nc; ++k) {
                bool clash = false;
                for (int q : cur) {
                    if (cuts[q].c == cuts[k].c) clash = true;
                    // a lobby room holds its west M1 wall and its east ball wall at once (flags 2 and 4)
                    for (const auto& [r, f] : cuts[k].rooms) {
                        const auto it = cuts[q].rooms.find(r);
                        if (it != cuts[q].rooms.end() && ((it->second & f) || ((it->second | f) & 1))) clash = true;
                    }
                    for (const auto& [lk, g] : cuts[k].link) {
                        const auto it = cuts[q].link.find(lk);
                        if (it != cuts[q].link.end() && it->second != g) clash = true;
                    }
                }
                if (clash) continue;
                cur.push_back(k);
                dfs(k + 1);
                cur.pop_back();
            }
        };
        std::stable_sort(cuts.begin(), cuts.end(), [](const Cut& a, const Cut& b) { return a.c < b.c; });
        dfs(0);
        if (std::getenv("SAVIOR_GEN_DEBUG2")) for (const Cut& ct : cuts) {
            std::string rs;
            for (const auto& [r, f] : ct.rooms) rs += std::to_string(r + 1) + ":" + std::to_string(f) + " ";
            std::string ls;
            for (const auto& [k, g] : ct.link) ls += "(" + std::to_string(k.first) + "," + std::to_string(k.second) + ")=" + std::to_string(g) + " ";
            std::fprintf(stderr, "cutinfo L%d c%d w%d rooms %s links %s\n", level, ct.c, ct.width, rs.c_str(), ls.c_str());
        }
        for (int k : bestSet) {
            for (const auto& [r, f] : cuts[k].rooms) out[r] |= f;
            for (const auto& [lk, g] : cuts[k].link) result.link[lk] = g;
            chosen.push_back(cuts[k].c);
        }
    }
    result.bombs = (int)chosen.size();
    if (std::getenv("SAVIOR_GEN_DEBUG")) {
        std::string cs, rs;
        for (int c : chosen) cs += std::to_string(c) + " ";
        for (const auto& [r, f] : out) rs += std::to_string(r + 1) + (f & 1 ? "V " : (f & 6 ? "H " : "? "));
        std::fprintf(stderr, "gateplan L%d: D=%d need %d cuts %s| chosen [%s] rooms [%s]\n", level, D, kBombsRequired(level), info.c_str(), cs.c_str(), rs.c_str());
    }
    return result;
}

namespace {
int GateCapacity(int level, const std::vector<GridPos>& walk, int* freeCorridors, int* crunchHosts,
                 std::vector<int>* sigs) {
    const GatePlanData g = PlanGates(level, walk, PlanFor(level).twogap);
    if (freeCorridors) {
        int f = 0;
        const int n = (int)walk.size();
        for (int i = 1; i + 1 < n; ++i) {
            if (g.rooms.count(i) || IsChannelRoom(level, walk, walk[i])) continue;
            if (HasRoomAt(walk, walk[i].x - 1, walk[i].y) || HasRoomAt(walk, walk[i].x + 1, walk[i].y)) ++f;
        }
        *freeCorridors = f;
    }
    if (sigs) {
        // a room's rough SHAPE signature (links, flavour parity, gate kind): the shape library is shared by
        // every level and is nearly full, so the layout search prefers shapes earlier levels already use
        const int n = (int)walk.size();
        for (int i = 0; i < n; ++i) {
            const GridPos& p = walk[i];
            const auto gi = g.rooms.find(i);
            sigs->push_back((HasRoomAt(walk, p.x, p.y - 1) ? 1 : 0) | (HasRoomAt(walk, p.x, p.y + 1) ? 2 : 0)
                | ((HasRoomAt(walk, p.x - 1, p.y) || HasRoomAt(walk, p.x + 1, p.y)) ? 4 : 0)
                | ((p.y & 1) << 3) | (i == 0 ? 16 : 0) | (i == n - 1 ? 32 : 0)
                | (gi != g.rooms.end() ? (gi->second & 7) << 6 : 0)
                | (IsChannelRoom(level, walk, p) ? 512 : 0));
        }
    }
    if (crunchHosts) {
        // a crunch room (user rule 2026-10-25): exits above AND below, not a planned gate room, the room
        // under it neither the goal nor a channel
        int c = 0;
        const int n = (int)walk.size();
        for (int i = 1; i + 1 < n; ++i) {
            if (g.rooms.count(i) || IsChannelRoom(level, walk, walk[i])) continue;
            if (FirstEntry(walk, i) == 0) continue;
            if (!HasRoomAt(walk, walk[i].x, walk[i].y - 1)) continue;
            for (int j = 0; j < n; ++j)
                if (walk[j].x == walk[i].x && walk[j].y == walk[i].y + 1 && j != n - 1
                        && !g.rooms.count(j) && !IsChannelRoom(level, walk, walk[j])) { ++c; break; }
        }
        *crunchHosts = c;
    }
    return g.bombs;
}
}  // namespace

void DataSerializer::Build20LevelStage(std::vector<LevelData>& levels,
                                       std::vector<ModelData>& models) {
    if (!g_stageRepair) {
        // OUTER CALL: build, check that every level can be FINISHED, and when
        // one cannot, flatten one more archetype in that level and rebuild
        // (deterministic: no RNG, the repair order is the discovery order).
        // User report 2026-10-25: levels 8, 9, 15 and 18 had no route to the
        // miner at all (the archetypes' centre walls split every reachable
        // room into two mirrored chambers that never join).
        StageRepair rep;
        struct Guard {
            ~Guard() { g_stageRepair = nullptr; g_channelOff = nullptr; }
        } guard;
        g_stageRepair = &rep;
        g_channelOff = &rep.chanOff;
        for (int pass = 0; pass < 400; ++pass) {
            rep.next.clear();
            rep.nextChan.clear();
            rep.nextNoPatch.clear();
            rep.nextNoSpider.clear();
            rep.problems.clear();
            levels.clear();
            models.clear();
            g_pass = pass + 1;
            if (progress) progress(g_pass, 0);
            Build20LevelStage(levels, models);
            if (rep.next.empty() && rep.nextChan.empty()
                    && rep.nextNoPatch.empty()
                    && rep.nextNoSpider.empty()) {
                // A level whose finished stage still has a layout-bound problem (no host for a cell, too few
                // enemy kinds, no door / key host...) takes the NEXT best layout and the stage is built again.
                std::vector<std::string> probs = rep.problems;
                AuditStage(levels, models, probs, false);
                bool retried = false;
                for (const auto& pr : probs) {
                    int lvNo = 0;
                    if (std::sscanf(pr.c_str(), "level %d", &lvNo) != 1 || lvNo < 6 || lvNo > kStageLevels) continue;
                    if (g_layoutPick[lvNo] >= 20) continue;
                    ++g_layoutPick[lvNo];
                    retried = true;
                    for (auto* st : {&rep.flat, &rep.noPatch, &rep.noSpider})
                        for (auto it = st->begin(); it != st->end();) it = it->first == lvNo ? st->erase(it) : std::next(it);
                    for (auto it = rep.chanOff.begin(); it != rep.chanOff.end();) it = std::get<0>(*it) == lvNo ? rep.chanOff.erase(it) : std::next(it);
                    ++g_layoutRetries;
                    if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "layout retry: level %d -> candidate %d (%s)\n", lvNo, g_layoutPick[lvNo], pr.c_str());
                }
                if (retried) continue;
                break;
            }
            bool grew = false;
            ++g_repairPasses;
            if (std::getenv("SAVIOR_GEN_DEBUG"))
                std::fprintf(stderr, "repair pass %d: flat %zu chan %zu noPatch %zu noSpider %zu\n", pass, rep.next.size(),
                             rep.nextChan.size(), rep.nextNoPatch.size(), rep.nextNoSpider.size());
            for (const auto& q : rep.next) grew = rep.flat.insert(q).second || grew;
            for (const auto& q : rep.nextChan)
                grew = rep.chanOff.insert(q).second || grew;
            for (const auto& q : rep.nextNoPatch)
                grew = rep.noPatch.insert(q).second || grew;
            for (const auto& q : rep.nextNoSpider)
                grew = rep.noSpider.insert(q).second || grew;
            if (!grew) break;
        }
        AuditStage(levels, models, rep.problems);
        std::fprintf(stdout, "layout retries: %d\nrepair rebuilds: %d\n", g_layoutRetries, g_repairPasses);
        if (!rep.problems.empty() && std::getenv("SAVIOR_GEN_FORCE")) {   // debugging aid: keep the stage
            for (const auto& pr : rep.problems) std::fprintf(stderr, "FORCED past: %s\n", pr.c_str());
            return;
        }
        if (!rep.problems.empty()) {
            std::string all;
            for (const auto& pr : rep.problems) all += "\n  " + pr;
            throw std::runtime_error("generated stage cannot be finished:" + all);
        }
        return;
    }
    StageRepair& repair = *g_stageRepair;
    // 1. Every level's walk + the shape mask of each of its rooms. A room's
    //    ROLE (hot / gate / water goal) is part of the shape, so the library
    //    carries hazard variants as well as exit masks. Two passes: the base
    //    library first; if it fits under kShapeBudget the EXTRA archetype
    //    variants are enabled (the generator spends real headroom, never
    //    guesses).
    std::vector<std::vector<GridPos>> walks(kStageLevels);
    std::vector<std::vector<int>> masks(kStageLevels);
    std::vector<std::vector<Role>> roles(kStageLevels);
    std::vector<int> lostPhase;   // levels whose phase room had no cell with wall above and below
    std::vector<std::map<int, int>> gatePlan(kStageLevels);   // Stage A: planned bomb-gate rooms per level (room -> flags)
    std::vector<std::map<std::pair<int, int>, int>> linkPlan(kStageLevels);   // Stage A: explicit vertical link flavours
    std::set<int> used;
    // `variety` = how many ARCHETYPES each room type may use. With the maze
    // layout the exit combinations multiply (7 combos x 2Gap x role bits), so
    // the archetype count is the budget knob: fixed pools wanted 103 shapes,
    // over the 64 the 6-bit shape index allows (measured 2026-10-24).
    auto buildLibrary = [&](bool withExtras, int variety) {
        used.clear();
        for (int l = 1; l <= kStageLevels; ++l) {
            {   // experiment knob: SAVIOR_GEN_ROOMS_CAP caps the room count of levels 21+
                // Room count: level N has N rooms up to 23, then 23 (measured 2026-11-15, exact window packing; 24 does not pack): the room tables of the
                // 32 levels live in two room banks whose data windows hold ~4.0 KB in total, and the tables do not
                // pack past 23 rooms per level (24 does not fit even with an exact packer; see docs/agents/banks.md). The extra levels grow in
                // doors, keys, power cells and enemy mix instead.
                int rooms = l < 2 ? 2 : std::min(l, 23);
                if (l > 20 && std::getenv("SAVIOR_GEN_ROOMS_CAP"))
                    rooms = std::min(rooms, std::atoi(std::getenv("SAVIOR_GEN_ROOMS_CAP")));
                walks[l - 1] = LevelLayout(l, rooms);
            }
            const LevelPlan plan = PlanFor(l);
            const int count = (int)walks[l - 1].size();
            masks[l - 1].clear();
            roles[l - 1].clear();
            // Pass 1: the roles. A hazard needs a room that can HOST it: the
            // maze decides which rooms have a vertical passage, and the three
            // vertical hazards (hot band, phase blink, crunch sweep) need one
            // — a crunch room also cannot host a side link (its band 1 is one
            // solid feature prefix). When the chosen room cannot host, the
            // role MOVES to the first free room that can (user rule 2026-10-24:
            // the layout decides the shapes, so the hazard follows the layout).
            std::vector<bool> vroom(count, false), hroom(count, false);
            std::vector<Role> rl(count, Role::Normal);
            for (int i = 0; i < count; ++i) {
                const GridPos& p = walks[l - 1][i];
                vroom[i] = HasRoomAt(walks[l - 1], p.x, p.y - 1)
                        || HasRoomAt(walks[l - 1], p.x, p.y + 1);
                hroom[i] = HasRoomAt(walks[l - 1], p.x - 1, p.y)
                        || HasRoomAt(walks[l - 1], p.x + 1, p.y);
                rl[i] = RoleForRoom(i, count, plan);
                if (IsChannelRoom(l, walks[l - 1], p)) rl[i] = Role::Normal;
            }
            {
                const GatePlanData gpd = PlanGates(l, walks[l - 1], plan.twogap);
                gatePlan[l - 1] = gpd.rooms;
                g_bombCap[l] = std::max(1, gpd.bombs);
                for (const auto& gr : gpd.rooms) g_gateRoomSet.insert({l, gr.first});
                linkPlan[l - 1] = gpd.link;
            }
            std::vector<Role> displaced;   // roles a planned gate room had: they move to another room
            for (const auto& g : gatePlan[l - 1]) {
                if (rl[g.first] != Role::Normal) displaced.push_back(rl[g.first]);
                rl[g.first] = Role::Normal;
            }
            auto canHost = [&](int i, Role r) {
                if (i <= 0 || i >= count - 1) return false;
                if (gatePlan[l - 1].count(i)) return false;     // a planned gate room hosts no hazard
                // user rule 2026-11-16: a hot room has NO side exit. The side aisle (and the
                // corridor span) is cut through band 1, which erased the hot walls of 120 of the
                // 130 hot rooms (HotSplit kept 1.0 of 7 hot cells, 23 rooms had none).
                if (r == Role::Hot) return vroom[i] && !hroom[i];
                // PHASE (user rule 2026-10-27): a horizontal obstacle only —
                // the player walks/flies across it left<->right, so the room
                // needs a SIDE link. Corridors, L, T and + rooms all qualify
                // (vertical links are fine: the cell has wall above/below).
                if (r == Role::Phase) return (bool)hroom[i];
                // Since 2026-10-24 the kernel prefix starts at pair 1, so a
                // crunch room keeps its side link (the crush gates the way out of
                // the 8-px edge vestibule); it still needs a vertical passage.
                if (r == Role::Hcrunch) {
                    // 2026-10-25: an exit above AND one below (the escape
                    // from band 1 is a >= 2-tile gap on both sides).
                    // and the room under it must take a widened ceiling: not
                    // a channel, not the water goal (see the gap step below).
                    const GridPos& p = walks[l - 1][i];
                    if (FirstEntry(walks[l - 1], i) == 0) return false;
                    if (IsChannelRoom(l, walks[l - 1], p)
                            || !HasRoomAt(walks[l - 1], p.x, p.y - 1)
                            || !HasRoomAt(walks[l - 1], p.x, p.y + 1)) {
                        return false;
                    }
                    for (int j = 0; j < count; ++j) {
                        const GridPos& q = walks[l - 1][j];
                        if (q.x != p.x || q.y != p.y + 1) continue;
                        return j != count - 1
                            && !IsChannelRoom(l, walks[l - 1], q);
                    }
                    return false;
                }
                return true;
            };
            // Most RESTRICTIVE first: the crunch needs a vertical-only room
            // (its band 1 is one solid feature prefix, so it cannot host a
            // side link), while hot/phase only need a vertical one. On a dense
            // level the stem room is usually the only vertical-only room, so
            // the crunch claims it and hot moves elsewhere.
            for (const Role want : {Role::Hcrunch, Role::Hot, Role::Phase}) {
                for (int i = 1; i < count - 1; ++i) {
                    if (rl[i] != want || canHost(i, want)) continue;
                    int host = -1;
                    for (int j = 1; j < count - 1 && host < 0; ++j) {
                        if (j != i && rl[j] == Role::Normal && canHost(j, want)) {
                            host = j;
                        }
                    }
                    if (host < 0) {
                        // No free host: STEAL one from a less restrictive role
                        // (hot/phase) that has somewhere else to go.
                        for (int j = 1; j < count - 1 && host < 0; ++j) {
                            if (j == i || !canHost(j, want)) continue;
                            if (rl[j] == Role::Normal) {
                                host = j;
                                break;
                            }
                            if (rl[j] != Role::Hot && rl[j] != Role::Phase) {
                                continue;
                            }
                            bool moved = false;
                            for (int k = 1; k < count - 1; ++k) {
                                if (k == i || k == j) continue;
                                if (rl[k] == Role::Normal && canHost(k, rl[j])) {
                                    rl[k] = rl[j];
                                    moved = true;
                                    break;
                                }
                            }
                            // The crunch is the rarest hazard (it needs a
                            // vertical-only room): if the victim cannot be
                            // rehoused, it is dropped and the crunch takes the
                            // host anyway.
                            rl[j] = Role::Normal;
                            host = j;
                            (void)moved;
                        }
                    }
                    if (host < 0) {
                        rl[i] = Role::Normal;   // nowhere to host it: drop it
                        continue;
                    }
                    rl[i] = Role::Normal;
                    rl[host] = want;
                }
            }
            for (const Role dr : displaced) {
                for (int j = 1; j < count - 1; ++j)
                    if (rl[j] == Role::Normal && canHost(j, dr)) { rl[j] = dr; break; }
            }
            // Pass 2: the shape mask (arch keyed by the room's role + the exit
            // combination; corridor rooms stay plain, see below).
            for (int i = 0; i < count; ++i) {
                const Role role = rl[i];
                roles[l - 1].push_back(role);
                const GridPos& here = walks[l - 1][i];
                const bool verticalRoom = vroom[i];
                int arch = 0;
                if (verticalRoom
                        && !IsChannelRoom(l, walks[l - 1], here)) {
                    if (role == Role::Hot) {
                        const int* pool;
                        int n;
                        if (l > 10) {
                            pool = withExtras ? kHotExtra : kHotLate;
                            n = withExtras ? 6 : 4;
                        } else {
                            pool = kHotBase;
                            n = 3;
                        }
                        if (n > variety) n = variety;
                        arch = pool[l % n];
                    } else if (i == 0 && l >= 8 && !hroom[0]) {
                        // The START room drops the player in at cell 4, so its
                        // band 1 MUST keep that column open: arch 14 is
                        // HotDrop, the only start archetype with the drop
                        // column carved. Only when the start room has NO side
                        // exit (a hot room has none, 2026-11-16); otherwise it
                        // stays plain (SHAPE_START opens the drop column).
                        arch = 14;
                    } else if (role == Role::Normal && i > 0
                               && i < count - 1) {
                        const int* pool = withExtras ? kNormalExtra
                                                     : kNormalBase;
                        int n = withExtras ? 7 : 5;
                        if (n > variety) n = variety;
                        arch = pool[(l + i) % n];
                    }
                }
                if (repair.flat.count({l, i})) arch = 0;   // reach repair
                const auto gp = gatePlan[l - 1].find(i);
                const int gateKind = gp == gatePlan[l - 1].end() ? 0 : ((gp->second & 1) ? 1 : 2);
                if (gateKind) arch = 0;                    // a gate room is a clean offset corridor
                const int mask = RoomShapeMask(l, walks[l - 1], walks[l - 1][i],
                                               i, role, plan.twogap,
                                               i == count - 1, gateKind, &linkPlan[l - 1])
                                 | (arch << kArchShift);
                masks[l - 1].push_back(mask);
            }
            // WIDE links (user rule 2026-11-10): both rooms of a vertical link
            // between two ordinary rooms take the wide cavern opening, on every
            // other link of a stack (rows alternate), so no through room has the
            // same width at the top and at the bottom.
            for (int i = 0; i < count; ++i) {
                const GridPos& pi = walks[l - 1][i];
                if ((pi.y + l) % 2 != 0) continue;
                if (i == 0) continue;     // the start room keeps a 1-cell exit: its band 3 stays walled for the start gate
                for (int j = 0; j < count; ++j) {
                    const GridPos& pj = walks[l - 1][j];
                    if (pj.x != pi.x || pj.y != pi.y + 1) continue;
                    auto plain = [&](int k) {
                        return (roles[l - 1][k] == Role::Normal
                                || roles[l - 1][k] == Role::Hot)
                            && !(masks[l - 1][k] & (SHAPE_CHANNEL | SHAPE_WATER | SHAPE_GATEWALL | SHAPE_GATEH));   // a planned gate room keeps its gate cell walled
                    };
                    if (!plain(i) || !plain(j)) continue;
                    if (!(masks[l - 1][i] & SHAPE_S)
                            || !(masks[l - 1][j] & SHAPE_N)) continue;
                    masks[l - 1][i] |= SHAPE_WIDE_S;
                    masks[l - 1][j] |= SHAPE_WIDE_N;
                }
            }
            for (const int m : masks[l - 1]) used.insert(m);
        }
    };
    // Widest archetype set that fits the budget, then the richer archetypes
    // if they also fit; otherwise keep the base library.
    for (int variety = 3; variety >= 1; --variety) {
        buildLibrary(false, variety);
        if ((int)used.size() <= kShapeBudget) break;
    }
    {
        const std::vector<std::vector<int>> baseMasks = masks;
        const std::vector<std::vector<Role>> baseRoles = roles;
        const std::set<int> baseUsed = used;
        buildLibrary(true, 3);
        if ((int)used.size() > kShapeBudget) {
            masks = baseMasks;
            roles = baseRoles;
            used = baseUsed;
        }
    }

    // --- VERTICAL APERTURE PAIRING (user report 2026-10-24, "stuck_002") ----
    // The player keeps his X through a vertical link (ExitEdgeTab drops him at
    // RoomY 0 with the same RoomX), so every column the room ABOVE can fall
    // through MUST be open in the room BELOW's ceiling. The library has two
    // vertical flavors — plain cells 8/9 (kVertExitA/B) and the 2-gap cells
    // 3/6 (kGapA/B) — and a mixed pair drops him through a hole that is a
    // solid cell below: StepDown then refuses for as long as he stands there,
    // so he hangs at the top of the new screen until he walks out of it.
    // Cure a broken pair by giving the room ABOVE the 2-gap flavor (its floor
    // becomes {3,6}, which both ceilings contain), else the room BELOW.
    // Water/channel floors are open 1..9 and are skipped: CheckBandTouch kills
    // him in the strip (RoomY >= 115) before a down exit can happen.
    {
        auto vertCells = [](int mask, bool ceiling) {
            // MakeShapeModel applies the 4-row expansion (the plan is 3 rows,
            // band 2 is derived), so the FLOOR is the model's LAST row, not
            // kGenRows-1 = the derived band 2 (which is open across the whole
            // route and made every pair look broken).
            const ModelData m = MakeShapeModel(0, mask);
            const int rows = (int)m.tiles.size() / kRoomWidth;
            const int base = ceiling ? 0 : (rows - 1) * kRoomWidth;
            std::set<int> air;
            for (int x = 0; x < kRoomWidth; ++x) {
                if (m.tiles[base + x] == (int)TileType::AIR) air.insert(x);
            }
            return air;
        };
        // Adding the 2-gap flavor to one room changes BOTH of its rows, so a
        // pair fixed here can break the pair below it: re-scan until stable.
        for (int pass = 0; pass < 8; ++pass) {
            bool changed = false;
            for (int l = 1; l <= kStageLevels; ++l) {
                const auto& wk = walks[l - 1];
                std::map<std::pair<int, int>, int> at;
                for (int i = 0; i < (int)wk.size(); ++i) {
                    at[{wk[i].x, wk[i].y}] = i;
                }
                for (int i = 0; i < (int)wk.size(); ++i) {
                    const auto it = at.find({wk[i].x, wk[i].y + 1});
                    if (it == at.end()) continue;
                    const int j = it->second;
                    int& above = masks[l - 1][i];
                    int& below = masks[l - 1][j];
                    if (above & (SHAPE_WATER | SHAPE_CHANNEL)) continue;
                    if (!(below & SHAPE_N)) continue;   // no ceiling opening
                    auto paired = [&]() {
                        const std::set<int> up = vertCells(above, false);
                        const std::set<int> dn = vertCells(below, true);
                        // EQUAL, not a subset (user report 2026-10-29, level 18
                        // room 5): an opening in the lower room's ceiling with no
                        // matching hole in the upper room's floor leads the player
                        // up into a wall - his head is stuck in it.
                        return up == dn;
                    };
                    if (paired()) continue;
                    // Search the flavour bits of the two rooms (2-gap on either,
                    // the narrow floor S1 above, the narrow ceiling N1 below) for
                    // the cheapest combination whose floor and ceiling are EQUAL
                    // and that is not a straight drop (ceiling == floor == one
                    // cell, which the plan forbids).
                    const int aBase = above, bBase = below;
                    int bestA = -1, bestB = -1, bestCost = 99;
                    auto straight = [&](int m) {
                        if (!(m & SHAPE_N) || !(m & SHAPE_S)) return false;
                        const std::set<int> top = vertCells(m, true);
                        if (top != vertCells(m, false)) return false;
                        // level 6+: a room with no side exit may not be a straight
                        // fall at all (test_generator); earlier: one cell only
                        return top.size() == 1 || (l >= 6 && !(m & SHAPE_H));
                    };
                    for (int a2 = 0; a2 < 2; ++a2)
                    for (int s1 = 0; s1 < 3; ++s1)
                    for (int b2 = 0; b2 < 2; ++b2)
                    for (int n1 = 0; n1 < 3; ++n1)
                    for (int fa = 0; fa < 2; ++fa)
                    for (int fb = 0; fb < 2; ++fb) {
                        int ma = aBase, mb = bBase;
                        if (fa) ma ^= SHAPE_FLIP;
                        if (fb) mb ^= SHAPE_FLIP;
                        const int noFlip = SHAPE_START | SHAPE_GATE | SHAPE_CHANNEL | SHAPE_WATER;
                        auto flippable = [&](int base) {
                            return !(base & noFlip)
                                && (base & (SHAPE_N | SHAPE_S)) == (SHAPE_N | SHAPE_S);
                        };
                        if ((fa && !flippable(aBase)) || (fb && !flippable(bBase))) continue;
                        // planned gate rooms keep their flavours (a pocket needs a plain top, a lobby plain exits)
                        const int frozen = SHAPE_GATEWALL | SHAPE_GATEH;
                        if (((aBase & frozen) && (a2 || fa || s1)) || ((bBase & frozen) && (b2 || fb || n1))) continue;
                        if (a2) ma |= SHAPE_2GAP;
                        if (s1 == 1) ma &= ~SHAPE_S1;
                        if (s1 == 2) ma |= SHAPE_S1;
                        if (b2) mb |= SHAPE_2GAP;
                        if (n1 == 1) mb &= ~SHAPE_N1;
                        if (n1 == 2) mb |= SHAPE_N1;
                        const int cost = (ma != aBase) + (mb != bBase)
                                       + __builtin_popcount(ma ^ aBase)
                                       + __builtin_popcount(mb ^ bBase);
                        if (cost >= bestCost) continue;
                        if (vertCells(ma, false) != vertCells(mb, true)) continue;
                        if (straight(ma) || straight(mb)) continue;
                        bestCost = cost;
                        bestA = ma;
                        bestB = mb;
                    }
                    if (bestA >= 0) {
                        above = bestA;
                        below = bestB;
                        changed = true;
                    } else {
                        const std::set<int> up = vertCells(above, false);
                        const std::set<int> dn = vertCells(below, true);
                        std::string u, d;
                        for (int c : up) u += std::to_string(c);
                        for (int c : dn) d += std::to_string(c);
                        throw std::runtime_error(
                                "level " + std::to_string(l) + ": rooms "
                                + std::to_string(i) + " and "
                                + std::to_string(j) + " are stacked but the "
                                "upper floor {" + u + "} does not match the "
                                "lower ceiling {" + d + "} (masks "
                                + std::to_string(above) + "/"
                                + std::to_string(below) + ") — the player "
                                "would land inside a wall or drop into one");
                    }
                }
            }
            if (!changed) break;
        }
        // USER RULE 2026-12-08: in a vertical stack only ONE room may have the same entry and exit points
        // (a straight fall); every other room of the stack must vary (count or position).
        for (int l = 6; l <= kStageLevels; ++l) {
            std::map<int, int> straightIn;      // column x -> straight rooms in that column's stacks
            const auto& wk = walks[l - 1];
            for (int i = 1; i + 1 < (int)wk.size(); ++i) {
                const int m = masks[l - 1][i];
                if (!(m & SHAPE_N) || !(m & SHAPE_S)) continue;
                if (vertCells(m, true) != vertCells(m, false)) continue;
                ++straightIn[wk[i].x * 64 + 0];
            }
            for (const auto& [k, cnt] : straightIn) {
                if (cnt > 1 && std::getenv("SAVIOR_GEN_DEBUG"))
                    std::fprintf(stderr, "stack: level %d column %d has %d straight rooms (rule: one per stack)\n", l, k / 64, cnt);
                if (cnt > 1) repair.problems.push_back("level " + std::to_string(l) + ": column " + std::to_string(k / 64)
                        + " has " + std::to_string(cnt) + " straight-fall rooms (only one per vertical stack)");
            }
        }
        // HCRUNCH GAPS (user rule 2026-10-25): the player survives a crunch
        // only by leaving band 1, so its ceiling AND floor need a contiguous
        // gap of >= 4 tiles (user rule 2026-10-26: `###....###`, a 1-2 cell
        // gap is a death trap). Every shape under 4 gets the widened cells 3..6,
        // and the room below a widened floor widens its ceiling to match.
        // Channel / water neighbours cannot take the widening: the crunch
        // is dropped there (the room stays an ordinary one).
        auto longestRun = [](const std::set<int>& air) {
            int best = 0, run = 0;
            for (int x = 0; x < kRoomWidth; ++x) {
                run = air.count(x) ? run + 1 : 0;
                best = std::max(best, run);
            }
            return best;
        };
        // SHAPE BUDGET: the library holds kCrunchShapeCap shapes and the crunch rooms need room to widen.
        // When the plain masks already come close, the rarest archetype of ORDINARY rooms is dropped (a plain
        // room is cleaner and shared) until the budget is met.
        {
            auto countShapes = [&]() {
                std::set<int> live;
                for (const auto& row : masks) for (int m : row) live.insert(m);
                return (int)live.size();
            };
            const int budget = kCrunchShapeCap - 20;
            while (countShapes() > budget) {
                std::map<int, int> uses;
                for (const auto& row : masks) for (int m : row) ++uses[m];
                int pick = -1, pickUses = 1 << 20;
                for (const auto& [m, u] : uses) {
                    if (!((m >> kArchShift) & kArchMask)) continue;
                    if (m & (SHAPE_START | SHAPE_GATE | SHAPE_GATEH | SHAPE_GATEWALL | SHAPE_CHANNEL | SHAPE_WATER | SHAPE_HOT | SHAPE_PROFILE)) continue;
                    bool allNormal = true;
                    for (int l = 1; l <= kStageLevels; ++l)
                        for (int i = 0; i < (int)masks[l - 1].size(); ++i)
                            if (masks[l - 1][i] == m && roles[l - 1][i] != Role::Normal) allNormal = false;
                    if (!allNormal) continue;
                    if (u < pickUses) { pickUses = u; pick = m; }
                }
                if (pick < 0) break;
                const int plain = pick & ~(kArchMask << kArchShift);
                for (auto& row : masks) for (int& m : row) if (m == pick) m = plain;
            }
            if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "shape budget: %d shapes\n", countShapes());
        }
        const std::vector<std::vector<int>> plainMasks = masks;
        std::vector<std::pair<int, int>> crunchRooms;   // (level, room)
        for (int l = 1; l <= kStageLevels; ++l) {
            for (int i = 1; i + 1 < (int)walks[l - 1].size(); ++i) {
                if (roles[l - 1][i] == Role::Hcrunch) {
                    crunchRooms.push_back({l, i});
                }
            }
        }
        auto widen = [&](int l, int i) {
            const auto& wk = walks[l - 1];
            int& m = masks[l - 1][i];
            int below = -1;
            for (int j = 0; j < (int)wk.size(); ++j) {
                if (wk[j].x == wk[i].x && wk[j].y == wk[i].y + 1) below = j;
            }
            // Band 3 crunch (entered from above): its ceiling is the middle
            // band (always open on a crunch room: no archetype) and its floor
            // is the cave floor, so only the floor gap can be short.
            const bool bandThree = FirstEntry(wk, i) == 1;
            if (!bandThree && longestRun(vertCells(m, true)) < 4) m |= SHAPE_WN;
            // The band-2 crunch's floor is band 3 (row index 2),
            // NOT the cave floor (band 4) that vertCells(.., false) reads —
            // that mix-up let a 2-cell gap through (levels 17/19, 2026-10-27).
            const ModelData built = MakeShapeModel(0, m);
            std::set<int> lowAir;
            for (int x = 0; x < kRoomWidth; ++x) {
                if (built.tiles[2 * kRoomWidth + x] == (int)TileType::AIR) {
                    lowAir.insert(x);
                }
            }
            const bool floorShort = longestRun(vertCells(m, false)) < 4;
            if (floorShort || (!bandThree && longestRun(lowAir) < 4)) {
                m |= SHAPE_WS;
                if (floorShort && below >= 0) {
                    // An ordinary room under the widened floor drops its
                    // archetype: a plain ceiling-widened shape is shared by
                    // every such neighbour instead of costing a shape each.
                    if (roles[l - 1][below] == Role::Normal
                            && !(masks[l - 1][below] & SHAPE_START)) {
                        masks[l - 1][below] &= ~(kArchMask << kArchShift);
                    }
                    masks[l - 1][below] |= SHAPE_WN;
                }
            }
        };
        // A thin wall beats a crunch (user 2026-12-08): a crunch room whose widened floor would
        // reshape a planned gate room below it (plain exits, clean lobby) becomes an ordinary room.
        {
            std::vector<std::pair<int, int>> keep;
            for (const auto& c : crunchRooms) {
                const auto& wk = walks[c.first - 1];
                int below = -1;
                for (int j = 0; j < (int)wk.size(); ++j)
                    if (wk[j].x == wk[c.second].x && wk[j].y == wk[c.second].y + 1) below = j;
                const bool clash = below >= 0 && (masks[c.first - 1][below] & (SHAPE_GATEH | SHAPE_GATEWALL))
                                   && longestRun(vertCells(masks[c.first - 1][c.second], false)) < 4;
                if (clash) roles[c.first - 1][c.second] = Role::Normal;
                else keep.push_back(c);
            }
            if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "crunch rooms %zu -> %zu after the gate clash filter\n", crunchRooms.size(), keep.size());
            crunchRooms = keep;
        }
        // Every widened room (and the one under it) is a NEW shape; the bank3
        // shape window holds only so many, so the LAST crunch rooms go back to
        // ordinary rooms until the library fits kCrunchShapeCap.
        auto liveShapes = [&]() {
            std::set<int> live;
            for (const auto& row : masks) for (int m : row) live.insert(m);
            return (int)live.size();
        };
        // Keep order: the FIRST crunch of each level, then the extra ones, so
        // the capacity trim never leaves a level without its crunch.
        {
            std::vector<std::pair<int, int>> first, extra;
            std::set<int> seen;
            for (const auto& c : crunchRooms) {
                (seen.insert(c.first).second ? first : extra).push_back(c);
            }
            crunchRooms = first;
            crunchRooms.insert(crunchRooms.end(), extra.begin(), extra.end());
        }
        size_t kept = crunchRooms.size();
        if (std::getenv("SAVIOR_GEN_DEBUG")) { masks = plainMasks; std::fprintf(stderr, "shapes without crunch %d\n", liveShapes()); for (const auto& c : crunchRooms) widen(c.first, c.second); std::fprintf(stderr, "shapes with all crunch %d (cap %d)\n", liveShapes(), kCrunchShapeCap); masks = plainMasks; }
        for (const auto& c : crunchRooms) widen(c.first, c.second);
        while (kept > 0 && liveShapes() > kCrunchShapeCap) {
            --kept;
            masks = plainMasks;
            for (size_t k = 0; k < kept; ++k) {
                widen(crunchRooms[k].first, crunchRooms[k].second);
            }
            const auto& c = crunchRooms[kept];
            roles[c.first - 1][c.second] = Role::Normal;
        }
        // The pass REWRITES masks, so a pre-pass value that no room uses any
        // more is an orphan MODEL (15 of them after the first run): drop it —
        // model ids must stay contiguous with LEVEL_SHAPE_COUNT.
        std::set<int> live;
        for (const auto& row : masks) {
            for (int m : row) live.insert(m);
        }
        for (auto it = used.begin(); it != used.end();) {
            it = live.count(*it) ? std::next(it) : used.erase(it);
        }
        for (int m : live) used.insert(m);   // the post-pass masks themselves
    }

    // --- VERTICAL PROFILES (user rules 2026-11-10) --------------------------
    // After the pairing and crunch passes fixed every room's ceiling and floor,
    // a plain through room (N and S, no side exit, not the start / a hazard
    // corridor) swaps its archetype for a PROFILE (see VerticalProfiles). A hot
    // room becomes a hot BARRIER: its band-1 walls stay hot but the gap differs
    // from the ones above and below. A room with no valid profile keeps its
    // archetype (a hot one is then demoted to a plain room: no tunnel in red).
    for (int l = 1; l <= kStageLevels; ++l) {
        for (int i = 0; i < (int)walks[l - 1].size(); ++i) {
            int& m = masks[l - 1][i];
            const Role role = roles[l - 1][i];
            if (role != Role::Normal && role != Role::Hot) continue;
            if (i == 0 || i + 1 == (int)walks[l - 1].size()) continue;
            if ((m & (SHAPE_N | SHAPE_S)) != (SHAPE_N | SHAPE_S)) continue;
            if (m & (SHAPE_H | SHAPE_START | SHAPE_GATE | SHAPE_WATER
                     | SHAPE_CHANNEL | SHAPE_GATEWALL | SHAPE_GATEH)) continue;
            if (repair.flat.count({l, i}) && role != Role::Hot) continue;
            const int base = m & ~(kArchMask << kArchShift);
            const ModelData plain = MakeShapeModel(0, base);
            std::set<int> top, bottom;
            for (int x = 0; x < kRoomWidth; ++x) {
                if (plain.tiles[x] == (int)TileType::AIR) top.insert(x);
                if (plain.tiles[3 * kRoomWidth + x] == (int)TileType::AIR)
                    bottom.insert(x);
            }
            const bool hot = role == Role::Hot;
            VProfile probe;
            const int v = (l + i) % kProfVariants;
            if (PickVerticalProfile(top, bottom, hot, v, probe)) {
                m = base | SHAPE_PROFILE | (hot ? SHAPE_VHOT : 0)
                    | (v << kProfShift);
            } else if (hot) {
                m = base;                       // no tunnel painted red
                roles[l - 1][i] = Role::Normal;
            }
        }
    }
    {
        std::set<int> live;
        for (const auto& row : masks) for (int m : row) live.insert(m);
        used = live;
    }

    // 2. The shape library: model ids ARE the ascending masks (deterministic).
    models.clear();
    std::map<int, int> shapeId;
    for (int mask : used) {
        shapeId[mask] = (int)models.size();
        models.push_back(MakeShapeModel(shapeId[mask], mask));
    }

    // 3. The levels, in play order.
    levels.clear();
    levels.reserve(kStageLevels);
    // COMPLETABILITY GUARD: refuse to emit a stage whose rooms cannot be
    // crossed (construction opens the corridor, but a future edit could break
    // it; the editor and the CLI both surface this as a hard error).
    for (const ModelData& m : models) {
        const std::string problem = RoomConnectivityProblem(m);
        if (!problem.empty()) {
            throw std::runtime_error("generated room '" + m.name + "' is "
                                     "impassable: " + problem);
        }
    }

    for (int l = 1; l <= kStageLevels; ++l) {
        if (progress) progress(g_pass, l);
        LevelData level;
        level.level_id = l;
        level.name = "Level " + std::to_string(l);
        level.wall_r = kLevelPalettes[l - 1][0];
        level.wall_g = kLevelPalettes[l - 1][1];
        level.wall_b = kLevelPalettes[l - 1][2];
        level.wall2_r = kLevelPalettes2[l - 1][0];
        level.wall2_g = kLevelPalettes2[l - 1][1];
        level.wall2_b = kLevelPalettes2[l - 1][2];
        level.start_room = 0;                 // convert: 0 is the kernel constant
        const int roomCount = (int)walks[l - 1].size();
        level.miner_room = roomCount - 1;     // the goal is the last room
        level.miner_x = kMinerX;              // on the water-goal rock
        // User rule 2026-10-21: if the walk enters the goal room from a SIDE,
        // the miner waits on the OPPOSITE side (on the entry side the room is
        // trivial). Vertical entry keeps the left-positioned miner.
        // The side comes from the goal room's REAL neighbours on the grid (the
        // walk order is not adjacency: level 7's goal is entered from its left
        // neighbour, not from the room listed before it). The miner faces the
        // entrance (miner_dir 1 = right, -1 = left).
        level.miner_dir = 1;
        if (roomCount >= 2) {
            const GridPos& goalPos = walks[l - 1][roomCount - 1];
            const bool nl = HasRoomAt(walks[l - 1], goalPos.x - 1, goalPos.y);
            const bool nr = HasRoomAt(walks[l - 1], goalPos.x + 1, goalPos.y);
            if (nl != nr) {
                level.miner_x = nl ? kMinerFarX : kMinerX;   // far from the entry
                level.miner_dir = nl ? -1 : 1;               // facing the entry
            } else if (nl && nr) {
                const GridPos& prevPos = walks[l - 1][roomCount - 2];
                if (prevPos.x != goalPos.x) {
                    level.miner_x = (prevPos.x < goalPos.x) ? kMinerFarX
                                                            : kMinerX;
                    level.miner_dir = (prevPos.x < goalPos.x) ? -1 : 1;
                }
            }
        }
        if (level.miner_x > 8.0f && level.miner_dir > 0) level.miner_dir = -1;
        // Miner Y = the goal rock top - 12 px: 84 px (7 rows) on a 3-band room,
        // 96 px (8 rows) on a 4-band one (the floor band sits 36 px lower).
        // Every water-goal shape is a non-gate shape, so it is 4-row.
        level.miner_y = 8.0f;
        const LevelPlan plan = PlanFor(l);
        for (int i = 0; i < roomCount; ++i) {
            RoomData room;
            room.room_id = i;
            room.model_id = shapeId[masks[l - 1][i]];
            room.room_x = walks[l - 1][i].x;
            room.room_y = walks[l - 1][i].y;
            if (roles[l - 1][i] == Role::Gate) {
                // LOCKED_DOOR cells ON THE CORRIDOR (left/M1 side), one per
                // corridor cell (2 max = the patch cap). Solid until the
                // level's key is held, then touch opens the room's door.
                const int doorCol = (masks[l - 1][i] & SHAPE_2GAP)
                                        ? kGapA : kVertExitA;
                room.asym_patches.push_back(
                    {1, doorCol, (int)TileType::LOCKED_DOOR, 1});
            }
            if (roles[l - 1][i] == Role::Phase) {
                // The corridor blinks: 45 frames solid, 45 open. The cell sits
                // on band 2 of a straight corridor room with WALL above and
                // below it (cell 2: the floor holes are cells 4/5/8/9), so it
                // is only ever crossed sideways (user rule 2026-10-27).
                // User 2026-12-08: the wall sat too near the room edge to stop once you notice
                // it: it takes the first cell of 4, 3, 2 (towards the centre) with wall above/below.
                const ModelData& pm = models[shapeId[masks[l - 1][i]]];
                int pc = -1;
                for (int c : {4, 3, 2})
                    if (pm.tiles[0 * kRoomWidth + c] != 0 && pm.tiles[2 * kRoomWidth + c] != 0) { pc = c; break; }
                // no cell with wall above AND below: the wall moves to another corridor room after the build
                if (pc < 0) lostPhase.push_back(l);
                else room.feature_cells.push_back(
                    {1, pc, (int)TileType::PHASE});
            }
            if (roles[l - 1][i] == Role::Hcrunch) {
                // Fixed 10-cell prefix on the middle band (live stage form).
                // Band 3 (row 2) when he arrives falling from above, band 2
                // (row 1) when he arrives climbing from below.
                const int crow = FirstEntry(walks[l - 1], i) == 1 ? 2 : 1;
                for (int c = 0; c < kRoomWidth; ++c) {
                    room.feature_cells.push_back(
                        {crow, c, (int)TileType::HCRUNCH});
                }
            }
            // Advanced hot rooms (> level 10): a solid async block sits in
            // the gap the player must use — bomb it (thin cell) or take the
            // longer gap (usefull_hot_walls_004). The M1 column needs walls
            // in bands 0/2, so scan for a legal cell near the gap.
            // Start rooms never take a hot gap block: their drop column must
            // stay open (HotDrop), and they carry their own async rule below.
            if (roles[l - 1][i] == Role::Hot && l > 10 && i != 0
                    && !repair.noPatch.count({l, i})) {
                const ModelData& sm = models[shapeId[masks[l - 1][i]]];
                const int gapCell = HotGapCell(
                    sm, (masks[l - 1][i] >> kArchShift) & kArchMask);
                for (int c = gapCell; c <= gapCell + 1; ++c) {
                    if (c < 1 || c > 7) continue;
                    if (sm.tiles[1 * kRoomWidth + c] == 0
                            && sm.tiles[0 * kRoomWidth + c] != 0
                            && sm.tiles[2 * kRoomWidth + c] != 0
                            && (sm.height <= 3
                                || sm.tiles[3 * kRoomWidth + c] != 0)
                            && ThinWallOk(sm, 1, c)) {
                        room.asym_patches.push_back(
                            {1, c, (int)TileType::SOLID_WALL, 1});
                        break;
                    }
                }
            }
            // Start room: an async block beside the exit gap from level 7
            // (user rule 2026-10-21: first room has no enemies, but async in
            // the path is welcome). Cell 7 + its mirror cell 2 are open in
            // every start shape (row 1 is '#.........').
            if (i == 0 && plan.patch && l >= 7 && !repair.noPatch.count({l, 0})) {
                // M1 guard: the patch cell must be OPEN in band 1 and WALLED in
                // bands 0/2 (the whole-cave strip paints/hides the column).
                // Prefer col 7 (next to the exit gap); hot archetypes may fill
                // it, so fall back to 1.
                const ModelData& sm0 = models[shapeId[masks[l - 1][i]]];
                for (int c : {7, 6, 5, 4, 3, 2, 1}) {
                    if (sm0.tiles[1 * kRoomWidth + c] == 0
                            && sm0.tiles[0 * kRoomWidth + c] != 0
                            && sm0.tiles[2 * kRoomWidth + c] != 0
                            && (sm0.height <= 3
                                || sm0.tiles[3 * kRoomWidth + c] != 0)
                            && ThinWallOk(sm0, 1, c)) {
                        room.asym_patches.push_back(
                            {1, c, (int)TileType::SOLID_WALL, 1});
                        break;
                    }
                }
            }
            // Async BLOCKS: a plain solid patch (not a special) sprinkled
            // through ordinary rooms so async rides WITH enemies. The gate/
            // phase/hcrunch rooms keep their own special alone; the start and
            // goal rooms stay clean (spawn/pickup).
            //
            // M1 (side 1) is the primary: the whole-cave latch needs the
            // patched band OPEN and the other two bands WALLED at that column.
            // The optional second block is the BALL (side 0, additive) on the
            // mirrored cell — it only needs band 1 open there.
            // Stage A: a PLANNED gate room. V (pocket): both strips, M1 at col 7 and ball at col 12 (model
            // cell 7 mirrored). H (lobby): M1 at cell 4 for a west link, ball at col 15 (cell 5) for an east one.
            {
                const auto gp = gatePlan[l - 1].find(i);
                if (gp != gatePlan[l - 1].end()) {
                    const int f = gp->second;
                    if ((f & 1) && (masks[l - 1][i] & SHAPE_GATEWALL)) {
                        room.asym_patches.push_back({1, 7, (int)TileType::SOLID_WALL, 1});
                        room.asym_patches.push_back({1, 2, (int)TileType::SOLID_WALL, 0});
                    }
                    if ((f & 6) && (masks[l - 1][i] & SHAPE_GATEH)) {
                        if (f & 2) room.asym_patches.push_back({1, 4, (int)TileType::SOLID_WALL, 1});
                        if (f & 4) room.asym_patches.push_back({1, 5, (int)TileType::SOLID_WALL, 0});
                    }
                }
            }
            if (roles[l - 1][i] == Role::Normal && i > 0
                    && i < roomCount - 1 && plan.patch && i % 3 == 2
                    && !gatePlan[l - 1].count(i)
                    && !repair.noPatch.count({l, i})) {
                const ModelData& sm = models[shapeId[masks[l - 1][i]]];
                int col = -1;
                // cells 3..7 first: a left strip at cell c has c free columns on its
                // outer side (3 are needed for the return-trip bomb), 1 and 2 last
                for (int c : {3, 4, 5, 6, 7, 1, 2}) {
                    // The M1 strip paints ONE column across the WHOLE cave, so
                    // every band the patch does not paint must be walled there
                    // — band 3 included now that the floor is its own band
                    // (2026-10-24; the converter hard-fails otherwise).
                    if (sm.tiles[1 * kRoomWidth + c] == 0
                            && sm.tiles[0 * kRoomWidth + c] != 0
                            && sm.tiles[2 * kRoomWidth + c] != 0
                            && (sm.height <= 3
                                || sm.tiles[3 * kRoomWidth + c] != 0)
                            && ThinWallOk(sm, 1, c)) {
                        col = c;
                        break;
                    }
                }
                if (col >= 0) {
                    room.asym_patches.push_back(
                        {1, col, (int)TileType::SOLID_WALL, 1});
                    if (plan.patch2) {
                        const int other = BallStripCell(sm, kRoomWidth - 1 - col);
                        if (other >= 0) {
                            room.asym_patches.push_back(
                                {1, other, (int)TileType::SOLID_WALL, 0});
                        }
                    }
                }
            }
            // PLUG the dead side (user rule 2026-10-24, screenshot
            // layout_invalid_exists.png): the playfield is REFLECTED, so a side
            // link opens BOTH edges — a room with a single horizontal neighbour
            // shows a hole on its far side. M1 (left) / ball (right) paint an
            // 8-px cell there; both are OBJECTS, not PF, so no bomb can remove
            // them (indestructible by construction — no new kernel code).
            //
            // The plug owns only the DEAD side's object: an async block on the
            // other side survives, and a block that sat on the plugged side is
            // re-homed to the opposite object (the same mirrored pair the block
            // emitter above uses). Without this every edge room — half the
            // stage — would silently lose its async content.
            {
                const GridPos& p = walks[l - 1][i];
                const bool west = HasRoomAt(walks[l - 1], p.x - 1, p.y);
                const bool east = HasRoomAt(walks[l - 1], p.x + 1, p.y);
                if (west != east) {
                    const ModelData& sm = models[shapeId[masks[l - 1][i]]];
                    const int dead_side = west ? 0 : 1;   // 0 = right/ball
                    const int dead_col = west ? 9 : 0;
                    auto side_of = [](const std::vector<int>& pt) {
                        return (int)pt.size() > 3 ? pt[3] : 0;
                    };
                    // Keep the other side's patches, remember what the plug
                    // displaced so it can be re-homed.
                    std::vector<std::vector<int>> kept;
                    std::vector<int> displaced;   // column of a dropped block
                    for (const auto& pt : room.asym_patches) {
                        if (side_of(pt) == dead_side) {
                            if ((int)pt.size() >= 3 && pt[0] == 1)
                                displaced.push_back(pt[1]);
                            continue;
                        }
                        kept.push_back(pt);
                    }
                    room.asym_patches = kept;
                    // Only the bands where the shape really carries the
                    // aperture get a plug: the wall-hide guard requires the
                    // patched cell to be OPEN (a wall would hide the patch).
                    for (int band = kHorizExitA;
                         band <= std::min(kHorizExitB, sm.height - 2); ++band) {
                        if (sm.tiles[band * sm.width] != (int)TileType::AIR)
                            continue;
                        room.asym_patches.push_back(
                            {band, dead_col, (int)TileType::SOLID_WALL,
                             dead_side});
                    }
                    // Re-home the displaced async block on the free object.
                    if (!displaced.empty()
                            && (int)room.asym_patches.size() < 2) {
                        const int other = kRoomWidth - 1 - displaced.front();
                        if (dead_side == 1) {
                            // M1 was plugged → the BALL takes the block; it
                            // only needs its own band-1 cell open.
                            const int bc = BallStripCell(sm, other);
                            if (bc >= 0)
                                room.asym_patches.push_back(
                                    {1, bc, (int)TileType::SOLID_WALL, 0});
                        } else {
                            // BALL was plugged → the M1 takes the block; the
                            // whole-cave latch needs the other bands walled.
                            if (sm.tiles[1 * kRoomWidth + other] == 0
                                    && sm.tiles[0 * kRoomWidth + other] != 0
                                    && sm.tiles[2 * kRoomWidth + other] != 0
                                    && (sm.height <= 3
                                        || sm.tiles[3 * kRoomWidth + other] != 0)
                                    && ThinWallOk(sm, 1, other))
                                room.asym_patches.push_back(
                                    {1, other, (int)TileType::SOLID_WALL, 1});
                        }
                    }
                }
            }
            if (masks[l - 1][i] & SHAPE_CHANNEL) {
                // Water crossing: raft on the open water + one bat in the
                // centre shaft (cell 8). No role objects (the hot ceiling is
                // the challenge).
                room.bottom_band = true;
                room.bottom_r = 24;
                room.bottom_g = 88;
                room.bottom_b = 208;
                {
                    const int rc = RaftCell(models[shapeId[masks[l - 1][i]]]);
                    if (rc >= 0)
                        AddEnemy(room, EnemyType::RAFT, (float)(rc * 2), kRaftY,
                                 1.0f, 0.0f);
                }
                const int chBat = NearestAir(models[shapeId[masks[l - 1][i]]],
                                             0, 8);
                if (chBat >= 0) {
                    AddEnemy(room, EnemyType::BAT, (float)(chBat * 2),
                         BandY(models[shapeId[masks[l - 1][i]]], 0),
                             1.25f + 0.25f * (l % 4), 13.0f);
                }
            } else {
                const bool keyHost = (i + 1 < roomCount
                                      && roles[l - 1][i + 1] == Role::Gate);
                const int roomArch = (masks[l - 1][i] >> kArchShift) & kArchMask;
                const ModelData& roomShape = models[shapeId[masks[l - 1][i]]];
                FillRoomObjects(l, i, roomCount, roles[l - 1][i], plan, room,
                                roomShape, keyHost, roomArch);
            }
            // Two objects on the SAME display column blink vertically between
            // their bands (ONE GRP1, 30 Hz rotation) and read as "I can barely
            // see anything" until one dies (user report 2026-10-24: level 5
            // room 2, two enemies at column 16 in bands 0 and 3). Nudge the
            // later object at least 3 display columns away, onto an air cell of
            // its own band; if no such cell exists, leave the pair alone.
            {
                const ModelData& sm = models[shapeId[masks[l - 1][i]]];
                const int rowsPerBand = std::max(1, 12 / std::max(1, sm.height));
                // Stay on the LEFT half: display col 0..19 (the playfield is
                // mirrored, and convert/tests map a column with col/2).
                auto airAt = [&](int band, int dcol) {
                    if (dcol < 0 || dcol > 19) return false;
                    const int cell = dcol / 2;
                    return band >= 0 && band < sm.height
                        && sm.tiles[band * sm.width + cell]
                               == (int)TileType::AIR;
                };
                for (size_t b = 1; b < room.enemies.size(); ++b) {
                    const int cb = (int)std::lround(room.enemies[b].x);
                    const int bandB = (int)room.enemies[b].y / rowsPerBand;
                    bool clash = false;
                    for (size_t a = 0; a < b; ++a) {
                        if (std::abs((int)std::lround(room.enemies[a].x) - cb) < 3)
                            clash = true;
                    }
                    if (!clash) continue;
                    // A spider keeps to whole cells (even column): start at 4.
                    const bool spiderB = room.enemies[b].type == (int)EnemyType::SPIDER;
                    for (int d = spiderB ? 4 : 3; d <= 9 && clash; d += 2) {
                        for (int sign : {1, -1}) {
                            const int cand = cb + sign * d;
                            if (airAt(bandB, cand)) {
                                room.enemies[b].x = (float)cand;
                                clash = false;
                                break;
                            }
                        }
                    }
                }
            }
            level.rooms.push_back(room);
        }
        // Keys: one per gate, placed in the nearest earlier room that is not
        // another gate and has a free row (row 2 first). Row = y/4.
        for (int i = 1; i < roomCount; ++i) {
            if (roles[l - 1][i] != Role::Gate) continue;
            // Host search: PREFER middle rooms (the start room is the clean
            // spawn — no enemies/items unless there is no other host).
            bool keyPlaced = false;
            for (int j = i - 1; j >= 1 && !keyPlaced; --j) {
                if (roles[l - 1][j] == Role::Gate) continue;
                if (roles[l - 1][j] == Role::Hcrunch) continue;  // no objects
                if (ObjectCount(level.rooms[j]) >= 2) continue;
                // Free cells the shape actually has open: row 1 cell 5 (x 10)
                // on normal/hot shapes, else the exit corridor (cell 8, x 16).
                const ModelData& kShape = models[shapeId[masks[l - 1][j]]];
                int kband = 1, kprefer = 5;
                float ky = 5.0f;
                if (RowOccupied(level.rooms[j], 1)) {
                    if (!RowOccupied(level.rooms[j], 0)) {
                        kband = 0; kprefer = 8; ky = BandY(kShape, 0);
                    } else if (!RowOccupied(level.rooms[j],
                                            FloorBand(kShape))) {
                        kband = FloorBand(kShape); kprefer = 8;
                        ky = BandY(kShape, kband);
                    } else {
                        continue;
                    }
                }
                const int kcell = NearestAir(kShape, kband, kprefer);
                if (kcell < 0) continue;
                AddEnemy(level.rooms[j], EnemyType::KEY, (float)(kcell * 2),
                         ky, 1.0f, 0.0f);
                keyPlaced = true;
            }
            if (!keyPlaced && ObjectCount(level.rooms[0]) < 2
                    && !RowOccupied(level.rooms[0], 1)) {
                const int kcell = NearestAir(
                    models[shapeId[masks[l - 1][0]]], 1, 5);
                if (kcell >= 0) {
                    AddEnemy(level.rooms[0], EnemyType::KEY,
                             (float)(kcell * 2), 5.0f, 1.0f, 0.0f);
                }
            }
        }
        // Two-gap route choice (user rule 2026-10-20): one of the two
        // ceiling gaps carries a lamp (even rooms) or a spider (odd rooms),
        // the other stays empty — dropping blind is the risk. Runs AFTER the
        // keys so a gate's host room keeps its free slot; gate/hcrunch rooms
        // are skipped (door rule / no objects).
        if (plan.twogap) {
            for (int i = 1; i < roomCount - 1; ++i) {
                if (roles[l - 1][i] == Role::Hcrunch
                        || roles[l - 1][i] == Role::Gate
                        || roles[l - 1][i] == Role::Phase) continue;
                RoomData& room = level.rooms[i];
                if (ObjectCount(room) >= 2 || RowOccupied(room, 0)) continue;
                const int gap = (i % 2) ? kGapB : kGapA;
                const ModelData& gShape = models[shapeId[masks[l - 1][i]]];
                if (i % 2 || i >= 8) {   // lamps only where the dark mask works
                    const int gcell = NearestAir(gShape, 0, gap);
                    if (gcell < 0) continue;
                    AddEnemy(room, EnemyType::SPIDER, (float)(gcell * 2),
                             BandY(gShape, 0), 1.0f + 0.25f * (l % 4),
                             8.0f);
                } else {
                    const int gcell = LampCell(gShape, 0, gap);
                    if (gcell < 0) continue;
                    LampData lamp;
                    lamp.x = (float)(gcell * 2);
                    lamp.y = BandY(gShape, 0);
                    lamp.lit = true;
                    room.lamps.push_back(lamp);
                }
            }
        }
        // NO INSTANT DEATH ON ARRIVAL (user report 2026-10-24, level 6 room 2:
        // "on the next screen he stops falling"). A vertical link drops the
        // player at the band-0 aperture columns with NO input yet, so an enemy
        // sitting there overlaps his box the frame the room loads and
        // CheckEnemyHit takes a life before he can move; the respawn hover then
        // holds him at the top. Runs AFTER the keys and the two-gap hazard so it
        // sees every object. Only BAND 0 is instant: from band 1 on he has
        // landed and can react — the two-gap "drop blind is the risk" hazard
        // survives, one band lower. Lamps are collectibles, harmless to touch.
        // SIDE links are the same class (guard only, the live stage has none
        // today): entering from a neighbour keeps the player's Y, so an enemy
        // standing in a side-aperture band on the entry edge column kills him
        // the frame the room loads.
        std::set<std::pair<int, int>> occupied;
        for (const RoomData& q : level.rooms) {
            occupied.insert({q.room_x, q.room_y});
        }
        for (int j = 0; j < (int)level.rooms.size(); ++j) {
            RoomData& room = level.rooms[j];
            const ModelData& sm = models[shapeId[masks[l - 1][j]]];
            const int rowsPerBand = std::max(1, 12 / std::max(1, sm.height));
            auto airAt = [&](int band, int dcol) {
                if (dcol < 0 || dcol > 19) return false;
                const int cell = dcol / 2;
                return band >= 0 && band < sm.height
                    && sm.tiles[band * sm.width + cell]
                           == (int)TileType::AIR;
            };
            std::vector<int> aper;
            for (int x = 0; x < sm.width; ++x) {
                if (sm.tiles[x] == (int)TileType::AIR) {   // band 0 = entry
                    aper.push_back(2 * x);
                    aper.push_back(2 * x + 1);
                }
            }
            const bool westNbr = occupied.count({room.room_x - 1, room.room_y});
            const bool eastNbr = occupied.count({room.room_x + 1, room.room_y});
            std::set<int> sideBands;      // walkable bands open on col 0
            for (int b = 1; b + 1 < sm.height; ++b) {
                if (sm.tiles[b * sm.width] == (int)TileType::AIR) {
                    sideBands.insert(b);
                }
            }
            auto dangerous = [&](int band, int col) -> bool {
                if (band == 0) {                  // vertical arrival
                    for (int c : aper) {
                        if (std::abs(col - c) <= 1) return true;
                    }
                    return false;
                }
                if (!sideBands.count(band)) return false;
                return (westNbr && col <= 1) || (eastNbr && col >= 18);
            };
            std::set<int> taken;   // the editor's 1-object-per-row cap
            for (const EnemyData& q : room.enemies) taken.insert((int)q.y / 4);
            for (const LampData& q : room.lamps) taken.insert((int)q.y / 4);
            for (size_t k = 0; k < room.enemies.size();) {
                EnemyData& e = room.enemies[k];
                const int eband = (int)e.y / rowsPerBand;
                if (e.type == (int)EnemyType::RAFT
                        || !dangerous(eband, (int)std::lround(e.x))) {
                    ++k;
                    continue;
                }
                const int col = (int)std::lround(e.x);
                bool placed = false;
                const bool gated = roles[l - 1][j] == Role::Gate
                                   || roles[l - 1][j] == Role::Phase;
                for (int nb : {1, 2, 3}) {
                    if (nb >= sm.height) continue;
                    // Gate/phase rooms: band 1 holds the gate and band 2 stays
                    // empty (user ruling 2026-10-26) - floor band or nothing.
                    if (gated && nb != FloorBand(sm)) continue;
                    // A hot middle band is a hazard wall: an object parked in
                    // it is invisible and unkillable (the generator's own rule).
                    if (nb == 1 && sm.mid_band_type == 1) continue;
                    if (taken.count((int)BandY(sm, nb) / 4)) continue;
                    // A spider keeps to whole cells (even column): start at 4.
                    for (int d = e.type == (int)EnemyType::SPIDER ? 4 : 3;
                         d <= 15 && !placed; d += 2) {
                        for (int sign : {1, -1}) {
                            const int cand = col + sign * d;
                            if (!airAt(nb, cand) || dangerous(nb, cand)
                                    || (e.type == (int)EnemyType::BAT
                                        && AirRun(sm, nb, cand / 2) < kMinEnemyRun)
                                    || NearExitGap(sm, cand / 2)) {   // never on a vertical opening
                                continue;
                            }
                            e.x = (float)cand;
                            e.y = BandY(sm, nb);
                            taken.insert((int)e.y / 4);
                            placed = true;
                            break;
                        }
                    }
                    if (placed) break;
                }
                if (placed) {
                    ++k;
                    continue;
                }
                room.enemies.erase(room.enemies.begin() + (long)k);
            }
        }
        // ---- FINAL OBJECT SEPARATION (user rule 2026-10-25) ----------------
        // ONE GRP1 cannot draw two objects on the same scanlines: StageSlot1
        // (bank2) pairs slot 1 only when the two objects sit in DIFFERENT
        // bands, so a same-band pair falls back to the 30 Hz rotation and both
        // blink. Two objects in different bands can still end up in one band
        // as soon as either moves (moth/bat/snake patrol rows within a band),
        // and a shared display column looks like one flickering sprite.
        // User report: level 5 room 2, both enemies at column 19 -> "lots of
        // flicker". The nudge in the room loop runs BEFORE the keys, the lamps
        // and the arrival fix-ups, so it cannot see the final content: this
        // pass runs last, and convert_level.check_object_bands mirrors it.
        for (int j = 0; j < (int)level.rooms.size(); ++j) {
            RoomData& room = level.rooms[j];
            const ModelData& sm = models[shapeId[masks[l - 1][j]]];
            const int rowsPerBand = std::max(1, 12 / std::max(1, sm.height));
            auto bandOf = [&](float y) {
                return std::min(sm.height - 1,
                                std::max(0, (int)y / rowsPerBand));
            };
            auto bandRow = [&](int band) {
                return (float)(band * rowsPerBand + rowsPerBand / 2);
            };
            auto airAt = [&](int band, int dcol) {   // left half: 0..19
                if (dcol < 0 || dcol > 19) return false;
                const int cell = dcol / 2;
                return band >= 0 && band < sm.height
                    && sm.tiles[band * sm.width + cell]
                           == (int)TileType::AIR;
            };
            auto colOf = [&](float x) { return (int)std::lround(x); };
            auto clashes = [&](int band, int col, int skipEnemy,
                               int skipLamp) {
                for (int a = 0; a < (int)room.enemies.size(); ++a) {
                    if (a == skipEnemy) continue;
                    if (bandOf(room.enemies[a].y) == band
                        || std::abs(colOf(room.enemies[a].x) - col) < 3)
                        return true;
                }
                for (int a = 0; a < (int)room.lamps.size(); ++a) {
                    if (a == skipLamp) continue;
                    if (bandOf(room.lamps[a].y) == band
                        || std::abs(colOf(room.lamps[a].x) - col) < 3)
                        return true;
                }
                return false;
            };
            // BAND 0 IS THE ARRIVAL BAND: the vertical/side arrival pass
            // above owns it, and an object there kills the player on contact
            // the frame the room loads. Never move anything INTO it, and keep
            // clear of the side-entry edge columns when a neighbour exists.
            const bool westN = occupied.count({room.room_x - 1,
                                               room.room_y}) > 0;
            const bool eastN = occupied.count({room.room_x + 1,
                                               room.room_y}) > 0;
            const int colLo = westN ? 2 : 0;
            const int colHi = eastN ? 17 : 19;
            for (int b = 0; b < (int)room.enemies.size(); ++b) {
                // The raft is placed on purpose (under the drop shaft, on the
                // water surface): it never moves - its partner does. This pass
                // used to drag it to the first air column (user 2026-10-28:
                // level 11 room 8 / level 14 room 9, raft beside the shaft).
                if (room.enemies[b].type == (int)EnemyType::RAFT) continue;
                const int bandB = bandOf(room.enemies[b].y);
                if (!clashes(bandB, colOf(room.enemies[b].x), b, -1)) continue;
                bool fixed = false;
                for (int band = 1; band < sm.height && !fixed; ++band) {
                    if (band == 1 && sm.mid_band_type == 1) continue;
                    for (int dcol = colLo; dcol <= colHi && !fixed; ++dcol) {
                        if (!airAt(band, dcol)) continue;
                        if (room.enemies[b].type == (int)EnemyType::BAT
                                && AirRun(sm, band, dcol / 2) < kMinEnemyRun) continue;
                        if ((dcol & 1) && room.enemies[b].type == (int)EnemyType::SPIDER)
                            continue;   // whole cells only
                        if (clashes(band, dcol, b, -1)) continue;
                        room.enemies[b].x = (float)dcol;
                        room.enemies[b].y = bandRow(band);
                        fixed = true;
                    }
                }
                // Nothing legal left: one object beats a blinking pair (the
                // build gate rejects a same-band room).
                if (!fixed) room.enemies.erase(room.enemies.begin() + b--);
            }
            for (int b = 0; b < (int)room.lamps.size(); ++b) {
                const int bandB = bandOf(room.lamps[b].y);
                if (!clashes(bandB, colOf(room.lamps[b].x), -1, b)) continue;
                for (int band = 1; band < sm.height; ++band) {
                    if (band == 1 && sm.mid_band_type == 1) continue;
                    bool done = false;
                    for (int dcol = colLo; dcol <= colHi && !done; ++dcol) {
                        if (!airAt(band, dcol)) continue;
                        if (clashes(band, dcol, -1, b)) continue;
                        room.lamps[b].y = bandRow(band);
                        done = true;
                    }
                    if (done) break;
                }
            }
        }
        // WHOLE CELLS (user report 2026-10-28, enemy_inside_wall.png, level 14
        // room 8: a bat on column 13 straddled cells 6 and 7 and was drawn half
        // inside the wall): an enemy sprite is 8 px = one cell, and a column is
        // 4 px, so an ODD column straddles two cells while only cell x/2 was
        // ever checked for air. Every enemy except the snake (it lives in its
        // wall by design), the raft and the extra miner sits on an EVEN column.
        // Flooring keeps the validated cell; when that lands within 3 columns of
        // another object, the next even column is used if it is air too.
        for (int j = 0; j < (int)level.rooms.size(); ++j) {
            RoomData& room = level.rooms[j];
            const ModelData& sm = models[shapeId[masks[l - 1][j]]];
            const int rowsPerBand = std::max(1, 12 / std::max(1, sm.height));
            for (size_t k = 0; k < room.enemies.size(); ++k) {
                EnemyData& e = room.enemies[k];
                if (e.type == (int)EnemyType::SNAKE
                        || e.type == (int)EnemyType::RAFT
                        || e.type == (int)EnemyType::KEY) continue;
                const int col = (int)std::lround(e.x);
                if (!(col & 1)) continue;
                auto near = [&](int c) {
                    for (size_t o = 0; o < room.enemies.size(); ++o) {
                        if (o != k && std::abs((int)std::lround(
                                room.enemies[o].x) - c) < 3) return true;
                    }
                    for (const LampData& m : room.lamps) {
                        if (std::abs((int)std::lround(m.x) - c) < 3) return true;
                    }
                    return false;
                };
                const int band = std::min(sm.height - 1,
                                          std::max(0, (int)e.y / rowsPerBand));
                auto airEven = [&](int c) {
                    return c >= 0 && c <= 18 && !(c & 1)
                        && sm.tiles[band * sm.width + c / 2]
                               == (int)TileType::AIR;
                };
                int pick = col - 1;          // same cell as before: always air
                for (int d = 1; d <= 15 && near(pick); d += 2) {
                    for (int sign : {-1, 1}) {
                        const int cand = col + sign * d;
                        if (airEven(cand) && !near(cand)) { pick = cand; break; }
                    }
                }
                e.x = (float)pick;
            }
        }
        // SPIDER direction (user 2026-10-28): dir right = sweeps DOWN first,
        // left = UP first. Near the cave bottom/top the direction is forced so
        // the 24 px sweep never leaves the screen; elsewhere the generator's
        // pick stays. (AddEnemy sets it too; y may have moved since.)
        for (int j = 0; j < (int)level.rooms.size(); ++j) {
            const ModelData& sm = models[shapeId[masks[l - 1][j]]];
            for (EnemyData& e : level.rooms[j].enemies) {
                int f = 0;
                if (e.type == (int)EnemyType::SPIDER)
                    f = SpiderForcedDirIn(sm, e.y, (int)std::lround(e.x));
                else if (e.type == (int)EnemyType::GIANT_MOTH)
                    f = MothForcedDirIn(sm, e.y, (int)std::lround(e.x));
                else
                    continue;
                if (f != 0) e.dir = f;      // walls and cave edges, both ways
            }
        }
        levels.push_back(level);
    }

    // N=4 (2026-10-24): the PLANS are built in 3 rows (0 ceiling / 1 shaft /
    // 2 floor) and MakeShapeModel emits 4 bands, band 2 being the vertical
    // route's continuation. Gate/phase shapes stay 3-row (their door cell IS
    // the corridor, so band 2 has to stay open for the descent and the strip
    // cannot be patched twice) and the converter/editor pad those on load.

    // FINISHABILITY (user report 2026-10-25). Every level must reach the miner
    // with at most kMaxBombsPerLevel bombs. A failing level asks the outer loop
    // to flatten the archetype of the nearest room that still has one (a plain
    // shape keeps its band 1 open from the shaft to the seam); a hot room is
    // never flattened (its hot pattern is the arch itself).
    for (const auto& q : repair.noSpider) {
        auto& es = levels[q.first - 1].rooms[q.second].enemies;
        es.erase(std::remove_if(es.begin(), es.end(), [](const EnemyData& e) {
                     return e.type == (int)EnemyType::SPIDER;
                 }), es.end());
    }
    // The forced direction of a spider / moth (cave edge, wall) depends on its
    // final cell, and the reach analysis sweeps by that direction: re-apply it
    // whenever the repair moves one (found 2026-10-29 after the stacked-opening
    // pairing changed the shapes: a spider kept dir -1 at the cave top).
    auto fixDirs = [&](LevelData& lvl) {
        for (RoomData& room : lvl.rooms) {
            const ModelData* sm = nullptr;
            for (const ModelData& m : models) {
                if (m.id == room.model_id) { sm = &m; break; }
            }
            if (!sm) continue;
            FixEdgeColumns(room, *sm);
            FixSpiderSweeps(room, *sm);
            for (EnemyData& e : room.enemies) {
                int f = 0;
                if (e.type == (int)EnemyType::SPIDER)
                    f = SpiderForcedDirIn(*sm, e.y, (int)std::lround(e.x));
                else if (e.type == (int)EnemyType::GIANT_MOTH)
                    f = MothForcedDirIn(*sm, e.y, (int)std::lround(e.x));
                if (f != 0) e.dir = f;
            }
        }
    };
    // REAL per-room validation of the placed stage (flood on the mirrored map,
    // sides from the actual neighbours): a room that cannot be crossed is
    // flattened (or its channel demoted) and the stage rebuilt; an object in air
    // the player never reaches is moved to the nearest reachable cell of its
    // band, or dropped when the band has none.
    for (int l = 1; l <= kStageLevels; ++l) {
        LevelData& lv = levels[l - 1];
        bool queuedRoom = false;
        for (int ri = 0; ri < (int)lv.rooms.size(); ++ri) {
            RoomData& room = lv.rooms[ri];
            const ModelData* sm = nullptr;
            for (const ModelData& m : models) {
                if (m.id == room.model_id) { sm = &m; break; }
            }
            if (!sm) continue;
            const RoomFlood fl = FloodRoom(lv, room, *sm);
            if (fl.bands < 3) continue;
            if (!fl.problem.empty()) {
                const int arch = (masks[l - 1][ri] >> kArchShift) & kArchMask;
                if (arch != 0 && roles[l - 1][ri] != Role::Hot
                        && !repair.flat.count({l, ri})) {
                    repair.next.push_back({l, ri});
                } else if ((masks[l - 1][ri] & SHAPE_CHANNEL)
                        && !repair.chanOff.count(
                               {l, room.room_x, room.room_y})) {
                    repair.nextChan.push_back({l, room.room_x, room.room_y});
                } else {
                    repair.problems.push_back(
                        "level " + std::to_string(l) + " room "
                        + std::to_string(ri + 1) + ": " + fl.problem);
                }
                queuedRoom = true;
                continue;
            }
            const int units = BandUnits(*sm);
            auto cellOf = [&](float x) {
                int c = (int)x / 2;
                if (c < 0) c = 0;
                if (c > 2 * kRoomWidth - 1) c = 2 * kRoomWidth - 1;
                return c;
            };
            auto reachable = [&](int b, int f) {
                return b >= 0 && b < fl.bands && fl.reach[b][f];
            };
            auto relocate = [&](float& x, float y, bool& drop) {
                const int b = (int)y / units;
                const int f = cellOf(x);
                if (reachable(b, f)) return;
                int best = -1;
                for (int d = 0; d < 2 * kRoomWidth && best < 0; ++d) {
                    for (int s = 0; s < 2; ++s) {
                        const int g = f + (s ? d : -d);
                        if (g >= 0 && g < kRoomWidth && reachable(b, g)) {
                            best = g;
                            break;
                        }
                    }
                }
                if (best < 0) drop = true;
                else x = (float)(best * 2);
            };
            for (size_t e = room.enemies.size(); e-- > 0;) {
                bool drop = false;
                relocate(room.enemies[e].x, room.enemies[e].y, drop);
                if (drop) room.enemies.erase(room.enemies.begin() + e);
            }
            for (size_t k = room.lamps.size(); k-- > 0;) {
                bool drop = false;
                relocate(room.lamps[k].x, room.lamps[k].y, drop);
                if (drop) room.lamps.erase(room.lamps.begin() + k);
            }
        }
        if (queuedRoom) continue;
        // Density rule (from level 5 a level needs a room with two objects):
        // the object separation and the wide caverns can strip every pair, so
        // CHECK the level and, when it has none, give one single-object room a
        // bat on another band - on a cell the player really reaches.
        if (l >= 5) {
            auto objs = [](const RoomData& r) {
                return (int)(r.enemies.size() + r.lamps.size());
            };
            bool have = false;
            for (const RoomData& r : lv.rooms) have = have || objs(r) >= 2;
            for (int ri = 1; !have && ri + 1 < (int)lv.rooms.size(); ++ri) {
                RoomData& room = lv.rooms[ri];
                if (objs(room) != 1) continue;
                bool door = false;
                for (const auto& p : room.asym_patches)
                    door = door || (p.size() >= 3 && p[2] == 9);
                if (door || roles[l - 1][ri] == Role::Gate
                        || roles[l - 1][ri] == Role::Phase) continue;
                const ModelData* sm = nullptr;
                for (const ModelData& m : models) {
                    if (m.id == room.model_id) { sm = &m; break; }
                }
                if (!sm) continue;
                const RoomFlood fl = FloodRoom(lv, room, *sm);
                if (fl.bands < 3) continue;
                const int units = BandUnits(*sm);
                const int firstCol = room.enemies.empty()
                    ? (int)room.lamps[0].x : (int)room.enemies[0].x;
                const int firstBand = (int)(room.enemies.empty()
                    ? room.lamps[0].y : room.enemies[0].y) / units;
                for (int b = 1; b < fl.bands && !have; ++b) {
                    if (b == firstBand || (b == 1 && sm->mid_band_type == 1))
                        continue;
                    for (int cell = 0; cell < kRoomWidth && !have; ++cell) {
                        const int x2 = cell * 2;
                        if (!fl.reach[b][cell] || std::abs(x2 - firstCol) < 6
                                || NearExitGap(*sm, cell)
                                || !CellAir(*sm, b, cell)
                                || AirRun(*sm, b, cell) < kMinEnemyRun) continue;
                        AddEnemy(room, EnemyType::BAT, (float)x2,
                                 BandY(*sm, b),
                                 1.25f + 0.25f * (l % 4), 13.0f);
                        have = true;
                    }
                }
            }
            // no room has air for a second bat (corridor levels): a lamp is an object too
            if (!have && std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "density L%d: lamp fallback\n", l);
            for (int ri = 1; !have && ri < (int)lv.rooms.size(); ++ri) {
                RoomData& room = lv.rooms[ri];
                if (objs(room) != 1 || ri == lv.miner_room || room.bottom_band) continue;
                bool door = false;
                for (const auto& p : room.asym_patches)
                    door = door || (p.size() >= 3 && p[2] == 9);
                if (door || roles[l - 1][ri] == Role::Gate || roles[l - 1][ri] == Role::Phase) continue;
                const ModelData* sm = nullptr;
                for (const ModelData& m : models) if (m.id == room.model_id) { sm = &m; break; }
                if (!sm || sm->mid_band_type == 1) continue;
                const int units = BandUnits(*sm);
                const int firstRow = room.enemies.empty() ? (int)room.lamps[0].y : (int)room.enemies[0].y;
                const int nb = (int)sm->tiles.size() / std::max(1, sm->width);
                for (int b = 0; b < nb && !have; ++b) {
                    if ((int)BandY(*sm, b) == firstRow || (int)BandY(*sm, b) / std::max(1, units) == firstRow / std::max(1, units)) continue;
                    int cell = LampCell(*sm, b, 8);
                    for (int c = 0; cell < 0 && c < kRoomWidth; ++c) {   // any air cell with a wall beside it
                        const auto wall = [&](int x) { return x < 0 || x >= kRoomWidth || sm->tiles[b * sm->width + x] != 0; };
                        if (!wall(c) && (wall(c - 1) || wall(c + 1)) && c > 0 && c < kRoomWidth - 1) cell = c;
                    }
                    if (cell < 0) continue;
                    LampData lamp;
                    lamp.x = (float)(cell * 2);
                    lamp.y = BandY(*sm, b);
                    lamp.lit = true;
                    room.lamps.push_back(lamp);
                    have = true;
                }
            }
        }
    }
    for (int l = 1; l <= kStageLevels; ++l) {
        // A spider the route has to pass: slide it to a clear column first
        // (content stays), remove it only when no column works.
        fixDirs(levels[l - 1]);
        for (int tries = 0; tries < 16; ++tries) {
            const ReachResult pre = AnalyseReach(levels[l - 1], models);
            if (pre.dangerRooms.empty()) break;
            if (!RelocateSpider(levels[l - 1], pre.dangerRooms.front(), models))
                break;
            fixDirs(levels[l - 1]);
        }
        const ReachResult rr = AnalyseReach(levels[l - 1], models);
        // Still crossing one: remove that spider (the room keeps its other
        // object). Checked first - the blocks and the chambers below are
        // judged on the route that remains.
        {
            bool dq = false;
            for (int ri : rr.dangerRooms) {
                if (repair.noSpider.count({l, ri})) continue;
                repair.nextNoSpider.push_back({l, ri});
                dq = true;
                break;
            }
            if (dq) continue;
        }
        // A strip nobody can bomb (see AnalyseReach) is a pointless wall, and in the
        // start room it can trap the player in the arrival chamber (user report
        // 2026-10-26, level 18): drop it and rebuild the level without it.
        {
            // Stage C: a dead decorative wall is erased IN PLACE (no rebuild of the stage): the strips of a
            // room that is not a planned mandatory-wall room go, the edge plug and the doors stay.
            bool dropped = false;
            for (int ri : rr.deadStrips) {
                if (gatePlan[l - 1].count(ri)) continue;
                RoomData& dr = levels[l - 1].rooms[ri];
                const bool west = HasRoomAt(walks[l - 1], walks[l - 1][ri].x - 1, walks[l - 1][ri].y);
                const bool east = HasRoomAt(walks[l - 1], walks[l - 1][ri].x + 1, walks[l - 1][ri].y);
                const int plugSide = west ? 0 : 1, plugCol = west ? 9 : 0;
                const size_t before = dr.asym_patches.size();
                dr.asym_patches.erase(std::remove_if(dr.asym_patches.begin(), dr.asym_patches.end(), [&](const std::vector<int>& pt) {
                    if ((int)pt.size() < 3 || pt[2] != (int)TileType::SOLID_WALL) return false;
                    const int side = (int)pt.size() > 3 ? pt[3] : 0;
                    return !(west != east && side == plugSide && pt[1] == plugCol);   // the plug stays
                }), dr.asym_patches.end());
                if (dr.asym_patches.size() != before) {
                    dropped = true;
                    if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "drop DEAD strip: level %d room %d\n", l, ri + 1);
                }
            }
            if (dropped) { l -= 1; continue; }   // judge the level again, on its route without the wall
        }
        bool onlyStartBlock = true;     // the one block a route may cross
        for (int ri : rr.crossed)
            onlyStartBlock = onlyStartBlock && (ri == 0 || gatePlan[l - 1].count(ri));   // + the planned mandatory walls
        if (rr.bombs >= 0 && rr.bombs <= std::max(kMaxBombsPerLevel, kBombsRequired(l)) && onlyStartBlock)
            continue;
        // creatures in the way of a planned mandatory wall are cleared after the build (below), not by flattening rooms
        if (rr.bombs < 0 && !gatePlan[l - 1].empty()) continue;
        bool queued = false;
        if (rr.bombs > 0) {
            // Reachable only through ledge blocks (a level may ask for the
            // START room's designed block and nothing else): drop the ledge
            // block of a room on that route.
            for (int ri : rr.crossed) {
                if (ri == 0 || repair.noPatch.count({l, ri})) continue;
                if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "drop CROSSED block: level %d room %d (route bombs %d)\n", l, ri + 1, rr.bombs);
                repair.nextNoPatch.push_back({l, ri});
                queued = true;
                break;
            }
        }
        if (queued) continue;
        for (int ri : rr.order) {
            const int arch = (masks[l - 1][ri] >> kArchShift) & kArchMask;
            if (arch == 0 || roles[l - 1][ri] == Role::Hot) continue;
            if (repair.flat.count({l, ri})) continue;
            repair.next.push_back({l, ri});
            queued = true;
            break;
        }
        if (!queued) {
            // Nothing left to flatten: a CHANNEL room (hot ceiling, water
            // floor) is only crossable from a vertical shaft, and the side
            // exit is walled off from the water - demote the first one.
            for (int i = 0; i < (int)walks[l - 1].size() && !queued; ++i) {
                if (!(masks[l - 1][i] & SHAPE_CHANNEL)) continue;
                repair.nextChan.push_back(
                    {l, walks[l - 1][i].x, walks[l - 1][i].y});
                queued = true;
            }
        }
        if (!queued) {
            repair.problems.push_back(
                "level " + std::to_string(l) + ": "
                + (rr.bombs < 0 ? std::string("the miner is unreachable")
                                : "the miner needs " + std::to_string(rr.bombs)
                                  + " bombs")
                + " and no room is left to flatten");
        }
    }

    // Stage A: a planned gate room is clean (HERO-like): no creature may stand in the lobby / pocket
    // where the player has to plant the bomb (a spider zone there made the strip unbombable).
    for (int l : lostPhase) {
        int hostRoom = -1, hostCol = -1;
        if (FindPhaseHost(levels[l - 1], models, -1, {}, &hostRoom, &hostCol))   // never seals an enemy off (see FindPhaseHost)
            levels[l - 1].rooms[hostRoom].feature_cells.push_back({1, hostCol, (int)TileType::PHASE});
        else if (std::getenv("SAVIOR_GEN_DEBUG")) std::fprintf(stderr, "level %d: the phase wall found no corridor room\n", l);
    }
    auto clearGateRooms = [&]() {
        for (int l = 1; l <= kStageLevels; ++l)
            for (const auto& g : gatePlan[l - 1]) {
                auto& en = levels[l - 1].rooms[g.first].enemies;
                en.erase(std::remove_if(en.begin(), en.end(), [](const EnemyData& e) {
                    return e.type == (int)EnemyType::SPIDER   // bats are dodgeable (user): they may stay
                        || e.type == (int)EnemyType::SNAKE || e.type == (int)EnemyType::GIANT_MOTH;
                }), en.end());
            }
    };
    clearGateRooms();
    // A creature zone the route is forced through (a one-band corridor with a spider / moth) is removed
    // before any item is placed: items and the route planner need a creature-free way.
    for (int l = 6; l <= kStageLevels; ++l) {
        for (int pass = 0; pass < 4; ++pass) {
            const ReachResult rg = AnalyseReach(levels[l - 1], models);
            if (rg.dangerRooms.empty() && rg.deadStrips.empty()) break;
            bool removed = false;
            std::vector<int> clearRooms = rg.dangerRooms;
            for (int ds : rg.deadStrips) {      // a mandatory wall nobody can reach: the creature in the room before it goes
                const RoomData& dead = levels[l - 1].rooms[ds];
                for (int q = 0; q < (int)levels[l - 1].rooms.size(); ++q)
                    if (std::abs(levels[l - 1].rooms[q].room_x - dead.room_x) + std::abs(levels[l - 1].rooms[q].room_y - dead.room_y) <= 1)
                        clearRooms.push_back(q);
            }
            for (int dr : clearRooms) {
                auto& en = levels[l - 1].rooms[dr].enemies;
                const size_t before = en.size();
                en.erase(std::remove_if(en.begin(), en.end(), [](const EnemyData& e) {
                    return e.type == (int)EnemyType::SPIDER || e.type == (int)EnemyType::SNAKE
                        || e.type == (int)EnemyType::GIANT_MOTH;
                }), en.end());
                removed = removed || en.size() != before;
            }
            if (!removed) break;
        }
    }
    // Bomb gates: the cheapest route needs exactly kBombsRequired(level) bombs.
    for (int l = 1; l <= kStageLevels; ++l) {
        // SAVIOR_SKIP_BOMB_PLAN=1: no bomb gates / packs (their reachability search is slow);
        // the user runs that step later (2026-12-08).
        if (std::getenv("SAVIOR_SKIP_BOMB_PLAN") && std::getenv("SAVIOR_GEN_DEBUG")) {
            g_dbgStrips = true;
            std::fprintf(stderr, "-- level %d\n", l);
            const ReachResult rg = AnalyseReach(levels[l - 1], models);
            g_dbgStrips = false;
            std::string ds;
            for (int dr : rg.deadStrips) ds += std::to_string(dr + 1) + " ";
            std::fprintf(stderr, "stageA: level %d needs %d bomb(s), the planned gates give %d; dead strips in rooms [%s]\n", l, kBombsRequired(l), rg.bombs, ds.c_str());
        }
        if (!std::getenv("SAVIOR_SKIP_BOMB_PLAN") && PlanBombGates(levels[l - 1], models, l) < 0) {
            // best effort for now: report how many bombs the cheapest route really needs
            const ReachResult rg = AnalyseReach(levels[l - 1], models);
            std::fprintf(stderr, "bomb gates: level %d needs %d bomb(s) on its route but only %d could be placed\n",
                         l, kBombsRequired(l), rg.bombs);
        }
    }
    // Extra miners next, then the power cells: the cells' route has to include
    // the miners the player must walk to.
    for (int l = 1; l <= kStageLevels; ++l) fixDirs(levels[l - 1]);   // last word on spider placement
    for (int l = 1; l <= kStageLevels; ++l) {
        if (PlaceExtraMiners(levels[l - 1], models, l) < 0) {
            repair.problems.push_back(
                "level " + std::to_string(l) + ": no room can host its extra "
                "miner(s)");
        }
    }
    // Power cells go in LAST: the route they sit on is the finished level's.
    for (int l = 1; l <= kStageLevels; ++l) {
        if (PlanPowerCells(levels[l - 1], models, l) < 0) {
            repair.problems.push_back(
                "level " + std::to_string(l) + ": the route is longer than the "
                "timer but no room can host a power cell");
        }
    }
    // Bomb packs: enough supply for every strip the player may explore.
    for (int l = 1; l <= kStageLevels; ++l) {
        if (!std::getenv("SAVIOR_SKIP_BOMB_PLAN") && PlanBombPacks(levels[l - 1], models, l) < 0) {
            repair.problems.push_back(
                "level " + std::to_string(l) + ": no room can host the bomb packs its strips need");
        }
    }
    // Doors + the key (level 15+) take their slots before the moths and snakes.
    for (int l = 15; l <= kStageLevels; ++l) {
        if (PlaceDoorsAndKey(levels[l - 1], models, l) < 0) {
            repair.problems.push_back(
                "level " + std::to_string(l) + ": no sideways room can host a "
                "locked door with its key placed earlier");
        }
    }
    // Moths (every level) and snakes (level 4+) go in after the cells and miners.
    for (int l = 1; l <= kStageLevels; ++l) {
        // one route analysis per level feeds both the lamps and the snakes (the pass is slow)
        const ReachResult routeRr = AnalyseReach(levels[l - 1], models);
        RelocateLamps(levels[l - 1], models, l, routeRr);
        std::set<std::tuple<int, int, int>> routeSet;
        for (const auto& nd : routeRr.route)
            routeSet.insert({nd.room, nd.band, nd.col});
        // the route ends where the player ENTERS the miner's room: from there he falls (or walks) on
        // to the miner, so the entry column counts in every band of that room
        for (const auto& nd : routeRr.route)
            if (nd.room == levels[l - 1].miner_room)
                for (int b = 0; b < 4; ++b) routeSet.insert({nd.room, b, nd.col});
        if (PlaceMothsAndSnakes(levels[l - 1], models, l, routeSet) < 0) {
            repair.problems.push_back(
                "level " + std::to_string(l) + ": no room can host its giant "
                "moth / snake");
        }
    }
    clearGateRooms();
    // A planned mandatory wall that the player cannot reach is cut off by a spider / moth / snake zone
    // in the room before it (a one-band corridor): the creature goes, the wall stays reachable.
    for (int l = 6; l <= kStageLevels; ++l) {
        if (gatePlan[l - 1].empty()) continue;
        for (int pass = 0; pass < 4; ++pass) {
            const ReachResult rg = AnalyseReach(levels[l - 1], models);
            if (rg.deadStrips.empty()) break;
            bool removed = false;
            for (int dr : rg.deadStrips) {
                const RoomData& dead = levels[l - 1].rooms[dr];
                for (auto& nb : levels[l - 1].rooms) {
                    if (std::abs(nb.room_x - dead.room_x) + std::abs(nb.room_y - dead.room_y) > 1) continue;
                    auto& en = nb.enemies;
                    const size_t before = en.size();
                    en.erase(std::remove_if(en.begin(), en.end(), [](const EnemyData& e) {
                        return e.type == (int)EnemyType::SPIDER || e.type == (int)EnemyType::SNAKE
                            || e.type == (int)EnemyType::GIANT_MOTH;
                    }), en.end());
                    removed = removed || en.size() != before;
                }
            }
            if (!removed) break;
        }
    }
    // Density rule, last word (from level 5 a level needs a room with two objects): the placements above
    // strip creatures from the gate corridors, so a level may be left without a pair. A lamp is harmless
    // (it lights, it never hurts and blocks nothing): it goes next to a wall in a one-object room.
    for (int l = 5; l <= kStageLevels; ++l) {
        LevelData& lv = levels[l - 1];
        auto objs = [](const RoomData& r) { return (int)(r.enemies.size() + r.lamps.size()); };
        bool have = false;
        for (const RoomData& r : lv.rooms) have = have || objs(r) >= 2;
        for (int ri = 1; !have && ri < (int)lv.rooms.size(); ++ri) {
            RoomData& room = lv.rooms[ri];
            if (objs(room) != 1 || ri == lv.miner_room || room.bottom_band || !room.feature_cells.empty()) continue;
            bool door = false;
            for (const auto& pt : room.asym_patches) door = door || (pt.size() >= 3 && pt[2] == 9);
            if (door) continue;
            const ModelData* sm = nullptr;
            for (const ModelData& m : models) if (m.id == room.model_id) { sm = &m; break; }
            if (!sm || sm->mid_band_type == 1 || sm->width != kRoomWidth) continue;
            const int units = std::max(1, BandUnits(*sm));
            const int nb = (int)sm->tiles.size() / sm->width;
            const int firstRow = room.enemies.empty() ? (int)room.lamps[0].y : (int)room.enemies[0].y;
            for (int b = 0; b < nb && !have; ++b) {
                if ((int)BandY(*sm, b) == firstRow || (int)BandY(*sm, b) / units == firstRow / units) continue;
                const auto wall = [&](int x) { return sm->tiles[b * sm->width + x] != 0; };
                for (int c = 1; c < kRoomWidth - 1 && !have; ++c) {
                    if (wall(c) || !(wall(c - 1) || wall(c + 1)) || (wall(c - 1) && wall(c + 1) && false)) continue;
                    LampData lamp;
                    lamp.x = (float)(c * 2);
                    lamp.y = BandY(*sm, b);
                    lamp.lit = true;
                    room.lamps.push_back(lamp);
                    have = true;
                }
            }
        }
    }
    if (std::getenv("SAVIOR_GEN_DEBUG")) {
        for (int l = 6; l <= kStageLevels; ++l) {
            g_dbgStrips = true;
            std::fprintf(stderr, "-- final level %d\n", l);
            const ReachResult rg = AnalyseReach(levels[l - 1], models);
            g_dbgStrips = false;
            std::string ds;
            for (int dr : rg.deadStrips) ds += std::to_string(dr + 1) + " ";
            std::string cr, gp;
            for (int c : rg.crossed) cr += std::to_string(c + 1) + " ";
            for (const auto& g : gatePlan[l - 1]) gp += std::to_string(g.first + 1) + " ";
            std::fprintf(stderr, "stageAfinal: level %d needs %d, gates give %d; dead [%s] crossed [%s] planned rooms [%s]\n", l, kBombsRequired(l), rg.bombs, ds.c_str(), cr.c_str(), gp.c_str());
        }
    }
}

// ---------------------------------------------------------------------------
// Authentic stage import: converts pixel-decoded maps of the original
// Activision H.E.R.O. levels (source: atariage.com HEROMaps by Adam Lewis)
// into standard LevelData JSON files.
// ---------------------------------------------------------------------------
namespace {

struct AuthEntity {
    int col = 0;
    int row = 0;
    int n = 0;
    std::string kind;
    template <class Archive>
    void serialize(Archive& ar) {
        ar(CEREAL_NVP(col), CEREAL_NVP(row), CEREAL_NVP(n), CEREAL_NVP(kind));
    }
};

struct AuthRoom {
    std::vector<std::string> grid;
    std::vector<AuthEntity> entities;
    template <class Archive>
    void serialize(Archive& ar) {
        ar(CEREAL_NVP(grid), CEREAL_NVP(entities));
    }
};

struct AuthLevel {
    int id = 0;
    std::vector<AuthRoom> rooms;
    template <class Archive>
    void serialize(Archive& ar) {
        ar(CEREAL_NVP(id), CEREAL_NVP(rooms));
    }
};

struct AuthFile {
    std::vector<AuthLevel> levels;
    template <class Archive>
    void serialize(Archive& ar) {
        ar(CEREAL_NVP(levels));
    }
};

// Maps a 16-wide engine column onto the 19-wide source map column
static int SrcCol(int c) {
    int s = (int)(((c + 0.5f) * 19.0f / 16.0f) - 0.5f);
    return std::max(0, std::min(18, s));
}

static bool Passable(char ch) { return ch != '#' && ch != 'M' && ch != 'F'; }

} // namespace

bool DataSerializer::ImportAuthenticMaps(const std::string& intermediateJsonPath, const std::string& outputDirectory) {
    // Check if levels already exist in output directory (avoid overwriting user-edited levels)
    for (int i = 1; i <= 20; ++i) {
        std::string filename = outputDirectory + "/level_" + (i < 10 ? "0" : "") + std::to_string(i) + ".json";
        if (!std::filesystem::exists(filename)) {
            // At least one level missing, proceed with import
            goto import_levels;
        }
    }
    // All 20 levels already exist, skip import - user has edited levels
    return true;

import_levels:
    try {
        std::ifstream is(intermediateJsonPath);
        if (!is.is_open()) return false;

        AuthFile file;
        try {
            cereal::JSONInputArchive archive(is);
            archive(cereal::make_nvp("levels", file.levels));
        } catch (const std::exception&) {
            return false;
        }
        if (file.levels.empty()) return false;

        std::filesystem::create_directories(outputDirectory);

        // Collect all models across all levels into a global models vector
        std::vector<ModelData> allModels;
        int nextModelId = 0;

        for (const auto& srcLevel : file.levels) {
            if (srcLevel.id < 1 || srcLevel.id > 20 || srcLevel.rooms.empty()) continue;

            LevelData lvl;
            lvl.level_id = srcLevel.id;
            lvl.name = "Level " + std::to_string(srcLevel.id);
            lvl.wall_r = kLevelPalettes[srcLevel.id - 1][0];
            lvl.wall_g = kLevelPalettes[srcLevel.id - 1][1];
            lvl.wall_b = kLevelPalettes[srcLevel.id - 1][2];
            lvl.start_room = 0;

            // Temporary vector for this level's models (for connectivity checks)
            std::vector<ModelData> levelModels;
            int roomIdx = 0;
            for (const auto& srcRoom : srcLevel.rooms) {
                if ((int)srcRoom.grid.size() < 12) continue;

                // Create model for this room
                ModelData model;
                model.name = "Level " + std::to_string(srcLevel.id) + " Room " + std::to_string(roomIdx + 1);
                model.width = 16;
                model.height = 12;
                model.tiles.assign(16 * 12, (int)TileType::AIR);

                // Decode structure with 19 -> 16 column compression
                static const std::map<char, int> charToTile = {
                    {'#', (int)TileType::SOLID_WALL},
                    {'F', (int)TileType::FRAGILE_WALL},
                    {'M', (int)TileType::REINFORCED_WALL},
                    {'~', (int)TileType::LAVA},
                };

                for (int y = 0; y < 12; ++y) {
                    const std::string& srcLine = srcRoom.grid[y];
                    for (int x = 0; x < 16; ++x) {
                        char ch = SrcCol(x) < (int)srcLine.size() ? srcLine[SrcCol(x)] : '.';
                        auto it = charToTile.find(ch);
                        if (it != charToTile.end()) {
                            model.tiles[y * 16 + x] = it->second;
                        }
                    }
                }

                // Solid borders with preserved shaft openings from the map
                auto borderIsOpen = [&](int y, int x) {
                    if (y == 0) return Passable(srcRoom.grid[0][SrcCol(x)]) && Passable(srcRoom.grid[1][SrcCol(x)]) && Passable(srcRoom.grid[2][SrcCol(x)]);
                    if (y == 11) return Passable(srcRoom.grid[11][SrcCol(x)]) && Passable(srcRoom.grid[10][SrcCol(x)]) && Passable(srcRoom.grid[9][SrcCol(x)]);
                    if (x == 0) return Passable(srcRoom.grid[y][0]) && Passable(srcRoom.grid[y][1]) && Passable(srcRoom.grid[y][2]);
                    if (x == 15) return Passable(srcRoom.grid[y][18]) && Passable(srcRoom.grid[y][17]) && Passable(srcRoom.grid[y][16]);
                    return false;
                };
                for (int x = 0; x < 16; ++x) {
                    model.tiles[x] = borderIsOpen(0, x) ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
                    model.tiles[11 * 16 + x] = borderIsOpen(11, x) ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
                }
                for (int y = 1; y < 11; ++y) {
                    model.tiles[y * 16] = borderIsOpen(y, 0) ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
                    model.tiles[y * 16 + 15] = borderIsOpen(y, 15) ? (int)TileType::AIR : (int)TileType::SOLID_WALL;
                }

                // Guard against degenerate hollow bands
                int solids = 0;
                for (int t : model.tiles) {
                    if (t == (int)TileType::SOLID_WALL) solids++;
                }
                if (solids < 30) {
                    for (int y = 1; y < 11; ++y) {
                        model.tiles[y * 16] = (int)TileType::SOLID_WALL;
                        model.tiles[y * 16 + 15] = (int)TileType::SOLID_WALL;
                    }
                    int cx = 7 + (roomIdx % 2);
                    model.tiles[cx] = (int)TileType::AIR;
                    model.tiles[11 * 16 + cx] = (int)TileType::AIR;
                }

                // Connectivity: stacked rooms must link vertically
                if (roomIdx > 0 && !levelModels.empty()) {
                    auto& prevModel = levelModels.back();
                    std::vector<int> prevOpen;
                    for (int x = 0; x < 16; ++x) {
                        if (prevModel.tiles[11 * 16 + x] == (int)TileType::AIR) prevOpen.push_back(x);
                    }
                    bool linked = false;
                    for (int x : prevOpen) {
                        if (model.tiles[x] == (int)TileType::AIR) linked = true;
                    }
                    if (!linked) {
                        if (!prevOpen.empty()) {
                            for (int x : prevOpen) model.tiles[x] = (int)TileType::AIR;
                        } else {
                            for (int x = 7; x <= 8; ++x) {
                                prevModel.tiles[11 * 16 + x] = (int)TileType::AIR;
                                model.tiles[x] = (int)TileType::AIR;
                            }
                        }
                    }
                }

                model.id = nextModelId;
                levelModels.push_back(model);
                allModels.push_back(model);

                // Create room referencing this model
                RoomData room;
                room.room_id = roomIdx;
                room.model_id = nextModelId;
                room.room_x = 0;
                room.room_y = roomIdx;
                nextModelId++;

                // Entities detected in the map art
                int enemyCount = 0;
                for (const auto& ent : srcRoom.entities) {
                    float ex = (float)ent.col + 0.5f;
                    float ey = (float)ent.row + 0.4f;

                    if (roomIdx == 0 && ent.kind == "H") {
                        continue;
                    }

                    EnemyData ed;
                    bool isEnemy = true;
                    switch (ent.kind[0]) {
                        case 'v': ed.type = (int)hero::EnemyType::SNAKE; break;
                        case 's': ed.type = (int)hero::EnemyType::SPIDER; break;
                        case 'P': ed.type = (int)hero::EnemyType::BAT; break;
                        default: isEnemy = false; break;
                    }

                    if (isEnemy && enemyCount < 3 && ent.row >= 2 && ent.row <= 10) {
                        if (roomIdx == (int)srcLevel.rooms.size() - 1 && ent.row >= 6 &&
                            (ed.type == (int)hero::EnemyType::SNAKE || ed.type == (int)hero::EnemyType::BAT) &&
                            ent.col >= 10) {
                            lvl.miner_room = roomIdx;
                            lvl.miner_x = ex;
                            lvl.miner_y = ey;
                            isEnemy = false;
                        }
                    } else {
                        isEnemy = false;
                    }

                    if (isEnemy) {
                        ed.x = ex;
                        ed.y = ey;
                        ed.range_min = std::max(0.0f, ex - 3.0f);
                        ed.range_max = std::min(15.0f, ex + 3.0f);
                        ed.speed = 1.0f + (srcLevel.id % 5) * 0.15f;
                        ed.dir = (enemyCount % 2 == 0) ? 1 : -1;
                        room.enemies.push_back(ed);
                        enemyCount++;
                    } else if (ent.kind == "L") {
                        LampData lamp;
                        lamp.x = ex;
                        lamp.y = (float)ent.row + 0.5f;
                        lamp.lit = true;
                        room.lamps.push_back(lamp);
                    }
                }

                lvl.rooms.push_back(room);
                roomIdx++;
            }

            // Defaults if detection missed the miner
            if (lvl.miner_room == 0 && lvl.rooms.size() > 1) {
                lvl.miner_room = (int)lvl.rooms.size() - 1;
                lvl.miner_x = 13.0f;
                lvl.miner_y = 9.9f;
            }

            std::string filename = outputDirectory + "/level_" +
                                   (srcLevel.id < 10 ? "0" : "") + std::to_string(srcLevel.id) + ".json";
            SaveLevelToFile(lvl, filename);
            std::cout << "Imported authentic stage " << srcLevel.id << " (" << lvl.rooms.size() << " rooms)" << std::endl;
        }

        // Save all models to models/models.json
        std::string modelsDir = outputDirectory + "/models";
        std::filesystem::create_directories(modelsDir);
        SaveModelsToFile(allModels, modelsDir + "/models.json");

        return true;
    } catch (const std::exception& e) {
        std::cerr << "ImportAuthenticMaps failed: " << e.what() << std::endl;
        return false;
    }
}

} // namespace hero
