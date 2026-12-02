#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string_view>
#include <vector>
#include <unordered_map>

#include "settings.hpp"
#include "game_panel.hpp"
#include "silhouette.hpp"
#include "arcade.hpp"

namespace {
using Byte = unsigned char;
using Vec = Arcade::Vec;
struct Matrix { Vec row[4]; };
using Silhouette::Point;
struct Vertex { float x, y, z, rhw; DWORD color; };
struct Viewport { DWORD x, y, width, height; float nearZ, farZ; };

template<class T> T& field(void* object, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<Byte*>(object) + offset);
}
template<class T> T at(HMODULE module, size_t offset) {
    return reinterpret_cast<T>(reinterpret_cast<Byte*>(module) + offset);
}
template<class T> T vtable(void* object, size_t index) {
    return reinterpret_cast<T>((*reinterpret_cast<void***>(object))[index]);
}

using CharacterDestruct = void(__thiscall*)(void*);
using CharacterTick = void(__thiscall*)(void*, const void*);
using CharacterWeapons = void(__thiscall*)(void*, const void*, const Matrix*);
using GetPointer = void*(__thiscall*)(void*);
using GetTransform = const Matrix*(__thiscall*)(void*);
using GetVec = const Vec*(__thiscall*)(void*);
using GetBool = bool(__thiscall*)(void*);
using GetFloat = float(__thiscall*)(void*);
using HeadPosition = void(__thiscall*)(void*, Vec*);
using BoneOffset = void(__thiscall*)(void*, const char*, Matrix*);
using Project = const Vec*(__thiscall*)(void*, const Vec*);
using MouseUpdate = void(__thiscall*)(void*, float);
using SwapBuffer = void(__thiscall*)(void*, const RECT*);
using FindBone = void*(__thiscall*)(void*, const void*);
using LevelProjectile = void(__thiscall*)(void*, void*, void*, const Vec*, const Vec*, const void*);
using LoadProjectiles = void(__thiscall*)(void*, void*, const void*, const void*);

HMODULE gameObjects, graphics, levelRuntime, sharedDb, kf2, physics, messages;
CharacterTick originalPost;
CharacterDestruct originalDestruct;
CharacterDestruct originalItemUpdate;
CharacterDestruct originalProjectileUnload;
LoadProjectiles originalProjectileLoad;
LevelProjectile originalLevelProjectile;
CharacterWeapons originalWeapons;
GetPointer originalFirstScene;
GetFloat originalAccuracy;
std::array<GetFloat, 4> originalShake;
SwapBuffer originalSwap;
MouseUpdate originalMouseUpdate;
bool playerWeaponUpdate;
AssistSettings settings;
bool diagnostic, menuOpen, insertWasDown, mouseDown, mouseClicked;
int draggedRangeRow = -1;
int menuRow;
AssistPanel::Tab menuTab = AssistPanel::Tab::enemies;
Point menuCursor{float(AssistPanel::width / 2), float(AssistPanel::firstRowTop + 16)};
bool enemyEspActive() { return settings.boxes || settings.skeleton || settings.head || settings.health || settings.outline; }
bool itemEspActive() { return settings.painkillers || settings.ammo || settings.weapons || settings.explosives; }
bool espActive() { return enemyEspActive() || itemEspActive(); }
wchar_t profilePath[MAX_PATH];
AssistPanel::Panel panel;
DWORD playerSeen;
void* playerCharacter;
void* weaponOwner;
std::array<void*, 2> playerHands;
Vec playerPosition{};
unsigned shotCount;
wchar_t logFile[MAX_PATH];

constexpr const char* boneNames[] = {
    "Bip01 Pelvis", "Bip01 Spine1", "Bip01 Neck", "Bip01 Head",
    "Bip01 L UpperArm", "Bip01 L Forearm", "Bip01 L Hand",
    "Bip01 R UpperArm", "Bip01 R Forearm", "Bip01 R Hand",
    "Bip01 L Thigh", "Bip01 L Calf", "Bip01 L Foot",
    "Bip01 R Thigh", "Bip01 R Calf", "Bip01 R Foot",
};
constexpr int parents[] = {-1, 0, 1, 2, 2, 4, 5, 2, 7, 8, 0, 10, 11, 0, 13, 14};
constexpr size_t boneCount = std::size(boneNames);

struct Target {
    void* id;
    DWORD seen;
    Vec head, feet;
    std::array<Vec, boneCount> bones;
    unsigned validBones;
};
std::array<Target, 256> targets;
Arcade::Effects effects;
struct PaperPiece { Point position; float size, angle; DWORD color; };
std::array<PaperPiece, Arcade::burstLimit * Arcade::piecesPerBurst> paper;
unsigned paperCount;
bool playerRecent(DWORD now) { return playerSeen && now - playerSeen <= 350; }
bool showsEffects(DWORD now) {
    return playerRecent(now) && settings.confetti && paperCount;
}
void resetModelStyles();
void restoreHeldWeapons();
namespace MiniPlayer { void reset(void* owner); }
void resetLevelEffects() {
    MiniPlayer::reset(playerCharacter);
    weaponOwner = nullptr;
    restoreHeldWeapons();
    playerHands = {};
    resetModelStyles();
    playerCharacter = nullptr;
    for (auto& target : targets) target.id = nullptr;
    effects = {};
    paperCount = playerSeen = 0;
}
enum class Icon { health, ammo, weapon, blast, canister, barrel, cylinder, crate, tank, monitor,
                  grenade, molotov, melee, beretta, berettaDual, desertEagle, desertEagleDual,
                  sawedOff, shotgun, striker, ingram, ingramDual, mp5, carbine, kalashnikov, sniper, dragunov };
struct ExplosiveRef { void* object = nullptr; unsigned slot = 0; };
struct Item { Vec position; ItemKind kind; Icon icon; ExplosiveRef explosive; };
struct ItemMarker { Point position; ItemKind kind; Icon icon; ExplosiveRef explosive; };
constexpr size_t itemCapacity = 1024;
std::array<void*, 32768> detonatedExplosives;
std::array<Item, itemCapacity> items;
std::array<ItemMarker, itemCapacity> itemMarkers;
size_t itemCount, itemMarkerCount;
DWORD itemsSeen;
std::array<unsigned, 4> projectedItems;

std::array<Vertex, (targets.size() * (boneCount + 4 + Silhouette::maxVertices) + itemCapacity * 24) * 2> lines;
std::array<Vertex, targets.size() * 12> healthVertices;
std::vector<Silhouette::Segment> outlineEdges;
unsigned lineVertices, barVertices;
unsigned projectedTargets, projectedBones, projectedHeads, projectedHealth;

void log(const char* message) {
    if (!diagnostic) return;
    HANDLE file = CreateFileW(logFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD count;
    WriteFile(file, message, static_cast<DWORD>(std::strlen(message)), &count, nullptr);
    CloseHandle(file);
}

Vec transform(const Matrix& m, const Vec& v);
#include "mini_player.inl"

struct LegacyString {
    DWORD allocator;
    union { char inlineText[16]; const char* heapText; };
    unsigned length, capacity;
    const char* text() const { return capacity < 16 ? inlineText : heapText; }
};
static_assert(sizeof(LegacyString) == 28);

bool itemEnabled(ItemKind kind) {
    switch (kind) {
    case ItemKind::painkiller: return settings.painkillers;
    case ItemKind::ammo: return settings.ammo;
    case ItemKind::weapon: return settings.weapons;
    case ItemKind::explosive: return settings.explosives;
    default: return false;
    }
}

bool containsAscii(std::string_view text, std::string_view word) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; };
    return std::search(text.begin(), text.end(), word.begin(), word.end(),
                       [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}

struct Pickup { ItemKind kind; Icon icon; };

Icon weaponIconFor(std::string_view message, size_t opening) {
    auto name = message.substr(opening + 1);
    const auto first = name.find_first_not_of(" \t");
    if (first == std::string_view::npos) return Icon::weapon;
    name.remove_prefix(first);
    name = name.substr(0, name.find_first_of(" \t,)"));
    // The authored order in the game's HUD sprite sheet.
    constexpr const char* names[] = {
        "grenade", "molotov", "melee", "beretta", "berettadual", "deserteagle", "deserteagledual",
        "sawedshotgun", "pumpshotgun", "striker", "ingram", "ingramdual", "mp5", "coltcommando",
        "kalashnikov", "sniper", "dragunov",
    };
    for (size_t row = 0; row < std::size(names); ++row) {
        if (name.size() == std::strlen(names[row]) && _strnicmp(name.data(), names[row], name.size()) == 0) {
            return static_cast<Icon>(static_cast<size_t>(Icon::grenade) + row);
        }
    }
    return Icon::weapon;
}

Pickup identifyPickup(void* definition) {
    using GetInt = int(__thiscall*)(void*);
    using GetName = const LegacyString*(__thiscall*)(void*);
    using GetMessage = const LegacyString*(__thiscall*)(void*, int);
    const auto* name = at<GetName>(sharedDb, 0x22220)(definition);
    if (_stricmp(name->text(), "Painkiller") == 0) return {ItemKind::painkiller, Icon::health};
    const int count = at<GetInt>(sharedDb, 0x12d50)(definition);
    bool ammo = false;
    for (int index = 0; index < std::clamp(count, 0, 64); ++index) {
        const auto& message = *at<GetMessage>(sharedDb, 0x12d60)(definition, index);
        const std::string_view text(message.text(), message.length);
        const auto open = text.find('(');
        if (open == std::string_view::npos) continue;
        const auto command = text.substr(0, open);
        if (containsAscii(command, "c_pickupweapon")) return {ItemKind::weapon, weaponIconFor(text, open)};
        ammo |= containsAscii(command, "c_pickupammo");
    }
    return ammo ? Pickup{ItemKind::ammo, Icon::ammo} : Pickup{ItemKind::unknown, Icon::weapon};
}

// The runtime FSM keeps parsed message vectors and state-keyed trees after the level string pool is released.
template<class Predicate>
bool searchMessageTree(void* tree, const Predicate& predicate) {
    const auto sentinel = field<void*>(tree, 4);
    const auto count = field<unsigned>(tree, 8);
    if (!sentinel || !count || count > 4096) return false;
    const auto search = [&](const auto& self, void* node, unsigned depth) -> bool {
        if (!node || node == sentinel || depth == 32) return false;
        return predicate(node) || self(self, field<void*>(node, 0), depth + 1) ||
               self(self, field<void*>(node, 8), depth + 1);
    };
    return search(search, field<void*>(sentinel, 4), 0);
}

bool isExplosionMessage(void* message) {
    if (!message || field<void*>(message, 0) != at<void*>(gameObjects, 0x121b70)) return false;
    const auto* projectile = static_cast<const char*>(message) + 0x30;
    return containsAscii({projectile, strnlen_s(projectile, 32)}, "damage_explosion");
}

bool hasExplosionMessage(void* list, unsigned receiver) {
    auto* first = field<void**>(list, 4);
    auto* end = field<void**>(list, 8);
    const auto bytes = reinterpret_cast<uintptr_t>(end) - reinterpret_cast<uintptr_t>(first);
    if (!first || bytes > 512 * sizeof(void*) || bytes % sizeof(void*)) return false;
    for (auto* cursor = first; cursor != end; ++cursor) {
        void* message = *cursor;
        if (isExplosionMessage(message) && field<unsigned>(message, 0x0c) == receiver) return true;
    }
    return false;
}

bool hasExplosionGroup(void* group, unsigned receiver) {
    auto* bytes = static_cast<Byte*>(group);
    return hasExplosionMessage(group, receiver) || hasExplosionMessage(bytes + 0x1c, receiver) ||
           searchMessageTree(bytes + 0x10, [receiver](void* node) {
               return hasExplosionMessage(static_cast<Byte*>(node) + 0x28, receiver);
           });
}

bool hasExplosionScript(void* object) {
    auto* bytes = static_cast<Byte*>(object);
    const unsigned receiver = field<unsigned short>(object, 0x1a0);
    if (hasExplosionGroup(bytes + 0x1fc, receiver)) return true;
    for (const unsigned offset : {0x228u, 0x234u, 0x240u}) {
        if (searchMessageTree(bytes + offset, [receiver](void* node) {
            void* group = field<void*>(node, 0x28);
            return group && hasExplosionGroup(group, receiver);
        })) return true;
    }
    return false;
}

std::string_view objectNamePart(std::string_view path) {
    const auto split = path.rfind("::");
    return split == std::string_view::npos ? path : path.substr(split + 2);
}

Icon explosiveIconFor(std::string_view path) {
    const auto name = objectNamePart(path);
    const auto prefab = path.rfind("::prefab::");
    const auto parent = prefab == std::string_view::npos ? std::string_view{} : objectNamePart(path.substr(0, prefab));
    const auto named = [&](std::string_view type) { return containsAscii(name, type) || containsAscii(parent, type); };
    if (containsAscii(name, "canister") || containsAscii(name, "jerry") ||
        containsAscii(name, "gascan") || containsAscii(name, "gas_can") ||
        containsAscii(name, "fuelcan") || containsAscii(name, "explosivecan") ||
        containsAscii(name, "explodingcan") ||
        (name.size() >= 3 && _strnicmp(name.data(), "can", 3) == 0)) return Icon::canister;
    if (named("barrel") || named("drum")) return Icon::barrel;
    if (named("cylinder") || named("bottle") || named("propane") || named("gasbott")) return Icon::cylinder;
    if (named("crate") || named("box")) return Icon::crate;
    if (named("tank")) return Icon::tank;
    if (named("monitor")) return Icon::monitor;
    return Icon::blast;
}

void* dynamicObjectArray() {
    using GetArray = void*(__fastcall*)(int);
    const int classId = *at<int*>(gameObjects, 0x198594);
    return classId < 0 ? nullptr : at<GetArray>(messages, 0x10000)(classId);
}

void* mappedDynamicObject(void* objects, unsigned index) {
    using IsValid = bool(__thiscall*)(void*, int);
    using GetMapped = void**(__thiscall*)(void*, int);
    if (index >= field<unsigned>(objects, 4) || !at<IsValid>(messages, 0xc2b0)(objects, index)) return nullptr;
    return *at<GetMapped>(messages, 0xc2c0)(objects, index);
}

bool hasDetonated(const ExplosiveRef& ref) {
    return ref.object && detonatedExplosives[ref.slot] == ref.object;
}

void __fastcall createLevelProjectile(void* self, void*, void* message, void* room,
                                      const Vec* position, const Vec* target, const void* rotation) {
    if (isExplosionMessage(message)) {
        const unsigned slot = field<unsigned>(message, 0x0c);
        if (slot < detonatedExplosives.size()) {
            if (void* objects = dynamicObjectArray()) {
                void* object = mappedDynamicObject(objects, slot);
                if (object && field<void*>(object, 0x34) == room && hasExplosionScript(object)) {
                    detonatedExplosives[slot] = object;
                    if (diagnostic) {
                        char messageText[100];
                        sprintf_s(messageText, "Explosive ESP removed after detonation: object %u\r\n", slot);
                        log(messageText);
                    }
                }
            }
        }
    }
    originalLevelProjectile(self, message, room, position, target, rotation);
}

void __fastcall unloadLevelProjectiles(void* self, void*) {
    resetLevelEffects();
    detonatedExplosives.fill(nullptr);
    originalProjectileUnload(self);
}

void __fastcall loadLevelProjectiles(void* self, void*, void* file, const void* rooms, const void* materials) {
    resetLevelEffects();
    detonatedExplosives.fill(nullptr);
    originalProjectileLoad(self, file, rooms, materials);
}

void captureExplosives() {
    using GetName = const LegacyString*(__thiscall*)(void*);
    void* objects = dynamicObjectArray();
    if (!objects) return;
    const unsigned slots = field<unsigned>(objects, 4);
    if (slots > detonatedExplosives.size()) return;
    for (unsigned index = 0; index < slots && itemCount < items.size(); ++index) {
        void* object = mappedDynamicObject(objects, index);
        if (detonatedExplosives[index] != object) detonatedExplosives[index] = nullptr;
        const ExplosiveRef explosive{object, index};
        if (hasDetonated(explosive)) continue;
        if (!object || !at<GetBool>(gameObjects, 0xc5b20)(object) || field<Byte>(object, 0x295)) continue;
        // Stock blastable props lose their dynamic-object hit points on impact or chain damage.
        if (!(field<float>(object, 0x2c8) > 0.0f)) continue;
        auto* base = static_cast<Byte*>(object) + 0x30;
        if (!at<GetBool>(levelRuntime, 0x1430)(base)) continue;
        const auto& state = *at<GetName>(gameObjects, 0xa6930)(object);
        if (containsAscii({state.text(), state.length}, "exploded")) continue;
        if (!hasExplosionScript(object)) continue;
        const auto& name = *at<GetName>(levelRuntime, 0x1420)(base);
        Vec position = *at<GetVec>(levelRuntime, 0x1aa0)(base);
        position.y += 0.30f;
        items[itemCount++] = {position, ItemKind::explosive, explosiveIconFor({name.text(), name.length}), explosive};
    }
}

void __fastcall captureLevelItems(void* implementation, void*) {
    originalItemUpdate(implementation);
    itemCount = 0;
    itemsSeen = GetTickCount();
    if (!itemEspActive()) return;
    using Next = void(__thiscall*)(void**);
    void* sentinel = field<void*>(implementation, 0x10);
    if (sentinel && (settings.painkillers || settings.ammo || settings.weapons)) {
        void* node = field<void*>(sentinel, 0);
        while (node && node != sentinel && itemCount < items.size()) {
            void* item = field<void*>(node, 0x0c);
            if (item && at<GetBool>(levelRuntime, 0x1430)(item)) {
                void* definition = field<void*>(item, 0x98);
                const Pickup pickup = definition ? identifyPickup(definition) : Pickup{ItemKind::unknown, Icon::weapon};
                if (itemEnabled(pickup.kind)) {
                    Vec position = *at<GetVec>(levelRuntime, 0x1aa0)(item);
                    position.y += 0.12f;
                    items[itemCount++] = {position, pickup.kind, pickup.icon, {}};
                }
            }
            at<Next>(gameObjects, 0xf0500)(&node);
        }
    }
    if (settings.explosives) captureExplosives();
}

Vec transform(const Matrix& m, const Vec& v) {
    return {
        v.x * m.row[0].x + v.y * m.row[1].x + v.z * m.row[2].x + m.row[3].x,
        v.x * m.row[0].y + v.y * m.row[1].y + v.z * m.row[2].y + m.row[3].y,
        v.x * m.row[0].z + v.y * m.row[1].z + v.z * m.row[2].z + m.row[3].z,
    };
}

bool isPlayer(void* character) {
    return field<Byte>(character, 0x59c) != 0;
}

void captureBones(void* character, Target& target) {
    target.validBones = 0;
    void* animation = field<void*>(character, 0x404);
    if (!animation) return;
    void* skeleton = at<GetPointer>(kf2, 0x1ca90)(animation);
    if (!skeleton) return;
    auto findBone = vtable<FindBone>(skeleton, 0xf8 / 4);
    const auto& world = *at<GetTransform>(levelRuntime, 0x1ab0)(static_cast<Byte*>(character) + 0x30);
    for (size_t index = 0; index < boneCount; ++index) {
        const char* name = boneNames[index];
        LegacyString lookup{};
        lookup.length = static_cast<unsigned>(std::strlen(name));
        if (lookup.length < sizeof(lookup.inlineText)) {
            std::memcpy(lookup.inlineText, name, lookup.length + 1);
            lookup.capacity = 15;
        } else {
            lookup.heapText = name;
            lookup.capacity = lookup.length;
        }
        if (!findBone(skeleton, &lookup)) continue;
        Matrix offset{};
        at<BoneOffset>(gameObjects, 0x38920)(character, name, &offset);
        target.bones[index] = transform(world, offset.row[3]);
        target.validBones |= (1u << index);
    }
}

void addLine(Point a, Point b, DWORD color);

// The D3D8 driver asks each skinned mesh for a read-only list of bone matrices.
// The campaign continues to use its original palette for animation, attachments and physics.
struct Palette { DWORD allocator; const Matrix** begin; const Matrix** end; const Matrix** capacity; };
using GetPalette = const Palette*(__thiscall*)(void*);
using CountBones = int(__thiscall*)(void*);
using BoneAt = const Matrix*(__thiscall*)(void*, int);
using ObjectAt = void*(__thiscall*)(void*, int);
GetPalette originalPalette;
struct ModelStyle {
    const Matrix* key{};
    struct Anchor { int index{}; Vec rest{}; };
    int count{};
    Anchor first{}, second{};
    void* animation{};
    DWORD seen{};
    bool ready{};
    Matrix changedHead{};
    std::array<const Matrix*, 256> pointers{};
    Palette view{};
};
std::array<ModelStyle, targets.size()+1> styles;
std::unordered_map<const Matrix*, ModelStyle*> styleForPalette;
std::array<Matrix, 256> miniPose;
void forgetStyle(ModelStyle& style) {
    if (style.key) styleForPalette.erase(style.key);
    style.key = nullptr;
    style.ready = false;
}
void resetModelStyles() {
    styleForPalette.clear();
    for (auto& style : styles) style.key = nullptr;
}
Matrix scaledMatrix(Matrix matrix, Vec pivot, float scale) {
    for (auto& row : matrix.row) row = {row.x*scale, row.y*scale, row.z*scale};
    auto& p = matrix.row[3];
    p = {p.x+(1-scale)*pivot.x, p.y+(1-scale)*pivot.y, p.z+(1-scale)*pivot.z};
    return matrix;
}
const Palette* __fastcall renderPalette(void* mesh, void*) {
    const Palette* native = originalPalette(mesh);
    if ((!settings.bigHeads && MiniPlayer::scale == 1.f) || !native || !native->begin || native->begin == native->end)
        return native;
    const auto found = styleForPalette.find(native->begin[0]);
    if (found == styleForPalette.end()) return native;
    auto& style = *found->second;
    const bool mini = &style == &styles.back();
    if (!(mini ? MiniPlayer::scale != 1.f : settings.bigHeads) || native->end-native->begin != style.count ||
        GetTickCount()-style.seen > 350) return native;
    if (!style.ready) {
        const auto anchorPoint = [&](const ModelStyle::Anchor& anchor) {
            return transform(*native->begin[anchor.index], anchor.rest);
        };
        if (!native->begin[style.first.index] || !native->begin[style.second.index]) return native;
        const Vec a = anchorPoint(style.first), b = anchorPoint(style.second);
        const Vec pivot{(a.x+b.x)*.5f,(a.y+b.y)*.5f,(a.z+b.z)*.5f};
        if (!std::isfinite(pivot.x) || !std::isfinite(pivot.y) || !std::isfinite(pivot.z)) return native;
        for (int i = 0; i < style.count; ++i) {
            const Matrix* original = native->begin[i];
            if (!original) return native;
            style.pointers[i] = original;
            if (mini || i == style.first.index) {
                Matrix& output = mini ? miniPose[i] : style.changedHead;
                output = scaledMatrix(*original, pivot, mini ? MiniPlayer::scale : 1.85f);
                style.pointers[i] = &output;
            }
        }
        auto first = style.pointers.data();
        style.view = {native->allocator, first, first+style.count, first+style.count};
        style.ready = true;
        if (diagnostic) {
            static bool seenMini, seenHead;
            bool& reported = mini ? seenMini : seenHead;
            if (!reported) {
                char message[144];
                sprintf_s(message, "%s mesh drawn: %d bones, local pivot %.3f %.3f %.3f\r\n",
                    mini ? "Mini player" : "Large enemy head", style.count, pivot.x, pivot.y, pivot.z);
                log(message);
            }
            reported = true;
        }
    }
    return &style.view;
}
// The KF2 palette starts from each bone's inverse bind matrix. Solve for the mesh-space
// point it maps to zero, then the live palette maps that same point to the displayed joint.
bool bindOrigin(const Matrix& inverse, Vec& origin) {
    const auto cross = [](Vec a, Vec b) {
        return Vec{a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
    };
    const auto dot = [](Vec a, Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; };
    const auto& r = inverse.row;
    const Vec u=cross(r[1],r[2]), v=cross(r[2],r[0]), w=cross(r[0],r[1]);
    const float determinant = dot(r[0],u);
    if (!std::isfinite(determinant) || std::abs(determinant)<1e-6f) return false;
    origin = {-dot(r[3],u)/determinant,-dot(r[3],v)/determinant,-dot(r[3],w)/determinant};
    return std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z);
}
void styleModel(void* owner, ModelStyle& style, bool miniature, DWORD now) {
    void* anim = field<void*>(owner, 0x404);
    if (!anim || !field<void*>(anim, 0x11d)) return;
    const int count = at<CountBones>(kf2, 0x1d040)(anim);
    if (count < 1 || count > 256) return;
    const Matrix* key = at<BoneAt>(kf2, 0x1dab0)(anim, 0);
    if (style.key != key || style.animation != anim || style.count != count) {
        forgetStyle(style);
        const auto bind = field<const Matrix*>(anim, 0x12d);
        if (!key || !bind || field<const Matrix*>(anim, 0x131) - bind != count) return;
        void* skeleton = at<GetPointer>(kf2, 0x1ca90)(anim);
        if (!skeleton || vtable<CountBones>(skeleton, 0x64/4)(skeleton) != count) return;
        const auto boneAnchor = [&](const char* text, ModelStyle::Anchor& out) {
            LegacyString name{};
            strcpy_s(name.inlineText, text);
            name.length = static_cast<unsigned>(std::strlen(text));
            name.capacity = 15;
            void* bone = vtable<FindBone>(skeleton, 0xf8/4)(skeleton, &name);
            if (!bone) return false;
            const auto boneAt = vtable<ObjectAt>(skeleton, 0x68/4);
            for (int i = 0; i < count; ++i) {
                if (boneAt(skeleton, i) == bone) {
                    out.index = i;
                    return bindOrigin(bind[i], out.rest);
                }
            }
            return false;
        };
        if (!boneAnchor(miniature ? "Bip01 L Foot" : "Bip01 Head", style.first)) return;
        style.second = style.first;
        if (miniature && !boneAnchor("Bip01 R Foot", style.second)) return;
        style.key = key;
        style.animation = anim;
        style.count = count;
        styleForPalette[key] = &style;
    }
    style.seen = now;
    style.ready = false;
}

using RenderWeapon = void*(__thiscall*)(void*, bool, void*);
using SetPlacement = void(__thiscall*)(void*, const Matrix*);
RenderWeapon originalRenderWeapon;
struct WeaponPose { void* mesh{}; Matrix original{}, shown{}; };
std::array<WeaponPose, 2> heldPoses;
Vec weaponFootOffset{};

void __fastcall weaponBone(void* character, void*, const char* name, Matrix* pose) {
    at<BoneOffset>(gameObjects,0x38920)(character,name,pose);
    if (MiniPlayer::scale != 1.f && character == weaponOwner)
        pose->row[3] = MiniPlayer::scaledPoint(pose->row[3],weaponFootOffset);
}

void restoreHeldWeapons() {
    for (size_t i = 0; i < heldPoses.size(); ++i) {
        auto& pose = heldPoses[i];
        if (pose.mesh && playerHands[i] && field<void*>(playerHands[i], 0x12c) == pose.mesh &&
            !std::memcmp(&field<Matrix>(pose.mesh, 0x38), &pose.shown, sizeof(Matrix)))
            at<SetPlacement>(gameObjects, 0x4920)(pose.mesh, &pose.original);
        pose.mesh = nullptr;
    }
}

Vec updateMiniFeet(void* character) {
    const auto& style = styles.back();
    weaponOwner = nullptr;
    if (!style.key || style.animation != field<void*>(character, 0x404)) return playerPosition;
    Matrix left{}, right{};
    const auto offset = at<BoneOffset>(gameObjects, 0x38920);
    offset(character, "Bip01 L Foot", &left);
    offset(character, "Bip01 R Foot", &right);
    const auto a=left.row[3], b=right.row[3];
    weaponFootOffset = {(a.x+b.x)*.5f,(a.y+b.y)*.5f,(a.z+b.z)*.5f};
    weaponOwner = character;
    const Matrix& world = *at<GetTransform>(levelRuntime,0x1ab0)(static_cast<Byte*>(character)+0x30);
    return transform(world,weaponFootOffset);
}
void trackHands(void* character) {
    using WeaponSetAt = void*(__thiscall*)(void*, int);
    playerHands = {};
    if (weaponOwner != character) return;
    void* arsenal = at<GetPointer>(gameObjects, 0xd7d0)(character);
    if (!arsenal || !field<void*>(arsenal, 8)) return;
    for (unsigned i = 0; i < playerHands.size(); ++i)
        playerHands[i] = at<WeaponSetAt>(gameObjects, 0x79ac0)(arsenal, i);
}

void* __fastcall renderHeldWeapon(void* hand, void*, bool reflected, void* camera) {
    void* mesh = originalRenderWeapon(hand, reflected, camera);
    if (!mesh || MiniPlayer::scale == 1.f) return mesh;
    for (size_t i = 0; i < playerHands.size(); ++i) {
        if (hand != playerHands[i]) continue;
        auto& pose = heldPoses[i];
        pose.mesh = mesh;
        pose.original = field<Matrix>(mesh, 0x38);
        // The arsenal already uses the miniature hand position for aiming and firing.
        pose.shown = scaledMatrix(pose.original, pose.original.row[3], MiniPlayer::scale);
        at<SetPlacement>(gameObjects, 0x4920)(mesh, &pose.shown);
        if (diagnostic) {
            static bool reported;
            if (!reported) {
                const Vec grip = pose.shown.row[3];
                char message[180];
                sprintf_s(message, "Mini gun grip (%.3f %.3f %.3f), ground %.3f\r\n",
                    grip.x,grip.y,grip.z,playerPosition.y);
                log(message);
            }
            reported = true;
        }
        break;
    }
    return mesh;
}

template<class ProjectPoint>
void drawCharacterContours(void* character, ProjectPoint project, DWORD color) {
    using GetInt = int(__thiscall*)(void*);
    using GeometryAt = void*(__thiscall*)(void*, int);
    using GeometryBone = const char*(__thiscall*)(void*);
    using WriteTransform = void(__thiscall*)(void*, Matrix*);
    using LocalTransform = void(__thiscall*)(void*, Matrix*, int);

    // Same rigid body and validity checks as X_Character::visualizeShootingTargets.
    void* body = field<void*>(character, 0x1a8);
    if (!body || !vtable<GetBool>(body, 0x30 / 4)(body) || !vtable<GetBool>(body, 0x0c / 4)(body)) return;

    const int geometryCount = at<GetInt>(physics, 0x1090)(body);
    if (geometryCount <= 0 || geometryCount > Silhouette::maxParts) return;

    static std::array<Silhouette::Hull, Silhouette::maxParts> parts;
    std::array<Point, Silhouette::maxVertices> points;
    int partCount = 0;
    Matrix bodyWorld{};
    vtable<WriteTransform>(body, 0x38 / 4)(body, &bodyWorld);
    for (int index = 0; index < geometryCount; ++index) {
        void* geometry = at<GeometryAt>(physics, 0x1590)(body, index);
        if (!geometry) continue;
        // The projectile hit code uses this identifier to resolve the skin's shooting target.
        const char* bone = at<GeometryBone>(physics, 0x50e0)(geometry);
        if (!bone || _strnicmp(bone, "Bip01 ", 6) != 0) continue;
        const bool head = _stricmp(bone, "Bip01 Head") == 0;
        if (!settings.outline && !head) continue;
        const int count = at<GetInt>(physics, 0x4d20)(geometry);
        const Vec* vertices = at<GetVec>(physics, 0x4d10)(geometry);
        if (!vertices || count < 3 || count > Silhouette::maxVertices) continue;

        Matrix local{};
        at<LocalTransform>(physics, 0x1c20)(body, &local, index);
        int projected = 0;
        for (int vertex = 0; vertex < count; ++vertex) {
            const Vec world = transform(bodyWorld, transform(local, vertices[vertex]));
            if (project(world, points[projected])) ++projected;
        }
        auto& hull = parts[partCount];
        if (!Silhouette::makeHull(points.data(), projected, hull)) continue;
        if (settings.head && head) {
            for (int edge = 0; edge < hull.count; ++edge) addLine(hull.points[edge], hull.points[edge + 1], color);
            ++projectedHeads;
        }
        if (!settings.outline) return;
        ++partCount;
    }
    Silhouette::exterior(parts, partCount, [](Silhouette::Segment edge) { outlineEdges.push_back(edge); });
    if (diagnostic && partCount > 0) {
        static int largest;
        if (partCount > largest) {
            largest = partCount;
            char message[96];
            sprintf_s(message, "Enemy outline: %d projected hit volumes\r\n", partCount);
            log(message);
        }
    }
}

bool isDying(void* character) {
    return at<GetBool>(gameObjects, 0x55960)(static_cast<Byte*>(character) + 0x1e2);
}

float currentHealth(void* character) {
    return at<GetFloat>(gameObjects, 0xde10)(character);
}

bool canDrawTarget(void* character) {
    return at<GetBool>(gameObjects, 0xd790)(character) && field<Byte>(character, 0x580) &&
        !field<Byte>(character, 0x15d) && !field<Byte>(character, 0x15c) &&
        !isDying(character) && currentHealth(character) > 0.0f;
}

void clearTarget(Target& target, DWORD now) {
    if ((diagnostic || settings.confetti) && now - target.seen <= 350 &&
        (field<Byte>(target.id, 0x15c) || isDying(target.id) || currentHealth(target.id) <= 0.0f)) {
        if (settings.confetti && playerRecent(now))
            effects.fallen(target.feet, now);
        if (diagnostic && !field<Byte>(target.id, 0x15c)) log("ESP removed before the final dead flag\r\n");
    }
    target.id = nullptr;
}

void __fastcall destructCharacter(void* character, void*) {
    if (character == playerCharacter) {
        weaponOwner = nullptr;
        MiniPlayer::reset(character);
        restoreHeldWeapons();
        playerHands = {};
        forgetStyle(styles.back());
        playerCharacter = nullptr;
        playerSeen = 0;
    }
    for (auto& target : targets) {
        if (target.id == character) {
            forgetStyle(styles[&target-targets.data()]);
            target.id = nullptr;
            break;
        }
    }
    originalDestruct(character);
}

void maintainPlayerHealth(void* character) {
    const float hp = currentHealth(character);
    if (!(hp > 0) || isDying(character)) return;
    const float maximum = at<GetFloat>(gameObjects, 0xda20)(character); // X_Character::getMaximumHealth
    if (std::isfinite(maximum) && hp < maximum) {
        using SetHealth = void(__thiscall*)(void*, float);
        void* properties = at<GetPointer>(gameObjects, 0xdde0)(character);
        at<SetHealth>(gameObjects, 0x55c70)(properties, maximum);
    }
}

void maintainPlayerAmmo(void* character) {
    using GetInt = int(__thiscall*)(void*);
    using GetForWeapon = int(__thiscall*)(void*, int);
    using AddAmmo = void(__thiscall*)(void*, int, int);
    using Reload = void(__thiscall*)(void*);
    void* arsenal = at<GetPointer>(gameObjects, 0xd7d0)(character); // X_Character::getWeaponArsenal
    if (!arsenal || !at<GetBool>(gameObjects, 0x79980)(arsenal)) return; // hasActiveWeaponBeenSet
    void* weapon = at<GetPointer>(gameObjects, 0x79ce0)(arsenal); // getActiveWeaponSharedDB
    if (!weapon || at<GetInt>(sharedDb, 0x2fc60)(weapon) <= 0) return; // getClipSize
    const int weaponId = at<GetInt>(sharedDb, 0x2fc50)(weapon);
    // The RU campaign's weaponid.h assigns the firearms IDs 1 (Beretta) through 14 (Dragunov).
    if (weaponId < 1 || weaponId > 14) return;
    if (settings.infiniteAmmo) {
        const int capacity = at<GetInt>(sharedDb, 0x2fc70)(weapon); // getPocketSize
        const int total = at<GetForWeapon>(gameObjects, 0x7a5f0)(arsenal, weaponId); // getWeaponTotalAmmo
        if (total >= 0 && total < capacity) {
            at<AddAmmo>(gameObjects, 0x7a530)(arsenal, weaponId, capacity - total);
        }
    }
    if (settings.noReload && !at<GetBool>(gameObjects, 0x79f40)(arsenal) &&
        at<GetForWeapon>(gameObjects, 0xdf20)(character, weaponId) > 0) {
        // The arsenal transfers reserve rounds to the active gun(s) without starting an animation.
        at<Reload>(gameObjects, 0x79ec0)(arsenal);
    }
}

void __fastcall postPhysics(void* character, void*, const void* timeUpdate) {
    originalPost(character, timeUpdate);
    const DWORD now = GetTickCount();
    if (isPlayer(character)) {
        if (at<GetBool>(gameObjects, 0xd790)(character)) {
            playerSeen = now;
            if (playerCharacter && playerCharacter != character) MiniPlayer::reset(nullptr);
            playerCharacter = character;
            playerPosition = *at<GetVec>(gameObjects, 0xf7a0)(character);
            const float scale = settings.miniPlayer ? settings.playerPercent / 100.f : 1.f;
            if (scale != MiniPlayer::scale) {
                // Rebuild from the game's original hulls so repeated slider changes never compound.
                MiniPlayer::reset(character);
                restoreHeldWeapons();
                weaponOwner = nullptr;
                MiniPlayer::scale = scale;
            }
            if (scale != 1.f) {
                styleModel(character, styles.back(), true, now);
                MiniPlayer::update(character,updateMiniFeet(character));
            }
            if (settings.autoHeal) maintainPlayerHealth(character);
        }
        return;
    }

    Target* slot = nullptr;
    Target* expired = nullptr;
    for (auto& target : targets) {
        if (target.id == character) {
            slot = &target;
            break;
        }
        if (!expired && (!target.id || now - target.seen > 350)) expired = &target;
    }

    // Auto-aim eligibility is authored for each character skin and can be changed by the level.
    if ((!enemyEspActive() && !settings.confetti && !settings.bigHeads) ||
        !canDrawTarget(character) || !field<void*>(character, 0x404)) {
        if (slot) { forgetStyle(styles[slot-targets.data()]); clearTarget(*slot, now); }
        return;
    }
    if (!slot) slot = expired;
    if (!slot) return;
    slot->id = character;
    slot->seen = now;
    if (settings.bigHeads) styleModel(character, styles[slot-targets.data()], false, now);
    slot->feet = *at<GetVec>(gameObjects, 0xf7a0)(character);
    if (settings.boxes || settings.health) {
        at<HeadPosition>(gameObjects, 0x38e80)(character, &slot->head);
    }
    if (settings.skeleton) captureBones(character, *slot);
}

void __fastcall updateWeapons(void* character, void*, const void* timeUpdate, const Matrix* camera) {
    const bool preceding = playerWeaponUpdate;
    playerWeaponUpdate = isPlayer(character);
    if (playerWeaponUpdate && (heldPoses[0].mesh || heldPoses[1].mesh)) restoreHeldWeapons();
    if (playerWeaponUpdate && MiniPlayer::scale != 1.f) trackHands(character);
    originalWeapons(character, timeUpdate, camera);
    if (playerWeaponUpdate && (settings.noReload || settings.infiniteAmmo)) maintainPlayerAmmo(character);
    playerWeaponUpdate = preceding;
}

float __fastcall projectileAccuracy(void* projectile, void*) {
    using GetName = const LegacyString*(__thiscall*)(void*);
    const auto& name = *at<GetName>(sharedDb, 0x22220)(projectile);
    const bool playerBullet = name.length >= 7 &&
        _stricmp(name.text() + name.length - 7, "_player") == 0;
    const float original = originalAccuracy(projectile);
    if (playerBullet && diagnostic && shotCount++ < 16) {
        char message[160];
        sprintf_s(message, "Projectile %s: %.3f -> %.3f\r\n", name.text(), original,
                  settings.noSpread ? 0.0 : static_cast<double>(original));
        log(message);
    }
    return playerBullet && settings.noSpread ? 0.0f : original;
}

template<size_t index>
float __fastcall weaponShake(void* weapon, void*) {
    return playerWeaponUpdate && settings.noSpread ? 0.0f : originalShake[index](weapon);
}

void addLine(Point a, Point b, DWORD color) {
    if (lineVertices + 2 > lines.size()) return;
    lines[lineVertices++] = {a.x, a.y, 0.0f, 1.0f, color};
    lines[lineVertices++] = {b.x, b.y, 0.0f, 1.0f, color};
}

void addBarRect(float left, float top, float right, float bottom, DWORD color) {
    if (barVertices + 6 > healthVertices.size()) return;
    const Vertex a{left, top, 0, 1, color}, b{right, top, 0, 1, color};
    const Vertex c{left, bottom, 0, 1, color}, d{right, bottom, 0, 1, color};
    for (const auto& vertex : {a, b, c, c, b, d}) healthVertices[barVertices++] = vertex;
}

void drawHealthBar(float left, float top, float bottom, float aspectScale, float health) {
    const float barWidth = std::clamp((bottom - top) * 0.049f, 0.0025f, 0.0055f) * aspectScale;
    const float right = left - 0.003f * aspectScale;
    const float edge = right - barWidth;
    const float fillTop = bottom - (bottom - top) * health;
    const auto red = static_cast<DWORD>(235.0f - 170.0f * health);
    const auto green = static_cast<DWORD>(70.0f + 150.0f * health);
    const DWORD color = settings.enemyColor(EnemyEsp::health, 0xff00005au | (red << 16) | (green << 8));
    addBarRect(edge, top, right, bottom, 0xff1b1b22);
    addBarRect(edge, fillTop, right, bottom, color);
    ++projectedHealth;
}

bool withinEspDistance(const Vec& player, const Vec& target, float limitSquared) {
    if (limitSquared == 0.0f) return true;
    const float x = target.x - player.x;
    const float y = target.y - player.y;
    const float z = target.z - player.z;
    return x * x + y * y + z * z <= limitSquared;
}

template<class ProjectPoint> void projectPaper(ProjectPoint project, DWORD now);

void projectTargets(void* camera) {
    outlineEdges.clear();
    lineVertices = barVertices = projectedTargets = projectedBones = projectedHeads = projectedHealth = 0;
    itemMarkerCount = 0;
    projectedItems.fill(0);
    const DWORD now = GetTickCount();
    paperCount = 0;
    if ((!espActive() && !settings.confetti) || !playerRecent(now)) return;

    auto project = at<Project>(graphics, 0x15bd0);
    const float width = field<float>(camera, 0x20c);
    const float height = field<float>(camera, 0x210);
    if (width <= 0 || height <= 0) return;
    auto screenPoint = [&](const Vec& world, Point& out) {
        const Vec p = *project(camera, &world);
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
            p.z <= 0.0f || p.z > 16.0f) return false;
        out = {p.x / 640.0f, p.y / 480.0f};
        return std::abs(out.x) < 8 && std::abs(out.y) < 8;
    };

    if (itemEspActive() && itemsSeen && now - itemsSeen <= 350) {
        const float limit = static_cast<float>(espDistances[settings.itemDistance].meters);
        for (size_t index = 0; index < itemCount; ++index) {
            const auto& item = items[index];
            if (!itemEnabled(item.kind) || hasDetonated(item.explosive) ||
                !withinEspDistance(playerPosition, item.position, limit * limit)) continue;
            Point position;
            if (!screenPoint(item.position, position) || position.x <= 0 || position.x >= 1 ||
                position.y <= 0 || position.y >= 1) continue;
            itemMarkers[itemMarkerCount++] = {position, item.kind, item.icon, item.explosive};
            ++projectedItems[static_cast<size_t>(item.kind)];
        }
    }
    if (!enemyEspActive() && !settings.confetti) return;
    const DWORD base = espPalette[settings.baseColor];
    const DWORD boxColor = settings.enemyColor(EnemyEsp::box, base);
    const DWORD headColor = settings.enemyColor(EnemyEsp::head, base);
    const DWORD boneColor = settings.enemyColor(EnemyEsp::bones, base);
    const float limit = static_cast<float>(espDistances[settings.espDistance].meters);
    const float limitSquared = limit * limit;
    for (auto& target : targets) {
        if (!target.id || now - target.seen > 350) continue;
        // Projectiles can finish a target after the post-physics snapshot in the same frame.
        if (!canDrawTarget(target.id)) {
            forgetStyle(styles[&target-targets.data()]);
            clearTarget(target, now);
            continue;
        }
        if (!enemyEspActive() || !withinEspDistance(playerPosition, target.feet, limitSquared)) continue;
        if (settings.outline || settings.head) drawCharacterContours(target.id, screenPoint, headColor);
        Point head{}, feet{};
        if ((settings.boxes || settings.health) && screenPoint(target.head, head) && screenPoint(target.feet, feet)) {
            const float bodyHeight = feet.y - head.y;
            const float halfWidth = bodyHeight * 0.23f * height / width;
            const float left = (head.x + feet.x) / 2 - halfWidth;
            const float right = left + 2 * halfWidth;
            const float top = head.y - bodyHeight * 0.11f;
            if (bodyHeight >= 0.004f && right > 0 && left < 1 && feet.y > 0 && top < 1) {
                if (settings.boxes) {
                    ++projectedTargets;
                    addLine({left, top}, {right, top}, boxColor);
                    addLine({right, top}, {right, feet.y}, boxColor);
                    addLine({right, feet.y}, {left, feet.y}, boxColor);
                    addLine({left, feet.y}, {left, top}, boxColor);
                }
                if (settings.health) {
                    const float health = at<GetFloat>(gameObjects, 0xde20)(target.id);
                    if (std::isfinite(health) && health > 0.0f) {
                        drawHealthBar(left, top, feet.y, height / width, std::clamp(health, 0.0f, 1.0f));
                    }
                }
            }
        }
        if (!settings.skeleton) continue;
        for (size_t index = 1; index < boneCount; ++index) {
            const int parent = parents[index];
            const unsigned mask = (1u << index) | (1u << parent);
            if ((target.validBones & mask) != mask) continue;
            Point a, b;
            if (screenPoint(target.bones[index], a) && screenPoint(target.bones[parent], b)) {
                ++projectedBones;
                addLine(a, b, boneColor);
            }
        }
    }
    if (settings.confetti) projectPaper(screenPoint, now);
}

template<class ProjectPoint>
void projectPaper(ProjectPoint project, DWORD now) {
    paperCount = 0;
    for (const auto& burst : effects.bursts) {
        if (!burst.active || now - burst.start >= Arcade::burstDuration) continue;
        Point center{}, top{};
        Vec raised = burst.origin;
        raised.y += 1;
        if (!project(burst.origin, center) || !project(raised, top)) continue;
        const float size = std::clamp(std::abs(center.y - top.y)*.045f, .0014f, .008f);
        Arcade::particles(burst, now, [&](Vec world, float angle, DWORD color) {
            Point p{};
            if (project(world, p) && p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1)
                paper[paperCount++] = {p, size, angle, color};
        });
    }
}

struct IconEdge { int x1, y1, x2, y2; };

constexpr IconEdge healthIcon[] = {
    {-2,-7,2,-7}, {2,-7,2,-2}, {2,-2,7,-2}, {7,-2,7,2}, {7,2,2,2}, {2,2,2,7},
    {2,7,-2,7}, {-2,7,-2,2}, {-2,2,-7,2}, {-7,2,-7,-2}, {-7,-2,-2,-2}, {-2,-2,-2,-7},
};
constexpr IconEdge ammoIcon[] = {
    {-4,7,4,7}, {-4,7,-4,-2}, {4,7,4,-2}, {-4,-2,0,-8}, {0,-8,4,-2},
    {-4,-1,4,-1}, {-4,4,4,4},
};
constexpr IconEdge weaponIcon[] = {
    {-8,-5,8,-5}, {8,-5,8,0}, {8,0,1,0}, {1,0,-1,5}, {-1,5,-6,5},
    {-6,5,-4,0}, {-4,0,-8,0}, {-8,0,-8,-5}, {4,-5,4,-3}, {-4,0,1,0},
};
constexpr IconEdge explosionIcon[] = {
    {0,-8,2,-4}, {2,-4,6,-6}, {6,-6,5,-2}, {5,-2,8,0}, {8,0,5,2}, {5,2,6,6},
    {6,6,2,4}, {2,4,0,8}, {0,8,-2,4}, {-2,4,-6,6}, {-6,6,-5,2}, {-5,2,-8,0},
    {-8,0,-5,-2}, {-5,-2,-6,-6}, {-6,-6,-2,-4}, {-2,-4,0,-8},
};
constexpr IconEdge canisterIcon[] = {
    {-6,-4,-3,-4}, {-3,-4,-3,-8}, {-3,-8,4,-8}, {4,-8,4,-5}, {4,-5,7,-2}, {7,-2,7,7},
    {7,7,-6,7}, {-6,7,-6,-4}, {0,-5,3,-5}, {-3,-1,4,4}, {4,-1,-3,4},
};
constexpr IconEdge barrelIcon[] = {
    {-6,-6,6,-6}, {6,-6,7,6}, {7,6,5,8}, {5,8,-5,8}, {-5,8,-7,6}, {-7,6,-6,-6},
    {-6,-6,-4,-8}, {-4,-8,4,-8}, {4,-8,6,-6}, {-6,-2,6,-2}, {-7,4,7,4},
};
constexpr IconEdge cylinderIcon[] = {
    {-2,-8,2,-8}, {2,-8,2,-5}, {2,-5,5,-3}, {5,-3,5,6}, {5,6,3,8}, {3,8,-3,8},
    {-3,8,-5,6}, {-5,6,-5,-3}, {-5,-3,-2,-5}, {-2,-5,-2,-8}, {-5,2,5,2},
};
constexpr IconEdge crateIcon[] = {
    {-8,-6,8,-6}, {8,-6,8,6}, {8,6,-8,6}, {-8,6,-8,-6}, {-7,-5,7,5}, {7,-5,-7,5},
};
constexpr IconEdge tankIcon[] = {
    {-7,-5,7,-5}, {7,-5,9,-3}, {9,-3,9,3}, {9,3,7,5}, {7,5,-7,5}, {-7,5,-9,3},
    {-9,3,-9,-3}, {-9,-3,-7,-5}, {-4,5,-4,8}, {4,5,4,8}, {1,-5,1,-8}, {1,-8,5,-8},
};
constexpr IconEdge monitorIcon[] = {
    {-8,-7,8,-7}, {8,-7,8,4}, {8,4,-8,4}, {-8,4,-8,-7}, {0,4,0,7}, {-4,7,4,7},
    {-5,0,-2,-3}, {-2,-3,1,1}, {1,1,5,-2},
};
struct ItemIcon { const IconEdge* edges; size_t count; };
constexpr ItemIcon itemIcons[] = {
    {healthIcon, std::size(healthIcon)},
    {ammoIcon, std::size(ammoIcon)},
    {weaponIcon, std::size(weaponIcon)},
    {explosionIcon, std::size(explosionIcon)},
    {canisterIcon, std::size(canisterIcon)},
    {barrelIcon, std::size(barrelIcon)},
    {cylinderIcon, std::size(cylinderIcon)},
    {crateIcon, std::size(crateIcon)},
    {tankIcon, std::size(tankIcon)},
    {monitorIcon, std::size(monitorIcon)},
};
static_assert(std::size(itemIcons) == static_cast<size_t>(Icon::grenade));

struct WeaponVertex { float x, y, z, rhw; DWORD color; float u, v; };
std::array<WeaponVertex, itemCapacity * 6> weaponVertices;

void* weaponTexture(void* device) {
    using GetMap = void*(__fastcall*)();
    using ValidateMap = void(__thiscall*)(void*);
    using Ref = ULONG(WINAPI*)(void*);
    static void* texture = nullptr;
    static void* lastDevice = nullptr;
    static DWORD lastSearch = 0;
    if (device != lastDevice) {
        if (texture) vtable<Ref>(texture, 2)(texture);
        texture = nullptr;
        lastDevice = device;
        lastSearch = 0;
    }
    if (texture) return texture;
    const DWORD now = GetTickCount();
    if (lastSearch && now - lastSearch < 1000) return nullptr;
    lastSearch = now;

    const auto next = at<GetMap>(graphics, 0x255d0);
    for (void* map = at<GetMap>(graphics, 0x25140)(); map; map = next()) {
        const auto& name = field<LegacyString>(map, 0xb0);
        if (_stricmp(name.text(), "HUD: Weapon inventory") != 0) continue;
        void* driverMap = field<void*>(map, 4);
        if (!driverMap || !field<void*>(driverMap, 0x30)) {
            at<ValidateMap>(graphics, 0x25ce0)(map);
            driverMap = field<void*>(map, 4);
        }
        texture = driverMap ? field<void*>(driverMap, 0x30) : nullptr;
        if (texture) {
            vtable<Ref>(texture, 1)(texture);
            log("Weapon ESP uses the game's HUD texture\r\n");
        }
        return texture;
    }
    return nullptr;
}

unsigned drawItemIcons(const Viewport& viewport, bool useWeaponTexture) {
    const float scale = std::clamp(static_cast<float>(viewport.height) / 1000.0f, 0.8f, 1.6f)
                      * itemIconSizes[settings.itemIconSize].scale;
    unsigned weaponCount = 0;
    for (size_t index = 0; index < itemMarkerCount; ++index) {
        const auto& marker = itemMarkers[index];
        if (hasDetonated(marker.explosive)) continue;
        const float x = static_cast<float>(viewport.x) + marker.position.x * static_cast<float>(viewport.width);
        const float y = static_cast<float>(viewport.y) + marker.position.y * static_cast<float>(viewport.height);
        const DWORD tint = espPalette[settings.itemColors[static_cast<size_t>(marker.kind)]];
        const bool atlasIcon = marker.icon >= Icon::grenade;
        if (atlasIcon && useWeaponTexture) {
            const float left = x - 20 * scale, right = x + 20 * scale;
            const float top = y - 10 * scale, bottom = y + 10 * scale;
            const unsigned row = static_cast<unsigned>(marker.icon) - static_cast<unsigned>(Icon::grenade);
            const float v1 = row / 18.0f, v2 = (row + 1) / 18.0f;
            const WeaponVertex a{left, top, 0, 1, tint, 0, v1}, b{right, top, 0, 1, tint, 1, v1};
            const WeaponVertex c{left, bottom, 0, 1, tint, 0, v2}, d{right, bottom, 0, 1, tint, 1, v2};
            const WeaponVertex quad[] = {a, b, c, c, b, d};
            std::copy(std::begin(quad), std::end(quad), weaponVertices.begin() + weaponCount);
            weaponCount += 6;
            continue;
        }
        const auto& glyph = itemIcons[static_cast<size_t>(atlasIcon ? Icon::weapon : marker.icon)];
        for (size_t edge = 0; edge < glyph.count; ++edge) {
            const auto& v = glyph.edges[edge];
            addLine({x + v.x1 * scale, y + v.y1 * scale}, {x + v.x2 * scale, y + v.y2 * scale}, tint);
        }
    }
    return weaponCount;
}

void drawOutlines(void* device, const Viewport& viewport) {
    using Draw = HRESULT(WINAPI*)(void*, DWORD, UINT, const void*, UINT);
    const auto draw = vtable<Draw>(device, 72);
    const float pixel = std::clamp(float(viewport.height) / 1080.0f, 0.8f, 1.6f);
    const auto stroke = [&](float radius, DWORD color) {
        std::array<Vertex, 6 * 192> batch;
        unsigned count = 0;
        for (const auto& edge : outlineEdges) {
            const float dx = (edge.b.x - edge.a.x) * viewport.width;
            const float dy = (edge.b.y - edge.a.y) * viewport.height;
            const float length = std::sqrt(dx * dx + dy * dy);
            if (length < 0.01f) continue;
            const float tx = dx * radius / length, ty = dy * radius / length;
            const float ax = viewport.x + edge.a.x * viewport.width - tx;
            const float ay = viewport.y + edge.a.y * viewport.height - ty;
            const float bx = viewport.x + edge.b.x * viewport.width + tx;
            const float by = viewport.y + edge.b.y * viewport.height + ty;
            const Vertex a{ax - ty, ay + tx, 0, 1, color}, b{ax + ty, ay - tx, 0, 1, color};
            const Vertex c{bx - ty, by + tx, 0, 1, color}, d{bx + ty, by - tx, 0, 1, color};
            for (const auto& vertex : {a, b, c, c, b, d}) batch[count++] = vertex;
            if (count == batch.size()) {
                draw(device, 4, count / 3, batch.data(), sizeof(Vertex));
                count = 0;
            }
        }
        if (count) draw(device, 4, count / 3, batch.data(), sizeof(Vertex));
    };
    stroke(1.65f * pixel, 0xff191b20);
    stroke(0.9f * pixel, settings.enemyColor(EnemyEsp::outline, espPalette[settings.baseColor]));
}

void drawWeaponIcons(void* device, void* atlas, unsigned weaponCount) {
    using State = HRESULT(WINAPI*)(void*, DWORD);
    using StateValue = HRESULT(WINAPI*)(void*, DWORD, DWORD);
    using Stage = HRESULT(WINAPI*)(void*, DWORD, DWORD, DWORD);
    using SetTexture = HRESULT(WINAPI*)(void*, DWORD, void*);
    using Draw = HRESULT(WINAPI*)(void*, DWORD, UINT, const void*, UINT);
    const auto stage = vtable<Stage>(device, 63);
    const auto renderState = vtable<StateValue>(device, 50);
    vtable<State>(device, 76)(device, 0x144); // D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1
    vtable<SetTexture>(device, 61)(device, 0, atlas);
    stage(device, 0, 1, 4); // COLOROP = MODULATE
    stage(device, 0, 2, 2); // COLORARG1 = TEXTURE
    stage(device, 0, 3, 0); // COLORARG2 = DIFFUSE
    stage(device, 0, 5, 2); // ALPHAARG1 = TEXTURE
    stage(device, 0, 11, 0); // TEXCOORDINDEX
    stage(device, 0, 13, 3); // ADDRESSU = CLAMP
    stage(device, 0, 14, 3); // ADDRESSV = CLAMP
    stage(device, 0, 16, 2); // MAGFILTER = LINEAR
    stage(device, 0, 17, 2); // MINFILTER = LINEAR
    stage(device, 0, 24, 0); // TEXTURETRANSFORMFLAGS = DISABLE
    renderState(device, 19, 5); // D3DBLEND_SRCALPHA
    renderState(device, 20, 6); // D3DBLEND_INVSRCALPHA
    renderState(device, 171, 1); // D3DBLENDOP_ADD
    renderState(device, 27, 1);
    vtable<Draw>(device, 72)(device, 4, weaponCount / 3, weaponVertices.data(), sizeof(WeaponVertex));
    renderState(device, 27, 0);
    stage(device, 0, 1, 2); // COLOROP = SELECTARG1
}

void drawPaper(void* device, const Viewport& vp) {
    using Draw = HRESULT(WINAPI*)(void*, DWORD, UINT, const void*, UINT);
    static std::vector<Vertex> batch;
    batch.clear();
    batch.reserve(Arcade::burstLimit*Arcade::piecesPerBurst*6);
    const auto quad = [&](Point a, Point b, Point c, Point d, DWORD color) {
        for (auto p : {a,b,c,c,b,d}) batch.push_back({p.x, p.y, 0, 1, color});
    };
    const auto strip = [&](float x, float y, float length, float halfWidth, float angle, DWORD color) {
        const float cosine = std::cos(angle), sine = std::sin(angle);
        const float dx = cosine*length, dy = sine*length, sx = -sine*halfWidth, sy = cosine*halfWidth;
        quad({x-dx-sx,y-dy-sy}, {x+dx-sx,y+dy-sy}, {x-dx+sx,y-dy+sy}, {x+dx+sx,y+dy+sy}, color);
    };
    for (unsigned i = 0; i < paperCount; ++i) {
        const auto& piece = paper[i];
        const float size = vp.height * piece.size;
        strip(vp.x + vp.width*piece.position.x, vp.y + vp.height*piece.position.y,
              size, size*.39f, piece.angle, piece.color);
    }
    if (!batch.empty())
        vtable<Draw>(device, 72)(device, 4, static_cast<UINT>(batch.size()/3), batch.data(), sizeof(Vertex));
}

void drawOverlay(void* device, unsigned width, unsigned height) {
    using Call = HRESULT(WINAPI*)(void*);
    using State = HRESULT(WINAPI*)(void*, DWORD);
    using StateValue = HRESULT(WINAPI*)(void*, DWORD, DWORD);
    using Stage = HRESULT(WINAPI*)(void*, DWORD, DWORD, DWORD);
    using SetTexture = HRESULT(WINAPI*)(void*, DWORD, void*);
    using GetViewport = HRESULT(WINAPI*)(void*, Viewport*);
    using SetViewport = HRESULT(WINAPI*)(void*, const Viewport*);
    using CreateState = HRESULT(WINAPI*)(void*, DWORD, DWORD*);
    using Draw = HRESULT(WINAPI*)(void*, DWORD, UINT, const void*, UINT);

    Viewport vp{};
    if (FAILED(vtable<GetViewport>(device, 41)(device, &vp))) return;
    const Viewport full{0, 0, width, height, 0.0f, 1.0f};
    DWORD saved = 0;
    if (FAILED(vtable<CreateState>(device, 57)(device, 1, &saved))) return; // D3DSBT_ALL
    if (SUCCEEDED(vtable<Call>(device, 34)(device))) {
        const DWORD now = GetTickCount();
        const bool hasEffects = showsEffects(now);
        const auto overlayViewport = menuOpen || itemMarkerCount || hasEffects ? full : vp;
        vtable<SetViewport>(device, 40)(device, &overlayViewport);
        auto renderState = vtable<StateValue>(device, 50);
        auto stage = vtable<Stage>(device, 63);
        // Draw transformed diffuse lines in screen space, after the room meshes.
        renderState(device, 7, 0);   // D3DRS_ZENABLE
        renderState(device, 14, 0);  // D3DRS_ZWRITEENABLE
        renderState(device, 15, 0);  // D3DRS_ALPHATESTENABLE
        renderState(device, 27, 0);  // D3DRS_ALPHABLENDENABLE
        renderState(device, 28, 0);  // D3DRS_FOGENABLE
        renderState(device, 22, 1);  // D3DRS_CULLMODE = D3DCULL_NONE
        renderState(device, 137, 0); // D3DRS_LIGHTING
        renderState(device, 168, 15);// D3DRS_COLORWRITEENABLE
        vtable<State>(device, 76)(device, 0x44); // D3DFVF_XYZRHW | D3DFVF_DIFFUSE
        vtable<State>(device, 88)(device, 0);
        vtable<SetTexture>(device, 61)(device, 0, nullptr);
        stage(device, 0, 1, 2); // COLOROP = SELECTARG1
        stage(device, 0, 2, 0); // COLORARG1 = DIFFUSE
        stage(device, 0, 4, 2); // ALPHAOP = SELECTARG1
        stage(device, 0, 5, 0); // ALPHAARG1 = DIFFUSE
        stage(device, 1, 1, 1); // COLOROP = DISABLE
        if (hasEffects) {
            renderState(device, 27, 1); // ALPHABLENDENABLE
            renderState(device, 19, 5); // SRCALPHA
            renderState(device, 20, 6); // INVSRCALPHA
            renderState(device, 171, 1); // BLENDOP_ADD
            drawPaper(device, vp);
            renderState(device, 27, 0);
        }
        if (settings.outline && !outlineEdges.empty()) drawOutlines(device, vp);
        const auto toViewport = [&vp](Vertex* vertices, unsigned count) {
            for (unsigned index = 0; index < count; ++index) {
                vertices[index].x = static_cast<float>(vp.x) + vertices[index].x * static_cast<float>(vp.width);
                vertices[index].y = static_cast<float>(vp.y) + vertices[index].y * static_cast<float>(vp.height);
            }
        };
        toViewport(lines.data(), lineVertices);
        toViewport(healthVertices.data(), barVertices);
        void* atlas = projectedItems[static_cast<size_t>(ItemKind::weapon)] ? weaponTexture(device) : nullptr;
        const unsigned weaponCount = drawItemIcons(full, atlas != nullptr);
        const auto barStatus = barVertices ? vtable<Draw>(device, 72)(
            device, 4, barVertices / 3, healthVertices.data(), sizeof(Vertex)) : S_OK;
        const auto status = lineVertices ?
            vtable<Draw>(device, 72)(device, 2, lineVertices / 2, lines.data(), sizeof(Vertex)) : S_OK;
        if (weaponCount) drawWeaponIcons(device, atlas, weaponCount);
        if (menuOpen) {
            const float scale = std::clamp(static_cast<float>(height) / 750.0f, 0.65f, 1.4f);
            const float x = (static_cast<float>(width) - AssistPanel::width * scale) * 0.5f;
            const float y = (static_cast<float>(height) - AssistPanel::height * scale) * 0.30f;
            const auto menuResult = panel.draw(device, x, y, scale, menuTab, menuRow, settings);
            const float cx = x + menuCursor.x * scale, cy = y + menuCursor.y * scale;
            const auto cursorTriangle = [&](float size, DWORD color) {
                const Vertex vertices[] = {{cx, cy, 0, 1, color}, {cx + 6 * size, cy + 18 * size, 0, 1, color},
                    {cx + 14 * size, cy + 11 * size, 0, 1, color}};
                vtable<Draw>(device, 72)(device, 4, 1, vertices, sizeof(Vertex));
            };
            vtable<State>(device, 76)(device, 0x44);
            vtable<SetTexture>(device, 61)(device, 0, nullptr);
            stage(device, 0, 2, 0);
            stage(device, 0, 5, 0);
            cursorTriangle(scale * 1.18f, 0xff16191c);
            cursorTriangle(scale, 0xffe9fcfa);
            if (diagnostic) {
                static HRESULT last = E_PENDING;
                if (menuResult != last) {
                    char message[140];
                    sprintf_s(message, "Menu draw: hr=%08lX, drawable %ux%u\r\n", menuResult, width, height);
                    log(message);
                    last = menuResult;
                }
            }
        }
        if (diagnostic) {
            static std::array<unsigned, 4> lastItems{};
            static unsigned reports;
            if (projectedItems != lastItems && reports++ < 40) {
                char message[160];
                sprintf_s(message, "Item ESP: %u health, %u ammo, %u weapons, %u explosives\r\n",
                          projectedItems[0], projectedItems[1], projectedItems[2], projectedItems[3]);
                log(message);
                lastItems = projectedItems;
            }
        }
        if (diagnostic) {
            static unsigned lastCount, lastBones, lastHeads, lastHealth, reports;
            if ((lastCount != projectedTargets || lastBones != projectedBones || lastHeads != projectedHeads ||
                 lastHealth != projectedHealth) &&
                reports++ < 30) {
                char message[180];
                sprintf_s(message, "ESP: %u boxes, %u bone segments, %u heads, %u health bars, %ux%u, hr=%08lX/%08lX\r\n",
                          projectedTargets, projectedBones, projectedHeads, projectedHealth, vp.width, vp.height,
                          status, barStatus);
                log(message);
                lastCount = projectedTargets;
                lastBones = projectedBones;
                lastHeads = projectedHeads;
                lastHealth = projectedHealth;
            }
        }
        vtable<Call>(device, 35)(device);
        vtable<State>(device, 54)(device, saved);
        vtable<SetViewport>(device, 40)(device, &vp);
    }
    vtable<State>(device, 56)(device, saved);
}

void setRangeFromCursor(int row, float x) {
    const int step = AssistPanel::rangeStepAt(row, x);
    if (row == AssistPanel::playerScaleRow) {
        if (settings.playerPercent != step) {
            settings.playerPercent = step;
            writeSetting(profilePath, L"PlayerScalePercent", step);
            panel.invalidate();
        }
        return;
    }
    const bool enemies = row == AssistPanel::enemyRangeRow;
    int& current = enemies ? settings.espDistance : settings.itemDistance;
    if (step == current) return;
    current = step;
    writeSetting(profilePath, enemies ? L"ESPDistance" : L"ESPItemDistance", step);
    panel.invalidate();
    if (diagnostic) {
        char message[90];
        sprintf_s(message, "%s ESP distance: %d m (0 = whole map)\r\n",
                  enemies ? "Enemy" : "Item", espDistances[step].meters);
        log(message);
    }
}

void changeMenuRow(int row, float x) {
    if (row == AssistPanel::baseColorRow) {
        const int swatch = AssistPanel::swatchAt(x);
        if (swatch >= 0 && swatch != settings.baseColor) {
            settings.baseColor = swatch;
            writeSetting(profilePath, L"BaseEnemyColor", swatch);
            panel.invalidate();
        }
        return;
    }
    const bool enemy = AssistPanel::enemyColorRow(row);
    if ((enemy && x >= AssistPanel::autoLeft) || (AssistPanel::categoryRow(row) && x >= AssistPanel::paletteLeft)) {
        if (x >= AssistPanel::paletteRight) return;
        const int swatch = x < AssistPanel::paletteLeft ? EnemyEsp::automatic : AssistPanel::swatchAt(x);
        const int index = enemy ? row : row - AssistPanel::painkillerRow;
        int& choice = enemy ? settings.enemyColors[index] : settings.itemColors[index];
        if (choice != swatch) {
            choice = swatch;
            writeSetting(profilePath, enemy ? EnemyEsp::colorKeys[index] : itemColorKeys[index], choice);
            panel.invalidate();
        }
        return;
    }
    const auto toggle = [](bool& enabled, const wchar_t* name) {
        enabled = !enabled;
        writeSetting(profilePath, name, enabled);
    };
    switch (row) {
    case EnemyEsp::outline: toggle(settings.outline, L"ESPOutline"); break;
    case AssistPanel::painkillerRow: toggle(settings.painkillers, L"ESPPainkillers"); break;
    case AssistPanel::ammoRow: toggle(settings.ammo, L"ESPAmmo"); break;
    case AssistPanel::weaponRow: toggle(settings.weapons, L"ESPWeapons"); break;
    case AssistPanel::explosiveRow: toggle(settings.explosives, L"ESPExplosives"); break;
    case AssistPanel::noReloadRow: toggle(settings.noReload, L"NoReload"); break;
    case AssistPanel::infiniteAmmoRow: toggle(settings.infiniteAmmo, L"InfiniteAmmo"); break;
    case AssistPanel::autoHealRow: toggle(settings.autoHeal, L"AutoHeal"); break;
    case AssistPanel::confettiRow:
        toggle(settings.confetti, L"Confetti");
        effects.bursts = {};
        paperCount = 0;
        break;
    case AssistPanel::bigHeadsRow: toggle(settings.bigHeads, L"BigHeads"); break;
    case AssistPanel::miniPlayerRow:
        toggle(settings.miniPlayer, L"MiniPlayer");
        if (!settings.miniPlayer) {
            MiniPlayer::reset(playerCharacter);
            restoreHeldWeapons();
        }
        break;
    case AssistPanel::iconSizeRow:
        settings.itemIconSize = (settings.itemIconSize + 1) % static_cast<int>(std::size(itemIconSizes));
        writeSetting(profilePath, L"ItemIconSize", settings.itemIconSize);
        break;
    case EnemyEsp::box:
        settings.boxes = !settings.boxes;
        writeSetting(profilePath, L"ESPBoxes", settings.boxes);
        log(settings.boxes ? "Boxes on\r\n" : "Boxes off\r\n");
        break;
    case EnemyEsp::bones:
        settings.skeleton = !settings.skeleton;
        writeSetting(profilePath, L"ESPSkeleton", settings.skeleton);
        log(settings.skeleton ? "Skeleton on\r\n" : "Skeleton off\r\n");
        break;
    case EnemyEsp::head:
        settings.head = !settings.head;
        writeSetting(profilePath, L"ESPHead", settings.head);
        log(settings.head ? "Head marker on\r\n" : "Head marker off\r\n");
        break;
    case AssistPanel::spreadRow:
        settings.noSpread = !settings.noSpread;
        writeSetting(profilePath, L"NoSpread", settings.noSpread);
        log(settings.noSpread ? "No spread on\r\n" : "No spread off\r\n");
        break;
    case EnemyEsp::health:
        settings.health = !settings.health;
        writeSetting(profilePath, L"ESPHealth", settings.health);
        break;
    }
    panel.invalidate();
}

void __fastcall updateMouse(void* mouse, void*, float delta) {
    if (!menuOpen) {
        originalMouseUpdate(mouse, delta);
        return;
    }

    // Read DirectInput normally, then keep its movement and clicks out of the gameplay state.
    auto* memory = static_cast<Byte*>(mouse);
    Byte position[40];
    std::memcpy(position, memory + 91, sizeof(position));
    originalMouseUpdate(mouse, delta);
    const LONG x = field<LONG>(mouse, 9), y = field<LONG>(mouse, 13);
    const bool button = (memory[21] & 0x80) != 0;
    if (x || y) {
        menuCursor.x = std::clamp(menuCursor.x + static_cast<float>(x), 0.0f, float(AssistPanel::width - 1));
        menuCursor.y = std::clamp(menuCursor.y + static_cast<float>(y), 0.0f, float(AssistPanel::height - 1));
        const int hover = AssistPanel::hitRow(menuTab, menuCursor.x, menuCursor.y);
        if (draggedRangeRow < 0 && menuRow != hover) {
            menuRow = hover;
            panel.invalidate();
        }
    }
    mouseClicked |= button && !mouseDown;
    mouseDown = button;

    std::memset(memory + 9, 0, 20);
    std::memcpy(memory + 91, position, sizeof(position));
    // The input code derives relative motion from pairs of current and previous coordinates.
    std::memcpy(memory + 99, memory + 91, 8);
    std::memcpy(memory + 115, memory + 107, 8);
    std::memcpy(memory + 127, memory + 123, 4);
    auto* buttons = field<Byte*>(mouse, 73);
    const int count = std::clamp(field<int>(mouse, 45), 0, 8);
    if (buttons) {
        for (int index = 0; index < count; ++index) {
            std::memset(buttons + index * 15, 0, 4);
            std::memset(buttons + index * 15 + 8, 0, 2);
        }
    }
}

void updateMenu() {
    DWORD foregroundPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
    if (foregroundPid != GetCurrentProcessId()) {
        insertWasDown = false;
        mouseClicked = false;
        draggedRangeRow = -1;
        return;
    }
    const bool insertDown = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
    const bool toggle = insertDown && !insertWasDown;
    insertWasDown = insertDown;
    if (toggle) {
        menuOpen = !menuOpen;
        mouseClicked = false;
        draggedRangeRow = -1;
        mouseDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (menuOpen) {
            settings = readSettings(profilePath);
            menuRow = AssistPanel::hitRow(menuTab, menuCursor.x, menuCursor.y);
            panel.invalidate();
        } else {
            panel.clear();
        }
        log(menuOpen ? "Menu open\r\n" : "Menu closed\r\n");
    }
    if (!menuOpen) return;
    if (mouseClicked) {
        mouseClicked = false;
        if (AssistPanel::overTabs(menuCursor.x, menuCursor.y)) {
            menuTab = AssistPanel::tabAt(menuCursor.x);
            menuRow = -1;
            draggedRangeRow = -1;
            panel.invalidate();
            log("Menu tab selected\r\n");
            return;
        }
        const int row = AssistPanel::hitRow(menuTab, menuCursor.x, menuCursor.y);
        if (AssistPanel::isRangeRow(row)) {
            menuRow = row;
            panel.invalidate();
            if (menuCursor.y >= AssistPanel::rangeTrack(row) - 15) {
                draggedRangeRow = row;
                setRangeFromCursor(row, menuCursor.x);
            }
        } else if (row >= 0) {
            changeMenuRow(row, menuCursor.x);
        }
    }
    if (draggedRangeRow >= 0) {
        if (mouseDown) setRangeFromCursor(draggedRangeRow, menuCursor.x);
        else draggedRangeRow = -1;
    }
}

void __fastcall swapBuffer(void* driver, void*, const RECT* rect) {
    if (heldPoses[0].mesh || heldPoses[1].mesh) restoreHeldWeapons();
    const HMODULE driverModule = GetModuleHandleW(L"e2_d3d8_driver_mfc.dll");
    if (driverModule && vtable<SwapBuffer>(driver, 0x58 / 4) == at<SwapBuffer>(driverModule, 0x1ff60)) {
        updateMenu();
        if (void* device = field<void*>(driver, 0x100)) {
            const unsigned width = field<unsigned>(driver, 4);
            const unsigned height = field<unsigned>(driver, 8);
            if (diagnostic) {
                static unsigned lastWidth, lastHeight;
                if (width != lastWidth || height != lastHeight) {
                    char message[120];
                    sprintf_s(message, "Direct3D drawable: %ux%u\r\n", width, height);
                    log(message);
                    lastWidth = width;
                    lastHeight = height;
                }
            }
            const bool drawEsp = espActive() && (lineVertices || barVertices || itemMarkerCount || !outlineEdges.empty());
            if (width && height && (menuOpen || drawEsp || showsEffects(GetTickCount()))) {
                if (!espActive()) {
                    lineVertices = barVertices = 0;
                    itemMarkerCount = 0;
                }
                drawOverlay(device, width, height);
            }
        }
    }
    lineVertices = barVertices = 0;
    outlineEdges.clear();
    itemMarkerCount = 0;
    paperCount = 0;
    originalSwap(driver, rect);
}

bool writeMemory(void* address, const void* bytes, SIZE_T size) {
    DWORD previous;
    if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &previous)) return false;
    std::memcpy(address, bytes, size);
    FlushInstructionCache(GetCurrentProcess(), address, size);
    DWORD unused;
    VirtualProtect(address, size, previous, &unused);
    return true;
}

template<size_t Size, class Function, class Hook>
bool installJump(Byte* entry, const Byte (&prefix)[Size], Function& original, Hook replace) {
    static_assert(Size >= 5);
    if (std::memcmp(entry, prefix, Size)) return false;
    constexpr size_t trampolineSize = Size + 5;
    auto* trampoline = static_cast<Byte*>(VirtualAlloc(nullptr, trampolineSize, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE));
    if (!trampoline) return false;
    auto jump = [](Byte* from, std::uintptr_t target, Byte* bytes) {
        bytes[0] = 0xe9;
        const auto relative = static_cast<DWORD>(target - reinterpret_cast<std::uintptr_t>(from + 5));
        std::memcpy(bytes + 1, &relative, sizeof(relative));
    };
    std::memcpy(trampoline, prefix, Size);
    jump(trampoline + Size, reinterpret_cast<std::uintptr_t>(entry + Size), trampoline + Size);
    DWORD prior;
    if (!VirtualProtect(trampoline, trampolineSize, PAGE_EXECUTE_READ, &prior)) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), trampoline, trampolineSize);
    Byte patch[Size];
    std::memset(patch, 0x90, Size);
    jump(entry, reinterpret_cast<std::uintptr_t>(replace), patch);
    original = reinterpret_cast<Function>(trampoline);
    if (writeMemory(entry, patch, Size)) return true;
    original = nullptr;
    VirtualFree(trampoline, 0, MEM_RELEASE);
    return false;
}

bool installRuntimeHooks() {
    auto* destruct = at<Byte*>(gameObjects, 0x40e00);
    constexpr Byte destructPrefix[] = {0x55, 0x8b, 0xe9, 0x8a, 0x85, 0x08, 0x01, 0, 0};
    auto* updateItems = at<Byte*>(gameObjects, 0xeb5d0);
    constexpr Byte itemPrefix[] = {0x51, 0x56, 0x57, 0x8b, 0xf9};
    constexpr Byte swapPrefix[] = {0x55, 0x8b, 0xec, 0x6a, 0xff};
    if (!installJump(destruct, destructPrefix, originalDestruct, &destructCharacter)) return false;
    if (installJump(updateItems, itemPrefix, originalItemUpdate, &captureLevelItems)) {
        if (installJump(at<Byte*>(graphics, 0x2ce00), swapPrefix, originalSwap, &swapBuffer)) {
            log("Direct3D overlay installed\r\n");
            return true;
        }
        writeMemory(updateItems, itemPrefix, sizeof(itemPrefix));
    }
    writeMemory(destruct, destructPrefix, sizeof(destructPrefix));
    return false;
}

void* __fastcall firstScene(void* self, void*) {
    void* scene = originalFirstScene(self);
    if (originalSwap && scene) {
        void* camera = at<GetPointer>(gameObjects, 0x4260)(self);
        if (camera) projectTargets(camera);
    }
    return scene;
}

struct ImportChange {
    void* slot;
    void* original;
    void* replacement;
};
// These three RU call sites request the two weapon grips and the line-of-fire bone.
// Redirect only their relative operands. Level scripting and other bones use the native poses.
ImportChange miniGunBoneCall(size_t offset) {
    auto* entry = at<Byte*>(gameObjects,offset);
    const auto next = reinterpret_cast<std::uintptr_t>(entry+5);
    return {entry+1, reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(at<void*>(gameObjects,0x38920))-next),
            reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(&weaponBone)-next)};
}
template<class Function, class Hook>
ImportChange change(HMODULE module, size_t offset, Function& original, Hook replacement) {
    auto** slot = at<void**>(module, offset);
    original = reinterpret_cast<Function>(*slot);
    return {slot, *slot, reinterpret_cast<void*>(replacement)};
}
}

extern "C" DWORD WINAPI Initialize(void* options) {
    static bool initialized;
    if (initialized) return 1;
    const HMODULE exe = GetModuleHandleW(nullptr);
    gameObjects = GetModuleHandleW(L"X_GameObjectsMFC.dll");
    graphics = GetModuleHandleW(L"e2mfc.dll");
    levelRuntime = GetModuleHandleW(L"X_LevelRuntimeMFC.dll");
    sharedDb = GetModuleHandleW(L"X_SharedDBMFC.dll");
    kf2 = GetModuleHandleW(L"KF2MFC.dll");
    physics = GetModuleHandleW(L"X_PhysicalSimulationMFC.dll");
    messages = GetModuleHandleW(L"X_MessageMFC.dll");
    if (!gameObjects || !graphics || !levelRuntime || !sharedDb || !kf2 || !physics || !messages) return 0;
    diagnostic = options != nullptr;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&Initialize), &module) ||
        !siblingPath(module, L"MP2Assist.ini", profilePath)) return 0;
    if (diagnostic) siblingPath(module, L"MP2Assist.log", logFile);
    settings = readSettings(profilePath);

    const auto input = GetModuleHandleW(L"X_Inputmfc.dll");
    if (!input || *at<void**>(input, 0xa94c) != at<void*>(input, 0x6cf0) ||
        *at<void**>(gameObjects, 0x1218b0) != at<void*>(gameObjects, 0x98a00) ||
        *at<void**>(gameObjects, 0x1218bc) != at<void*>(gameObjects, 0x992f0) ||
        *at<void**>(gameObjects, 0x1218d0) != at<void*>(gameObjects, 0x98680)) return 0;
    const auto driver = GetModuleHandleW(L"e2_d3d8_driver_mfc.dll");
    if (!driver || *at<void**>(driver, 0x5838c) != at<void*>(graphics, 0x63e0) ||
        *at<void**>(gameObjects, 0x120aa0) != at<void*>(gameObjects, 0x7d900)) return 0;
    if (*at<void**>(gameObjects, 0x11aa5c) != at<void*>(physics, 0xf3f0) ||
        *at<void**>(gameObjects, 0x11e72c) != at<void*>(gameObjects, 0xda90) ||
        *at<void**>(gameObjects, 0x11e730) != at<void*>(gameObjects, 0xdaa0) ||
        *at<void**>(gameObjects, 0x11e734) != at<void*>(gameObjects, 0xdab0)) return 0;
    const ImportChange changes[] = {
        miniGunBoneCall(0x45167), miniGunBoneCall(0x4518d), miniGunBoneCall(0x38d9a),
        change(gameObjects, 0x11aa5c, MiniPlayer::originalBone, &MiniPlayer::updateBone),
        change(gameObjects, 0x11e72c, MiniPlayer::originalCamera[0], &MiniPlayer::cameraPoint<0>),
        change(gameObjects, 0x11e730, MiniPlayer::originalCamera[1], &MiniPlayer::cameraPoint<1>),
        change(gameObjects, 0x11e734, MiniPlayer::originalCamera[2], &MiniPlayer::cameraPoint<2>),
        change(driver, 0x5838c, originalPalette, &renderPalette),
        change(gameObjects, 0x120aa0, originalRenderWeapon, &renderHeldWeapon),
        change(input, 0xa94c, originalMouseUpdate, &updateMouse),
        change(exe, 0xe4a30, originalPost, &postPhysics),
        change(exe, 0xe4a34, originalWeapons, &updateWeapons),
        change(exe, 0xe4ab8, originalFirstScene, &firstScene),
        change(gameObjects, 0x11ade0, originalAccuracy, &projectileAccuracy),
        change(gameObjects, 0x11acf4, originalShake[0], &weaponShake<0>),
        change(gameObjects, 0x11acf8, originalShake[1], &weaponShake<1>),
        change(gameObjects, 0x11ad00, originalShake[2], &weaponShake<2>),
        change(gameObjects, 0x11ad04, originalShake[3], &weaponShake<3>),
        change(gameObjects, 0x1218b0, originalProjectileUnload, &unloadLevelProjectiles),
        change(gameObjects, 0x1218bc, originalProjectileLoad, &loadLevelProjectiles),
        change(gameObjects, 0x1218d0, originalLevelProjectile, &createLevelProjectile),
    };
    size_t applied = 0;
    while (applied < std::size(changes)) {
        const auto& patch = changes[applied];
        if (std::memcmp(patch.slot, &patch.original, sizeof(void*)) ||
            !writeMemory(patch.slot, &patch.replacement, sizeof(void*))) break;
        ++applied;
    }
    if (applied != std::size(changes) || !installRuntimeHooks()) {
        while (applied) {
            const auto& patch = changes[--applied];
            writeMemory(patch.slot, &patch.original, sizeof(void*));
        }
        return 0;
    }
    initialized = true;
    log("Max Payne 2 Assist initialized\r\n");
    return 1;
}
