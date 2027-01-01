#pragma once
#include "drawing.hpp"
#include <array>

namespace todo {
enum class Part { None, Close, Size, Minimize, Clear, Add, Input, Row, Check, Delete, Scroll, Menu, Retry };
struct Hit {
    Part part = Part::None;
    int index = -1;
    bool operator==(const Hit& b) const { return part == b.part && index == b.index; }
    bool operator!=(const Hit& b) const { return !(*this == b); }
};
struct Row {
    int index;
    RECT rect, check, label, remove;
    Line line;
};

struct View {
    double dpi = 1, scale = 1;
    int w = 0, h = 0, gap = 1, baseHeight = 0, menuRow = 0, scroll = 0;
    RECT client{}, header{}, clockRect{}, clearBtn{}, input{}, inputText{}, plus{};
    RECT list{}, menuRect{}, thumb{}, notice{};
    std::array<RECT, 3> lights{};
    Fonts fonts;
    Typesetter type;
    Hit hover;
    int dragging = -1, target = -1, editing = -1, keyboard = -1;
    bool menu = false;
    DWORD error = 0;
    std::wstring time, draft;
    std::vector<Row> rows;

    int px(double v) const { return int(std::lround(v * dpi)); }
    int count() const { return int(heights.size()); }
    int total() const { return offsets.empty() ? 0 : std::max(0, offsets.back() - gap); }
    int maxScroll() const { return std::max(0, total() - height(list)); }
    int thumbTravel() const { return height(list) - height(thumb); }

    void resize(HDC dc, int widthPx, int heightPx, int dpiValue) {
        w = widthPx;
        h = heightPx;
        dpi = dpiValue / 96.0;
        scale = std::clamp(w / dpi / 340.0, 0.8, 1.2);
        fonts.set(dc, scale * dpi);
        client = box(0, 0, w, h);
        const int pad = px(12);
        header = box(pad, pad, w - 2 * pad, px(8 + 18 * 1.27 * scale));
        const int cy = midY(header);
        for (int i = 0; i < 3; ++i) lights[i] = box(px(12 + i * 16), cy - px(5), px(10), px(10));
        int cw = std::max(px(39 * scale), textWidth(dc, fonts.clock, L"00:00") + px(1));
        clockRect = box(w - pad - cw, header.top, cw, height(header));
        int bw = px(20 + 34 * scale), bh = px(6 + 15 * scale);
        clearBtn = box(clockRect.left - px(8) - bw, cy - bh / 2, bw, bh);
        input = box(pad, header.bottom + px(8), w - pad * 2, px(22 + 20 * scale));
        plus = box(input.left + px(8), input.top, px(21 * scale + 6), height(input));
        inputText =
            box(plus.right + px(2), input.top, input.right - px(12) - plus.right - px(2), height(input));
        list = {pad, input.bottom + px(10), w - pad, h - pad - px(2)};
        notice = box(pad, h - pad - px(33), w - pad * 2, px(33));
        if (error) list.bottom = notice.top - px(4);
        menuRow = px(16 + 18 * scale);
        const int menuWidth = px(160);
        const int left = std::clamp(int(clearBtn.right) - menuWidth, pad, w - pad - menuWidth);
        menuRect = box(left, clearBtn.bottom + px(4), menuWidth, px(8) + 3 * menuRow);
        gap = std::max(1, px(1));
        baseHeight = px(22 + std::max(20., 19.6 * scale));
        resetRows();
    }

    const Row* row(int i) const {
        if (rows.empty() || i < rows.front().index || i > rows.back().index) return nullptr;
        return &rows[size_t(i - rows.front().index)];
    }
    int atY(int y) const {
        if (y < list.top || y >= list.bottom) return -1;
        for (auto& r : rows)
            if (y >= r.rect.top && y < r.rect.bottom) return r.index;
        return -1;
    }

    // The heights of unseen rows are initially estimated as one line. A prefix
    // table finds the first visible row without creating a control for each task.
    void resetRows(bool keepAnchor = false) {
        if (keepAnchor && !rows.empty()) {
            // Preserve the top index when the heights of offscreen rows are
            // invalidated after an edit, delete or reorder.
            int clipped = std::clamp(int(list.top - rows.front().rect.top), 0, baseHeight - 1);
            scroll = rows.front().index * (baseHeight + gap) + clipped;
        }
        rows.clear();
        heights.clear();
        offsets.clear();
    }
    void layout(HDC dc, const Board& data, bool stickBottom = false) {
        if (data.size() != heights.size() || offsets.empty()) {
            heights.assign(data.size(), baseHeight);
            offsets.resize(data.size() + 1);
            for (size_t i = 0; i < offsets.size(); ++i) offsets[i] = int(i) * (baseHeight + gap);
        }
        scroll = std::clamp(scroll, 0, maxScroll());
        int first = int(std::upper_bound(offsets.begin(), offsets.end(), scroll) - offsets.begin()) - 1;
        const int available = width(list) - px(86);
        int remaining = height(list) + (stickBottom ? gap : scroll - offsets[first]);
        int changed = count();
        std::vector<Row> next;
        next.reserve(height(list) / baseHeight + 2);
        // From End or the scrollbar bottom, measure backwards. The final row
        // stays visible even when every previously unseen row wraps.
        for (int i = stickBottom ? count() - 1 : first; i >= 0 && i < count() && remaining > 0;
             i += stickBottom ? -1 : 1) {
            const auto& item = data[i];
            auto cached = row(i);
            auto info = cached ? cached->line
                               : type.measure(dc, item.done ? fonts.done : fonts.body, item.text, available);
            int rh = std::max(baseHeight, info.height + px(22));
            if (heights[i] != rh) {
                heights[i] = rh;
                changed = std::min(changed, i);
            }
            next.push_back({i, {}, {}, {}, {}, std::move(info)});
            remaining -= rh + gap;
        }
        for (int i = changed; i < count(); ++i) offsets[i + 1] = offsets[i] + heights[i] + gap;
        if (stickBottom) {
            scroll = maxScroll();
            std::reverse(next.begin(), next.end());
        }
        rows.swap(next);
        for (auto& r : rows) {
            int y = list.top + offsets[r.index] - scroll, rh = heights[r.index], cy = y + rh / 2;
            r.rect = box(list.left, y, width(list), rh);
            r.check = box(list.left + px(13), cy - px(10), px(20), px(20));
            r.label = box(list.left + px(43), y, available, rh);
            r.remove = box(list.right - px(33), cy - px(10), px(20), px(20));
        }
        if (maxScroll()) {
            int len = std::max(px(24), int(double(height(list)) * height(list) / total()));
            int y = list.top + int(std::round(double(height(list) - len) * scroll / maxScroll()));
            thumb = box(list.right - px(4), y, px(4), len);
        } else
            thumb = {};
    }
    int topFor(int i) const {
        if (i < 0 || i >= count()) return scroll;
        if (offsets[i] < scroll) return offsets[i];
        return std::max(scroll, offsets[i] + heights[i] - height(list));
    }
    Hit hit(POINT p) const {
        if (menu && PtInRect(&menuRect, p)) {
            int i = std::clamp((int(p.y) - menuRect.top - px(4)) / menuRow, 0L, 2L);
            return {Part::Menu, i};
        }
        if (error && PtInRect(&notice, p)) return {Part::Retry};
        for (int i = 0; i < 3; ++i) {
            auto r = grown(lights[i], px(3));
            if (PtInRect(&r, p)) return {std::array<Part, 3>{Part::Close, Part::Size, Part::Minimize}[i]};
        }
        if (PtInRect(&clearBtn, p)) return {Part::Clear};
        if (PtInRect(&input, p)) return {p.x <= plus.right ? Part::Add : Part::Input};
        if (!PtInRect(&list, p)) return {};
        if (maxScroll() && p.x >= thumb.left - px(2)) return {Part::Scroll};
        const auto* r = row(atY(p.y));
        if (!r) return {};
        auto check = grown(r->check, px(4)), remove = grown(r->remove, px(4));
        if (PtInRect(&check, p)) return {Part::Check, r->index};
        if (PtInRect(&remove, p)) return {Part::Delete, r->index};
        return {Part::Row, r->index};
    }

    void paint(HDC dc, RECT update, const Board& data) {
        if (IsRectEmpty(&update)) return;
        Surface s(dc, update);
        if (overlaps(header, update) || overlaps(grown(input, px(16)), update)) paintHeader(s);
        if (overlaps(list, update)) paintRows(s, data);
        if (error && overlaps(notice, update)) {
            {
                Shapes a(s);
                a.round(notice, px(9), RGB(255, 230, 226));
            }
            auto message = error == ERROR_REVISION_MISMATCH
                               ? L"文件已更改，关闭时可另存副本"
                               : (L"保存失败 (" + std::to_wstring(error) + L")，点此重试");
            s.text(notice, fonts.small, message, RGB(178, 33, 25), true);
        }
        if (menu && overlaps(grown(menuRect, px(18)), update)) paintMenu(s);
    }

  private:
    std::vector<int> heights, offsets;
    void paintHeader(Surface& s) {
        int cx = midX(plus), cy = midY(plus), arm = px(5 * scale);
        {
            Shapes a(s);
            a.circle(lights[0], RGB(255, 95, 87));
            a.circle(lights[1], RGB(254, 188, 46));
            a.circle(lights[2], RGB(40, 200, 64));
            a.round(clearBtn, height(clearBtn) / 2, hover.part == Part::Clear ? RGB(209, 209, 214) : button);
            int x = clearBtn.right - px(15), y = midY(clearBtn);
            a.line(x - px(2), y - px(1), x, y + px(1), RGB(99, 99, 102), float(dpi));
            a.line(x, y + px(1), x + px(2), y - px(1), RGB(99, 99, 102), float(dpi));
            a.shadow(input, px(12), px(15), 19);
            a.round(input, px(12), card);
            auto c = hover.part == Part::Add ? RGB(0, 86, 204) : blue;
            a.line(cx - arm, cy, cx + arm, cy, c, float(1.1 * dpi));
            a.line(cx, cy - arm, cx, cy + arm, c, float(1.1 * dpi));
        }
        s.text({px(66), header.top, clearBtn.left, header.bottom}, fonts.title, L"待办", ink);
        s.text(clockRect, fonts.clock, time, gray, true);
        auto clearText = clearBtn;
        clearText.left += px(10);
        clearText.right -= px(18);
        s.text(clearText, fonts.small, L"清空", RGB(99, 99, 102));
        if (editing != -2) {
            if (draft.empty())
                s.text(inputText, fonts.body, L"添加新的待办事项...", light);
            else {
                auto old = SelectObject(s.dc(), fonts.body);
                SetTextColor(s.dc(), ink);
                DrawTextW(s.dc(), draft.data(), int(draft.size()), &inputText,
                          DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
                SelectObject(s.dc(), old);
            }
        }
    }
    void paintRows(Surface& s, const Board& data) {
        if (!data.size()) {
            s.text(list, fonts.empty, L"暂无待办", light, true);
            return;
        }
        {
            Shapes a(s);
            a.clip(list);
            for (auto& r : rows) {
                if (!overlaps(grown(r.rect, px(3)), s.dirty)) continue;
                const bool hot = hover.index == r.index && hover.part != Part::Menu;
                const bool moving = dragging == r.index;
                const bool done = data[r.index].done;
                if (moving || hot) a.shadow(r.rect, px(10), px(5), moving ? 35 : 16);
                a.round(r.rect, px(10), moving ? RGB(239, 246, 255) : card);
                if (target == r.index || keyboard == r.index)
                    a.outline(grown(r.rect, -1), px(10), blue, float(dpi), target == r.index);
                a.circle(r.check, done ? green : blue);
                if (done) {
                    int x = r.check.left, y = r.check.top;
                    a.line(x + px(5), y + px(10), x + px(9), y + px(14), white, float(2 * dpi));
                    a.line(x + px(9), y + px(14), x + px(15), y + px(7), white, float(2 * dpi));
                } else {
                    auto fill = hot && hover.part == Part::Check ? RGB(230, 242, 255) : card;
                    a.circle(grown(r.check, -px(2)), fill);
                }
                if (hot && dragging < 0) {
                    bool onDelete = hover.part == Part::Delete;
                    if (onDelete) a.round(r.remove, px(4), RGB(255, 235, 234));
                    int x = midX(r.remove), y = midY(r.remove), d = px(3);
                    auto c = onDelete ? red : light;
                    a.line(x - d, y - d, x + d, y + d, c, float(1.2 * dpi));
                    a.line(x - d, y + d, x + d, y - d, c, float(1.2 * dpi));
                }
            }
            if (maxScroll()) a.round(thumb, px(2), RGB(0, 0, 0), hover.part == Part::Scroll ? 77 : 38);
        }
        int old = SaveDC(s.dc());
        IntersectClipRect(s.dc(), list.left, list.top, list.right, list.bottom);
        for (auto& r : rows) {
            if (!overlaps(r.label, s.dirty) || editing == r.index) continue;
            const auto& item = data[r.index];
            auto color = item.done ? light : ink;
            const auto& font = item.done ? fonts.done : fonts.body;
            if (!type.draw(s.dc(), r.label, r.line, color, font.px))
                s.text(r.label, font, item.text, color, false, &r.line);
        }
        RestoreDC(s.dc(), old);
    }
    void paintMenu(Surface& s) {
        static const wchar_t* labels[] = {L"清空已完成待办", L"清空待办", L"清空全部"};
        auto rectFor = [this](int i) {
            return box(menuRect.left + px(4), menuRect.top + px(4) + i * menuRow, width(menuRect) - px(8),
                       menuRow);
        };
        {
            Shapes a(s);
            a.shadow(menuRect, px(12), px(18), 45);
            a.round(menuRect, px(12), white);
            if (hover.part == Part::Menu) a.round(rectFor(hover.index), px(8), RGB(230, 242, 255));
        }
        for (int i = 0; i < 3; ++i) {
            auto r = rectFor(i);
            r.left += px(14);
            s.text(r, fonts.menu, labels[i], hover == Hit{Part::Menu, i} ? blue : ink);
        }
    }
};
} // namespace todo
