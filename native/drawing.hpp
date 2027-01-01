#pragma once
#include "model.hpp"
#include <array>
#include <d2d1.h>
#include <dwrite.h>
#include <cmath>
#include <memory>

namespace todo {
constexpr COLORREF background = RGB(242, 242, 247);
constexpr COLORREF card = RGB(253, 253, 254);
constexpr COLORREF ink = RGB(28, 28, 30);
constexpr COLORREF gray = RGB(142, 142, 147);
constexpr COLORREF light = RGB(174, 174, 178);
constexpr COLORREF blue = RGB(0, 122, 255);
constexpr COLORREF green = RGB(52, 199, 89);
constexpr COLORREF red = RGB(255, 59, 48);
constexpr COLORREF button = RGB(229, 229, 234);
constexpr COLORREF white = RGB(255, 255, 255);

inline int width(RECT r) {
    return r.right - r.left;
}
inline int height(RECT r) {
    return r.bottom - r.top;
}
inline int midX(RECT r) {
    return (r.left + r.right) / 2;
}
inline int midY(RECT r) {
    return (r.top + r.bottom) / 2;
}
inline RECT box(int x, int y, int w, int h) {
    return {x, y, x + w, y + h};
}
inline RECT grown(RECT r, int d) {
    InflateRect(&r, d, d);
    return r;
}
inline bool overlaps(RECT a, RECT b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}
inline RECT intersect(RECT a, RECT b) {
    RECT out{};
    IntersectRect(&out, &a, &b);
    return out;
}

class Font {
    HFONT h = nullptr;

  public:
    int px = 0;
    int line = 0;
    bool strike = false;
    Font() = default;
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
    ~Font() {
        if (h) DeleteObject(h);
    }
    operator HFONT() const { return h; }
    void set(HDC dc, int size, int weight = FW_NORMAL, bool strikeOut = false) {
        auto next =
            CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, strikeOut, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        if (!next) throw std::runtime_error("Font");
        if (h) DeleteObject(h);
        h = next;
        px = size;
        strike = strikeOut;
        auto old = SelectObject(dc, h);
        TEXTMETRICW metric{};
        GetTextMetricsW(dc, &metric);
        line = metric.tmHeight;
        SelectObject(dc, old);
    }
};

struct Fonts {
    Font body, done, title, clock, menu, small, empty;
    void set(HDC dc, double scale) {
        auto px = [scale](int value) { return int(std::lround(value * scale)); };
        body.set(dc, px(14));
        done.set(dc, px(14), FW_NORMAL, true);
        title.set(dc, px(18), FW_BOLD);
        clock.set(dc, px(14), FW_SEMIBOLD);
        menu.set(dc, px(13));
        small.set(dc, px(11));
        empty.set(dc, px(16));
    }
};

inline int textWidth(HDC dc, const Font& f, const std::wstring& s) {
    auto old = SelectObject(dc, f);
    SIZE sz{};
    std::array<WORD, 1024> glyphs;
    DWORD n = s.size() <= glyphs.size()
                  ? GetGlyphIndicesW(dc, s.data(), int(s.size()), glyphs.data(), GGI_MARK_NONEXISTING_GLYPHS)
                  : GDI_ERROR;
    if (n == GDI_ERROR || n != s.size() ||
        std::find(glyphs.begin(), glyphs.begin() + n, 0xffff) != glyphs.begin() + n)
        sz.cx = INT_MAX / 4;
    else
        GetTextExtentPointI(dc, glyphs.data(), int(n), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

template <typename T> inline void release(T*& obj) {
    if (obj) obj->Release();
    obj = nullptr;
}

struct Line {
    int height = 0;
    bool wrapped = false;
    std::shared_ptr<IDWriteTextLayout> layout;
};

// GDI draws the common single-line Chinese/Latin case directly. Load the
// system shaping engine only for complex scripts, emoji or text that wraps.
class Typesetter {
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dwrite = nullptr;
    ID2D1DCRenderTarget* target = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteTextFormat* format = nullptr;
    int lastSize = 0;
    bool attempted = false;

    bool initialize(int px) {
        if (!attempted) {
            attempted = true;
            HMODULE mod2d = LoadLibraryExW(L"d2d1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            HMODULE modWrite = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!mod2d || !modWrite) return false;
            using Create2D = HRESULT(WINAPI*)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
            auto create2D =
                reinterpret_cast<Create2D>(reinterpret_cast<void*>(GetProcAddress(mod2d, "D2D1CreateFactory")));
            auto createWrite = reinterpret_cast<decltype(&DWriteCreateFactory)>(
                reinterpret_cast<void*>(GetProcAddress(modWrite, "DWriteCreateFactory")));
            if (!create2D || !createWrite) return false;
            create2D(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                     reinterpret_cast<void**>(&d2d));
            createWrite(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(&dwrite));
        }
        if (!d2d || !dwrite) return false;
        if (!target) {
            auto prop = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
            if (FAILED(d2d->CreateDCRenderTarget(&prop, &target))) return false;
        }
        if (!brush && FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0), &brush))) return false;
        if (!format || px != lastSize) {
            release(format);
            if (FAILED(dwrite->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, float(px),
                                                L"zh-CN", &format)))
                return false;
            lastSize = px;
        }
        return true;
    }
    static bool basic(wchar_t c) {
        return (c >= 32 && c <= 126) || (c >= 0x4e00 && c <= 0x9fff) || (c >= 0x3000 && c <= 0x303f) ||
               (c >= 0xff01 && c <= 0xff5e) || (c >= 0x2010 && c <= 0x2027);
    }

  public:
    ~Typesetter() {
        release(brush);
        release(target);
        release(format);
        release(dwrite);
        release(d2d);
    }
    Line measure(HDC dc, const Font& f, const std::wstring& text, int available) {
        if (text.size() < 1024 && std::all_of(text.begin(), text.end(), basic) &&
            textWidth(dc, f, text) <= available)
            return {f.line, false, {}};
        IDWriteTextLayout* layout = nullptr;
        if (initialize(f.px) && SUCCEEDED(dwrite->CreateTextLayout(text.data(), UINT32(text.size()), format,
                                                                   float(available), 1.0e8f, &layout))) {
            DWRITE_TEXT_METRICS m{};
            if (f.strike) layout->SetStrikethrough(TRUE, {0, UINT32(text.size())});
            if (SUCCEEDED(layout->GetMetrics(&m))) {
                auto ptr =
                    std::shared_ptr<IDWriteTextLayout>(layout, [](IDWriteTextLayout* t) { t->Release(); });
                return {int(std::ceil(m.height)), true, std::move(ptr)};
            }
            layout->Release();
        }
        auto old = SelectObject(dc, f);
        auto rect = box(0, 0, available, 0);
        DrawTextW(dc, text.data(), int(text.size()), &rect,
                  DT_CALCRECT | DT_NOPREFIX | DT_WORDBREAK | DT_EDITCONTROL);
        SelectObject(dc, old);
        return {height(rect), true, {}};
    }

    bool draw(HDC dc, RECT area, const Line& line, COLORREF color, int fontSize) {
        if (!line.layout || !initialize(fontSize)) return false;
        RECT clip;
        GetClipBox(dc, &clip);
        auto visible = intersect(clip, area);
        if (IsRectEmpty(&visible)) return true;
        auto origin =
            D2D1::Point2F(float(area.left - visible.left), float(midY(area) - line.height / 2 - visible.top));
        auto physical = visible;
        POINT offset{};
        GetViewportOrgEx(dc, &offset);
        OffsetRect(&physical, offset.x, offset.y);
        SetViewportOrgEx(dc, 0, 0, nullptr);
        bool ok = false;
        if (SUCCEEDED(target->BindDC(dc, &physical))) {
            target->BeginDraw();
            brush->SetColor(
                D2D1::ColorF(GetRValue(color) / 255.f, GetGValue(color) / 255.f, GetBValue(color) / 255.f));
            // D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT (missing in old MinGW headers).
            target->DrawTextLayout(origin, line.layout.get(), brush, static_cast<D2D1_DRAW_TEXT_OPTIONS>(4));
            HRESULT hr = target->EndDraw();
            if (hr == HRESULT(D2DERR_RECREATE_TARGET)) {
                release(brush);
                release(target);
            }
            ok = SUCCEEDED(hr);
        }
        SetViewportOrgEx(dc, offset.x, offset.y, nullptr);
        return ok;
    }
};

// A buffer only as big as the dirty rectangle. It is released before the
// window becomes idle. Coordinates in the drawing code remain client pixels.
inline DWORD pixel(COLORREF c) {
    return (DWORD(GetRValue(c)) << 16) | (DWORD(GetGValue(c)) << 8) | GetBValue(c);
}
class Surface {
    HDC destination, buffer;
    HBITMAP bitmap;
    HGDIOBJ previous;

  public:
    DWORD* pixels = nullptr;
    const RECT dirty;
    Surface(HDC dest, RECT update) : destination(dest), dirty(update) {
        buffer = CreateCompatibleDC(dest);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width(dirty);
        info.bmiHeader.biHeight = -height(dirty);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* data = nullptr;
        bitmap = CreateDIBSection(dest, &info, DIB_RGB_COLORS, &data, nullptr, 0);
        pixels = static_cast<DWORD*>(data);
        if (!buffer || !bitmap) {
            if (bitmap) DeleteObject(bitmap);
            if (buffer) DeleteDC(buffer);
            throw std::runtime_error("Buffer");
        }
        previous = SelectObject(buffer, bitmap);
        SetBkMode(buffer, TRANSPARENT);
        SetViewportOrgEx(buffer, -dirty.left, -dirty.top, nullptr);
        std::fill_n(pixels, size_t(width(dirty)) * height(dirty), pixel(background));
    }
    ~Surface() {
        BitBlt(destination, dirty.left, dirty.top, width(dirty), height(dirty), buffer, dirty.left, dirty.top,
               SRCCOPY);
        SelectObject(buffer, previous);
        DeleteObject(bitmap);
        DeleteDC(buffer);
    }
    HDC dc() const { return buffer; }

    void text(RECT r, const Font& font, const std::wstring& s, COLORREF color, bool center = false,
              const Line* line = nullptr) {
        if (s.empty() || !overlaps(r, dirty)) return;
        auto old = SelectObject(buffer, font);
        SetTextColor(buffer, color);
        if (line && line->wrapped) {
            r.top = midY(r) - line->height / 2;
            DrawTextW(buffer, s.data(), int(s.size()), &r, DT_NOPREFIX | DT_WORDBREAK | DT_EDITCONTROL);
        } else {
            const int x = center ? midX(r) - textWidth(buffer, font, s) / 2 : r.left;
            ExtTextOutW(buffer, x, midY(r) - font.line / 2, ETO_CLIPPED | ETO_IGNORELANGUAGE, &r, s.data(),
                        UINT(std::min<size_t>(s.size(), 8192)), nullptr);
        }
        SelectObject(buffer, old);
    }
};

// Opaque fills use spans. Only edges, shadows and the small controls
// need per-pixel coverage. All regions are clipped to the dirty bitmap.
class Shapes {
    Surface& surface;
    RECT bounds;
    DWORD* at(int x, int y) const {
        return surface.pixels + size_t(y - surface.dirty.top) * width(surface.dirty) + (x - surface.dirty.left);
    }
    static void blend(DWORD& dst, DWORD src, int opacity) {
        if (opacity >= 255) {
            dst = src;
            return;
        }
        if (opacity <= 0) return;
        const DWORD rb = 0xff00ff, g = 0x00ff00;
        unsigned a = unsigned(opacity), b = 256 - a;
        dst = ((((dst & rb) * b + (src & rb) * a) >> 8) & rb) | ((((dst & g) * b + (src & g) * a) >> 8) & g);
    }
    // Only walk the four edges when drawing a border or shadow.
    template <class Paint> void border(RECT r, int radius, int grow, int inside, Paint paint) {
        auto clip = intersect(bounds, grown(r, grow));
        if (IsRectEmpty(&clip)) return;
        int edge = std::max(radius, inside);
        for (int y = clip.top; y < clip.bottom; ++y) {
            float dy = float(std::max(r.top + radius - y, y + 1 - r.bottom + radius)) - 0.5f;
            int skipTo = y >= r.top + inside && y < r.bottom - inside ? r.right - edge : 0;
            for (int x = clip.left; x < clip.right;) {
                if (x >= r.left + edge && x < skipTo) {
                    x = skipTo;
                    continue;
                }
                float dx = float(std::max(r.left + radius - x, x + 1 - r.right + radius)) - 0.5f;
                float distance =
                    (dx <= 0 || dy <= 0 ? std::max(dx, dy) : std::sqrt(dx * dx + dy * dy)) - radius;
                paint(*at(x, y), distance, x, y);
                ++x;
            }
        }
    }

  public:
    explicit Shapes(Surface& s) : surface(s), bounds(s.dirty) { GdiFlush(); }
    void clip(RECT r) { bounds = intersect(surface.dirty, r); }

    void round(RECT r, int radius, COLORREF c, int alpha = 255) {
        auto area = intersect(bounds, r);
        if (IsRectEmpty(&area)) return;
        const DWORD color = pixel(c);
        const int rad = std::min({radius, width(r) / 2, height(r) / 2});
        for (int y = area.top; y < area.bottom; ++y) {
            const int dy = std::max(r.top + rad - y, y + 1 - r.bottom + rad);
            float inset = 0;
            if (dy > 0) inset = rad - std::sqrt(rad * rad - (dy - 0.5f) * (dy - 0.5f));
            const int left = r.left + int(inset), right = r.right - int(inset);
            int x0 = std::max(left, int(area.left)), x1 = std::min(right, int(area.right));
            if (x1 <= x0) continue;
            int edge = int((1 - (inset - int(inset))) * alpha + 0.5f);
            if (x0 == left) blend(*at(x0++, y), color, edge);
            if (x1 == right && x1 > x0) blend(*at(--x1, y), color, edge);
            if (x1 <= x0) continue;
            auto* span = at(x0, y);
            if (alpha == 255)
                std::fill_n(span, x1 - x0, color);
            else
                for (int i = 0; i < x1 - x0; ++i) blend(span[i], color, alpha);
        }
    }
    void circle(RECT r, COLORREF c) {
        auto area = intersect(bounds, r);
        float radius = std::min(width(r), height(r)) * .5f;
        auto color = pixel(c);
        for (int y = area.top; y < area.bottom; ++y) {
            float dy = y + .5f - (r.top + r.bottom) * .5f;
            for (int x = area.left; x < area.right; ++x) {
                float dx = x + .5f - (r.left + r.right) * .5f;
                float amount = radius + .5f - std::sqrt(dx * dx + dy * dy);
                blend(*at(x, y), color, int(amount * 255));
            }
        }
    }
    void outline(RECT r, int radius, COLORREF c, float thickness, bool dashed = false) {
        int pad = int(thickness + 1);
        int dash = std::max(3, int(thickness * 3));
        border(r, radius, pad, pad, [&](DWORD& dest, float distance, int x, int y) {
            if (dashed && ((x + y) / dash) % 2) return;
            blend(dest, pixel(c), int((thickness * .5f + .5f - std::abs(distance)) * 255));
        });
    }
    void line(int x1, int y1, int x2, int y2, COLORREF c, float stroke) {
        auto r = box(std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1) + 1, std::abs(y2 - y1) + 1);
        auto area = intersect(bounds, grown(r, int(stroke + 1)));
        float dx = float(x2 - x1), dy = float(y2 - y1), len = std::max(1.f, dx * dx + dy * dy);
        for (int y = area.top; y < area.bottom; ++y) {
            for (int x = area.left; x < area.right; ++x) {
                float ax = x + .5f - x1, ay = y + .5f - y1;
                float t = std::clamp((ax * dx + ay * dy) / len, 0.f, 1.f);
                ax -= t * dx;
                ay -= t * dy;
                blend(*at(x, y), pixel(c), int((stroke * .5f + .5f - std::sqrt(ax * ax + ay * ay)) * 255));
            }
        }
    }
    void shadow(RECT r, int radius, int spread, int strength) {
        const int offset = std::max(1, spread / 5);
        OffsetRect(&r, 0, offset);
        border(r, radius, spread, offset + 1, [&](DWORD& dest, float d, int, int) {
            float t = std::clamp(1.f - d / spread, 0.f, 1.f);
            blend(dest, 0, int(t * t * strength * .68f + .5f));
        });
    }
};
} // namespace todo
