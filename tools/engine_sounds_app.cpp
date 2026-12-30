// Light Edition: a small native window for making engine sounds. Uses only
// what is built into Windows (GDI+). Draws its own 2011-style look, window frame
// included, because Windows 10 and 11 no longer have one.

#include "../include/app_settings_store.h"
#include "../include/engine_library.h"
#include "../include/sound_maker.h"

#include <Windows.h>
#include <CommCtrl.h>
#include <mmsystem.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#undef min
#undef max

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' \
version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace Gdiplus;
using Mode = SoundStudio::Mode;

namespace {
    const char *AssetsDir = "../assets";
    constexpr UINT SoundDone = WM_APP + 1;
    constexpr int Width = 900, Height = 600;   // contents, before screen scaling
    constexpr int FrameX = 8, FrameY = 30;     // window frame around them
    constexpr int TotalWidth = Width + 2 * FrameX, TotalHeight = Height + FrameY + FrameX;
    constexpr int CloseX = 860, MinimizeX = 831, CaptionButtonHeight = 20;
    constexpr int SoundCount = SoundStudio::ModeCount - 1;
    constexpr int BuilderRows = 7;
    constexpr double GaugeMax = 12000.0;

    enum Id { ListId = 100, SoundId = 200, RpmId = 300, LoadId, SecondsId, MakeId = 400, StopId, FolderId, ThemeId, BuildId = 500 };

    struct Theme {
        const wchar_t *button, *font;
        int rowHeight, label, ink, value, note;
    };
    const Theme Themes[] = {
        { L"Theme: Windows 7", L"Segoe UI", 26, 0x003399, 0x000000, 0x1E395B, 0x5A5A5A },
        { L"Theme: Glossy", L"Arial", 34, 0x4C566C, 0x222222, 0x324F85, 0x4C566C }
    };

    struct App {
        HWND window = nullptr;
        HBITMAP back = nullptr;     // the painted window, also used behind the controls
        double scale = 1.0;
        AppSettingsStore settings;
        int themeIndex = 0;
        const Theme &theme() const { return Themes[themeIndex]; }
        bool aero() const { return themeIndex == 0; }
        std::vector<EngineEntry> engines;
        EngineBuilderSettings builder;
        Mode mode = Mode::Cruise;
        bool busy = false;
        double lastRpm = 0.0;
        std::wstring title = L"Ready";
        std::wstring detail = L"Pick an engine and a sound, then press Make sound";
    } app;

    int px(double v) { return (int)std::lround(v * app.scale); }
    HWND item(int id) { return GetDlgItem(app.window, id); }
    int slider(int id) { return (int)SendMessageW(item(id), TBM_GETPOS, 0, 0); }

    std::wstring wide(const std::string &utf8) {
        std::wstring out(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &out[0], (int)out.size());
        return out;
    }

    // The first list row is "Build my own engine"
    int selectedEngine() { return (int)SendMessageW(item(ListId), LB_GETCURSEL, 0, 0) - 1; }
    bool building() { return selectedEngine() < 0; }

    // ------------------------------------------------------------------
    // Drawing

    Color rgb(int hex, int alpha = 255) { return Color((BYTE)alpha, (BYTE)(hex >> 16), (BYTE)(hex >> 8), (BYTE)hex); }

    void roundedPath(GraphicsPath *path, RectF r, float radius) {
        const float d = std::min(radius * 2, std::min(r.Width, r.Height));
        path->AddArc(r.X, r.Y, d, d, 180, 90);
        path->AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
        path->AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
        path->AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
        path->CloseFigure();
    }

    void fillRounded(Graphics &g, RectF r, float radius, Color top, Color bottom, Color border) {
        GraphicsPath path;
        roundedPath(&path, r, radius);
        // A little taller than the shape: GDI+ gradients repeat at the edge
        LinearGradientBrush brush(RectF(r.X, r.Y - 1, r.Width, r.Height + 2), top, bottom, LinearGradientModeVertical);
        g.FillPath(&brush, &path);
        Pen pen(border);
        g.DrawPath(&pen, &path);
    }

    void drawText(Graphics &g, const std::wstring &s, RectF r, float size, bool bold, Color color,
        StringAlignment align = StringAlignmentNear, Color shadow = Color(0, 0, 0, 0), float shadowY = 1)
    {
        if (app.aero()) { bold = false; shadow = Color(0, 0, 0, 0); }
        Font font(app.theme().font, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        StringFormat format(StringFormatFlagsNoWrap);
        format.SetAlignment(align);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetTrimming(StringTrimmingEllipsisCharacter);

        if (shadow.GetA() > 0) {
            RectF below = r;
            below.Offset(0, shadowY);
            SolidBrush brush(shadow);
            g.DrawString(s.c_str(), -1, &font, below, &format, &brush);
        }

        SolidBrush brush(color);
        g.DrawString(s.c_str(), -1, &font, r, &format, &brush);
    }

    void drawLabel(Graphics &g, const std::wstring &s, RectF r, StringAlignment align = StringAlignmentNear) {
        drawText(g, s, r, 15, true, rgb(app.theme().label), align, rgb(0xFFFFFF));
    }

    // Windows 7 surfaces: two gradients that meet halfway, with a white inner edge
    void drawAeroFace(Graphics &g, RectF r, float radius, const int (&c)[4], int border) {
        GraphicsPath path, inner;
        roundedPath(&path, r, radius);
        LinearGradientBrush brush(RectF(r.X, r.Y - 1, r.Width, r.Height + 2), Color(), Color(), LinearGradientModeVertical);
        const Color colors[] = { rgb(c[0]), rgb(c[1]), rgb(c[2]), rgb(c[3]) };
        const REAL stops[] = { 0.0f, 0.49f, 0.5f, 1.0f };
        brush.SetInterpolationColors(colors, stops, 4);
        g.FillPath(&brush, &path);
        roundedPath(&inner, RectF(r.X + 1, r.Y + 1, r.Width - 2, r.Height - 2), std::max(0.5f, radius - 1));
        Pen shine(rgb(0xFFFFFF, 190)), edge(rgb(border));
        g.DrawPath(&shine, &inner);
        g.DrawPath(&edge, &path);
    }

    enum class Face { Normal, Default, Chosen, Disabled };

    void drawAeroButton(Graphics &g, RectF r, Face face) {
        switch (face) {
        case Face::Normal: drawAeroFace(g, r, 3, { 0xF2F2F2, 0xEBEBEB, 0xDDDDDD, 0xCFCFCF }, 0x707070); break;
        case Face::Default: drawAeroFace(g, r, 3, { 0xEAF6FD, 0xD9F0FC, 0xBEE6FD, 0xA7D9F5 }, 0x3C7FB1); break;
        case Face::Chosen: drawAeroFace(g, r, 3, { 0xE5F4FC, 0xC4E5F6, 0x98D1EF, 0x68B3DB }, 0x2C628B); break;
        case Face::Disabled: drawAeroFace(g, r, 3, { 0xF4F4F4, 0xF4F4F4, 0xF4F4F4, 0xF4F4F4 }, 0xADB2B5); break;
        }
    }

    void paintFrame(Graphics &g) {
        const bool aero = app.aero();
        LinearGradientBrush glass(RectF(0, -1, TotalWidth, TotalHeight + 2),
            rgb(aero ? 0xC9DDF1 : 0xDDE1E6), rgb(aero ? 0xA3C3E4 : 0xA4ABB5), LinearGradientModeVertical);
        g.FillRectangle(&glass, 0, 0, TotalWidth, TotalHeight);
        if (aero) {
            SolidBrush sheen(rgb(0xFFFFFF, 60));
            for (float x : { 60.0f, 330.0f, 560.0f }) {
                const PointF band[] = { PointF(x + 60, 0), PointF(x + 190, 0), PointF(x + 130, 30), PointF(x, 30) };
                g.FillPolygon(&sheen, band, 4);
            }
        }

        const RectF title(14, 5, 400, 22);
        for (int i = 0; i < 8 && aero; ++i) { // soft white glow behind the title
            RectF glow = title;
            glow.Offset((i % 3 - 1) * 1.6f, (i / 3 - 1) * 1.6f);
            drawText(g, L"Engine Sounds", glow, 13, false, rgb(0xFFFFFF, 90));
        }
        drawText(g, L"Engine Sounds", title, 13, true, rgb(0x111111), StringAlignmentNear, rgb(0xFFFFFF, 160));

        // Caption buttons hang from the top edge
        g.SetClip(RectF(0, 1, TotalWidth, FrameY));
        drawAeroFace(g, RectF(MinimizeX, -5, CloseX - MinimizeX, CaptionButtonHeight + 5.0f), 4,
            { 0xDCE8F4, 0xC6D8EA, 0xA9C2DA, 0xC5DAEE }, 0x5F7489);
        drawAeroFace(g, RectF(CloseX, -5, 48, CaptionButtonHeight + 5.0f), 4,
            { 0xE8A598, 0xD98474, 0xBC3A25, 0xD9694D }, 0x5B2018);
        g.ResetClip();
        const float mx = (MinimizeX + CloseX) / 2.0f, cx = CloseX + 24.0f, cy = 10;
        for (int pass = 0; pass < 2; ++pass) { // dark outline, then white
            Pen pen(rgb(pass == 0 ? 0x3A4654 : 0xFFFFFF), pass == 0 ? 4.0f : 2.2f);
            g.DrawLine(&pen, mx - 5, cy + 4, mx + 5, cy + 4);
            g.DrawLine(&pen, cx - 4, cy - 4, cx + 4, cy + 4);
            g.DrawLine(&pen, cx + 4, cy - 4, cx - 4, cy + 4);
        }

        GraphicsPath outer, inner;
        roundedPath(&outer, RectF(0, 0, TotalWidth - 1, TotalHeight - 1), 7);
        roundedPath(&inner, RectF(1, 1, TotalWidth - 3, TotalHeight - 3), 6);
        Pen dark(rgb(0x2B3643)), light(rgb(0xFFFFFF, 170)), edge(rgb(0x5C7085));
        g.DrawPath(&light, &inner);
        g.DrawPath(&dark, &outer);
        g.DrawRectangle(&edge, FrameX - 1, FrameY - 1, Width + 1, Height + 1);
    }

    void drawGauge(Graphics &g, float cx, float cy, float radius) {
        auto disc = [&](float r, Color top, Color bottom) {
            const RectF box(cx - r, cy - r, r * 2, r * 2);
            LinearGradientBrush brush(RectF(box.X, box.Y - 1, box.Width, box.Height + 2), top, bottom, LinearGradientModeVertical);
            g.FillEllipse(&brush, box);
        };
        disc(radius + 2, rgb(0x000000, 40), rgb(0x000000, 110));
        disc(radius, rgb(0xFDFDFD), rgb(0x7E848C));
        disc(radius - 6, rgb(0x70767E), rgb(0xF2F4F6));
        disc(radius - 10, rgb(0x33363B), rgb(0x08090A));

        auto angleOf = [](double rpm) { return 135.0 + 270.0 * std::min(1.0, rpm / GaugeMax); };
        auto point = [&](double degrees, double r) {
            const double a = degrees * 3.14159265358979 / 180.0;
            return PointF((float)(cx + r * std::cos(a)), (float)(cy + r * std::sin(a)));
        };

        if (building()) {
            const double from = angleOf(app.builder.redlineRpm);
            const float r = radius - 16;
            Pen red(rgb(0xE0261C), 6);
            g.DrawArc(&red, cx - r, cy - r, r * 2, r * 2, (float)from, (float)(405.0 - from));
        }

        for (int i = 0; i <= 24; ++i) {
            const bool major = i % 2 == 0;
            const double a = angleOf(i * 500.0);
            Pen tick(rgb(0xFFFFFF, major ? 255 : 150), major ? 2.0f : 1.0f);
            g.DrawLine(&tick, point(a, radius - 13), point(a, radius - (major ? 24 : 19)));
            if (major) {
                const PointF p = point(a, radius - 35);
                drawText(g, std::to_wstring(i / 2), RectF(p.X - 15, p.Y - 9, 30, 18), 13, true, rgb(0xFFFFFF), StringAlignmentCenter);
            }
        }
        drawText(g, L"RPM x1000", RectF(cx - 45, cy - 42, 90, 14), 10, false, rgb(0xB8BEC6), StringAlignmentCenter);

        const double rpm = SoundStudio::usesTargetRpm(app.mode) ? slider(RpmId) : app.lastRpm;
        const RectF lcd(cx - 34, cy + 38, 68, 24);
        fillRounded(g, lcd, 4, rgb(0xC3CBB0), rgb(0xE3E9D2), rgb(0x000000));
        drawText(g, rpm > 0 ? std::to_wstring((int)std::lround(rpm)) : L"----", lcd, 15, true, rgb(0x2B3024), StringAlignmentCenter);

        const double a = angleOf(rpm);
        const PointF needle[3] = { point(a, radius - 22), point(a + 90, 4), point(a - 90, 4) };
        SolidBrush needleBrush(rgb(0xFF4A1C));
        g.FillPolygon(&needleBrush, needle, 3);
        LinearGradientBrush hub(RectF(cx - 12, cy - 12, 24, 24), rgb(0xE8EBEE), rgb(0x5B6168), LinearGradientModeVertical);
        g.FillEllipse(&hub, cx - 11, cy - 11, 22.0f, 22.0f);

        // Glass reflection
        const RectF glass(cx - radius * 0.72f, cy - radius * 0.88f, radius * 1.44f, radius * 0.86f);
        LinearGradientBrush shine(RectF(glass.X, glass.Y - 1, glass.Width, glass.Height + 2),
            rgb(0xFFFFFF, 95), rgb(0xFFFFFF, 8), LinearGradientModeVertical);
        g.FillEllipse(&shine, glass);
    }

    std::wstring builderValue(int row) {
        const EngineBuilderSettings &b = app.builder;
        std::string s;
        switch (row) {
        case 0: s = EngineBuilder::layoutName(b.layout); break;
        case 1: s = std::to_string(b.cylinders); break;
        case 2: { const int tenths = (int)std::lround(b.displacementLiters * 10);
            s = std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " L"; break; }
        case 3: s = std::to_string(b.redlineRpm) + " rpm"; break;
        case 4: s = EngineBuilder::characterName(b.character); break;
        case 5: s = EngineBuilder::camName(b.cam); break;
        case 6: s = EngineBuilder::exhaustName(b.exhaust); break;
        }
        return wide(s.substr(0, s.find(" (")));
    }

    void paintWindow(Graphics &g) {
        const bool aero = app.aero();
        const RectF status(344, 9, 536, 47);
        SolidBrush page(rgb(aero ? 0xFFFFFF : 0xC5CCD4));
        g.FillRectangle(&page, 0, 0, Width, Height);

        if (aero) {
            // Toolbar on top, command strip under the settings
            drawAeroFace(g, RectF(-2, -2, Width + 4, 67), 1, { 0xFDFEFF, 0xEBF3FB, 0xDCE7F5, 0xE1EBF8 }, 0xA0AFC3);
            SolidBrush strip(rgb(0xF0F0F0)), line(rgb(0xDFDFDF));
            g.FillRectangle(&strip, 332, 462, Width - 332, Height - 462);
            g.FillRectangle(&line, 332, 462, Width - 332, 1);
            g.FillRectangle(&line, 332, 462, 1, Height - 462);
            drawText(g, L"Make a sound", RectF(20, 0, 170, 65), 22, false, rgb(0x003399));
            fillRounded(g, status, 2, rgb(0xFFFFFF), rgb(0xFFFFFF), rgb(0xA0AFC3));
        }
        else {
            SolidBrush stripe(rgb(0xCDD3DA));
            for (int x = 0; x < Width; x += 7) g.FillRectangle(&stripe, x, 0, 2, Height);

            LinearGradientBrush bar(RectF(0, -1, Width, 68), rgb(0xB4C0D1), rgb(0x6D84A2), LinearGradientModeVertical);
            g.FillRectangle(&bar, 0, 0, Width, 66);
            SolidBrush gloss(rgb(0xFFFFFF, 38)), edge(rgb(0x2D3642));
            g.FillRectangle(&gloss, 0, 0, Width, 33);
            g.FillRectangle(&edge, 0, 65, Width, 1);
            drawText(g, L"Make a sound", RectF(20, 0, 170, 65), 22, true, rgb(0xFFFFFF), StringAlignmentNear, rgb(0x000000, 130), -1);
            fillRounded(g, status, 6, rgb(0xD6DBC4), rgb(0xF3F6E4), rgb(0x55606E));
        }
        drawText(g, app.title, RectF(354, 12, 516, 22), 14, true, rgb(aero ? 0x000000 : 0x2B3024), StringAlignmentCenter);
        drawText(g, app.detail, RectF(354, 32, 516, 20), 12, false, rgb(aero ? 0x5A5A5A : 0x4A5140), StringAlignmentCenter);

        // Left: engines and builder
        const Color white = rgb(0xFFFFFF), border = rgb(aero ? 0x828790 : 0x9FA6AF);
        const Color ink = rgb(app.theme().ink), value = rgb(app.theme().value), note = rgb(app.theme().note);
        const float corner = aero ? 1.0f : 9.0f;
        drawLabel(g, L"Engine", RectF(28, 74, 280, 24));
        fillRounded(g, RectF(20, 100, 300, building() ? 236.0f : 480.0f), corner, white, white, border);
        if (building()) {
            drawLabel(g, L"Your engine", RectF(28, 342, 280, 24));
            fillRounded(g, RectF(20, 368, 300, 212), corner, white, white, border);
            const wchar_t *names[] = { L"Layout", L"Cylinders", L"Size", L"Redline", L"Style", L"Cam", L"Exhaust" };
            for (int i = 0; i < BuilderRows; ++i) {
                const float y = 369.0f + i * 30;
                drawText(g, names[i], RectF(30, y, 90, 30), 14, true, ink);
                drawText(g, builderValue(i), RectF(154, y, 126, 30), 14, false, value, StringAlignmentCenter);
                Pen line(rgb(0xE0E0E0));
                if (i > 0) g.DrawLine(&line, 21.0f, y, 319.0f, y);
            }
        }

        // Right: sound settings
        drawLabel(g, L"Sound", RectF(352, 74, 400, 24));
        drawText(g, wide(SoundStudio::modeDescription(app.mode)), RectF(352, 192, 528, 22), 13, false, note,
            StringAlignmentNear, rgb(0xFFFFFF));
        drawGauge(g, 460, 336, 110);

        const std::wstring values[] = {
            std::to_wstring(slider(RpmId)) + L" rpm", std::to_wstring(slider(LoadId)) + L"%", std::to_wstring(slider(SecondsId)) + L" s" };
        const wchar_t *names[] = { L"Speed", L"Load", L"Length" };
        for (int i = 0; i < 3; ++i) {
            const RectF r(600, 228.0f + i * 70, 280, 24);
            drawLabel(g, names[i], r);
            drawLabel(g, IsWindowEnabled(item(RpmId + i)) ? values[i] : L"Automatic", r, StringAlignmentFar);
        }

        drawText(g, L"Every sound is a seamless loop, saved as a WAV file in Music\\Engine Sounds.",
            RectF(344, 548, 536, 24), 13, false, note, StringAlignmentCenter, rgb(0xFFFFFF));
    }

    void refresh() {
        const HDC screen = GetDC(app.window);
        if (app.back == nullptr) app.back = CreateCompatibleBitmap(screen, px(TotalWidth), px(TotalHeight));
        const HDC memory = CreateCompatibleDC(screen);
        const HGDIOBJ old = SelectObject(memory, app.back);
        {
            Graphics g(memory);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.ScaleTransform((REAL)app.scale, (REAL)app.scale);
            paintFrame(g);
            g.TranslateTransform(FrameX, FrameY);
            paintWindow(g);
        }
        SelectObject(memory, old);
        DeleteDC(memory);
        ReleaseDC(app.window, screen);
        RedrawWindow(app.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    // Draws a control over its piece of the window background, without flicker
    template <typename Draw>
    void paintControl(HWND control, HDC target, Draw draw) {
        RECT rc;
        GetWindowRect(control, &rc);
        MapWindowPoints(nullptr, app.window, (POINT *)&rc, 2);
        const int w = rc.right - rc.left, h = rc.bottom - rc.top;

        const HDC memory = CreateCompatibleDC(target), source = CreateCompatibleDC(target);
        const HBITMAP bitmap = CreateCompatibleBitmap(target, w, h);
        const HGDIOBJ oldBitmap = SelectObject(memory, bitmap), oldSource = SelectObject(source, app.back);
        BitBlt(memory, 0, 0, w, h, source, rc.left, rc.top, SRCCOPY);
        {
            Graphics g(memory);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.ScaleTransform((REAL)app.scale, (REAL)app.scale);
            draw(g, (float)(w / app.scale), (float)(h / app.scale));
        }
        BitBlt(target, 0, 0, w, h, memory, 0, 0, SRCCOPY);
        SelectObject(source, oldSource);
        SelectObject(memory, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(source);
        DeleteDC(memory);
    }

    void drawButton(const DRAWITEMSTRUCT &d) {
        const int id = (int)d.CtlID;
        const bool pressed = (d.itemState & ODS_SELECTED) != 0;
        const bool disabled = (d.itemState & ODS_DISABLED) != 0;
        const bool chosen = id >= SoundId && id < SoundId + SoundCount && id - SoundId + 1 == (int)app.mode;
        const bool arrow = id >= BuildId;

        wchar_t label[64];
        GetWindowTextW(d.hwndItem, label, 64);
        const float textSize = arrow ? 11.0f : id == ThemeId ? 13.0f : 15.0f;

        if (app.aero()) {
            const bool focused = (d.itemState & ODS_FOCUS) != 0;
            const Face face = disabled ? Face::Disabled : pressed || chosen ? Face::Chosen
                : id == MakeId || focused ? Face::Default : Face::Normal;
            paintControl(d.hwndItem, d.hDC, [&](Graphics &g, float w, float h) {
                const RectF r(1, 1, w - 3, h - 3);
                drawAeroButton(g, r, face);
                if (focused) {
                    Pen dots(rgb(0x555555));
                    dots.SetDashStyle(DashStyleDot);
                    g.DrawRectangle(&dots, RectF(r.X + 3, r.Y + 3, r.Width - 6, r.Height - 6));
                }
                drawText(g, label, r, id == MakeId ? 17.0f : textSize, false, rgb(disabled ? 0x838383 : 0x000000), StringAlignmentCenter);
            });
            return;
        }

        int top = 0xFDFDFD, bottom = 0xC9CED6, text = 0x324F85;
        if (chosen) { top = 0x6FA3EE; bottom = 0x1C5BD0; text = 0xFFFFFF; }
        if (id == MakeId) { top = 0x86D35C; bottom = 0x2F8F1B; text = 0xFFFFFF; }
        if (disabled) { top = 0xDDE1E6; bottom = 0xC3C9D1; text = 0x7A828D; }
        if (pressed) std::swap(top, bottom);

        paintControl(d.hwndItem, d.hDC, [&](Graphics &g, float w, float h) {
            const RectF r(2, 1, w - 4, h - 4);
            const float radius = arrow ? 6.0f : 10.0f;

            RectF below = r;
            below.Offset(0, 1.5f);
            fillRounded(g, below, radius, rgb(0xFFFFFF, 160), rgb(0xFFFFFF, 160), rgb(0xFFFFFF, 0));
            fillRounded(g, r, radius, rgb(top), rgb(bottom), rgb(disabled ? 0xA3AAB4 : 0x4A5566));
            if (!pressed && !disabled) {
                const RectF shine(r.X + 1.5f, r.Y + 1.5f, r.Width - 3, r.Height / 2 - 1);
                fillRounded(g, shine, radius - 2, rgb(0xFFFFFF, 150), rgb(0xFFFFFF, 40), rgb(0xFFFFFF, 0));
            }
            if (d.itemState & ODS_FOCUS) {
                GraphicsPath ring;
                roundedPath(&ring, r, radius);
                Pen pen(rgb(0x2E8BFF, 200), 2.5f);
                g.DrawPath(&pen, &ring);
            }

            const bool light = text == 0xFFFFFF;
            drawText(g, label, r, id == MakeId ? 20.0f : textSize, true, rgb(text), StringAlignmentCenter,
                light ? rgb(0x000000, 110) : rgb(0xFFFFFF, 200), light ? -1.0f : 1.0f);
        });
    }

    void drawListRow(const DRAWITEMSTRUCT &d) {
        if (d.itemID == (UINT)-1) return;
        const bool selected = (d.itemState & ODS_SELECTED) != 0;
        wchar_t label[256] = { 0 };
        SendMessageW(d.hwndItem, LB_GETTEXT, d.itemID, (LPARAM)label);

        Graphics g(d.hDC);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        const RectF r((REAL)d.rcItem.left, (REAL)d.rcItem.top,
            (REAL)(d.rcItem.right - d.rcItem.left), (REAL)(d.rcItem.bottom - d.rcItem.top));
        const RectF text(r.X + px(10), r.Y, r.Width - px(14), r.Height);
        SolidBrush white(rgb(0xFFFFFF));
        g.FillRectangle(&white, r);

        if (app.aero()) {
            if (selected) {
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                fillRounded(g, RectF(r.X + 1, r.Y, r.Width - 3, r.Height - 1), (float)px(3), rgb(0xDCEBFC), rgb(0xC1DCFC), rgb(0x7DA2CE));
            }
            drawText(g, label, text, (float)px(13), false, rgb(0x000000));
            return;
        }

        if (selected) {
            LinearGradientBrush fill(RectF(r.X, r.Y - 1, r.Width, r.Height + 2), rgb(0x058CF5), rgb(0x015DE6), LinearGradientModeVertical);
            g.FillRectangle(&fill, r);
        }
        SolidBrush line(rgb(0xE0E0E0));
        g.FillRectangle(&line, r.X, r.GetBottom() - 1, r.Width, 1.0f);
        drawText(g, label, text, (float)px(14), true, rgb(selected ? 0xFFFFFF : 0x222222));
    }

    void drawSlider(const NMCUSTOMDRAW &d) {
        const HWND control = d.hdr.hwndFrom;
        const bool enabled = IsWindowEnabled(control) != 0;
        RECT channel, thumb;
        SendMessageW(control, TBM_GETCHANNELRECT, 0, (LPARAM)&channel);
        SendMessageW(control, TBM_GETTHUMBRECT, 0, (LPARAM)&thumb);
        const float x = (float)((thumb.left + thumb.right) / 2 / app.scale);

        paintControl(control, d.hdc, [&](Graphics &g, float w, float h) {
            const float y = h / 2;
            if (app.aero()) {
                fillRounded(g, RectF(4, y - 2, w - 8, 4), 1, rgb(0xE7EAEA), rgb(0xFFFFFF), rgb(0xA8ACB0));
                if (enabled) drawAeroButton(g, RectF(x - 6, y - 11, 11, 21), GetFocus() == control ? Face::Default : Face::Normal);
                return;
            }

            fillRounded(g, RectF(4, y - 5, w - 8, 10), 5, rgb(0xB9BEC5), rgb(0xFFFFFF), rgb(0x8A9099));
            if (!enabled) return;

            fillRounded(g, RectF(4, y - 5, std::max(10.0f, x - 4), 10), 5, rgb(0x1F5FC4), rgb(0x7DB3F5), rgb(0x2A4C85));
            const RectF knob(x - 11, y - 12, 22, 22);
            SolidBrush shadow(rgb(0x000000, 60));
            g.FillEllipse(&shadow, RectF(knob.X, knob.Y + 2, 22, 22));
            LinearGradientBrush face(RectF(knob.X, knob.Y - 1, 22, 24), rgb(0xD2D6DB), rgb(0xFFFFFF), LinearGradientModeVertical);
            g.FillEllipse(&face, knob);
            Pen pen(GetFocus() == control ? rgb(0x2E8BFF) : rgb(0x858C96), GetFocus() == control ? 2.5f : 1.0f);
            g.DrawEllipse(&pen, knob);
        });
    }

    // ------------------------------------------------------------------
    // Behaviour

    void updateControls() {
        EnableWindow(item(RpmId), SoundStudio::usesTargetRpm(app.mode));
        EnableWindow(item(LoadId), app.mode == Mode::Cruise);
        SetWindowPos(item(ListId), nullptr, 0, 0, px(296), px(building() ? 228 : 472), SWP_NOMOVE | SWP_NOZORDER);
        for (int i = 0; i < BuilderRows * 2; ++i) ShowWindow(item(BuildId + i), building() ? SW_SHOWNA : SW_HIDE);
        refresh();
    }

    void applyTheme() {
        SendMessageW(item(ListId), LB_SETITEMHEIGHT, 0, px(app.theme().rowHeight));
        SetWindowTextW(item(ThemeId), app.theme().button);
        updateControls();
    }

    void stopPlaying() {
        PlaySoundW(nullptr, nullptr, 0);
        EnableWindow(item(StopId), FALSE);
    }

    void makeSound() {
        SoundMaker::Request request;
        request.builder = app.builder;
        request.engineName = EngineBuilder::engineName(app.builder);
        if (!building()) {
            const EngineEntry &entry = app.engines[selectedEngine()];
            request.enginePath = entry.relativePath;
            request.engineName = entry.name;
        }
        request.mode = app.mode;
        request.rpm = slider(RpmId);
        request.load = slider(LoadId) / 100.0;
        request.seconds = slider(SecondsId);
        request.folder = SoundMaker::defaultFolder();

        stopPlaying();
        app.busy = true;
        app.title = L"Making your sound...";
        app.detail = wide(request.engineName + " - " + SoundStudio::modeName(request.mode));
        if (GetFocus() == item(MakeId)) SetFocus(item(ListId)); // a disabled button can't keep it
        EnableWindow(item(MakeId), FALSE);
        refresh();

        const HWND window = app.window;
        std::thread([request, window]() {
            auto *result = new SoundMaker::Result(SoundMaker::make(AssetsDir, request));
            PostMessageW(window, SoundDone, 0, (LPARAM)result);
        }).detach();
    }

    void soundDone(const SoundMaker::Result &result) {
        app.busy = false;
        EnableWindow(item(MakeId), TRUE);

        if (!result.error.empty()) {
            app.title = L"That didn't work";
            app.detail = wide(result.error);
        }
        else {
            const std::filesystem::path path(result.path);
            app.lastRpm = result.averageRpm;
            app.title = path.filename().wstring();
            app.detail = L"Saved. Now playing at " + std::to_wstring((int)std::lround(result.averageRpm)) + L" rpm";
            if (PlaySoundW(path.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT)) {
                EnableWindow(item(StopId), TRUE);
            }
            else {
                app.detail = L"Saved, but Windows could not play it";
            }
        }
        refresh();
    }

    void onCommand(int id, int code) {
        if (id == ListId) {
            if (code == LBN_SELCHANGE) updateControls();
            return;
        }
        if (code != BN_CLICKED && code != BN_DOUBLECLICKED) return;

        if (id >= SoundId && id < SoundId + SoundCount) {
            app.mode = (Mode)(id - SoundId + 1);
            app.lastRpm = 0;
            updateControls();
        }
        else if (id >= BuildId && id < BuildId + BuilderRows * 2) {
            EngineBuilder::adjust(&app.builder, (id - BuildId) / 2, (id - BuildId) % 2 ? 1 : -1);
            refresh();
        }
        else if (id == MakeId && !app.busy) {
            makeSound();
        }
        else if (id == StopId) {
            stopPlaying();
            app.detail = L"Saved in Music\\Engine Sounds";
            refresh();
        }
        else if (id == ThemeId) {
            app.themeIndex = 1 - app.themeIndex;
            app.settings.setInt("theme", app.themeIndex);
            app.settings.save();
            applyTheme();
        }
        else if (id == FolderId) {
            const std::filesystem::path folder(SoundMaker::defaultFolder());
            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
            ShellExecuteW(app.window, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    void createControls() {
        auto add = [](const wchar_t *type, const wchar_t *text, DWORD style, int id, int x, int y, int w, int h) {
            return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, px(x + FrameX), px(y + FrameY), px(w), px(h),
                app.window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
        };

        const HWND list = add(L"LISTBOX", L"Engine",
            WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT, ListId, 22, 104, 296, 472);
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"Build my own engine");
        int start = 1;
        for (const EngineEntry &entry : app.engines) {
            const LRESULT row = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide(entry.name).c_str());
            if (entry.name == "GM LS (V8)") start = (int)row;
        }
        SendMessageW(list, LB_SETCURSEL, app.engines.empty() ? 0 : start, 0);

        for (int i = 0; i < BuilderRows; ++i) {
            add(L"BUTTON", L"\x25C4", BS_OWNERDRAW, BuildId + i * 2, 122, 371 + i * 30, 32, 27);
            add(L"BUTTON", L"\x25BA", BS_OWNERDRAW, BuildId + i * 2 + 1, 280, 371 + i * 30, 32, 27);
        }
        for (int i = 0; i < SoundCount; ++i) {
            add(L"BUTTON", wide(SoundStudio::modeName((Mode)(i + 1))).c_str(), BS_OWNERDRAW, SoundId + i,
                344 + (i % 3) * 182, 100 + (i / 3) * 46, 172, 42);
        }

        const struct { const wchar_t *name; int lo, hi, value, page; } sliders[] = {
            { L"Speed", 600, (int)GaugeMax, 3000, 500 }, { L"Load", 0, 100, 30, 10 }, { L"Length", 1, 30, 4, 5 } };
        for (int i = 0; i < 3; ++i) {
            const HWND s = add(TRACKBAR_CLASSW, sliders[i].name, TBS_HORZ | TBS_NOTICKS, RpmId + i, 596, 252 + i * 70, 288, 34);
            SendMessageW(s, TBM_SETRANGEMIN, FALSE, sliders[i].lo);
            SendMessageW(s, TBM_SETRANGEMAX, FALSE, sliders[i].hi);
            SendMessageW(s, TBM_SETPAGESIZE, 0, sliders[i].page);
            SendMessageW(s, TBM_SETLINESIZE, 0, i == 0 ? 50 : 1);
            SendMessageW(s, TBM_SETPOS, TRUE, sliders[i].value);
        }

        add(L"BUTTON", L"Make sound", BS_OWNERDRAW, MakeId, 344, 480, 220, 58);
        add(L"BUTTON", L"Stop", BS_OWNERDRAW, StopId, 574, 480, 130, 58);
        add(L"BUTTON", L"Open folder", BS_OWNERDRAW, FolderId, 714, 480, 166, 58);
        add(L"BUTTON", L"", BS_OWNERDRAW, ThemeId, 192, 18, 140, 30);
        EnableWindow(item(StopId), FALSE);
    }

    // Which part of the window frame a screen position is on
    LRESULT frameHit(HWND window, LPARAM position) {
        POINT p = { (short)LOWORD(position), (short)HIWORD(position) };
        ScreenToClient(window, &p);
        if (p.y >= px(FrameY)) return HTCLIENT;
        if (p.y < px(CaptionButtonHeight) && p.x >= px(MinimizeX) && p.x < px(CloseX + 48)) {
            return p.x >= px(CloseX) ? HTCLOSE : HTMINBUTTON;
        }
        return HTCAPTION;
    }

    LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
        case WM_CREATE:
            app.window = window;
            createControls();
            applyTheme();
            return 0;
        case WM_SETFOCUS:
            SetFocus(item(ListId));
            return 0;
        case WM_NCHITTEST:
            return frameHit(window, lParam);
        case WM_NCLBUTTONDOWN:
            if (wParam == HTCLOSE || wParam == HTMINBUTTON) return 0; // act on release
            break;
        case WM_NCLBUTTONUP:
            if (wParam == HTCLOSE) PostMessageW(window, WM_CLOSE, 0, 0);
            else if (wParam == HTMINBUTTON) ShowWindow(window, SW_MINIMIZE);
            else break;
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            const HDC dc = BeginPaint(window, &ps);
            const HDC memory = CreateCompatibleDC(dc);
            const HGDIOBJ old = SelectObject(memory, app.back);
            BitBlt(dc, 0, 0, px(TotalWidth), px(TotalHeight), memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteDC(memory);
            EndPaint(window, &ps);
            return 0;
        }
        case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT &d = *(const DRAWITEMSTRUCT *)lParam;
            if (d.CtlID == ListId) drawListRow(d);
            else drawButton(d);
            return TRUE;
        }
        case WM_NOTIFY:
        {
            const NMHDR &header = *(const NMHDR *)lParam;
            if (header.code == NM_CUSTOMDRAW && header.idFrom >= RpmId && header.idFrom <= SecondsId) {
                const NMCUSTOMDRAW &d = *(const NMCUSTOMDRAW *)lParam;
                if (d.dwDrawStage == CDDS_PREPAINT) drawSlider(d);
                return CDRF_SKIPDEFAULT;
            }
            break;
        }
        case WM_CTLCOLORLISTBOX:
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        case WM_HSCROLL:
            refresh();
            return 0;
        case WM_COMMAND:
            onCommand(LOWORD(wParam), HIWORD(wParam));
            return 0;
        case SoundDone:
        {
            auto *result = (SoundMaker::Result *)lParam;
            soundDone(*result);
            delete result;
            return 0;
        }
        case WM_DESTROY:
            stopPlaying();
            PostQuitMessage(0);
            return 0;
        }

        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int WINAPI WinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPSTR, _In_ int show) {
    SetProcessDPIAware();

    if (SoundMaker::enterAssetsFolder()) app.engines = EngineLibrary::scan(AssetsDir);
    app.settings.load("../engine-sounds.ini");
    app.themeIndex = app.settings.getInt("theme", 0) == 1 ? 1 : 0;
    if (app.engines.empty()) {
        MessageBoxW(nullptr, L"The engine files are missing. Unzip the whole download first, then open Engine Sounds from the unzipped folder.",
            L"Engine Sounds", MB_ICONERROR);
        return 1;
    }

    GdiplusStartupInput startup;
    ULONG_PTR token;
    GdiplusStartup(&token, &startup, nullptr);
    InitCommonControls();

    WNDCLASSW type = {};
    type.style = CS_DROPSHADOW;
    type.lpfnWndProc = windowProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    type.hIcon = LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
    type.lpszClassName = L"EngineSounds";
    RegisterClassW(&type);

    // Follow the Windows text size setting, but always fit on the screen
    const HDC screen = GetDC(nullptr);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    app.scale = std::min({ GetDeviceCaps(screen, LOGPIXELSX) / 96.0,
        (work.bottom - work.top) / (double)TotalHeight, (work.right - work.left) / (double)TotalWidth });
    ReleaseDC(nullptr, screen);

    const int w = px(TotalWidth), h = px(TotalHeight);
    const HWND window = CreateWindowW(L"EngineSounds", L"Engine Sounds", WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h,
        nullptr, nullptr, instance, nullptr);
    SetWindowRgn(window, CreateRoundRectRgn(0, 0, w + 1, h + 1, px(14), px(14)), FALSE);
    ShowWindow(window, show);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    GdiplusShutdown(token);
    return 0;
}
