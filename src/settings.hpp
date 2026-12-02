#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <iterator>

struct EspDistance { int meters; const wchar_t* label; };
inline constexpr EspDistance espDistances[] = {
    {5, L"5 м"}, {10, L"10 м"}, {20, L"20 м"}, {30, L"30 м"},
    {50, L"50 м"}, {70, L"70 м"}, {100, L"100 м"}, {0, L"Вся карта"},
};
inline constexpr int lastEspDistance = static_cast<int>(sizeof(espDistances) / sizeof(espDistances[0])) - 1;

struct IconSize { float scale; const wchar_t* label; };
inline constexpr IconSize itemIconSizes[] = {
    {0.75f, L"75 %"}, {1.0f, L"100 %"}, {1.25f, L"125 %"}, {1.5f, L"150 %"},
};
inline constexpr int defaultIconSize = 1;
inline constexpr int minPlayerPercent = 10, defaultPlayerPercent = 55, maxPlayerPercent = 200;

enum class ItemKind { painkiller, ammo, weapon, explosive, unknown };
inline constexpr DWORD espPalette[] = {
    0xff79f6a5, 0xfff9dc85, 0xff77d8ff, 0xffffad68,
    0xffff6464, 0xffcc98ff, 0xffff93cd, 0xfff7f7f7, 0xff53e3d4,
};
inline constexpr int espPaletteSize = static_cast<int>(std::size(espPalette));
inline constexpr int legacyBaseColors[] = {4, 8, 1}; // Red, turquoise, yellow.
inline constexpr std::array<int, static_cast<size_t>(ItemKind::unknown)> defaultItemColors{0, 1, 2, 3};
inline constexpr const wchar_t* itemColorKeys[] = {
    L"PainkillerColor", L"AmmoColor", L"WeaponColor", L"ExplosiveColor",
};
static_assert(std::size(itemColorKeys) == defaultItemColors.size());

namespace EnemyEsp {
enum Part { box, bones, head, health, outline, count };
inline constexpr int automatic = -1;
inline constexpr const wchar_t* colorKeys[] = {
    L"BoxColor", L"BoneColor", L"HeadColor", L"HealthColor", L"OutlineColor",
};
static_assert(std::size(colorKeys) == count);
}

struct AssistSettings {
    int resolution = 0;
    int displayMode = 0;
    bool boxes = true;
    bool skeleton = true;
    bool head = true;
    bool health = true;
    bool noSpread = true;
    int baseColor = legacyBaseColors[0];
    int espDistance = lastEspDistance;
    int itemDistance = lastEspDistance;
    bool painkillers = true;
    bool ammo = true;
    bool weapons = true;
    bool explosives = true;
    int itemIconSize = defaultIconSize;
    bool outline = false;
    std::array<int, defaultItemColors.size()> itemColors = defaultItemColors;
    std::array<int, EnemyEsp::count> enemyColors = {
        EnemyEsp::automatic, EnemyEsp::automatic, EnemyEsp::automatic, EnemyEsp::automatic, EnemyEsp::automatic,
    };
    bool noReload = false;
    bool infiniteAmmo = false;
    bool autoHeal = false;
    bool confetti = false;
    bool bigHeads = false;
    bool miniPlayer = false;
    int playerPercent = defaultPlayerPercent;

    DWORD enemyColor(EnemyEsp::Part part, DWORD automaticColor) const {
        const int swatch = enemyColors[part];
        return swatch == EnemyEsp::automatic ? automaticColor : espPalette[swatch];
    }
};

struct Resolution { DWORD width, height; };
inline constexpr Resolution resolutions[] = {{3440, 1440}, {2560, 1080}, {1920, 1080}};
inline constexpr wchar_t profileSection[] = L"MP2Assist";

inline bool siblingPath(HMODULE module, const wchar_t* filename, wchar_t (&path)[MAX_PATH]) {
    const DWORD size = GetModuleFileNameW(module, path, MAX_PATH);
    if (size == 0 || size >= MAX_PATH) return false;
    wchar_t* slash = wcsrchr(path, L'\\');
    return slash && wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), filename) == 0;
}

inline AssistSettings readSettings(const wchar_t* path) {
    const auto read = [path](const wchar_t* field, int fallback, int max) {
        const UINT value = GetPrivateProfileIntW(profileSection, field, fallback, path);
        return value <= static_cast<UINT>(max) ? static_cast<int>(value) : fallback;
    };
    const int oldEsp = read(L"ESP", 2, 2);
    const int baseColor = read(L"BaseEnemyColor", legacyBaseColors[read(L"Color", 0, 2)], espPaletteSize - 1);
    AssistSettings settings{read(L"Resolution", 0, 2), read(L"DisplayMode", 0, 2),
            read(L"ESPBoxes", oldEsp != 0, 1) != 0, read(L"ESPSkeleton", oldEsp == 2, 1) != 0,
            read(L"ESPHead", oldEsp != 0, 1) != 0, read(L"ESPHealth", 1, 1) != 0,
            read(L"NoSpread", 1, 1) != 0,
            baseColor, read(L"ESPDistance", lastEspDistance, lastEspDistance),
            read(L"ESPItemDistance", lastEspDistance, lastEspDistance),
            read(L"ESPPainkillers", 1, 1) != 0, read(L"ESPAmmo", 1, 1) != 0,
            read(L"ESPWeapons", 1, 1) != 0, read(L"ESPExplosives", 1, 1) != 0,
            read(L"ItemIconSize", defaultIconSize, static_cast<int>(std::size(itemIconSizes)) - 1),
            read(L"ESPOutline", 0, 1) != 0};
    for (size_t i = 0; i < settings.itemColors.size(); ++i) {
        settings.itemColors[i] = read(itemColorKeys[i], defaultItemColors[i], espPaletteSize - 1);
    }
    for (size_t i = 0; i < settings.enemyColors.size(); ++i) {
        settings.enemyColors[i] = read(EnemyEsp::colorKeys[i], EnemyEsp::automatic, espPaletteSize - 1);
    }
    settings.noReload = read(L"NoReload", 0, 1) != 0;
    settings.infiniteAmmo = read(L"InfiniteAmmo", 0, 1) != 0;
    settings.autoHeal = read(L"AutoHeal", 0, 1) != 0;
    settings.confetti = read(L"Confetti", 0, 1) != 0;
    settings.bigHeads = read(L"BigHeads", 0, 1) != 0;
    settings.miniPlayer = read(L"MiniPlayer", 0, 1) != 0;
    const int percent = read(L"PlayerScalePercent", defaultPlayerPercent, maxPlayerPercent);
    settings.playerPercent = percent >= minPlayerPercent ? percent : defaultPlayerPercent;
    return settings;
}

inline bool writeSetting(const wchar_t* path, const wchar_t* key, int value) {
    wchar_t text[16];
    _itow_s(value, text, 10);
    return WritePrivateProfileStringW(profileSection, key, text, path) != FALSE;
}
