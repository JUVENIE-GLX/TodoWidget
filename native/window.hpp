#pragma once
#include "storage.hpp"
#include "view.hpp"
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>

namespace todo {
struct Preset {
    const char* key;
    int w, h;
};
constexpr Preset sizes[] = {{"small", 280, 420}, {"medium", 340, 540}, {"large", 420, 660}};
constexpr UINT trayClick = WM_APP + 1, restoreRequest = WM_APP + 2;
constexpr UINT_PTR clockTimer = 1, dragTimer = 2, flushTimer = 3;
constexpr int noEdit = -1, newTask = -2;

inline int systemDpi() {
    HDC dc = GetDC(nullptr);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    return dpi > 0 ? dpi : 96;
}
inline RECT workArea(HWND hwnd = nullptr) {
    MONITORINFO m{};
    m.cbSize = sizeof(m);
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &m)) return m.rcWork;
    RECT fallback{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &fallback, 0);
    return fallback;
}
inline RECT placement(RECT area, RECT desired) {
    int w = std::min(width(area), width(desired)), h = std::min(height(area), height(desired));
    int x = desired.left, y = desired.top;
    if (x < area.left - w / 2 || x > area.right - w / 2 || y < area.top - h / 2 || y > area.bottom - h / 2) {
        x = midX(area) - w / 2;
        y = midY(area) - h / 2;
    }
    // Leave the header reachable even if the last screen has disappeared.
    return box(std::clamp(x, int(area.left), int(area.right) - w),
               std::clamp(y, int(area.top), int(area.bottom) - h), w, h);
}
inline SYSTEMTIME localNow() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    return t;
}

class Widget {
    JsonFile dataFile, settingsFile;
    Json settings;
    Board board;
    View v;
    std::unique_ptr<SaveQueue> saves;
    HWND hwnd = nullptr, edit = nullptr;
    WNDPROC originalEditProc = nullptr;
    HBRUSH editBrush = nullptr;
    HICON icon = nullptr;
    UINT taskbarCreated = 0;
    int dpi = 96, sizeIndex = 1, wheel = 0;
    bool composing = false, inTray = false, endingEdit = false, shutdown = false;
    Hit pressed;
    POINT origin{}, pointer{};
    int thumbOffset = 0;
    std::string lastSettings;

    static LRESULT CALLBACK windowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Widget*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<Widget*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(h, msg, wp, lp);
        try {
            return self->message(msg, wp, lp);
        } catch (const std::exception&) {
            if (msg != WM_PAINT && msg != WM_PRINTCLIENT)
                MessageBoxW(h, L"操作未完成。请检查剩余内存和文件权限。", L"待办", MB_OK | MB_ICONERROR);
            return 0;
        }
    }

    void redraw(const RECT* r = nullptr) { InvalidateRect(hwnd, r, FALSE); }
    void layout(bool reset = false, bool stickBottom = false) {
        // A short list need not repaint every empty pixel below the last row.
        auto bottom = [this]() {
            if (v.rows.empty() || v.maxScroll()) return v.list.bottom;
            return std::min(v.list.bottom, v.rows.back().rect.bottom + v.px(7));
        };
        LONG before = bottom();
        if (reset) v.resetRows(v.scroll != 0);
        HDC dc = GetDC(hwnd);
        v.layout(dc, board, stickBottom);
        ReleaseDC(hwnd, dc);
        auto dirty = v.list;
        dirty.bottom = std::max(before, bottom());
        redraw(&dirty);
    }
    void resize() {
        if (IsIconic(hwnd)) return;
        RECT r{};
        GetClientRect(hwnd, &r);
        if (width(r) < 1 || height(r) < 1) return;
        HDC dc = GetDC(hwnd);
        v.resize(dc, width(r), height(r), dpi);
        v.layout(dc, board);
        ReleaseDC(hwnd, dc);
        v.menu = false;
        if (v.editing != noEdit) positionEdit();
        redraw();
    }
    void roundWindow() {
        DWORD round = 2;
        if (FAILED(DwmSetWindowAttribute(hwnd, 33, &round, sizeof(round)))) {
            auto r = CreateRoundRectRgn(0, 0, v.w + 1, v.h + 1, v.px(28), v.px(28));
            if (r && !SetWindowRgn(hwnd, r, TRUE)) DeleteObject(r);
        }
    }
    void changeSize() {
        sizeIndex = (sizeIndex + 1) % 3;
        auto size = sizes[sizeIndex];
        RECT r{};
        GetWindowRect(hwnd, &r);
        auto next = placement(workArea(hwnd), box(r.left, r.top, v.px(size.w), v.px(size.h)));
        SetWindowPos(hwnd, nullptr, next.left, next.top, width(next), height(next), SWP_NOZORDER);
        savePosition(false);
    }
    bool savePosition(bool showError) {
        WINDOWPLACEMENT loc{};
        loc.length = sizeof(loc);
        if (!GetWindowPlacement(hwnd, &loc)) return false;
        auto r = loc.rcNormalPosition;
        if (!IsIconic(hwnd)) GetWindowRect(hwnd, &r);
        settings["size"] = sizes[sizeIndex].key;
        settings["x"] = MulDiv(r.left, 96, dpi);
        settings["y"] = MulDiv(r.top, 96, dpi);
        auto encoded = settings.dump();
        if (encoded == lastSettings) return true;
        auto error = settingsFile.save(encoded);
        if (!error)
            lastSettings = encoded;
        else if (showError)
            MessageBoxW(hwnd, L"窗口设置保存失败，原设置文件未被覆盖。", L"待办", MB_OK | MB_ICONWARNING);
        return error == 0;
    }
    void submit() {
        saves->submit(board.snapshot());
        if (IsIconic(hwnd) || !SetTimer(hwnd, flushTimer, 750, nullptr)) saves->requestFlush();
    }
    void changed(int reveal = -1) {
        v.keyboard = -1;
        submit();
        bool atEnd = v.maxScroll() > 0 && v.scroll == v.maxScroll();
        layout(true, atEnd);
        if (reveal >= 0) ensureVisible(reveal);
        if (!IsIconic(hwnd)) setHover(v.hit(pointer));
    }
    bool flush(bool interactive) {
        finishEdit(false);
        DWORD error = saves->wait();
        while (error && interactive) {
            auto message = error == ERROR_REVISION_MISMATCH
                               ? L"待办文件已被其他程序修改。为防止覆盖，当前列表还未写入。\n\n"
                                 L"选择“是”把当前列表另存为恢复副本并退出，选择“否”返回待办。"
                               : L"待办保存失败。请检查文件权限和剩余空间。\n\n"
                                 L"选择“是”重试保存，选择“否”返回待办。";
            if (MessageBoxW(hwnd, message, L"待办尚未保存", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
                return false;
            if (error == ERROR_REVISION_MISMATCH) {
                auto copy =
                    dataDirectory() + L"\\todo_recovery_" + std::to_wstring(GetTickCount64()) + L".json";
                JsonFile recovery(copy);
                if (recovery.save(board.snapshot())) {
                    MessageBoxW(hwnd, L"无法另存恢复副本，已取消退出。", L"待办", MB_OK | MB_ICONWARNING);
                    return false;
                }
                MessageBoxW(hwnd, (L"恢复副本已保存至\n" + copy).c_str(), L"待办", MB_OK);
                error = 0;
            } else {
                submit();
                error = saves->wait();
            }
        }
        if (error) return false;
        savePosition(interactive);
        return true;
    }
    void tick() {
        auto t = localNow();
        auto day = dayKey(t);
        if (day != board.day) {
            finishEdit(false);
            cancelDrag();
            dismissMenu();
            board.load(Json::parse(board.snapshot()), day);
            v.scroll = 0;
            changed();
        }
        wchar_t buf[8];
        std::swprintf(buf, 8, L"%02d:%02d", int(t.wHour), int(t.wMinute));
        if (v.time != buf) {
            v.time = buf;
            redraw(&v.clockRect);
        }
        if (!IsIconic(hwnd))
            SetTimer(hwnd, clockTimer, 60000 - t.wSecond * 1000 - t.wMilliseconds + 5, nullptr);
    }
    void tray(bool add) {
        if (add == inTray) return;
        NOTIFYICONDATAW n{};
        n.cbSize = sizeof(n);
        n.hWnd = hwnd;
        n.uID = 1;
        n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        n.uCallbackMessage = trayClick;
        n.hIcon = icon;
        lstrcpynW(n.szTip, L"待办 · 单击恢复", int(sizeof(n.szTip) / sizeof(wchar_t)));
        // The shell library is only needed for the tray while minimized.
        static HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        static auto notify = shell ? reinterpret_cast<decltype(&Shell_NotifyIconW)>(
                                         reinterpret_cast<void*>(GetProcAddress(shell, "Shell_NotifyIconW")))
                                   : nullptr;
        bool ok = notify && notify(add ? NIM_ADD : NIM_DELETE, &n);
        inTray = add && ok;
    }
    void restore() {
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        tray(false);
        SetForegroundWindow(hwnd);
        tick();
    }

    // One native EDIT is reused for new items and inline edits. This keeps
    // the Windows IME, clipboard, undo, selection and context menu intact.
    static LRESULT CALLBACK editProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Widget*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (!self) return DefWindowProcW(h, msg, wp, lp);
        if (msg == WM_IME_STARTCOMPOSITION) self->composing = true;
        if (msg == WM_IME_ENDCOMPOSITION) self->composing = false;
        if (msg == WM_KEYDOWN && !self->composing) {
            if (wp == VK_RETURN) {
                if (self->v.editing == newTask)
                    self->add();
                else
                    self->finishEdit(false);
                return 0;
            }
            if (wp == VK_ESCAPE || wp == VK_TAB) {
                self->finishEdit(wp == VK_ESCAPE);
                return 0;
            }
        }
        if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;
        return CallWindowProcW(self->originalEditProc, h, msg, wp, lp);
    }
    std::wstring editText() const {
        std::wstring s(size_t(GetWindowTextLengthW(edit)) + 1, L'\0');
        int n = GetWindowTextW(edit, s.data(), int(s.size()));
        s.resize(n);
        return s;
    }
    void positionEdit() {
        const Row* r = v.row(v.editing);
        if (v.editing >= 0 && !r) {
            finishEdit(false);
            return;
        }
        RECT area = r ? r->label : v.inputText;
        int line = v.fonts.body.line + v.px(1);
        int y = midY(area) - line / 2;
        if (r) y = std::clamp(y, int(v.list.top), int(v.list.bottom) - line);
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(HFONT(v.fonts.body)), FALSE);
        SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        SetWindowPos(edit, HWND_TOP, area.left, y, width(area), line, SWP_NOACTIVATE);
    }
    void beginEdit(int index) {
        if (v.editing == index) {
            SetFocus(edit);
            return;
        }
        finishEdit(false);
        if (index >= 0 && !v.row(index)) return;
        if (!edit) {
            edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 1, 1, hwnd,
                                   nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!edit) throw std::runtime_error("Editor");
            editBrush = CreateSolidBrush(card);
            SetWindowLongPtrW(edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            originalEditProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(editProc)));
            SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
        }
        v.keyboard = -1;
        v.editing = index;
        positionEdit();
        SetWindowTextW(edit, index == newTask ? v.draft.c_str() : board[size_t(index)].text.c_str());
        ShowWindow(edit, SW_SHOW);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, index == newTask ? GetWindowTextLengthW(edit) : 0, -1);
        redraw();
    }
    void finishEdit(bool cancel) {
        if (v.editing == noEdit || endingEdit) return;
        endingEdit = true;
        int index = v.editing;
        auto text = editText();
        v.editing = noEdit;
        composing = false;
        if (GetFocus() == edit) SetFocus(hwnd);
        ShowWindow(edit, SW_HIDE);
        if (index == newTask)
            v.draft = cancel ? L"" : text;
        else if (!cancel && board.edit(size_t(index), trimmed(text)))
            changed();
        endingEdit = false;
        redraw();
    }
    void add() {
        auto text = trimmed(v.editing == newTask ? editText() : v.draft);
        if (text.empty()) {
            beginEdit(newTask);
            return;
        }
        auto index = board.add(text);
        v.draft.clear();
        if (v.editing == newTask) SetWindowTextW(edit, L"");
        changed(int(index));
        beginEdit(newTask);
    }

    void dismissMenu() {
        if (!v.menu) return;
        v.menu = false;
        v.hover = {};
        redraw();
    }
    void invalidateHit(Hit hit) {
        if (hit.part == Part::None) return;
        if (hit.part == Part::Menu)
            redraw(&v.menuRect);
        else if (auto r = v.row(hit.index)) {
            auto area = intersect(grown(r->rect, v.px(6)), v.list);
            redraw(&area);
        } else if (hit.part == Part::Scroll)
            redraw(&v.list);
        else if (hit.part == Part::Add || hit.part == Part::Input)
            redraw(&v.input);
        else
            redraw(&v.header);
    }
    void setHover(Hit next) {
        if (v.hover == next) return;
        invalidateHit(v.hover);
        v.hover = next;
        invalidateHit(next);
    }
    void scrollTo(int y) {
        int clamped = std::clamp(y, 0, v.maxScroll());
        if (v.scroll == clamped) return;
        v.scroll = clamped;
        layout(false, clamped == v.maxScroll());
        setHover(v.hit(pointer));
    }
    void ensureVisible(int index) {
        scrollTo(v.topFor(index));
        if (v.row(index)) scrollTo(v.topFor(index));
    }
    void cancelDrag() {
        KillTimer(hwnd, dragTimer);
        if (v.dragging >= 0) redraw(&v.list);
        v.dragging = v.target = -1;
        pressed = {};
        if (GetCapture() == hwnd) ReleaseCapture();
    }
    void dragAt(POINT p) {
        int next = v.atY(p.y);
        if (next != v.target) {
            invalidateHit({Part::Row, v.target});
            v.target = next;
            invalidateHit({Part::Row, next});
        }
    }
    void movePointer(POINT p) {
        pointer = p;
        if (pressed.part == Part::Scroll) {
            if (v.thumbTravel() > 0)
                scrollTo(MulDiv(p.y - thumbOffset - v.list.top, v.maxScroll(), v.thumbTravel()));
            return;
        }
        if (pressed.part == Part::Row && v.dragging < 0 && std::abs(p.y - origin.y) > v.px(5)) {
            v.dragging = pressed.index;
            redraw(&v.list);
        }
        if (v.dragging >= 0) {
            dragAt(p);
            if (p.y < v.list.top + v.px(12) || p.y > v.list.bottom - v.px(12))
                SetTimer(hwnd, dragTimer, 40, nullptr);
            else
                KillTimer(hwnd, dragTimer);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return;
        }
        setHover(v.hit(p));
        TRACKMOUSEEVENT e{sizeof(e), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&e);
    }
    void mouseDown(POINT p, bool twice) {
        if (dayKey(localNow()) != board.day) tick();
        pointer = origin = p;
        auto hit = v.hit(p);
        if (v.menu && hit.part != Part::Menu) {
            dismissMenu();
            return;
        }
        if (v.editing != noEdit && !(hit.part == Part::Add && v.editing == newTask)) finishEdit(false);
        if (v.keyboard >= 0) {
            v.keyboard = -1;
            redraw(&v.list);
        }
        if (hit.part == Part::Input) {
            beginEdit(newTask);
            return;
        }
        if (twice && hit.part == Part::Row) {
            beginEdit(hit.index);
            return;
        }
        if (hit.part == Part::None) {
            POINT screen = p;
            ClientToScreen(hwnd, &screen);
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(screen.x, screen.y));
            return;
        }
        pressed = hit;
        SetCapture(hwnd);
        if (hit.part == Part::Scroll) {
            if (!PtInRect(&v.thumb, p)) scrollTo(v.scroll + (p.y < v.thumb.top ? -1 : 1) * height(v.list));
            thumbOffset = std::clamp(int(p.y - v.thumb.top), 0, height(v.thumb));
        }
    }
    void activate(Hit hit) {
        switch (hit.part) {
        case Part::Close:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            break;
        case Part::Minimize:
            ShowWindow(hwnd, SW_MINIMIZE);
            break;
        case Part::Size:
            changeSize();
            break;
        case Part::Clear:
            v.menu = true;
            setHover({});
            redraw();
            break;
        case Part::Menu:
            dismissMenu();
            if (board.clear(static_cast<Board::Clear>(hit.index))) changed();
            break;
        case Part::Add:
            add();
            break;
        case Part::Check:
            board.toggle(hit.index);
            changed();
            break;
        case Part::Delete:
            board.erase(hit.index);
            changed();
            break;
        case Part::Retry:
            submit();
            break;
        default:
            break;
        }
    }
    void mouseUp(POINT p) {
        pointer = p;
        auto hit = v.hit(p);
        Hit before = pressed;
        int from = v.dragging, to = v.atY(p.y);
        cancelDrag();
        if (from >= 0) {
            if (to >= 0 && from != to) {
                board.move(from, to);
                changed();
            }
        } else if (before == hit)
            activate(hit);
    }
    void key(WPARAM k) {
        if (k == VK_ESCAPE) {
            dismissMenu();
            cancelDrag();
            v.keyboard = -1;
            redraw();
            return;
        }
        if (v.menu) {
            int i = v.hover.part == Part::Menu ? v.hover.index : -1;
            if (k == VK_UP || k == VK_DOWN)
                setHover({Part::Menu, i < 0 ? 0 : (i + (k == VK_UP ? 2 : 1)) % 3});
            else if (k == VK_RETURN && i >= 0)
                activate(v.hover);
            return;
        }
        int n = int(board.size());
        if (k == VK_TAB || (k == VK_RETURN && v.keyboard < 0)) {
            beginEdit(newTask);
            return;
        }
        if (!n) return;
        if (k == VK_UP || k == VK_DOWN || k == VK_HOME || k == VK_END) {
            int current = v.keyboard;
            if (k == VK_HOME)
                current = 0;
            else if (k == VK_END)
                current = n - 1;
            else
                current = std::clamp(current + (k == VK_UP ? -1 : 1), 0, n - 1);
            v.keyboard = current;
            ensureVisible(current);
            redraw(&v.list);
        } else if (k == VK_NEXT || k == VK_PRIOR) {
            scrollTo(v.scroll + (k == VK_NEXT ? 1 : -1) * height(v.list));
        } else if (v.keyboard >= 0) {
            if (k == VK_RETURN || k == VK_F2)
                beginEdit(v.keyboard);
            else if (k == VK_SPACE)
                activate({Part::Check, v.keyboard});
            else if (k == VK_DELETE)
                activate({Part::Delete, v.keyboard});
        }
    }

    LRESULT border(POINT p) const {
        ScreenToClient(hwnd, &p);
        int d = v.px(4);
        bool left = p.x < d, right = p.x >= v.w - d;
        if (p.y < d) return left ? HTTOPLEFT : (right ? HTTOPRIGHT : HTTOP);
        if (p.y >= v.h - d) return left ? HTBOTTOMLEFT : (right ? HTBOTTOMRIGHT : HTBOTTOM);
        return left ? HTLEFT : (right ? HTRIGHT : HTCLIENT);
    }
    LRESULT message(UINT msg, WPARAM wp, LPARAM lp) {
        POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        switch (msg) {
        case WM_NCCALCSIZE:
            return 0; // keep native edge sizing without a caption
        case WM_GETMINMAXINFO: {
            auto* m = reinterpret_cast<MINMAXINFO*>(lp);
            m->ptMinTrackSize = {MulDiv(260, dpi, 96), MulDiv(250, dpi, 96)};
            return 0;
        }
        case WM_NCHITTEST:
            return border(point);
        case WM_NCACTIVATE:
            return TRUE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_SIZE:
            if (!saves) return 0;
            if (wp == SIZE_MINIMIZED) {
                finishEdit(false);
                cancelDrag();
                dismissMenu();
                KillTimer(hwnd, clockTimer);
                KillTimer(hwnd, flushTimer);
                saves->requestFlush();
                tray(true);
            } else {
                if (inTray || wp == SIZE_RESTORED) {
                    tray(false);
                    tick();
                }
                if (LOWORD(lp) != v.w || HIWORD(lp) != v.h) {
                    resize();
                    roundWindow();
                }
            }
            return 0;
        case WM_DPICHANGED: {
            dpi = HIWORD(wp);
            auto r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, width(*r), height(*r), SWP_NOZORDER | SWP_NOACTIVATE);
            if (saves) resize();
            return 0;
        }
        case WM_EXITSIZEMOVE:
            if (saves) savePosition(false);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            auto dc = BeginPaint(hwnd, &paint);
            try {
                v.paint(dc, paint.rcPaint, board);
            } catch (...) {
                EndPaint(hwnd, &paint);
                throw;
            }
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_PRINTCLIENT: {
            auto dc = reinterpret_cast<HDC>(wp);
            RECT clip{};
            GetClipBox(dc, &clip);
            v.paint(dc, intersect(v.client, clip), board);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            auto dc = reinterpret_cast<HDC>(wp);
            SetBkColor(dc, card);
            SetTextColor(dc, ink);
            return reinterpret_cast<LRESULT>(editBrush);
        }
        case WM_COMMAND:
            if (edit && reinterpret_cast<HWND>(lp) == edit && HIWORD(wp) == EN_KILLFOCUS) finishEdit(false);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                dismissMenu();
                cancelDrag();
            } else if (saves && dayKey(localNow()) != board.day)
                tick();
            break;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                auto part = v.hover.part;
                LPCWSTR cursor = IDC_ARROW;
                if (part == Part::Input)
                    cursor = IDC_IBEAM;
                else if (v.dragging >= 0)
                    cursor = IDC_SIZEALL;
                else if (part != Part::Row && part != Part::None && part != Part::Scroll)
                    cursor = IDC_HAND;
                SetCursor(LoadCursorW(nullptr, cursor));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
            movePointer(point);
            return 0;
        case WM_MOUSELEAVE:
            if (GetCapture() != hwnd) setHover({});
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            mouseDown(point, msg == WM_LBUTTONDBLCLK);
            return 0;
        case WM_LBUTTONUP:
            mouseUp(point);
            return 0;
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            cancelDrag();
            return 0;
        case WM_MOUSEWHEEL: {
            if (v.menu) return 0;
            if (v.editing >= 0) finishEdit(false);
            wheel += GET_WHEEL_DELTA_WPARAM(wp) * v.baseHeight * 2;
            scrollTo(v.scroll - wheel / WHEEL_DELTA);
            wheel %= WHEEL_DELTA;
            return 0;
        }
        case WM_KEYDOWN:
            key(wp);
            return 0;
        case WM_TIMER:
            if (wp == clockTimer)
                tick();
            else if (wp == flushTimer) {
                KillTimer(hwnd, flushTimer);
                saves->requestFlush();
            } else if (wp == dragTimer && v.dragging >= 0) {
                int direction = pointer.y < midY(v.list) ? -1 : 1;
                scrollTo(v.scroll + direction * v.px(10));
                dragAt(pointer);
            }
            return 0;
        case WM_TIMECHANGE:
            if (saves) tick();
            return 0;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC && saves) tick();
            if (wp == PBT_APMSUSPEND && saves) saves->wait();
            return TRUE;
        case trayClick:
            if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK || lp == WM_RBUTTONUP) restore();
            return 0;
        case restoreRequest:
            if (saves) restore();
            return 0;
        case saveResult:
            v.error = DWORD(wp);
            resize();
            return 0;
        case WM_QUERYENDSESSION:
            return !saves || flush(false);
        case WM_CLOSE:
            if (!shutdown && (!saves || flush(true))) {
                shutdown = true;
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            tray(false);
            PostQuitMessage(0);
            return 0;
        default:
            if (taskbarCreated && msg == taskbarCreated && IsIconic(hwnd)) {
                inTray = false;
                tray(true);
                return 0;
            }
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

  public:
    explicit Widget(const std::wstring& dir)
        : dataFile(dir + L"\\todo_data.json"), settingsFile(dir + L"\\todo_settings.json") {}
    ~Widget() {
        if (editBrush) DeleteObject(editBrush);
    }
    int run(HINSTANCE instance, const std::wstring& className) {
        bool dirty = board.load(dataFile.read(), dayKey(localNow()));
        settings = settingsFile.read();
        lastSettings = settings.dump();
        for (int i = 0; i < 3; ++i)
            if (settings.contains("size") && settings["size"] == sizes[i].key) sizeIndex = i;
        dpi = systemDpi();
        auto size = sizes[sizeIndex];
        RECT area = workArea();
        int w = MulDiv(size.w, dpi, 96), h = MulDiv(size.h, dpi, 96);
        auto coordinate = [&](const char* key, int fallback) {
            if (!settings.contains(key) || !settings[key].is_number()) return fallback;
            double val = settings[key].get<double>();
            return std::abs(val) <= 1000000 ? int(std::lround(val * dpi / 96)) : fallback;
        };
        auto start = placement(
            area, box(coordinate("x", midX(area) - w / 2), coordinate("y", midY(area) - h / 2), w, h));
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpfnWndProc = windowProc;
        wc.lpszClassName = className.c_str();
        if (!RegisterClassExW(&wc)) throw std::runtime_error("Class registration");
        auto style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN;
        if (!CreateWindowExW(WS_EX_TOPMOST | WS_EX_APPWINDOW, className.c_str(), L"待办", style, start.left,
                             start.top, width(start), height(start), nullptr, nullptr, instance, this))
            throw std::runtime_error("Window creation");
        saves = std::make_unique<SaveQueue>(dataFile, hwnd);
        tick();
        resize();
        roundWindow();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
        if (dirty) submit();
        // Decode the PNG icon after the list has painted.
        icon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        auto smallIcon = LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                    GetSystemMetrics(SM_CYSMICON), LR_SHARED);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return int(msg.wParam);
    }
};
} // namespace todo
