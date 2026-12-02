#pragma once
#include <windows.h>
#include <cstdint>

// The caller sets the fixed-function pipeline and restores the game's Direct3D state.
namespace AssistPanel {
constexpr int width = 512, height = 419;
constexpr int textureHeight = 512;
constexpr int tabTop = 51, tabBottom = 84, tabMargin = 16, tabWidth = (width - 2 * tabMargin) / 3;
constexpr int firstRowTop = 94, rowStep = 34, rowHeight = 30;
constexpr int playerStep = 29, playerHeight = 26;
enum Row {
    baseColorRow = EnemyEsp::count, painkillerRow, ammoRow, weaponRow, explosiveRow, iconSizeRow,
    spreadRow, noReloadRow, infiniteAmmoRow, autoHealRow, confettiRow,
    bigHeadsRow, miniPlayerRow, enemyRangeRow, itemRangeRow, playerScaleRow
};
constexpr int rangeHeight = 55;
constexpr int rangeLeft = 40, rangeRight = 472;
constexpr int autoLeft = 218, paletteLeft = 274, swatchWidth = 24;
constexpr int paletteRight = paletteLeft + espPaletteSize * swatchWidth;
static_assert(paletteRight <= width - 16);
static_assert(explosiveRow - painkillerRow + 1 == static_cast<int>(ItemKind::unknown));
inline bool categoryRow(int row) { return row >= painkillerRow && row <= explosiveRow; }
inline bool enemyColorRow(int row) { return row >= 0 && row < EnemyEsp::count; }
inline int swatchAt(float x) {
    return x >= paletteLeft && x < paletteRight ? static_cast<int>(x - paletteLeft) / swatchWidth : -1;
}

enum class Tab { enemies, items, player };
struct TabLayout { const wchar_t* name; int first, end, range; };
constexpr TabLayout tabs[] = {
    {L"Враги", 0, painkillerRow, enemyRangeRow},
    {L"Предметы", painkillerRow, spreadRow, itemRangeRow},
    {L"Игрок", spreadRow, enemyRangeRow, playerScaleRow},
};
inline const TabLayout& layout(Tab tab) { return tabs[static_cast<int>(tab)]; }
inline Tab tabAt(float x) { return static_cast<Tab>(std::clamp((static_cast<int>(x) - tabMargin) / tabWidth, 0, 2)); }
inline bool isRangeRow(int row) { return row == enemyRangeRow || row == itemRangeRow || row == playerScaleRow; }
inline int rowTop(int row) {
    const int first = row >= spreadRow ? spreadRow : row >= painkillerRow ? painkillerRow : 0;
    return firstRowTop + (first == spreadRow ? playerStep : rowStep) * (row - first);
}
inline int rangeTop(int row) {
    if (row == playerScaleRow) return rowTop(miniPlayerRow) + playerStep;
    return rowTop(row == enemyRangeRow ? baseColorRow : iconSizeRow) + rowStep;
}
inline int rangeTrack(int row) { return rangeTop(row) + 41; }

inline int rangePosition(int row, int value) {
    const int first = row == playerScaleRow ? minPlayerPercent : 0;
    const int last = row == playerScaleRow ? maxPlayerPercent : lastEspDistance;
    return rangeLeft + ((rangeRight - rangeLeft) * (value - first) + (last - first) / 2) / (last - first);
}

inline int rangeStepAt(int row, float x) {
    const int first = row == playerScaleRow ? minPlayerPercent : 0;
    const int last = row == playerScaleRow ? maxPlayerPercent : lastEspDistance;
    const float fraction = std::clamp((x - rangeLeft) / (rangeRight - rangeLeft), 0.f, 1.f);
    return first + static_cast<int>(fraction * (last - first) + .5f);
}

inline bool overTabs(float x, float y) {
    return x >= 16 && x < width - 16 && y >= tabTop && y < tabBottom;
}

inline int hitRow(Tab tab, float x, float y) {
    const float relativeY = y - firstRowTop;
    if (x < 16 || x >= width - 16 || relativeY < 0) return -1;
    const int pixel = static_cast<int>(relativeY);
    const auto& page = layout(tab);
    const int step = tab == Tab::player ? playerStep : rowStep;
    const int row = page.first + pixel / step;
    if (row < page.end) return pixel % step < (tab == Tab::player ? playerHeight : rowHeight) ? row : -1;
    if (page.range >= 0 && y < rangeTop(page.range) + rangeHeight) return page.range;
    return -1;
}
struct TextureVertex { float x, y, z, rhw, u, v; };
struct LockedRect { int pitch; void* bits; };

template<class Function> Function method(void* object, unsigned slot) {
    return reinterpret_cast<Function>((*reinterpret_cast<void***>(object))[slot]);
}

class Panel {
    void* texture_ = nullptr;
    void* device_ = nullptr;
    bool dirty_ = true;

    bool paint(Tab tab, int selected, const AssistSettings& settings) {
        using Lock = HRESULT (WINAPI*)(void*, UINT, LockedRect*, const RECT*, DWORD);
        using Unlock = HRESULT (WINAPI*)(void*, UINT);
        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth = width;
        bitmap.bmiHeader.biHeight = -textureHeight;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        bitmap.bmiHeader.biCompression = BI_RGB;
        void* pixels = nullptr;
        HBITMAP dib = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!dib) {
            DeleteDC(dc);
            return false;
        }
        const auto oldBitmap = SelectObject(dc, dib);
        const auto fill = [dc](RECT rect, COLORREF color) {
            HBRUSH brush = CreateSolidBrush(color);
            FillRect(dc, &rect, brush);
            DeleteObject(brush);
        };
        const auto font = [](int size, int weight) {
            return CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                               DEFAULT_PITCH, L"Segoe UI");
        };
        HFONT titleFont = font(26, FW_SEMIBOLD);
        HFONT regularFont = font(17, FW_NORMAL);
        const auto text = [dc](int x, int y, int right, const wchar_t* caption, COLORREF color, bool alignRight = false) {
            RECT rect{x, y, right, y + 38};
            SetTextColor(dc, color);
            DrawTextW(dc, caption, -1, &rect, DT_TOP | DT_SINGLELINE | (alignRight ? DT_RIGHT : DT_LEFT));
        };
        constexpr auto white = RGB(233, 239, 244);
        constexpr auto accent = RGB(129, 214, 206);
        constexpr auto muted = RGB(175, 188, 201);
        fill({0, 0, width, textureHeight}, RGB(23, 26, 31));
        fill({0, 0, width, 3}, accent);
        SetBkMode(dc, TRANSPARENT);
        const auto oldFont = SelectObject(dc, titleFont);
        text(24, 16, 485, L"MP2Assist", white);
        SelectObject(dc, regularFont);
        const bool enemy = tab == Tab::enemies;
        for (int i = 0; i < static_cast<int>(std::size(tabs)); ++i) {
            const int left = tabMargin + i * tabWidth, right = left + tabWidth - 2;
            const bool active = static_cast<int>(tab) == i;
            fill({left, tabTop, right, tabBottom}, active ? RGB(48, 67, 74) : RGB(34, 39, 46));
            if (active) fill({left, tabBottom - 2, right, tabBottom}, accent);
            text(left + 12, tabTop + 6, right - 4, tabs[i].name, active ? white : muted);
        }

        const wchar_t* labels[] = {L"Рамки", L"Кости", L"Хитбокс головы", L"Полоска здоровья", L"Обводка врагов",
            L"Базовый цвет врагов", L"Обезболивающие", L"Патроны", L"Оружие", L"Взрывные предметы",
            L"Размер иконок", L"Без разброса", L"Без перезарядки", L"Бесконечные патроны", L"Автолечение",
            L"Бумажный салют",
            L"Большие головы врагов", L"Менять размер Макса"};
        const auto state = [](bool on) { return on ? L"Вкл." : L"Выкл."; };
        const wchar_t* values[] = {state(settings.boxes), state(settings.skeleton), state(settings.head),
            state(settings.health), state(settings.outline), L"", state(settings.painkillers),
            state(settings.ammo), state(settings.weapons), state(settings.explosives),
            itemIconSizes[settings.itemIconSize].label, state(settings.noSpread), state(settings.noReload),
            state(settings.infiniteAmmo), state(settings.autoHeal), state(settings.confetti),
            state(settings.bigHeads), state(settings.miniPlayer)};
        static_assert(std::size(labels) == enemyRangeRow && std::size(values) == std::size(labels));
        const auto rowBackground = [&](int top, int backgroundHeight, int row) {
            fill({16, top, width - 16, top + backgroundHeight}, row == selected ? RGB(48, 67, 74) : RGB(34, 39, 46));
            if (row == selected) fill({16, top, 19, top + backgroundHeight}, accent);
        };
        const auto& page = layout(tab);
        for (int row = page.first; row < page.end; ++row) {
            const int top = rowTop(row);
            rowBackground(top, tab == Tab::player ? playerHeight : rowHeight, row);
            text(29, top + 3, 484, labels[row], white);
            if (enemyColorRow(row) || row == baseColorRow || categoryRow(row)) {
                const int selectedColor = row == baseColorRow ? settings.baseColor :
                    enemy ? settings.enemyColors[row] : settings.itemColors[row - painkillerRow];
                if (row != baseColorRow) text(160, top + 3, (enemy ? autoLeft : paletteLeft) - 9, values[row], accent, true);
                if (enemyColorRow(row)) {
                    if (selectedColor == EnemyEsp::automatic)
                        fill({autoLeft + 1, top + 3, paletteLeft - 3, top + 27}, white);
                    fill({autoLeft + 3, top + 5, paletteLeft - 5, top + 25}, RGB(23, 26, 31));
                    text(autoLeft + 7, top + 3, paletteLeft - 5, L"Авто", white);
                }
                for (int i = 0; i < espPaletteSize; ++i) {
                    const int x = paletteLeft + i * swatchWidth;
                    if (i == selectedColor) fill({x + 2, top + 3, x + 24, top + 27}, white);
                    fill({x + 4, top + 5, x + 22, top + 25}, RGB(23, 26, 31));
                    const DWORD color = espPalette[i];
                    fill({x + 6, top + 7, x + 20, top + 23}, RGB(color >> 16, color >> 8, color));
                }
            } else {
                text(240, top + 3, 484, values[row], accent, true);
            }
        }
        if (page.range >= 0) {
            const int row = page.range;
            const int top = rangeTop(row), track = rangeTrack(row);
            const bool player = row == playerScaleRow;
            const int value = player ? settings.playerPercent : enemy ? settings.espDistance : settings.itemDistance;
            wchar_t percent[16]{};
            if (player) swprintf_s(percent, L"%d %%", value);
            rowBackground(top, rangeHeight, row);
            text(29, top + 5, 484, player ? L"Размер Макса" : enemy ? L"Дальность врагов" : L"Дальность предметов", white);
            text(240, top + 5, 484, player ? percent : espDistances[value].label, accent, true);
            const int marker = rangePosition(row, value);
            fill({rangeLeft, track - 2, rangeRight, track + 2}, RGB(99, 112, 123));
            if (marker > rangeLeft) fill({rangeLeft, track - 2, marker, track + 2}, accent);
            const auto tick = [&](int mark) {
                const int x = rangePosition(row, mark);
                fill({x - 1, track - 4, x + 2, track + 4}, mark <= value ? accent : muted);
            };
            if (player) {
                for (int mark : {minPlayerPercent, defaultPlayerPercent, 100, 150, maxPlayerPercent}) {
                    tick(mark);
                    wchar_t label[16];
                    swprintf_s(label, L"%d%%", mark);
                    const int x = rangePosition(row, mark);
                    RECT rect{x - 32, track + 12, x + 32, track + 38};
                    SetTextColor(dc, muted);
                    DrawTextW(dc, label, -1, &rect, DT_CENTER | DT_SINGLELINE);
                }
            } else {
                for (int index = 0; index <= lastEspDistance; ++index) tick(index);
            }
            fill({marker - 6, track - 8, marker + 7, track + 8}, accent);
        }
        text(24, height - 27, 490, tab == Tab::player ? L"Мышь — изменить     ·     Insert — закрыть"
                                                      : L"Справа — выбор цвета     ·     Insert — закрыть", muted);
        GdiFlush();

        LockedRect lock{};
        const bool locked = SUCCEEDED(method<Lock>(texture_, 16)(texture_, 0, &lock, nullptr, 0));
        if (locked) {
            for (int y = 0; y < textureHeight; ++y) {
                std::memcpy(static_cast<BYTE*>(lock.bits) + y * lock.pitch,
                            static_cast<BYTE*>(pixels) + y * width * 4, width * 4);
            }
            method<Unlock>(texture_, 17)(texture_, 0);
        }

        SelectObject(dc, oldFont);
        SelectObject(dc, oldBitmap);
        DeleteObject(titleFont);
        DeleteObject(regularFont);
        DeleteObject(dib);
        DeleteDC(dc);
        return locked;
    }

public:
    void invalidate() { dirty_ = true; }

    void clear() {
        if (texture_) method<ULONG(WINAPI*)(void*)>(texture_, 2)(texture_);
        texture_ = nullptr;
        device_ = nullptr;
        dirty_ = true;
    }

    HRESULT draw(void* device, float left, float top, float scale, Tab tab, int row, const AssistSettings& settings) {
        using Create = HRESULT (WINAPI*)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
        using State = HRESULT (WINAPI*)(void*, DWORD);
        using SetTexture = HRESULT (WINAPI*)(void*, DWORD, void*);
        using Stage = HRESULT (WINAPI*)(void*, DWORD, DWORD, DWORD);
        using Draw = HRESULT (WINAPI*)(void*, DWORD, UINT, const void*, UINT);
        if (device_ != device) clear();
        if (!texture_) {
            const auto result = method<Create>(device, 20)(device, width, textureHeight, 1, 0, 22, 1, &texture_);
            if (FAILED(result)) return result; // D3DFMT_X8R8G8B8, D3DPOOL_MANAGED
            device_ = device;
        }
        if (dirty_ && !paint(tab, row, settings)) return E_FAIL;
        dirty_ = false;

        method<State>(device, 76)(device, 0x104); // D3DFVF_XYZRHW | D3DFVF_TEX1
        method<SetTexture>(device, 61)(device, 0, texture_);
        auto stage = method<Stage>(device, 63);
        stage(device, 0, 2, 2); // COLORARG1 = TEXTURE
        stage(device, 0, 5, 2); // ALPHAARG1 = TEXTURE
        stage(device, 0, 16, 2); // MAGFILTER = LINEAR
        stage(device, 0, 17, 2); // MINFILTER = LINEAR
        const float right = left + width * scale, bottom = top + height * scale;
        const TextureVertex vertices[] = {
            {left, top, 0, 1, 0, 0}, {right, top, 0, 1, 1, 0},
            {left, bottom, 0, 1, 0, float(height) / textureHeight},
            {right, bottom, 0, 1, 1, float(height) / textureHeight},
        };
        return method<Draw>(device, 72)(device, 5, 2, vertices, sizeof(TextureVertex)); // D3DPT_TRIANGLESTRIP
    }
};
}
