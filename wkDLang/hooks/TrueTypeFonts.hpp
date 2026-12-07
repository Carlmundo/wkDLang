#pragma once

// Replace Display's font vtable entries, retaining the originals for fallback.
// GDI/Uniscribe are used only on the first draw, outside DllMain.
#include <Windows.h>
#include <usp10.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <list>
#include <new>
#include <string>
#include <vector>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "usp10.lib")

namespace TrueTypeFonts
{
    inline int ResolveFontResource(int id)
    {
        // Query at use time: WormKit may load wkExtendedOptions after us.
        // Do not cache a missing provider or keep a pointer across DLL unloads.
        const HMODULE module = GetModuleHandleW(L"wkExtendedOptions.dll");
        if (module)
        {
            using ResolveFn = int(__cdecl*)(int);
            const auto resolve = reinterpret_cast<ResolveFn>(
                GetProcAddress(module, "wkExtendedOptions_ResolveFontId"));
            if (resolve)
            {
                const int resource = resolve(id);
                if (resource >= 1 && resource <= 27) return resource;
            }
        }
        return id;
    }

    struct FontSpec
    {
        int height;
        COLORREF colour;
    };

    inline bool GetFontSpec(int id, FontSpec& spec)
    {
        id = ResolveFontResource(id);
        static const COLORREF teamColours[7] = {
            RGB(0xf6, 0x7d, 0x7e), RGB(0x9e, 0x9c, 0xf8),
            RGB(0x88, 0xfe, 0x76), RGB(0xfa, 0xfe, 0x7c),
            RGB(0xfc, 0x81, 0xfc), RGB(0x80, 0xfe, 0xfc),
            RGB(0xfc, 0xfe, 0xfc)
        };
        if (id >= 1 && id <= 23)
        {
            spec.height = id <= 8 ? 12 : id <= 16 ? 16 : 24;
            const int variant = (id - 1) % 8;
            spec.colour = variant == 7 ? RGB(0xa6, 0xa3, 0xa2) : teamColours[variant];
            return true;
        }
        static const COLORREF numberColours[4] = {
            RGB(0xfc, 0x00, 0x00), RGB(0xfc, 0xfe, 0xfc),
            RGB(0xb8, 0x00, 0x00), RGB(0xa6, 0xa3, 0xa2)
        };
        if (id >= 24 && id <= 27)
        {
            spec.height = 21;
            spec.colour = numberColours[id - 24];
            return true;
        }
        return false;
    }

    struct Position
    {
        int x, y;
    };

    struct Config
    {
        wchar_t face[LF_FACESIZE];
        UINT codePage;
        Position offsets[4] = {}; // sml, std, med, lnum; resolved INI overrides
        Config() : codePage(CP_ACP) { wcscpy_s(face, L"Arial"); }
    };

    inline int ReadOffset(const wchar_t* ini, const wchar_t* key, int defaultValue)
    {
        const int value = static_cast<int>(GetPrivateProfileIntW(L"Fonts", key, defaultValue, ini));
        return (std::max)(-32, (std::min)(32, value));
    }

    inline void LoadOffsets(Config& config, const wchar_t* ini)
    {
        const int x = ReadOffset(ini, L"OffsetX", 0);
        const int y = ReadOffset(ini, L"OffsetY", 0);
        static const wchar_t* keys[4][2] = {
            {L"SmlOffsetX", L"SmlOffsetY"}, {L"StdOffsetX", L"StdOffsetY"},
            {L"MedOffsetX", L"MedOffsetY"}, {L"LnumOffsetX", L"LnumOffsetY"}
        };
        for (int group = 0; group < 4; ++group)
            config.offsets[group] = {ReadOffset(ini, keys[group][0], x), ReadOffset(ini, keys[group][1], y)};
    }

    inline Position DrawOffset(const Config& config, int id)
    {
        id = ResolveFontResource(id);
        if (id < 1 || id > 27) return {0, 0};
        return config.offsets[id >= 24 ? 3 : (id - 1) / 8];
    }

    // DW2Lang stores translation bytes verbatim. A missing setting follows
    // the file's code page; an explicit zero always means system ANSI.
    inline bool LoadConfig(Config& config, const wchar_t* ini, UINT translationCodePage)
    {
        config = Config();
        GetPrivateProfileStringW(L"Fonts", L"Face", L"Arial", config.face, LF_FACESIZE, ini);
        config.codePage = GetPrivateProfileIntW(L"Fonts", L"CodePage", translationCodePage, ini);
        LoadOffsets(config, ini);
        if (config.codePage != CP_ACP && !IsValidCodePage(config.codePage))
        {
            OutputDebugStringA("wkDLang: invalid Fonts CodePage; TrueTypeFonts skipped.\n");
            return false;
        }
        const UINT actual = config.codePage == CP_ACP ? GetACP() : config.codePage;
        const UINT translation = translationCodePage == CP_ACP ? GetACP() : translationCodePage;
        if (actual != translation)
            OutputDebugStringA("wkDLang: Fonts CodePage differs from the language file; translation bytes are unchanged.\n");
        return true;
    }

    // 0 = transparent; 1 = face; 2 = one-pixel black outline.
    struct Mask
    {
        int width = 0;
        int height = 0;
        std::vector<BYTE> pixels;
    };

    inline bool Decode(const char* text, UINT codePage, std::wstring& out)
    {
        if (!text)
            return false;
        size_t length = 0;
        while (length < 4096 && text[length])
            ++length;
        if (length == 4096)
            return false;
        out.clear();
        if (!length)
            return true;
        const DWORD flags = codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
        const int count = MultiByteToWideChar(codePage, flags, text, static_cast<int>(length), nullptr, 0);
        if (!count)
            return false;
        out.resize(count);
        return MultiByteToWideChar(codePage, flags, text, static_cast<int>(length), &out[0], count) == count;
    }

    class Canvas
    {
    public:
        HDC dc = nullptr;
        HFONT font = nullptr;
        HBITMAP bitmap = nullptr;
        HGDIOBJ oldFont = nullptr;
        HGDIOBJ oldBitmap = nullptr;
        DWORD* bits = nullptr;
        SCRIPT_STRING_ANALYSIS analysis = nullptr;
        ~Canvas()
        {
            if (analysis) ScriptStringFree(&analysis);
            if (oldBitmap) SelectObject(dc, oldBitmap);
            if (oldFont) SelectObject(dc, oldFont);
            if (bitmap) DeleteObject(bitmap);
            if (font) DeleteObject(font);
            if (dc) DeleteDC(dc);
        }
        Canvas() = default;
        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;
    };

    inline bool Rasterize(const Config& config, const std::wstring& text, int height, Mask& mask)
    {
        if (height < 3 || height > 24 || text.size() > 4096)
            return false;
        mask = Mask();
        mask.height = height;
        if (text.empty())
            return true;

        Canvas canvas;
        canvas.dc = CreateCompatibleDC(nullptr);
        if (!canvas.dc)
            return false;
        // Positive height requests a character cell in MM_TEXT pixels.
        // Leave room for the outline and fit taller fallback glyphs below.
        canvas.font = CreateFontW(height - 2, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, config.face);
        if (!canvas.font)
            return false;
        canvas.oldFont = SelectObject(canvas.dc, canvas.font);
        TEXTMETRICW metrics = {};
        if (!GetTextMetricsW(canvas.dc, &metrics))
            return false;
        const int length = static_cast<int>(text.size());
        if (FAILED(ScriptStringAnalyse(canvas.dc, text.data(), length, length * 3 + 32,
                -1, SSA_GLYPHS | SSA_FALLBACK | SSA_LINK, 0, nullptr, nullptr,
                nullptr, nullptr, nullptr, &canvas.analysis)))
            return false;
        const SIZE* size = ScriptString_pSize(canvas.analysis);
        if (!size || size->cx < 0 || size->cx > 32768 || size->cy < 0 || size->cy > 256)
            return false;
        const int advance = size->cx;
        // Overscan captures italic overhangs, marks and fallback ascenders.
        const int pad = 32;
        const int width = advance + pad * 2;
        const int rows = (std::max)(size->cy, static_cast<LONG>(metrics.tmHeight)) + pad * 2;
        if (rows > 512)
            return false;
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -rows;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        canvas.bitmap = CreateDIBSection(canvas.dc, &info, DIB_RGB_COLORS,
            reinterpret_cast<void**>(&canvas.bits), nullptr, 0);
        if (!canvas.bitmap || !canvas.bits)
            return false;
        canvas.oldBitmap = SelectObject(canvas.dc, canvas.bitmap);
        std::memset(canvas.bits, 0, static_cast<size_t>(width) * rows * sizeof(DWORD));
        SetBkMode(canvas.dc, TRANSPARENT);
        SetTextColor(canvas.dc, RGB(255, 255, 255));
        SetTextAlign(canvas.dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
        if (FAILED(ScriptStringOut(canvas.analysis, pad, pad, 0, nullptr, 0, 0, FALSE)))
            return false;
        GdiFlush(); // Synchronize GDI before reading the DIB memory.

        int left = width, right = -1, top = rows, bottom = -1;
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < width; ++x)
                if (canvas.bits[y * width + x] & 0x00ffffff)
                {
                    left = (std::min)(left, x); right = (std::max)(right, x);
                    top = (std::min)(top, y); bottom = (std::max)(bottom, y);
                }
        // Keep the font's line origin instead of centring each string's ink.
        // Descenders, accents and weapon-delay suffixes must not move the
        // shared glyphs or change their scale within the same font cell.
        const int lineHeight = (std::max)(size->cy, static_cast<LONG>(metrics.tmHeight));
        const int denominator = (std::max)(height - 2, lineHeight);
        const int numerator = height - 2;
        const int origin = right < left ? pad : (std::min)(pad, left);
        const int extent = (std::max)(pad + advance, right + 1) - origin;
        mask.width = (extent * numerator + denominator - 1) / denominator + 2;
        mask.pixels.assign(static_cast<size_t>(mask.width) * height, 0);
        if (right < left)
            return true; // Whitespace still contributes advance width.
        // Area mapping keeps thin strokes when a taller fallback is reduced.
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x)
                if (canvas.bits[y * width + x] & 0x00ffffff)
                {
                    const int dx = 1 + (x - origin) * numerator / denominator;
                    const int dy = 1 + (y - pad) * numerator / denominator;
                    // Keep the outline margin even for glyphs extending
                    // outside the line cell reported by a fallback font.
                    if (dy >= 1 && dy < height - 1)
                        mask.pixels[dy * mask.width + dx] = 1;
                }
        const std::vector<BYTE> face = mask.pixels;
        for (int y = 1; y < height - 1; ++y)
            for (int x = 1; x < mask.width - 1; ++x)
                if (face[y * mask.width + x])
                    for (int oy = -1; oy <= 1; ++oy)
                        for (int ox = -1; ox <= 1; ++ox)
                        {
                            BYTE& pixel = mask.pixels[(y + oy) * mask.width + x + ox];
                            if (!pixel) pixel = 2;
                        }
        return true;
    }

    class Renderer
    {
        struct Entry { std::wstring text; Mask mask; };
        std::list<Entry> cache;
        size_t cacheBytes = 0;
    public:
        Config config;
        std::vector<BYTE> scratch;
        explicit Renderer(const Config& value) : config(value) {}
        const Mask* Get(const char* text, int height)
        {
            std::wstring decoded;
            if (!Decode(text, config.codePage, decoded))
                return nullptr;
            for (auto it = cache.begin(); it != cache.end(); ++it)
                if (it->mask.height == height && it->text == decoded)
                {
                    cache.splice(cache.begin(), cache, it);
                    return &cache.front().mask;
                }
            Entry entry;
            entry.text.swap(decoded);
            if (!Rasterize(config, entry.text, height, entry.mask))
                return nullptr;
            const size_t bytes = entry.mask.pixels.size() + entry.text.size() * sizeof(wchar_t);
            while (!cache.empty() && (cache.size() >= 128 || cacheBytes + bytes > 4 * 1024 * 1024))
            {
                cacheBytes -= cache.back().mask.pixels.size() + cache.back().text.size() * sizeof(wchar_t);
                cache.pop_back();
            }
            cache.push_front(std::move(entry));
            cacheBytes += bytes;
            return &cache.front().mask;
        }
        size_t CacheSize() const { return cache.size(); }
        size_t CacheBytes() const { return cacheBytes; }
    };

    // The game's PALETTEENTRY buffer stores R,G,B,flags, starting at +0x44.
    // Index zero is reserved for transparency, even for the black outline.
    inline BYTE NearestColour(const PALETTEENTRY* palette, COLORREF colour)
    {
        int bestDistance = 0x7fffffff;
        BYTE best = 1;
        for (int i = 1; i < 256; ++i)
        {
            const int r = palette[i].peRed - GetRValue(colour);
            const int g = palette[i].peGreen - GetGValue(colour);
            const int b = palette[i].peBlue - GetBValue(colour);
            const int distance = r * r + g * g + b * b;
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = static_cast<BYTE>(i);
            }
        }
        return best;
    }

#ifdef _M_IX86
    // BitmapImage8 is 0x2c bytes. Use the game's source vtable and destination
    // blit, so sprite transparency, clipping and DirectDraw stay game-owned.
    struct GameBitmap
    {
        uintptr_t* vtable;
        int externalBuffer;
        BYTE* pixels;
        int depth;
        int stride;
        int width;
        int height;
        int x0, y0, x1, y1;
    };
    static_assert(sizeof(GameBitmap) == 0x2c, "Unexpected BitmapImage ABI");
    static_assert(offsetof(GameBitmap, pixels) == 8, "Unexpected pixels offset");
    static_assert(offsetof(GameBitmap, x0) == 0x1c, "Unexpected clip offset");

    struct GamePalette
    {
        int first, last;
        WORD colours[256][3];
        WORD freeCount, freeIndices[256];
        WORD usedCount, usedIndices[256];
        int dirty, cursor;
    };
    static_assert(sizeof(GamePalette) == 0xa14, "Unexpected ColourPalette ABI");
    static_assert(offsetof(GamePalette, usedCount) == 0x80a, "Unexpected palette count offset");

    inline BYTE RegisteredColour(const GamePalette& palette, COLORREF colour)
    {
        if (palette.usedCount > 256) return 0;
        int bestDistance = 0x7fffffff;
        BYTE best = 0;
        for (unsigned int i = 0; i < palette.usedCount; ++i)
        {
            const unsigned int index = palette.usedIndices[i];
            if (!index || index >= 256) continue;
            const WORD* rgb = palette.colours[index];
            if (rgb[0] > 255 || rgb[1] > 255 || rgb[2] > 255) continue;
            const int r = rgb[0] - GetRValue(colour), g = rgb[1] - GetGValue(colour), b = rgb[2] - GetBValue(colour);
            const int distance = r * r + g * g + b * b;
            if (distance < bestDistance) { bestDistance = distance; best = static_cast<BYTE>(index); }
        }
        return best;
    }

    inline void FontColours(void* display, int id, COLORREF colour, BYTE& face, BYTE& outline)
    {
        BYTE* bytes = static_cast<BYTE*>(display);
        const int paletteId = *reinterpret_cast<const int*>(bytes + 0x4850 + id * 4);
        if (paletteId >= 1 && paletteId < 8)
        {
            const auto* original = *reinterpret_cast<GamePalette**>(bytes + 0x49d0 + paletteId * 4);
            if (original)
            {
                face = RegisteredColour(*original, colour);
                outline = RegisteredColour(*original, RGB(0, 0, 0));
                if (face && outline) return;
            }
        }
        const auto* current = reinterpret_cast<const PALETTEENTRY*>(bytes + 0x44);
        face = NearestColour(current, colour);
        outline = NearestColour(current, RGB(0, 0, 0));
    }

    typedef int (__thiscall *RenderFn)(void*, int, void*, int, int, const char*, DWORD*, DWORD*);
    typedef int (__thiscall *MeasureFn)(void*, int, const char*, DWORD*, DWORD*);
    typedef int (__thiscall *CharacterFn)(void*, int, BYTE);
    typedef int (__thiscall *BlitFn)(void*, int, int, int, int, GameBitmap*, int, int, int);

    struct Bindings
    {
        uintptr_t* fontTable = nullptr; // render, character enquiry, measure
        uintptr_t* bitmapTable = nullptr;
    };

    inline bool ExternalExecutable(uintptr_t address, uintptr_t codeBase, size_t imageSize)
    {
        if (address >= codeBase && address - codeBase < imageSize) return false;
        MEMORY_BASIC_INFORMATION memory = {};
        if (VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof(memory)) != sizeof(memory) ||
            memory.State != MEM_COMMIT || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const DWORD protection = memory.Protect & 0xff;
        return protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ ||
            protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
    }

    inline bool FindBindings(BYTE* image, size_t imageSize, uintptr_t codeBase, Bindings& out)
    {
        out = Bindings();
        if (!image || imageSize < sizeof(IMAGE_NT_HEADERS32)) return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
            static_cast<size_t>(dos->e_lfanew) > imageSize - sizeof(IMAGE_NT_HEADERS32)) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
            nt->FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER32) ||
            nt->OptionalHeader.SizeOfImage > imageSize) return false;
        imageSize = nt->OptionalHeader.SizeOfImage;
        // Confirm the object-field offsets used below against actual code.
        static const BYTE renderCode[] = { 0x8b,0x44,0x24,0x04,0x53,0x85,0xc0,0x7e,0x42,
            0x83,0xf8,0x20,0x7d,0x3d,0x8b,0x8c,0x81,0x50,0x49,0x00,0x00 };
        static const BYTE measureCode[] = { 0x8b,0x44,0x24,0x04,0x53,0x85,0xc0,0x7e,0x33,
            0x83,0xf8,0x20,0x7d,0x2e,0x8b,0x8c,0x81,0x50,0x49,0x00,0x00 };
        static const BYTE charCode[] = { 0x8b,0x44,0x24,0x04,0x85,0xc0,0x7e,0x22,
            0x83,0xf8,0x20,0x7d,0x1d,0x8b,0x8c,0x81,0x50,0x49,0x00,0x00 };
        static const BYTE bitmapCode[] = { 0x53,0x8b,0x51,0x0c,0x8b,0x44,0x24,0x0c,0x89,0x10,
            0x8b,0x54,0x24,0x08,0x8b,0x59,0x08,0x8b,0x44,0x24,0x10,0x89,0x1a,
            0x5b,0x8b,0x49,0x10,0x89,0x08,0xc2,0x0c,0x00 };
        static const BYTE paletteCode[] = { 0x8b,0x44,0x24,0x04,0x83,0xf8,0x01,0x7c,0x0f,
            0x83,0xf8,0x08,0x7d,0x0a,0x8b,0x84,0x81,0xd0,0x49,0x00,0x00,0xc2,0x04,0x00 };
        static const BYTE paletteInsertCode[] = { 0x53,0x56,0x57,0x33,0xdb,0x66,0x39,0x99,0x0a,0x08,
            0x00,0x00,0x55,0x7e,0x42,0x8d,0xb9,0x0c,0x08,0x00,0x00,0x8b,0x74,0x24,0x14,
            0x0f,0xbf,0x07,0x66,0x8b,0x2e,0x8d,0x14,0x40,0x66,0x39,0x6c,0x51,0x08 };
        static const BYTE fontPaletteStore[] = { 0x89,0x9c,0xbe,0x50,0x48,0x00,0x00 };
        // W2-Render replaces only the five-byte prologue of palette insert
        // with a near jump. We never call that routine: its remaining code
        // verifies the palette field offsets we read. Keep those bytes strict
        // while allowing this entry detour, without touching the detour itself.
        if (imageSize < 0x5a0e0 + sizeof(paletteInsertCode) ||
            std::memcmp(image + 0xc3b0, renderCode, sizeof(renderCode)) ||
            std::memcmp(image + 0xc410, measureCode, sizeof(measureCode)) ||
            std::memcmp(image + 0xc460, charCode, sizeof(charCode)) ||
            std::memcmp(image + 0x3e970, bitmapCode, sizeof(bitmapCode)) ||
            std::memcmp(image + 0xb950, paletteCode, sizeof(paletteCode)) ||
            (std::memcmp(image + 0x5a0e0, paletteInsertCode, sizeof(paletteInsertCode)) &&
                (image[0x5a0e0] != 0xe9 || std::memcmp(image + 0x5a0e0 + 5,
                    paletteInsertCode + 5, sizeof(paletteInsertCode) - 5)))) return false;
        bool foundStore = false;
        for (size_t offset = 0xc130; offset + sizeof(fontPaletteStore) <= 0xc270; ++offset)
            foundStore |= !std::memcmp(image + offset, fontPaletteStore, sizeof(fontPaletteStore));
        if (!foundStore) return false;
        const uintptr_t fontPattern[] = { codeBase + 0xc270, codeBase + 0xc130,
            codeBase + 0xc3b0, codeBase + 0xc460, codeBase + 0xc410, codeBase + 0xc490 };
        const uintptr_t bitmapPattern[] = { codeBase + 0x2fb0, codeBase + 0x3e8d0,
            codeBase + 0x3e8f0, codeBase + 0x3e940, codeBase + 0x3e970 };
        const auto* sections = IMAGE_FIRST_SECTION(nt);
        const size_t sectionOffset = reinterpret_cast<const BYTE*>(sections) - image;
        if (sectionOffset > imageSize || nt->FileHeader.NumberOfSections >
            (imageSize - sectionOffset) / sizeof(IMAGE_SECTION_HEADER)) return false;
        for (unsigned int s = 0; s < nt->FileHeader.NumberOfSections; ++s)
        {
            const auto& section = sections[s];
            if (!(section.Characteristics & IMAGE_SCN_MEM_READ) ||
                (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            const size_t start = section.VirtualAddress;
            const size_t length = (std::max)(section.Misc.VirtualSize, section.SizeOfRawData);
            if (start > imageSize || length > imageSize - start) return false;
            for (size_t offset = start; offset + sizeof(fontPattern) <= start + length; offset += 4)
            {
                if (!std::memcmp(image + offset, fontPattern, sizeof(fontPattern)))
                {
                    if (out.fontTable) return false;
                    out.fontTable = reinterpret_cast<uintptr_t*>(image + offset + 8);
                }
                // Split zoom hooks the size query (slot 1). Font blitting
                // relies on the unchanged destructor/pixel methods; retain
                // those exact entries and permit an executable external size
                // hook. Keep the live table so the renderer retains ownership.
                const auto* bitmap = reinterpret_cast<const uintptr_t*>(image + offset);
                if (bitmap[0] == bitmapPattern[0] &&
                    !std::memcmp(bitmap + 2, bitmapPattern + 2, sizeof(bitmapPattern) - 2 * sizeof(uintptr_t)) &&
                    (bitmap[1] == bitmapPattern[1] || ExternalExecutable(bitmap[1], codeBase, imageSize)))
                {
                    if (out.bitmapTable) return false;
                    out.bitmapTable = reinterpret_cast<uintptr_t*>(image + offset);
                }
            }
        }
        return out.fontTable && out.bitmapTable;
    }

    struct State
    {
        bool installed = false;
        CRITICAL_SECTION lock;
        Config config;
        Bindings bindings;
        uintptr_t original[3] = {};
        Renderer* renderer = nullptr;
    };
    inline State& Storage() { static State state; return state; }
    class Lock
    {
        CRITICAL_SECTION* value;
    public:
        explicit Lock(CRITICAL_SECTION& section) : value(&section) { EnterCriticalSection(value); }
        ~Lock() { LeaveCriticalSection(value); }
    };
    inline Renderer& GetRenderer()
    {
        State& state = Storage();
        if (!state.renderer) state.renderer = new Renderer(state.config);
        return *state.renderer;
    }
    inline bool LoadedFont(void* display, int id, FontSpec& spec)
    {
        return display && GetFontSpec(id, spec) &&
            *reinterpret_cast<void**>(static_cast<BYTE*>(display) + 0x4950 + id * 4);
    }

    inline int __fastcall Render(void* display, void*, int id, void* target, int x, int y,
        const char* text, DWORD* width, DWORD* height)
    {
        State& state = Storage();
        FontSpec spec;
        if (target && width && height && LoadedFont(display, id, spec))
        {
            try
            {
                Lock lock(state.lock);
                Renderer& renderer = GetRenderer();
                const Mask* mask = renderer.Get(text, spec.height);
                if (mask)
                {
                    if (mask->width)
                    {
                        // Match against the registered, unfaded palette. The
                        // game commits faded copies during transitions; keep
                        // the original indices so new text fades with sprites.
                        BYTE face = 0, outline = 0;
                        FontColours(display, id, spec.colour, face, outline);
                        renderer.scratch.resize(mask->pixels.size());
                        for (size_t i = 0; i < mask->pixels.size(); ++i)
                            renderer.scratch[i] = mask->pixels[i] == 1 ? face : mask->pixels[i] == 2 ? outline : 0;
                        GameBitmap source = { state.bindings.bitmapTable, 1, renderer.scratch.data(),
                            8, mask->width, mask->width, mask->height, 0, 0, mask->width, mask->height };
                        // Move the complete bitmap, including its outline.
                        // Measurement/cache dimensions retain their original values.
                        const Position offset = DrawOffset(state.config, id);
                        const auto* vtable = *reinterpret_cast<uintptr_t**>(target);
                        reinterpret_cast<BlitFn>(vtable[15])(target, x + offset.x, y + offset.y, source.width, source.height,
                            &source, 0, 0, 1);
                    }
                    *width = mask->width;
                    *height = spec.height;
                    return 1;
                }
            }
            catch (const std::bad_alloc&) { /* Preserve the stock renderer on allocation failure. */ }
        }
        return reinterpret_cast<RenderFn>(state.original[0])(display, id, target, x, y, text, width, height);
    }

    inline int __fastcall Measure(void* display, void*, int id, const char* text, DWORD* width, DWORD* height)
    {
        State& state = Storage();
        FontSpec spec;
        if (width && height && LoadedFont(display, id, spec))
        {
            try
            {
                Lock lock(state.lock);
                const Mask* mask = GetRenderer().Get(text, spec.height);
                if (mask)
                {
                    *width = mask->width;
                    *height = spec.height;
                    return 1;
                }
            }
            catch (const std::bad_alloc&) {}
        }
        return reinterpret_cast<MeasureFn>(state.original[2])(display, id, text, width, height);
    }

    // This routine returns font HEIGHT for an available byte, not glyph width.
    // The game also uses it to accept/reject typed characters. Multi-byte input
    // editing remains the responsibility of the game's input code.
    inline int __fastcall Character(void* display, void*, int id, BYTE character)
    {
        FontSpec spec;
        if (LoadedFont(display, id, spec))
            return character >= 32 && character != 127 ? spec.height : 0;
        return reinterpret_cast<CharacterFn>(Storage().original[1])(display, id, character);
    }

    inline bool WriteTable(uintptr_t* table, const uintptr_t* values)
    {
        DWORD oldProtection = 0;
        if (!VirtualProtect(table, sizeof(uintptr_t) * 3, PAGE_READWRITE, &oldProtection)) return false;
        std::memcpy(table, values, sizeof(uintptr_t) * 3);
        DWORD ignored = 0;
        VirtualProtect(table, sizeof(uintptr_t) * 3, oldProtection, &ignored);
        return std::memcmp(table, values, sizeof(uintptr_t) * 3) == 0;
    }

    inline bool Hook(const Config& config = Config())
    {
        State& state = Storage();
        if (state.installed) return true;
        BYTE* image = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
        if (!FindBindings(image, nt->OptionalHeader.SizeOfImage, reinterpret_cast<uintptr_t>(image), state.bindings))
        {
            OutputDebugStringA("wkDLang: unsupported font renderer; TrueTypeFonts skipped.\n");
            return false;
        }
        state.config = config;
        if (state.config.codePage != CP_ACP && !IsValidCodePage(state.config.codePage))
        {
            OutputDebugStringA("wkDLang: invalid Fonts CodePage; TrueTypeFonts skipped.\n");
            return false;
        }
        std::memcpy(state.original, state.bindings.fontTable, sizeof(state.original));
        InitializeCriticalSection(&state.lock);
        const uintptr_t hooks[] = { reinterpret_cast<uintptr_t>(&Render),
            reinterpret_cast<uintptr_t>(&Character), reinterpret_cast<uintptr_t>(&Measure) };
        if (!WriteTable(state.bindings.fontTable, hooks))
        {
            WriteTable(state.bindings.fontTable, state.original);
            DeleteCriticalSection(&state.lock);
            OutputDebugStringA("wkDLang: cannot install font hooks; TrueTypeFonts skipped.\n");
            return false;
        }
        state.installed = true;
        OutputDebugStringA("wkDLang: TrueType font hooks installed.\n");
        return true;
    }

    inline void Unhook()
    {
        State& state = Storage();
        if (!state.installed) return;
        // Do not overwrite a subsequent mod's hook when it owns these entries.
        const uintptr_t hooks[] = { reinterpret_cast<uintptr_t>(&Render),
            reinterpret_cast<uintptr_t>(&Character), reinterpret_cast<uintptr_t>(&Measure) };
        if (std::memcmp(state.bindings.fontTable, hooks, sizeof(hooks))) return;
        if (!WriteTable(state.bindings.fontTable, state.original)) return;
        delete state.renderer;
        state.renderer = nullptr;
        DeleteCriticalSection(&state.lock);
        state.installed = false;
    }
#else
    inline bool Hook(const Config& = Config()) { return false; }
    inline void Unhook() {}
#endif
}
