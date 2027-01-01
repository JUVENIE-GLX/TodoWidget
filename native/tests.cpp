#include "storage.hpp"
#include "view.hpp"
#include <cassert>
#include <cstdio>

using namespace todo;

static const std::string yesterday = "2026-12-31";
static const std::string today = "2027-01-01";
static const std::string tomorrow = "2027-01-02";

static Json sample(const std::string& text, bool done = false) {
    return {{"text", text}, {"done", done}};
}

static void calendarTests() {
    Board board;
    assert(board.load(Json::object(), today));
    auto next = Json::parse(board.snapshot());
    assert(next.size() == 1 && next.at(today) == Json::array());
    assert(!board.load(next, today));

    Json data = {{"2026-12-30", Json::array({sample("older"), sample("old done", true)})},
                 {yesterday, Json::array({sample("a"), sample("b", true), sample("a")})},
                 {tomorrow, Json::array({sample("future", true)})}};
    assert(board.load(data, today));
    assert(board.size() == 1 && board[0].text == L"a");
    next = Json::parse(board.snapshot());
    assert(next["2026-12-30"].size() == 1 && next.at(yesterday).size() == 2);
    assert(next.at(tomorrow) == data.at(tomorrow));
    assert(!board.load(next, today));
    board.clear(Board::Clear::All);
    next = Json::parse(board.snapshot());
    assert(!board.load(next, today) && board.size() == 0);
    data[yesterday] = Json::array({sample("done", true)});
    board.load(data, today);
    assert(!board.size());
    assert(!Json::parse(board.snapshot()).contains(yesterday));
    data[yesterday] = Json::array();
    board.load(data, today);
    assert(!board.size());
    board.add(L"pending");
    board.add(L"finished");
    board.toggle(1);
    board.load(Json::parse(board.snapshot()), tomorrow);
    assert(board.size() == 1 && board[0].text == L"future" && board[0].done);

    for (auto bad : {"[]", R"({"2027-01-01":2})", R"({"bad":[]})", R"({"2027-01-01":[{}]})",
                     R"({"2027-01-01":[{"text":2}]})", R"({"2027-01-01":[{"text":"test","done":"true"}]})"}) {
        bool rejected = false;
        try {
            board.load(Json::parse(bad), today);
        } catch (...) {
            rejected = true;
        }
        assert(rejected);
    }
}

static void actionTests() {
    Board board;
    auto item = sample("old");
    item["meta"] = Json::array({"unknown", 42});
    board.load(Json{{today, Json::array({item})}}, today);
    const std::wstring special = L"中文🌻 — \" \\ \n <h1>，é العربية";
    assert(trimmed(L"　 a \n\t") == L"a");
    assert(trimmed(L"　\t\r\n") == L"");
    assert(wide(utf8(special)) == special);
    assert(board.edit(0, special));
    assert(!board.edit(0, L"") && !board.edit(0, special));
    assert(board.toggle(0) == 0);
    assert(board.add(L"a") == 0);
    assert(board.add(L"b") == 1);
    assert(board.toggle(0) == 2);
    assert(board[0].text == L"b" && board[1].text == special && board[2].text == L"a");
    assert(board.toggle(2) == 1);
    board.move(2, 0);
    assert(board[0].done && board[0].text == special);
    board.move(0, 2);
    auto snapshot = Json::parse(board.snapshot());
    assert(snapshot[today][2]["meta"] == item["meta"]);
    assert(!board.load(snapshot, today) && board[2].text == special);
    assert(board.clear(Board::Clear::Pending) && board.size() == 1 && board[0].done);
    assert(!board.clear(Board::Clear::Pending));
    board.add(L"new");
    assert(board.clear(Board::Clear::Completed) && board.size() == 1 && !board[0].done);
    assert(board.clear(Board::Clear::All) && board.size() == 0);
}

static void storageTests() {
    const auto path = appDirectory() + L"\\test-data-" + std::to_wstring(GetCurrentProcessId()) + L".json";
    assert(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES);
    JsonFile file(path);
    Board board;
    board.load(file.read(), today);
    {
        SaveQueue saves(file, nullptr);
        for (int i = 0; i < 1000; ++i) {
            board.add(std::to_wstring(i));
            saves.submit(board.snapshot());
            if (i % 37 == 0) saves.requestFlush();
        }
        assert(saves.wait() == 0);
        assert(file.read() == Json::parse(board.snapshot()));
        for (int i = 0; i < 500; ++i) {
            board.toggle(0);
            saves.submit(board.snapshot());
            if (i % 23 == 0) saves.requestFlush();
        }
        board.clear(Board::Clear::All);
        saves.submit(board.snapshot());
        // Deliberately exit the scope with work outstanding.
    }
    assert(file.read() == Json::parse(board.snapshot()));
    auto original = file.read();
    auto key = path.c_str();
    assert(SetFileAttributesW(key, FILE_ATTRIBUTE_READONLY));
    assert(file.save("{}") != 0);
    assert(SetFileAttributesW(key, FILE_ATTRIBUTE_NORMAL));
    assert(file.read() == original);

    JsonFile other(path);
    other.read();
    assert(other.save("{}") == 0);
    assert(file.save(board.snapshot()) == ERROR_REVISION_MISMATCH);
    assert(other.read() == Json::object());
    assert(other.save("{invalid") == 0);
    bool rejected = false;
    try {
        file.read();
    } catch (...) {
        rejected = true;
    }
    assert(rejected);
    assert(DeleteFileW(key));
}

static void renderTests() {
    Board board;
    board.load(Json::object(), today);
    board.add(L"中文 123");
    board.add(L"跨行文字与表情，测试多行显示和系统字体回退。🌳");
    board.add(L"任务 C");
    board.toggle(2);
    View view;
    for (int dpi : {96, 120, 144, 192}) {
        for (auto size : {SIZE{280, 420}, SIZE{340, 540}, SIZE{420, 660}}) {
            int w = MulDiv(size.cx, dpi, 96);
            int h = MulDiv(size.cy, dpi, 96);
            HDC dc = CreateCompatibleDC(nullptr);
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = w;
            info.bmiHeader.biHeight = -h;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            assert(dc && bitmap && bits);
            auto old = SelectObject(dc, bitmap);
            view.resize(dc, w, h, dpi);
            view.time = L"08:30";
            view.menu = false;
            view.hover = {};
            view.layout(dc, board);
            assert(view.rows.size() == 3);
            assert(view.menuRect.left >= 0 && view.menuRect.right <= w && view.menuRect.bottom < h);
            assert(view.clockRect.right <= w && view.clockRect.left > view.clearBtn.right);
            assert(view.rows[1].line.wrapped);
            auto center = [](RECT r) -> POINT { return {midX(r), midY(r)}; };
            for (auto& r : view.rows) {
                assert(view.hit(center(r.check)).part == Part::Check);
                assert(view.hit(center(r.label)).part == Part::Row);
                assert(view.hit(center(r.remove)).part == Part::Delete);
            }
            view.paint(dc, view.client, board);
            auto row = view.rows[1];
            auto dirty = intersect(grown(row.rect, view.px(6)), view.list);
            view.hover = {Part::Delete, row.index};
            view.paint(dc, dirty, board);
            GdiFlush();
            auto* pixels = static_cast<DWORD*>(bits);
            std::vector<DWORD> partial(pixels, pixels + size_t(w) * h);
            view.paint(dc, view.client, board);
            GdiFlush();
            // A mouse pass must never shift a glyph or checkbox into another row.
            auto same = [](DWORD x, DWORD y) { return (x & 0xffffff) == (y & 0xffffff); };
            assert(std::equal(partial.begin(), partial.end(), pixels, same));
            auto p = center(row.remove);
            assert(GetPixel(dc, p.x, p.y) == red);
            view.menu = true;
            view.paint(dc, view.client, board);
            auto menuPoint = center(view.menuRect);
            assert(view.hit(menuPoint).index == 1 && view.hit(menuPoint).part == Part::Menu);
            SelectObject(dc, old);
            DeleteObject(bitmap);
            DeleteDC(dc);
        }
    }
}

int wmain() {
    // Report a failed assertion on stderr without opening a desktop dialog.
    _set_error_mode(_OUT_TO_STDERR);
    calendarTests();
    actionTests();
    storageTests();
    renderTests();
    std::puts("Pass: calendar, actions, Unicode, 1501 rapid saves, conflicts, 12 size/DPI render checks.");
    return 0;
}
