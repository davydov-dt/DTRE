// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A sheet on paper (hump_sheets.hpp): Windows' own printing window, the pages drawn with GDI on the printer it gives.
// Elsewhere there is only the PDF.

#include <openrts/dispatch/hump_sheets.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// COM before the dialogues: their newer printing window is declared with it alone.
#include <objbase.h>

#include <commdlg.h>
#include <winspool.h>

#include <cmath>
#endif

namespace openrts::dispatch {

using ui::tr;
using ui::trf;

struct SheetPrinter::Job {
    std::atomic<bool> busy{false};
    std::mutex mutex;
    std::string said;
    bool error = false;
};

bool SheetPrinter::busy() const { return job_ && job_->busy; }

std::string SheetPrinter::said(bool& error) const {
    if (!job_) return {};
    const std::scoped_lock lock(job_->mutex);
    error = job_->error;
    return job_->said;
}

#ifdef _WIN32

namespace {

[[nodiscard]] std::wstring wide(const std::string_view text) {
    std::wstring out(static_cast<std::size_t>(std::max(0, MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0))), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()));
    return out;
}

// The printer Windows has as the default one, set to an upright A4: the window begins with it.
[[nodiscard]] HGLOBAL upright_a4() {
    DWORD length = 0;
    GetDefaultPrinterW(nullptr, &length);
    if (length == 0) return nullptr;
    std::wstring name(length, L'\0');
    if (!GetDefaultPrinterW(name.data(), &length)) return nullptr;
    HANDLE printer = nullptr;
    if (!OpenPrinterW(name.data(), &printer, nullptr)) return nullptr;
    HGLOBAL memory = nullptr;
    if (const LONG size = DocumentPropertiesW(nullptr, printer, name.data(), nullptr, nullptr, 0); size > 0) {
        memory = GlobalAlloc(GHND, static_cast<SIZE_T>(size));
        if (auto* mode = memory ? static_cast<DEVMODEW*>(GlobalLock(memory)) : nullptr) {
            bool kept = DocumentPropertiesW(nullptr, printer, name.data(), mode, nullptr, DM_OUT_BUFFER) == IDOK;
            if (kept) {
                mode->dmFields |= DM_ORIENTATION | DM_PAPERSIZE;
                mode->dmOrientation = DMORIENT_PORTRAIT;
                mode->dmPaperSize = DMPAPER_A4;
                kept = DocumentPropertiesW(nullptr, printer, name.data(), mode, mode, DM_IN_BUFFER | DM_OUT_BUFFER) == IDOK;
            }
            GlobalUnlock(memory);
            if (!kept) memory = GlobalFree(memory);
        }
    }
    ClosePrinter(printer);
    return memory;
}

// The chosen pages to the printer. What to say of it.
[[nodiscard]] std::string print_pages(const HDC device, const SheetDocument& document, const SheetFont& font, const std::vector<std::size_t>& pages, bool& error) {
    const auto title = wide(document.title);
    DOCINFOW info{};
    info.cbSize = sizeof info;
    info.lpszDocName = title.c_str();
    if (StartDocW(device, &info) <= 0) {
        error = GetLastError() != ERROR_CANCELLED; // e.g. the name of a file asked for and not given
        return error ? tr("The printer has not taken the sheet.") : tr("Printing is called off.");
    }
    const double dots_x = GetDeviceCaps(device, LOGPIXELSX), dots_y = GetDeviceCaps(device, LOGPIXELSY);
    const int left = GetDeviceCaps(device, PHYSICALOFFSETX), top = GetDeviceCaps(device, PHYSICALOFFSETY);
    for (const auto page : pages) {
        if (StartPage(device) <= 0 || !draw_sheet_page(device, document, page, font, dots_x, dots_y, left, top) || EndPage(device) <= 0) {
            AbortDoc(device);
            error = true;
            return tr("The printer has stopped halfway.");
        }
    }
    EndDoc(device);
    return trf("Sent to the printer: pages %d.", static_cast<int>(pages.size()));
}

[[nodiscard]] std::string print_with_window(const SheetDocument& document, const SheetFont& font, const HWND window, bool& error) {
    std::array<PRINTPAGERANGE, 10> ranges{};
    PRINTDLGEXW ask{};
    ask.lStructSize = sizeof ask;
    ask.hwndOwner = window;
    ask.hDevMode = upright_a4();
    ask.Flags = PD_RETURNDC | PD_ALLPAGES | PD_NOSELECTION | PD_NOCURRENTPAGE | PD_USEDEVMODECOPIESANDCOLLATE;
    if (document.pages.size() < 2) ask.Flags |= PD_NOPAGENUMS;
    ask.nMaxPageRanges = static_cast<DWORD>(ranges.size());
    ask.lpPageRanges = ranges.data();
    ask.nMinPage = 1;
    ask.nMaxPage = static_cast<DWORD>(document.pages.size());
    ask.nCopies = 1;
    ask.nStartPage = START_PAGE_GENERAL;
    const HRESULT result = PrintDlgExW(&ask);
    std::string said;
    if (FAILED(result)) {
        error = true;
        said = tr("Windows has not opened the printing window.");
    } else if (ask.dwResultAction == PD_RESULT_PRINT && ask.hDC) {
        std::vector<std::size_t> pages;
        if ((ask.Flags & PD_PAGENUMS) != 0) {
            for (DWORD r = 0; r < ask.nPageRanges && r < ranges.size(); ++r)
                for (DWORD p = ranges[r].nFromPage; p <= ranges[r].nToPage && p <= document.pages.size(); ++p)
                    if (p > 0) pages.push_back(p - 1);
        } else {
            for (std::size_t p = 0; p < document.pages.size(); ++p) pages.push_back(p);
        }
        said = print_pages(ask.hDC, document, font, pages, error);
    }
    if (ask.hDC) DeleteDC(ask.hDC);
    if (ask.hDevMode) GlobalFree(ask.hDevMode);
    if (ask.hDevNames) GlobalFree(ask.hDevNames);
    return said;
}

} // namespace

bool draw_sheet_page(void* const to, const SheetDocument& document, const std::size_t page, const SheetFont& font, const double dots_x, const double dots_y, const int left, const int top) {
    const auto device = static_cast<HDC>(to);
    if (!device || page >= document.pages.size()) return false;
    const auto x_of = [&](const double mm) { return static_cast<int>(std::lround(mm / 25.4 * dots_x)) - left; };
    const auto y_of = [&](const double mm) { return static_cast<int>(std::lround(mm / 25.4 * dots_y)) - top; };
    const int kept = SaveDC(device);
    SetMapMode(device, MM_TEXT);
    SetBkMode(device, TRANSPARENT);
    SetTextColor(device, RGB(0, 0, 0));
    SetTextAlign(device, TA_LEFT | TA_BASELINE);
    const auto black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    for (const auto& l : document.pages[page].lines) {
        const int thick_x = std::max(1, static_cast<int>(std::lround(l.width / 25.4 * dots_x))), thick_y = std::max(1, static_cast<int>(std::lround(l.width / 25.4 * dots_y)));
        RECT bar{x_of(l.x0), y_of(l.y0), x_of(l.x1), y_of(l.y1)};
        if (bar.right <= bar.left) bar.right = bar.left + thick_x;
        if (bar.bottom <= bar.top) bar.bottom = bar.top + thick_y;
        FillRect(device, &bar, black);
    }
    const auto family = wide(font.family());
    double size = 0.0;
    HFONT chosen = nullptr;
    HGDIOBJ before = nullptr;
    for (const auto& t : document.pages[page].texts) {
        if (t.size_pt != size || !chosen) {
            size = t.size_pt;
            const HFONT next = CreateFontW(-static_cast<int>(std::lround(size / 72.0 * dots_y)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                           PROOF_QUALITY, VARIABLE_PITCH | FF_SWISS, family.c_str());
            const auto had = SelectObject(device, next);
            if (!before) before = had;
            if (chosen) DeleteObject(chosen);
            chosen = next;
        }
        // Every letter where the sheet was measured, not where the printer's own widths would have it.
        std::wstring words;
        std::vector<int> steps;
        double at = 0.0;
        int from = 0;
        for (const auto c : sheet_characters(t.text)) {
            at += font.advance_em(c) * size / 72.0 * dots_x;
            const int to_dot = static_cast<int>(std::lround(at));
            if (c < 0x10000) {
                words += static_cast<wchar_t>(c);
                steps.push_back(to_dot - from);
            } else {
                words += static_cast<wchar_t>(0xD800 + (c - 0x10000) / 0x400);
                words += static_cast<wchar_t>(0xDC00 + (c - 0x10000) % 0x400);
                steps.push_back(to_dot - from);
                steps.push_back(0);
            }
            from = to_dot;
        }
        ExtTextOutW(device, x_of(t.x), y_of(t.y), 0, nullptr, words.c_str(), static_cast<UINT>(words.size()), steps.data());
    }
    if (before) SelectObject(device, before);
    if (chosen) DeleteObject(chosen);
    RestoreDC(device, kept);
    return true;
}

bool SheetPrinter::there() { return true; }

void SheetPrinter::print(SheetDocument document, std::shared_ptr<const SheetFont> font, void* const window) {
    if (busy() || !font) return;
    job_ = std::make_shared<Job>();
    job_->busy = true;
    // The thread keeps what it works with: the console may close meanwhile.
    std::thread([job = job_, document = std::move(document), font = std::move(font), window = static_cast<HWND>(window)] {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        bool error = false;
        auto said = print_with_window(document, *font, window, error);
        if (com) CoUninitialize();
        {
            const std::scoped_lock lock(job->mutex);
            job->said = std::move(said);
            job->error = error;
        }
        job->busy = false;
    }).detach();
}

#else

bool draw_sheet_page(void*, const SheetDocument&, std::size_t, const SheetFont&, double, double, int, int) { return false; }
bool SheetPrinter::there() { return false; }
void SheetPrinter::print(SheetDocument, std::shared_ptr<const SheetFont>, void*) {}

#endif

} // namespace openrts::dispatch
