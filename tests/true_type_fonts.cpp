// Build as Win32, linking gdi32.lib and usp10.lib (the header supplies both).
// Fixture files are read-only. Only the pure bitmap blitter and its helpers
// execute from a private mapped copy; the game and its entry point never run.
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include "../wkDLang/hooks/TrueTypeFonts.hpp"

using namespace TrueTypeFonts;

static void Require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

static void TestRasterization()
{
    Config config;
    config.codePage = CP_UTF8;
    Renderer renderer(config);
    const char* samples[] = {
        "Worms 2", "1234567890", "Za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87 g\xc4\x99\xc5\x9bl\xc4\x85 ja\xc5\xba\xc5\x84",
        "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82",
        "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e",
        "\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9"
    };
    for (int height : {12, 16, 21, 24})
        for (const char* sample : samples)
        {
            const Mask* mask = renderer.Get(sample, height);
            Require(mask && mask->height == height && mask->width > 0, "Cannot rasterize sample");
            bool face = false, outline = false;
            for (BYTE pixel : mask->pixels) { face |= pixel == 1; outline |= pixel == 2; }
            Require(face && outline, "Missing text or outline");
            for (int x = 0; x < mask->width; ++x)
                Require(mask->pixels[x] != 1 && mask->pixels[(height - 1) * mask->width + x] != 1,
                    "Face clipped by top/bottom outline margin");
            const int width = mask->width;
            Require(renderer.Get(sample, height)->width == width, "Unstable cached width");
        }
    // Adding a descender, accent or delay must not move the weapon name.
    // The trailing space isolates the shared prefix from the suffix outline.
    for (int height : {12, 16, 21, 24})
    {
        Mask prefix;
        Require(Rasterize(config, L"Bazooka ", height, prefix), "Cannot rasterize weapon prefix");
        for (const wchar_t* label : {L"Bazooka g", L"Bazooka p", L"Bazooka \u00c9", L"Bazooka (-2)"})
        {
            Mask weapon;
            Require(Rasterize(config, label, height, weapon) && weapon.width >= prefix.width,
                "Cannot rasterize weapon label");
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < prefix.width - 2; ++x)
                    Require(prefix.pixels[y * prefix.width + x] == weapon.pixels[y * weapon.width + x],
                        "Weapon prefix moved when a descender, accent or delay was added");
        }
    }
    const Mask* empty = renderer.Get("", 12);
    Require(empty && empty->width == 0 && empty->height == 12, "Incorrect empty string metrics");
    const Mask* space = renderer.Get(" ", 12);
    Require(space && space->width > 0, "Whitespace lost its advance");
    for (BYTE pixel : space->pixels) Require(pixel == 0, "Whitespace produces visible pixels");
    Require(!renderer.Get("\xc3(", 12), "Accepted malformed UTF-8");
    Require(!renderer.Get(nullptr, 12), "Accepted null string");
    const std::string tooLong(4096, 'a');
    Require(!renderer.Get(tooLong.c_str(), 12), "Accepted oversized string");
    std::wstring decoded;
    Require(Decode("caf\xe9", 1252, decoded) && decoded == L"caf\u00e9", "Code page 1252 decoding failed");
    Require(Decode("\xbf\xf3\xb3\xe6", 1250, decoded) && decoded == L"\u017c\u00f3\u0142\u0107", "Code page 1250 decoding failed");
    for (int i = 0; i < 160; ++i)
        Require(renderer.Get(std::to_string(i).c_str(), 16) != nullptr, "Cache churn failed");
    Require(renderer.CacheSize() <= 128, "Unbounded text cache");
    // Large, distinct labels exercise the byte limit before the entry limit.
    for (int i = 0; i < 16; ++i)
    {
        const std::string large = std::string(1400, 'W') + std::to_string(i);
        Require(renderer.Get(large.c_str(), 24) != nullptr, "Large cached text failed");
        Require(renderer.CacheBytes() <= 4 * 1024 * 1024, "Text cache exceeded 4 MiB");
    }
}

static void TestOffsetSettings()
{
    struct IniFile
    {
        wchar_t path[MAX_PATH] = {};
        ~IniFile() { if (path[0]) DeleteFileW(path); }
    } ini;
    wchar_t relative[MAX_PATH] = {};
    Require(GetTempFileNameW(L"build", L"fnt", 0, relative) != 0, "Cannot create offset test INI");
    const DWORD length = GetFullPathNameW(relative, MAX_PATH, ini.path, nullptr);
    Require(length && length < MAX_PATH, "Cannot resolve offset test INI path");
    Config config;
    Require(LoadConfig(config, ini.path, 1250) && config.codePage == 1250,
        "Missing code page didn't follow the translation encoding");
    Require(WritePrivateProfileStringW(L"Fonts", L"CodePage", L"0", ini.path), "Cannot write code page");
    Require(LoadConfig(config, ini.path, 1250) && config.codePage == CP_ACP,
        "Explicit zero didn't select system ANSI");
    Require(WritePrivateProfileStringW(L"Fonts", L"CodePage", L"65001", ini.path), "Cannot write UTF-8 code page");
    Require(LoadConfig(config, ini.path, 1250) && config.codePage == CP_UTF8,
        "Explicit UTF-8 code page wasn't preserved");
    Require(WritePrivateProfileStringW(L"Fonts", L"CodePage", L"4294967295", ini.path), "Cannot write invalid code page");
    Require(!LoadConfig(config, ini.path, 1250), "Accepted invalid configured code page");
    LoadOffsets(config, ini.path);
    for (Position position : config.offsets)
        Require(position.x == 0 && position.y == 0, "Missing offset settings changed placement");
    Require(WritePrivateProfileStringW(L"Fonts", L"OffsetX", L"-1", ini.path) &&
        WritePrivateProfileStringW(L"Fonts", L"OffsetY", L"-2", ini.path) &&
        WritePrivateProfileStringW(L"Fonts", L"StdOffsetX", L"2", ini.path) &&
        WritePrivateProfileStringW(L"Fonts", L"MedOffsetY", L"0", ini.path) &&
        WritePrivateProfileStringW(L"Fonts", L"LnumOffsetY", L"1", ini.path), "Cannot write offset settings");
    LoadOffsets(config, ini.path);
    Require(config.offsets[0].x == -1 && config.offsets[0].y == -2, "Negative global offsets weren't inherited");
    Require(config.offsets[1].x == 2 && config.offsets[1].y == -2, "Standard override broke Y inheritance");
    Require(config.offsets[2].x == -1 && config.offsets[2].y == 0, "Zero medium override wasn't applied");
    Require(config.offsets[3].x == -1 && config.offsets[3].y == 1, "Numeric override broke X inheritance");
    Require(WritePrivateProfileStringW(L"Fonts", L"OffsetX", L"128", ini.path) &&
        WritePrivateProfileStringW(L"Fonts", L"OffsetY", L"-128", ini.path), "Cannot write oversized offsets");
    LoadOffsets(config, ini.path);
    Require(config.offsets[0].x == 32 && config.offsets[0].y == -32, "Offsets weren't limited to supported range");
}

static void TestNativeBlit(BYTE* image, const Bindings& bindings)
{
    State& state = Storage();
    InitializeCriticalSection(&state.lock);
    state.bindings = bindings;
    state.config = Config();
    state.config.codePage = CP_UTF8;
    std::memcpy(state.original, bindings.fontTable, sizeof(state.original));
    const uintptr_t original[] = {bindings.fontTable[0], bindings.fontTable[1], bindings.fontTable[2]};
    const uintptr_t hooks[] = {reinterpret_cast<uintptr_t>(&Render), reinterpret_cast<uintptr_t>(&Character),
        reinterpret_cast<uintptr_t>(&Measure)};
    Require(WriteTable(bindings.fontTable, hooks), "Cannot install fixture vtable hooks");
    state.installed = true;
    Require(!state.renderer, "Renderer wasn't initialized lazily");
    std::vector<BYTE> display(0x49d0 + 8 * 4, 0);
    auto* palette = reinterpret_cast<PALETTEENTRY*>(display.data() + 0x44);
    palette[1] = {0, 0, 0, 0};
    palette[2] = {0xfc, 0xfe, 0xfc, 0};
    GamePalette registered = {};
    registered.usedCount = 2;
    registered.usedIndices[0] = 1;
    registered.usedIndices[1] = 2;
    registered.colours[2][0] = 0xfc;
    registered.colours[2][1] = 0xfe;
    registered.colours[2][2] = 0xfc;
    *reinterpret_cast<int*>(display.data() + 0x4850 + 7 * 4) = 1;
    *reinterpret_cast<GamePalette**>(display.data() + 0x49d0 + 4) = &registered;
    // Palette fades must preserve original glyph indices even when the
    // current screen palette no longer contains the requested RGB colour.
    std::memset(palette, 0, sizeof(PALETTEENTRY) * 256);
    *reinterpret_cast<void**>(display.data() + 0x4950 + 7 * 4) = reinterpret_cast<void*>(1);
    std::vector<BYTE> pixels(120 * 40, 99);
    // Deliberately use a smaller clip rectangle than the destination extent.
    GameBitmap destination = {bindings.bitmapTable, 1, pixels.data(), 8, 120, 120, 40, 3, 4, 90, 30};
    DWORD width = 0, height = 0;
    const char* text = "Worms 2";
    DWORD measuredWidth = 0, measuredHeight = 0;
    for (Position offset : {Position{0, 0}, Position{-2, -1}, Position{3, 2}})
    {
        state.config.offsets[0] = offset;
        std::fill(pixels.begin(), pixels.end(), static_cast<BYTE>(99));
        Require(reinterpret_cast<RenderFn>(bindings.fontTable[0])(display.data(), 7,
            &destination, -5, 8, text, &width, &height) == 1, "Native render vtable ABI failed");
        const Mask* mask = state.renderer->Get(text, 12);
        bool changed = false;
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 120; ++x)
            {
                BYTE expected = 99;
                const int mx = x + 5 - offset.x, my = y - 8 - offset.y;
                if (x >= 3 && x < 90 && y >= 4 && y < 30 &&
                    mx >= 0 && mx < mask->width && my >= 0 && my < mask->height)
                {
                    const BYTE shade = mask->pixels[my * mask->width + mx];
                    if (shade) expected = shade == 1 ? 2 : 1;
                }
                Require(pixels[y * 120 + x] == expected, "Native offset/clipping/transparency mismatch");
                changed |= expected != 99;
            }
        Require(changed, "Native blitter didn't draw any pixels");
        Require(reinterpret_cast<MeasureFn>(bindings.fontTable[2])(display.data(), 7, text,
            &measuredWidth, &measuredHeight) == 1 && width == measuredWidth && height == measuredHeight &&
            width == static_cast<DWORD>(mask->width) && height == 12,
            "Draw offsets changed text measurements");
    }
    Require(reinterpret_cast<CharacterFn>(bindings.fontTable[1])(display.data(), 7, 'x') == 12,
        "Native character vtable ABI failed");
    // Invalid font IDs take the real stock return path without touching imports.
    Require(reinterpret_cast<MeasureFn>(bindings.fontTable[2])(display.data(), 0, text,
        &measuredWidth, &measuredHeight) == 0, "Native fallback ABI failed");
    // A subsequent mod owning an entry must not be overwritten on teardown.
    uintptr_t laterHooks[] = {hooks[0], hooks[1], original[2]};
    Require(WriteTable(bindings.fontTable, laterHooks), "Cannot install later fixture hook");
    Unhook();
    Require(state.installed && state.renderer && !std::memcmp(bindings.fontTable, laterHooks, sizeof(laterHooks)),
        "Teardown overwrote a subsequent hook");
    Require(WriteTable(bindings.fontTable, hooks), "Cannot restore owned fixture hooks");
    Unhook();
    Require(!state.installed && !state.renderer && !std::memcmp(bindings.fontTable, original, sizeof(original)),
        "Teardown didn't restore hooks and release renderer");
    Require(bindings.bitmapTable >= reinterpret_cast<uintptr_t*>(image), "Invalid mapped bitmap table");
}

struct NativeMapping
{
    BYTE* image;
    explicit NativeMapping(bool enabled) : image(enabled ? static_cast<BYTE*>(VirtualAlloc(
        nullptr, 0x100000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) : nullptr) {}
    ~NativeMapping() { if (image) VirtualFree(image, 0, MEM_RELEASE); }
};

static void Relocate(BYTE* image, size_t size)
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    Require(directory.VirtualAddress < size && directory.Size <= size - directory.VirtualAddress,
        "Invalid relocation directory");
    const DWORD delta = static_cast<DWORD>(reinterpret_cast<uintptr_t>(image) - nt->OptionalHeader.ImageBase);
    size_t offset = directory.VirtualAddress;
    const size_t end = offset + directory.Size;
    while (offset < end)
    {
        Require(end - offset >= sizeof(IMAGE_BASE_RELOCATION), "Truncated relocation block");
        const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + offset);
        Require(block->SizeOfBlock >= sizeof(*block) && block->SizeOfBlock <= end - offset,
            "Invalid relocation block");
        const auto* entries = reinterpret_cast<const WORD*>(block + 1);
        for (size_t i = 0; i < (block->SizeOfBlock - sizeof(*block)) / sizeof(WORD); ++i)
        {
            const WORD type = entries[i] >> 12;
            if (type == IMAGE_REL_BASED_ABSOLUTE) continue;
            Require(type == IMAGE_REL_BASED_HIGHLOW, "Unsupported fixture relocation type");
            const size_t target = block->VirtualAddress + (entries[i] & 0xfff);
            Require(target <= size - sizeof(DWORD), "Relocation outside mapped image");
            *reinterpret_cast<DWORD*>(image + target) += delta;
        }
        offset += block->SizeOfBlock;
    }
}

static int* __fastcall RendererSizeHook(void* bitmap, void*, int* width, int* height)
{
    const auto* value = static_cast<const GameBitmap*>(bitmap);
    if (width) *width = value->width;
    if (height) *height = value->height;
    return height;
}

static void TestFixtures(const wchar_t* directory, BYTE* mappedImage)
{
    Require(mappedImage != nullptr, "Cannot allocate native fixture image");
    const wchar_t* languages[] = {L"English", L"French", L"German", L"Italian", L"Dutch",
        L"Spanish", L"Spanish (Latin America)", L"Portuguese (Brazil)", L"Polish", L"Swedish"};
    for (const wchar_t* language : languages)
    {
        const std::wstring path = std::wstring(directory) + L"\\" + language + L"\\worms2.exe";
        std::ifstream file(path, std::ios::binary);
        Require(file.is_open(), "Missing language fixture");
        const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        Require(bytes.size() > sizeof(IMAGE_DOS_HEADER), "Invalid PE fixture");
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data());
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(bytes.data() + dos->e_lfanew);
        Require(nt->OptionalHeader.SizeOfImage <= 0x100000, "Fixture exceeds reserved range");
        std::vector<BYTE> image(nt->OptionalHeader.SizeOfImage, 0);
        std::memcpy(image.data(), bytes.data(), nt->OptionalHeader.SizeOfHeaders);
        const auto* sections = IMAGE_FIRST_SECTION(nt);
        for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            std::memcpy(image.data() + sections[i].VirtualAddress,
                bytes.data() + sections[i].PointerToRawData, sections[i].SizeOfRawData);
        const auto before = image;
        Bindings bindings;
        Require(FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings), "Unrecognized font ABI");
        Require(bindings.fontTable[0] == 0x40c3b0 && bindings.fontTable[1] == 0x40c460 &&
            bindings.fontTable[2] == 0x40c410, "Wrong font entries");
        Require(bindings.bitmapTable[4] == 0x43e970, "Wrong bitmap vtable");
        Require(image == before, "Binding discovery mutated fixture");
        const size_t tableOffset = reinterpret_cast<BYTE*>(bindings.fontTable) - image.data();
        const size_t bitmapOffset = reinterpret_cast<BYTE*>(bindings.bitmapTable) - image.data();
        // W2-Render detours ColourPalette::insert before WormKit loads us.
        // Its five-byte entry jump leaves the layout-verifying body intact.
        image[0x5a0e0] = 0xe9;
        const int paletteJump = 0x5a280 - (0x5a0e0 + 5);
        std::memcpy(image.data() + 0x5a0e1, &paletteJump, sizeof(paletteJump));
        const uintptr_t sizeHook = reinterpret_cast<uintptr_t>(&RendererSizeHook);
        std::memcpy(image.data() + bitmapOffset + 4, &sizeHook, sizeof(sizeHook));
        const auto withRenderer = image;
        Require(FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings),
            "W2-Render palette/zoom hooks disabled TrueType fonts");
        Require(image == withRenderer, "Binding discovery changed the renderer's detour");
        image[0x5a0e8] ^= 1; // ColourPalette usedCount offset, after the jump.
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings),
            "Accepted changed palette layout after renderer detour");
        image = withRenderer;
        image[bitmapOffset + 8] ^= 1;
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings),
            "Accepted changed bitmap pixel ABI with renderer hooks");
        image = withRenderer;
        const uintptr_t nonExecutableHook = reinterpret_cast<uintptr_t>(image.data());
        std::memcpy(image.data() + bitmapOffset + 4, &nonExecutableHook, sizeof(nonExecutableHook));
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings),
            "Accepted a non-executable bitmap size hook");
        image = withRenderer;
        image[0x5a0e0] = 0xe8;
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings),
            "Accepted an unrecognized palette entry patch");
        image = before;
        image[0xc3c1] ^= 1; // Font object offset operand.
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings), "Accepted changed font offset");
        image = before;
        image[0x3e979] ^= 1; // Bitmap depth operand.
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings), "Accepted changed bitmap ABI");
        image = before;
        image[tableOffset + 4] ^= 1;
        Require(!FindBindings(image.data(), image.size(), nt->OptionalHeader.ImageBase, bindings), "Accepted modified font vtable");
        Require(!FindBindings(image.data(), 64, nt->OptionalHeader.ImageBase, bindings), "Accepted truncated PE");
        image = before;
        std::memcpy(mappedImage, image.data(), image.size());
        Relocate(mappedImage, image.size());
        const std::vector<BYTE> relocated(mappedImage, mappedImage + image.size());
        Require(FindBindings(mappedImage, image.size(), reinterpret_cast<uintptr_t>(mappedImage), bindings),
            "Native binding discovery failed");
        FlushInstructionCache(GetCurrentProcess(), mappedImage, image.size());
        TestNativeBlit(mappedImage, bindings);
        Require(!std::memcmp(mappedImage, relocated.data(), relocated.size()), "Native test didn't restore fixture");
        // Also execute the native blitter with both renderer hooks present.
        mappedImage[0x5a0e0] = 0xe9;
        std::memcpy(mappedImage + 0x5a0e1, &paletteJump, sizeof(paletteJump));
        std::memcpy(mappedImage + bitmapOffset + 4, &sizeHook, sizeof(sizeHook));
        const std::vector<BYTE> rendererMapped(mappedImage, mappedImage + image.size());
        Require(FindBindings(mappedImage, image.size(), reinterpret_cast<uintptr_t>(mappedImage), bindings),
            "Relocated binding discovery failed with renderer hooks");
        TestNativeBlit(mappedImage, bindings);
        Require(!std::memcmp(mappedImage, rendererMapped.data(), rendererMapped.size()),
            "Native font hooks changed W2-Render hooks");
        std::wcout << L"Font ABI: " << language << L" passed\n";
    }
}

static int fallbackCalls = 0;
static int __fastcall FallbackRender(void*, void*, int, void*, int, int, const char*, DWORD*, DWORD*)
{ ++fallbackCalls; return 73; }
static int __fastcall FallbackMeasure(void*, void*, int, const char*, DWORD*, DWORD*)
{ ++fallbackCalls; return 74; }
static int __fastcall FallbackCharacter(void*, void*, int, BYTE)
{ ++fallbackCalls; return 75; }

struct Target
{
    uintptr_t* vtable;
    int width = 100;
    int height = 40;
    int draws = 0;
    int lastX = 0, lastY = 0;
    std::vector<BYTE> pixels;
    Target() : pixels(width * height, 99) {}
};
static int __fastcall Blit(void* self, void*, int x, int y, int width, int height,
    GameBitmap* source, int sx, int sy, int transparent)
{
    auto& target = *static_cast<Target*>(self);
    Require(source->depth == 8 && source->stride == source->width && transparent == 1,
        "Wrong blit format or transparency flag");
    Require(sx == 0 && sy == 0, "Unexpected source offset");
    ++target.draws;
    target.lastX = x;
    target.lastY = y;
    for (int row = 0; row < height; ++row)
        for (int column = 0; column < width; ++column)
        {
            const int dx = x + column, dy = y + row;
            const BYTE pixel = source->pixels[row * source->stride + column];
            if (dx >= 0 && dx < target.width && dy >= 0 && dy < target.height && pixel)
                target.pixels[dy * target.width + dx] = pixel;
        }
    return 1;
}

static void TestHooks()
{
    State& state = Storage();
    state.config = Config();
    state.config.codePage = CP_UTF8;
    state.config.offsets[0] = {-1, -2};
    state.config.offsets[1] = {2, -1};
    state.config.offsets[2] = {-2, 1};
    state.config.offsets[3] = {1, 2};
    InitializeCriticalSection(&state.lock);
    state.original[0] = reinterpret_cast<uintptr_t>(&FallbackRender);
    state.original[1] = reinterpret_cast<uintptr_t>(&FallbackCharacter);
    state.original[2] = reinterpret_cast<uintptr_t>(&FallbackMeasure);
    std::vector<BYTE> display(0x49d0 + 8 * 4, 0);
    auto* palette = reinterpret_cast<PALETTEENTRY*>(display.data() + 0x44);
    palette[0] = {0xfc, 0x00, 0x00, 0}; // Exact red must NOT select transparent zero.
    palette[1] = {0, 0, 0, 0};
    palette[2] = {0xfc, 0xfe, 0xfc, 0};
    palette[3] = {0xfc, 0x00, 0x00, 0};
    palette[4] = {0xa6, 0xa3, 0xa2, 0};
    Require(NearestColour(palette, RGB(0xfc, 0, 0)) == 3, "Selected transparent palette index");
    uintptr_t targetTable[16] = {};
    targetTable[15] = reinterpret_cast<uintptr_t>(&Blit);
    Target target;
    target.vtable = targetTable;
    for (int id = 1; id <= 27; ++id)
    {
        *reinterpret_cast<void**>(display.data() + 0x4950 + id * 4) = reinterpret_cast<void*>(1);
        FontSpec spec;
        Require(GetFontSpec(id, spec), "Missing font mapping");
        DWORD measuredWidth = 0, measuredHeight = 0, drawnWidth = 0, drawnHeight = 0;
        Require(Measure(display.data(), nullptr, id, "Worms 2", &measuredWidth, &measuredHeight) == 1,
            "Measurement hook failed");
        Require(Render(display.data(), nullptr, id, &target, -5, 10, "Worms 2", &drawnWidth, &drawnHeight) == 1,
            "Render hook failed");
        const int group = spec.height == 12 ? 0 : spec.height == 16 ? 1 : spec.height == 24 ? 2 : 3;
        Require(target.lastX == -5 + state.config.offsets[group].x &&
            target.lastY == 10 + state.config.offsets[group].y, "Wrong font group offset");
        Require(measuredWidth == drawnWidth && measuredHeight == drawnHeight && drawnHeight == static_cast<DWORD>(spec.height),
            "Drawing and measurement disagree");
        Require(Character(display.data(), nullptr, id, 'W') == spec.height, "Character query should return height");
        Require(Character(display.data(), nullptr, id, 0) == 0, "Accepted NUL as input");
    }
    Require(target.draws == 27 && fallbackCalls == 0, "Supported fonts unexpectedly fell back");
    for (int id : {24, 25, 26, 27})
    {
        FontSpec spec;
        GetFontSpec(id, spec);
        const COLORREF expected[] = {RGB(252,0,0), RGB(252,254,252), RGB(184,0,0), RGB(166,163,162)};
        Require(spec.height == 21 && spec.colour == expected[id - 24], "Incorrect numeric style");
    }
    FontSpec spec;
    GetFontSpec(6, spec); Require(spec.colour == RGB(128,254,252), "Incorrect cyan");
    GetFontSpec(8, spec); Require(spec.colour == RGB(166,163,162), "Incorrect wht2");
    GetFontSpec(16, spec); Require(spec.colour == RGB(166,163,162), "Incorrect stdwht2");
    DWORD width = 0, height = 0;
    Require(Render(display.data(), nullptr, 0, &target, 0, 0, "x", &width, &height) == 73, "Invalid font didn't fall back");
    Require(Measure(display.data(), nullptr, 28, "x", &width, &height) == 74, "Unknown font didn't fall back");
    Require(Character(display.data(), nullptr, 28, 'x') == 75, "Unknown character query didn't fall back");
    Require(Render(display.data(), nullptr, 1, &target, 0, 0, "\xc3(", &width, &height) == 73,
        "Malformed UTF-8 render didn't fall back");
    Require(Measure(display.data(), nullptr, 1, "\xc3(", &width, &height) == 74,
        "Malformed UTF-8 measurement didn't fall back");
    *reinterpret_cast<void**>(display.data() + 0x4950 + 4) = nullptr;
    Require(Measure(display.data(), nullptr, 1, "x", &width, &height) == 74, "Unloaded font didn't fall back");
    Require(!Hook(), "Hook accepted the test executable");
    delete state.renderer;
    state.renderer = nullptr;
    DeleteCriticalSection(&state.lock);
}

static void Preview(const wchar_t* path)
{
    Config config;
    config.codePage = CP_UTF8;
    const int width = 720, height = 620;
    std::vector<DWORD> pixels(width * height, 0x304050);
    const wchar_t* samples[] = {L"Worms 2  1234567890", L"Za\u017c\u00f3\u0142\u0107 g\u0119\u015bl\u0105 ja\u017a\u0144",
        L"\u041f\u0440\u0438\u0432\u0435\u0442", L"\u65e5\u672c\u8a9e", L"\u0627\u0644\u0639\u0631\u0628\u064a\u0629"};
    int y = 10;
    for (int h : {12, 16, 21, 24})
    {
        for (const wchar_t* sample : samples)
        {
            Mask mask;
            Require(Rasterize(config, sample, h, mask), "Preview rendering failed");
            for (int row = 0; row < h; ++row)
                for (int column = 0; column < mask.width && column < width - 10; ++column)
                {
                    const BYTE shade = mask.pixels[row * mask.width + column];
                    if (shade) pixels[(y + row) * width + column + 10] = shade == 1 ? 0xfcfefc : 0;
                }
            y += h + 4;
        }
        y += 10;
    }
    int x = 10;
    for (int id = 17; id <= 27; ++id)
    {
        FontSpec spec;
        GetFontSpec(id, spec);
        Mask mask;
        Require(Rasterize(config, L"123", spec.height, mask), "Colour preview failed");
        for (int row = 0; row < spec.height; ++row)
            for (int column = 0; column < mask.width && x + column < width; ++column)
            {
                BYTE shade = mask.pixels[row * mask.width + column];
                if (shade) pixels[(y + row) * width + x + column] = shade == 1 ?
                    GetRValue(spec.colour) * 65536 + GetGValue(spec.colour) * 256 + GetBValue(spec.colour) : 0;
            }
        x += mask.width + 10;
    }
    // Weapon labels share the same 16-pixel cell and amount position.
    // Guides show the cell boundaries, including for delayed red labels.
    y = 10;
    const wchar_t* weapons[] = {L"Bazooka", L"Grenade", L"Homing Missile", L"Shotgun",
        L"Uzi", L"Minigun", L"Dragon Ball", L"Holy Hand Grenade", L"Bazooka(2)", L"\u00c9p\u00e9e"};
    for (const wchar_t* weapon : weapons)
    {
        const DWORD colour = std::wcschr(weapon, L'(') ? 0xf67d7e : 0xfcfefc;
        for (int column = 390; column < 710; ++column)
        {
            pixels[(y - 1) * width + column] = 0x506070;
            pixels[(y + 16) * width + column] = 0x506070;
        }
        for (const wchar_t* label : {weapon, L"x3"})
        {
            Mask mask;
            Require(Rasterize(config, label, 16, mask), "Weapon preview failed");
            const int origin = label == weapon ? 400 : 675;
            for (int row = 0; row < 16; ++row)
                for (int column = 0; column < mask.width && origin + column < width; ++column)
                {
                    const BYTE shade = mask.pixels[row * mask.width + column];
                    if (shade) pixels[(y + row) * width + origin + column] = shade == 1 ? colour : 0;
                }
        }
        y += 30;
    }
    BITMAPFILEHEADER fileHeader = {};
    fileHeader.bfType = 0x4d42;
    fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(BITMAPINFOHEADER);
    fileHeader.bfSize = fileHeader.bfOffBits + static_cast<DWORD>(pixels.size() * 4);
    BITMAPINFOHEADER header = {};
    header.biSize = sizeof(header); header.biWidth = width; header.biHeight = -height;
    header.biPlanes = 1; header.biBitCount = 32; header.biCompression = BI_RGB;
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(reinterpret_cast<const char*>(pixels.data()), pixels.size() * 4);
    Require(file.good(), "Cannot save preview BMP");
}

static void TestDllIntegration(const wchar_t* dllPath)
{
    wchar_t absoluteDll[MAX_PATH] = {};
    const DWORD dllLength = GetFullPathNameW(dllPath, MAX_PATH, absoluteDll, nullptr);
    Require(dllLength && dllLength < MAX_PATH, "Cannot resolve DLL path");
    struct WorkingDirectory
    {
        wchar_t original[MAX_PATH] = {};
        bool changed = false;
        ~WorkingDirectory()
        {
            if (changed)
            {
                DeleteFileW(L"fixture.dw2lang");
                DeleteFileW(L"wkDLang.ini");
                SetCurrentDirectoryW(original);
            }
        }
    } directory;
    Require(GetCurrentDirectoryW(MAX_PATH, directory.original) < MAX_PATH, "Cannot save working directory");
    Require(CreateDirectoryW(L"build\\dll-integration", nullptr) || GetLastError() == ERROR_ALREADY_EXISTS,
        "Cannot create DLL integration directory");
    Require(SetCurrentDirectoryW(L"build\\dll-integration") != 0, "Cannot select DLL integration directory");
    directory.changed = true;
    const UINT codePages[] = {1252, 1250, CP_UTF8};
    const char* texts[] = {"caf\xe9", "\xbf\xf3\xb3\xe6", "Za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87"};
    for (int fonts : {0, 1})
        for (int encoding = 0; encoding < 3; ++encoding)
        {
            const char* translated = nullptr;
            // One translation, targeting a private pointer slot in this process.
            // This exercises the actual DLL's parser and unchanged byte patches.
            std::ofstream file(L"fixture.dw2lang", std::ios::binary | std::ios::trunc);
            const auto write = [&file](const auto& value) {
                file.write(reinterpret_cast<const char*>(&value), sizeof(value));
            };
            file.write("DW2Lang", 7);
            const int one = 1, zero = 0;
            write(one); write(codePages[encoding]); write(zero); // Version, encoding, empty language name.
            write(one); write(one); write(one); // String count, string ID, offset count.
            const unsigned long long slot = reinterpret_cast<uintptr_t>(&translated);
            write(slot);
            const int length = static_cast<int>(std::strlen(texts[encoding]));
            write(length);
            file.write(texts[encoding], length);
            file.close();
            Require(file.good(), "Cannot write translation fixture");
            Require(WritePrivateProfileStringW(L"Settings", L"Enabled", L"1", L".\\wkDLang.ini") &&
                WritePrivateProfileStringW(L"Settings", L"Language", L"fixture.dw2lang", L".\\wkDLang.ini") &&
                WritePrivateProfileStringW(L"Settings", L"TrueTypeFonts", fonts ? L"1" : L"0", L".\\wkDLang.ini"),
                "Cannot write DLL integration settings");
            HMODULE dll = LoadLibraryW(absoluteDll);
            Require(dll != nullptr, "wkDLang DLL failed to load");
            const bool preserved = translated && std::strcmp(translated, texts[encoding]) == 0;
            Require(FreeLibrary(dll) != 0, "wkDLang DLL failed to unload");
            Require(preserved, "Font integration changed translation bytes or disabled translation patches");
            // Disabled modules must leave the translation slot untouched.
            translated = nullptr;
            Require(WritePrivateProfileStringW(L"Settings", L"Enabled", L"0", L".\\wkDLang.ini"),
                "Cannot disable DLL fixture");
            dll = LoadLibraryW(absoluteDll);
            Require(dll != nullptr, "Disabled wkDLang DLL failed to load");
            const bool disabled = translated == nullptr;
            Require(FreeLibrary(dll) != 0 && disabled, "Enabled=0 no longer disables translation patches");
        }
    std::cout << "DLL load/unload and translation encodings passed\n";
}

static void TestAllianceFonts(const wchar_t* provider)
{
    Require(!GetModuleHandleW(L"wkExtendedOptions.dll"), "Alliance provider already loaded");
    FontSpec original[28] = {};
    for (int id = 1; id <= 27; ++id) Require(GetFontSpec(id, original[id]), "Missing stock font");
    FontSpec spec;
    Require(!GetFontSpec(28, spec), "Claimed an unknown custom font without alliances");
    HMODULE module = LoadLibraryW(provider);
    Require(module != nullptr, "Cannot load alliance font provider");
    using ConfigureFn = int(__cdecl*)(const int*, int);
    const auto configure = reinterpret_cast<ConfigureFn>(GetProcAddress(module, "SetTestAlliances"));
    Require(configure != nullptr && GetProcAddress(module, "wkExtendedOptions_ResolveFontId"),
            "Missing alliance font ABI exports");
    struct Case { int count, groups[6], colours[6]; };
    const Case cases[] = {
        {6,{4,2,2,2,0,0},{4,2,2,2,1,3}},
        {6,{2,3,4,5,6,1},{2,3,4,5,6,1}},
        {2,{2,1},{2,1}},
        {0,{},{}}
    };
    Config config;
    for (int group = 0; group < 4; ++group) config.offsets[group] = {group + 10, group + 20};
    std::vector<BYTE> display(0x49d0 + 8 * 4, 0);
    GamePalette palette = {};
    palette.usedCount = 28;
    for (int i = 1; i <= 28; ++i)
    {
        palette.usedIndices[i - 1] = static_cast<WORD>(i);
        const COLORREF colour = i == 1 ? RGB(0,0,0) : original[i - 1].colour;
        palette.colours[i][0] = GetRValue(colour);
        palette.colours[i][1] = GetGValue(colour);
        palette.colours[i][2] = GetBValue(colour);
    }
    *reinterpret_cast<GamePalette**>(display.data() + 0x49d0 + 4) = &palette;
    for (int id = 1; id <= 30; ++id)
    {
        *reinterpret_cast<int*>(display.data() + 0x4850 + id * 4) = 1;
        *reinterpret_cast<void**>(display.data() + 0x4950 + id * 4) = reinterpret_cast<void*>(1);
    }
    for (const auto& test : cases)
    {
        Require(configure(test.groups, test.count) == 1, "Cannot configure alliance provider");
        for (int id = 1; id <= 30; ++id)
        {
            int resource = id;
            if (test.count)
            {
                if (id == 28) resource = 9;
                else if (id == 29) resource = 1;
                else if (id == 30) resource = 17;
                else for (int first : {1,9,17})
                    if (id >= first && id < first + test.count)
                        resource = first + test.colours[id - first] - 1;
            }
            if (resource > 27)
            {
                Require(!LoadedFont(display.data(), id, spec), "Disabled alliance alias was rendered");
                continue;
            }
            Require(LoadedFont(display.data(), id, spec) && spec.height == original[resource].height &&
                    spec.colour == original[resource].colour,
                    "TrueType colour/height differs from the native alliance font resource");
            BYTE face = 0, outline = 0;
            FontColours(display.data(), id, spec.colour, face, outline);
            Require(face && outline && palette.colours[face][0] == GetRValue(spec.colour) &&
                    palette.colours[face][1] == GetGValue(spec.colour) &&
                    palette.colours[face][2] == GetBValue(spec.colour),
                    "Alliance text selected the wrong registered palette index");
            const int group = resource >= 24 ? 3 : (resource - 1) / 8;
            const Position offset = DrawOffset(config, id);
            Require(offset.x == config.offsets[group].x && offset.y == config.offsets[group].y,
                    "Alliance font or fixed-red alias used the wrong offset settings");
        }
    }
    Require(FreeLibrary(module) != 0, "Cannot unload alliance provider");
    Require(GetFontSpec(1, spec) && spec.colour == original[1].colour && !GetFontSpec(28, spec),
            "Kept a stale resolver after the alliance DLL was unloaded");
    std::cout << "Alliance font bridge, all colours/sizes, fixed red warnings, offsets and load order passed\n";
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        NativeMapping mapping(argc > 1);
        TestOffsetSettings();
        std::cout << "Configuration, code pages and offset inheritance passed\n";
        TestRasterization();
        std::cout << "Unicode rasterization, weapon baselines and cache bounds passed\n";
        TestHooks();
        std::cout << "Font IDs 1-27, matching measurements and original fallback passed\n";
        if (argc > 1) TestFixtures(argv[1], mapping.image);
        if (argc > 2) Preview(argv[2]);
        if (argc > 3) TestDllIntegration(argv[3]);
        if (argc > 4) TestAllianceFonts(argv[4]);
        std::cout << "TrueType font tests passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
