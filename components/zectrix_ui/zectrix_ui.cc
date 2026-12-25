#include "zectrix_ui.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "font_clock_84.h"
#include "font_temp_42.h"
#include "font_ui_13.h"
#include "font_ui_15.h"
#include "font_ui_18.h"
#include "scene_art.h"
#include "weather_icons_32.h"
#include "weather_icons_64.h"
#include "zectrix_bitmap_font.h"

namespace zectrix::ui {

namespace {

constexpr uint8_t kDegreeGlyphCode = 0x7F;

class Canvas1bpp {
public:
    explicit Canvas1bpp(uint8_t* buf) : buf_(buf) {}

    void ClearWhite() { std::memset(buf_, 0xFF, kFrameBytes); }

    void SetPixel(int x, int y, bool black) {
        if (x < 0 || x >= kPanelWidth || y < 0 || y >= kPanelHeight) {
            return;
        }
        uint8_t& byte = buf_[static_cast<size_t>(y) * kFrameStride + (x >> 3)];
        const uint8_t mask = static_cast<uint8_t>(1U << (7 - (x & 7)));
        if (black) {
            byte &= static_cast<uint8_t>(~mask);
        } else {
            byte |= mask;
        }
    }

    void FillRect(int x, int y, int w, int h, bool black = true) {
        const int x0 = std::max(0, x);
        const int y0 = std::max(0, y);
        const int x1 = std::min(kPanelWidth, x + w);
        const int y1 = std::min(kPanelHeight, y + h);
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) {
                SetPixel(px, py, black);
            }
        }
    }

    void HLine(int x0, int x1, int y, int thickness = 1, bool black = true) {
        FillRect(x0, y, x1 - x0 + 1, thickness, black);
    }

    void VLine(int x, int y0, int y1, int thickness = 1, bool black = true) {
        FillRect(x, y0, thickness, y1 - y0 + 1, black);
    }

    void DottedHLine(int x0, int x1, int y, int step = 2, bool black = true) {
        for (int x = x0; x <= x1; x += step) {
            SetPixel(x, y, black);
        }
    }

    void DottedVLine(int x, int y0, int y1, int step = 2, bool black = true) {
        for (int y = y0; y <= y1; y += step) {
            SetPixel(x, y, black);
        }
    }

    void RectOutline(int x, int y, int w, int h, int thickness = 1, bool black = true) {
        FillRect(x, y, w, thickness, black);
        FillRect(x, y + h - thickness, w, thickness, black);
        FillRect(x, y, thickness, h, black);
        FillRect(x + w - thickness, y, thickness, h, black);
    }

    static bool IsInsideRoundedRect(int px, int py, int x, int y, int w, int h, int r) {
        if (px < x || px >= x + w || py < y || py >= y + h) {
            return false;
        }
        if (r <= 0) {
            return true;
        }
        const int rx0 = x + r;
        const int rx1 = x + w - 1 - r;
        const int ry0 = y + r;
        const int ry1 = y + h - 1 - r;

        int dx = 0;
        int dy = 0;
        if (px < rx0 && py < ry0) {
            dx = rx0 - px;
            dy = ry0 - py;
        } else if (px > rx1 && py < ry0) {
            dx = px - rx1;
            dy = ry0 - py;
        } else if (px < rx0 && py > ry1) {
            dx = rx0 - px;
            dy = py - ry1;
        } else if (px > rx1 && py > ry1) {
            dx = px - rx1;
            dy = py - ry1;
        } else {
            return true;
        }
        return (dx * dx + dy * dy) <= (r * r);
    }

    void FillRoundedRect(int x, int y, int w, int h, int r, bool black = true) {
        const int x0 = std::max(0, x);
        const int y0 = std::max(0, y);
        const int x1 = std::min(kPanelWidth, x + w);
        const int y1 = std::min(kPanelHeight, y + h);
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) {
                if (IsInsideRoundedRect(px, py, x, y, w, h, r)) {
                    SetPixel(px, py, black);
                }
            }
        }
    }

    void RoundedRectOutline(int x, int y, int w, int h, int r, bool black = true) {
        const int x0 = std::max(0, x);
        const int y0 = std::max(0, y);
        const int x1 = std::min(kPanelWidth, x + w);
        const int y1 = std::min(kPanelHeight, y + h);
        const int inner_r = std::max(0, r - 1);
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) {
                if (IsInsideRoundedRect(px, py, x, y, w, h, r) &&
                    !IsInsideRoundedRect(px, py, x + 1, y + 1, w - 2, h - 2, inner_r)) {
                    SetPixel(px, py, black);
                }
            }
        }
    }

    void FillHalftoneRoundedRect(int x, int y, int w, int h, int r) {
        const int x0 = std::max(0, x);
        const int y0 = std::max(0, y);
        const int x1 = std::min(kPanelWidth, x + w);
        const int y1 = std::min(kPanelHeight, y + h);
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) {
                if (((px + py) & 1) == 0 &&
                    IsInsideRoundedRect(px, py, x, y, w, h, r)) {
                    SetPixel(px, py, true);
                }
            }
        }
    }

    void FillStipple12Rect(int x, int y, int w, int h) {
        const int x0 = std::max(0, x);
        const int y0 = std::max(0, y);
        const int x1 = std::min(kPanelWidth, x + w);
        const int y1 = std::min(kPanelHeight, y + h);
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) {
                const bool dot =
                    ((px & 3) == 0 && (py & 3) == 0) ||
                    ((px & 3) == 2 && (py & 3) == 2);
                if (dot) {
                    SetPixel(px, py, true);
                }
            }
        }
    }

    void BlitBitmap1bpp(int x, int y, int w, int h, const uint8_t* bmp, bool black = true) {
        const int stride = (w + 7) / 8;
        for (int row = 0; row < h; ++row) {
            const uint8_t* rptr = bmp + row * stride;
            for (int col = 0; col < w; ++col) {
                if ((rptr[col >> 3] & (1U << (7 - (col & 7)))) != 0) {
                    SetPixel(x + col, y + row, black);
                }
            }
        }
    }

    void BlitHalftoneBitmap1bpp(int x, int y, int w, int h, const uint8_t* bmp) {
        const int stride = (w + 7) / 8;
        for (int row = 0; row < h; ++row) {
            const uint8_t* rptr = bmp + row * stride;
            const int py = y + row;
            for (int col = 0; col < w; ++col) {
                const int px = x + col;
                if (((px + py) & 1) == 0 &&
                    (rptr[col >> 3] & (1U << (7 - (col & 7)))) != 0) {
                    SetPixel(px, py, true);
                }
            }
        }
    }

    static bool NextCode(const char*& p, uint8_t& out_code) {
        if (*p == '\0') {
            return false;
        }
        const unsigned char c0 = static_cast<unsigned char>(*p++);
        if (c0 == 0xC2 && static_cast<unsigned char>(*p) == 0xB0) {
            ++p;
            out_code = kDegreeGlyphCode;
            return true;
        }
        if (c0 < 0x20 || c0 > 0x7F) {
            out_code = '?';
            return true;
        }
        out_code = c0;
        return true;
    }

    static const Glyph* LookupGlyph(const BitmapFont& font, uint8_t code) {
        if (code < font.first_code || code > font.last_code) {
            return nullptr;
        }
        return &font.glyphs[code - font.first_code];
    }

    int MeasureText(const BitmapFont& font, const char* text) const {
        if (text == nullptr) {
            return 0;
        }
        int width = 0;
        const char* p = text;
        uint8_t code = 0;
        while (NextCode(p, code)) {
            const Glyph* g = LookupGlyph(font, code);
            if (g != nullptr) {
                width += g->x_advance;
            }
        }
        return width;
    }

    void DrawText(const BitmapFont& font,
                  int x,
                  int y,
                  const char* text,
                  bool black = true) {
        if (text == nullptr) {
            return;
        }
        int cursor_x = x;
        const int baseline_y = y + font.baseline;
        const char* p = text;
        uint8_t code = 0;
        while (NextCode(p, code)) {
            const Glyph* g = LookupGlyph(font, code);
            if (g == nullptr) {
                continue;
            }
            if (g->width > 0 && g->height > 0) {
                const int stride = (g->width + 7) / 8;
                const uint8_t* bmp = font.bitmaps + g->bitmap_offset;
                const int gx0 = cursor_x + g->x_offset;
                const int gy0 = baseline_y + g->y_offset;
                for (int row = 0; row < g->height; ++row) {
                    const uint8_t* row_ptr = bmp + row * stride;
                    for (int col = 0; col < g->width; ++col) {
                        const bool ink =
                            (row_ptr[col >> 3] & (1U << (7 - (col & 7)))) != 0;
                        if (ink) {
                            SetPixel(gx0 + col, gy0 + row, black);
                        }
                    }
                }
            }
            cursor_x += g->x_advance;
        }
    }

    void DrawTextCentered(const BitmapFont& font,
                          int cx,
                          int y,
                          const char* text,
                          bool black = true) {
        const int w = MeasureText(font, text);
        DrawText(font, cx - w / 2, y, text, black);
    }

    void DrawWeatherIcon(int x, int y, proto::WeatherCode code, bool black = true) {
        size_t idx = static_cast<size_t>(code);
        if (idx >= 12) {
            idx = 0;
        }
        const uint8_t* icon = assets::kWeatherIcons[idx];
        for (int row = 0; row < assets::kWeatherIconSize; ++row) {
            const uint8_t* rptr = icon + row * assets::kWeatherIconStride;
            for (int col = 0; col < assets::kWeatherIconSize; ++col) {
                const bool ink = (rptr[col >> 3] & (1U << (7 - (col & 7)))) != 0;
                if (ink) {
                    SetPixel(x + col, y + row, black);
                }
            }
        }
    }

    void DrawWeatherIcon32(int x, int y, proto::WeatherCode code) {
        size_t idx = static_cast<size_t>(code);
        if (idx >= 12) {
            idx = 0;
        }
        const uint8_t* icon = assets::kWeatherIcons32[idx];
        for (int row = 0; row < assets::kWeatherIcon32Size; ++row) {
            const uint8_t* rptr = icon + row * assets::kWeatherIcon32Stride;
            for (int col = 0; col < assets::kWeatherIcon32Size; ++col) {
                const bool ink = (rptr[col >> 3] & (1U << (7 - (col & 7)))) != 0;
                if (ink) {
                    SetPixel(x + col, y + row, true);
                }
            }
        }
    }

    void DrawBatteryIcon(int x, int y, uint8_t pct, bool valid, bool charging, bool black = true) {
        // 24x11 outer body + 2x5 nub on right (vertical center at y + 5)
        RectOutline(x, y, 24, 11, 1, black);
        FillRect(x + 24, y + 3, 2, 5, black);
        if (!valid) {
            HLine(x + 4, x + 19, y + 5, 1, black);
            return;
        }
        const int inner_max = 20;
        const int fill_w = std::clamp((static_cast<int>(pct) * inner_max + 50) / 100, 1, inner_max);
        FillRect(x + 2, y + 2, fill_w, 7, black);

        if (charging) {
            // Carve/overlay a clean 5x9 lightning bolt centered in the 24x11 body
            FillRect(x + 10, y + 1, 5, 9, !black);
            SetPixel(x + 13, y + 2, black);
            SetPixel(x + 12, y + 3, black);
            SetPixel(x + 11, y + 4, black);
            FillRect(x + 10, y + 5, 5, 1, black);
            SetPixel(x + 13, y + 6, black);
            SetPixel(x + 12, y + 7, black);
            SetPixel(x + 11, y + 8, black);
        }
    }

    void DrawDropletIcon(int x, int y, bool black = true) {
        // Clean 9x12 water droplet glyph
        static constexpr uint16_t kRows[12] = {
            0b000010000,
            0b000111000,
            0b000111000,
            0b001111100,
            0b011111110,
            0b011111110,
            0b111101111,
            0b111001111,
            0b111011111,
            0b011111110,
            0b001111100,
            0b000111000,
        };
        for (int r = 0; r < 12; ++r) {
            for (int c = 0; c < 9; ++c) {
                if ((kRows[r] & (1U << (8 - c))) != 0) {
                    SetPixel(x + c, y + r, black);
                }
            }
        }
    }

    void DrawWindIcon(int x, int y, bool black = true) {
        // Clean 15x13 wind gust glyph (matches FontUi18 cap height & droplet weight)
        static constexpr uint16_t kRows[13] = {
            0b000011100000000,
            0b000100010000000,
            0b000000010000000,
            0b011111100001110,
            0b011111100010001,
            0b000000000000001,
            0b111111111111110,
            0b111111111111100,
            0b000000000000000,
            0b001111111100000,
            0b001111111110000,
            0b000000000010000,
            0b000000011100000,
        };
        for (int r = 0; r < 13; ++r) {
            for (int c = 0; c < 15; ++c) {
                if ((kRows[r] & (1U << (14 - c))) != 0) {
                    SetPixel(x + c, y + r, black);
                }
            }
        }
    }

    void DrawSunEventIcon(int x, int y, bool is_sunrise, bool black = true) {
        // Crisp 13x10 horizon + filled half-sun + up/down arrow
        static constexpr uint16_t kSunrise[10] = {
            0b0000001000000,
            0b0000011100000,
            0b0000101010000,
            0b0000001000000,
            0b0000000000000,
            0b0010011100100,
            0b0001111111000,
            0b0011111111100,
            0b0000000000000,
            0b1111111111111,
        };
        static constexpr uint16_t kSunset[10] = {
            0b0000001000000,
            0b0000001000000,
            0b0000101010000,
            0b0000011100000,
            0b0000001000000,
            0b0010011100100,
            0b0001111111000,
            0b0011111111100,
            0b0000000000000,
            0b1111111111111,
        };
        const uint16_t* rows = is_sunrise ? kSunrise : kSunset;
        for (int r = 0; r < 10; ++r) {
            for (int c = 0; c < 13; ++c) {
                if ((rows[r] & (1U << (12 - c))) != 0) {
                    SetPixel(x + c, y + r, black);
                }
            }
        }
    }

    void DrawSyncIcon(int x, int y, bool black = true) {
        // Crisp 10x10 circular refresh arrows
        static constexpr uint16_t kRows[10] = {
            0b0011111101,
            0b0100000011,
            0b1000000111,
            0b1000000000,
            0b1000000000,
            0b0000000001,
            0b0000000001,
            0b1110000001,
            0b1100000010,
            0b1011111100,
        };
        for (int r = 0; r < 10; ++r) {
            for (int c = 0; c < 10; ++c) {
                if ((kRows[r] & (1U << (9 - c))) != 0) {
                    SetPixel(x + c, y + r, black);
                }
            }
        }
    }

private:
    uint8_t* buf_;
};

const char* WeekdayShort(uint8_t weekday) {
    static constexpr const char* kDays[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    return weekday < 7 ? kDays[weekday] : "---";
}

const char* MonthShort(uint8_t month) {
    static constexpr const char* kMonths[] = {
        "---", "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
        "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    return (month >= 1 && month <= 12) ? kMonths[month] : "---";
}

void FormatTemp(int16_t temp_x10, char* out, size_t out_size) {
    if (temp_x10 == proto::kInvalidTempX10) {
        std::snprintf(out, out_size, "--.-°");
        return;
    }
    const int abs_v = temp_x10 < 0 ? -temp_x10 : temp_x10;
    std::snprintf(out, out_size, "%s%d.%d°",
                  temp_x10 < 0 ? "-" : "",
                  abs_v / 10, abs_v % 10);
}

void FormatHum(uint16_t hum_x10, char* out, size_t out_size) {
    if (hum_x10 == proto::kInvalidUint16) {
        std::snprintf(out, out_size, "--%%");
        return;
    }
    const int rounded = (static_cast<int>(hum_x10) + 5) / 10;
    std::snprintf(out, out_size, "%d%%", rounded);
}

void FormatBatteryLabel(bool valid,
                        bool charging,
                        bool charge_full,
                        uint8_t pct,
                        char* out,
                        size_t out_size) {
    if (charging) {
        std::snprintf(out, out_size, "CHG");
    } else if (charge_full) {
        std::snprintf(out, out_size, "100%%");
    } else if (valid) {
        std::snprintf(out, out_size, "%u%%", static_cast<unsigned>(pct));
    } else {
        std::snprintf(out, out_size, "--%%");
    }
}

const char* Compass8(uint16_t deg) {
    if (deg > 360) {
        return nullptr;
    }
    static constexpr const char* kDirs[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    const unsigned idx = (((deg % 360U) + 22U) / 45U) & 7U;
    return kDirs[idx];
}

bool FormatWind(const Canvas1bpp& canvas,
                const DisplayState& state,
                const BitmapFont& font,
                int max_w,
                char* out,
                size_t out_size) {
    if (state.wind_speed_kmh == proto::kInvalidUint8) {
        return false;
    }
    const unsigned spd = state.wind_speed_kmh;
    const bool show_gust =
        (state.wind_gust_kmh != proto::kInvalidUint8) &&
        (state.wind_gust_kmh >= 15) &&
        (state.wind_gust_kmh >= spd + 5);
    const char* dir = Compass8(state.wind_dir_deg);

    if (spd == 0 && !show_gust) {
        std::snprintf(out, out_size, "0 kph");
        return true;
    }

    if (show_gust) {
        const unsigned gust = state.wind_gust_kmh;
        if (dir != nullptr) {
            std::snprintf(out, out_size, "%.2s %u/%u kph", dir, spd, gust);
            if (canvas.MeasureText(font, out) <= max_w) {
                return true;
            }
            std::snprintf(out, out_size, "%.2s %u/%u", dir, spd, gust);
            if (canvas.MeasureText(font, out) <= max_w) {
                return true;
            }
        }
        std::snprintf(out, out_size, "%u/%u kph", spd, gust);
        return true;
    }

    if (dir != nullptr) {
        std::snprintf(out, out_size, "%.2s %u kph", dir, spd);
        if (canvas.MeasureText(font, out) <= max_w) {
            return true;
        }
    }
    std::snprintf(out, out_size, "%u kph", spd);
    return true;
}

void DrawWindRow(Canvas1bpp& canvas,
                 const DisplayState& state,
                 int cx,
                 int y_ui18,
                 int max_w,
                 bool ink_black) {
    if (state.wind_speed_kmh == proto::kInvalidUint8) {
        return;
    }
    constexpr int kIconW = 15;
    const int gap = max_w <= 116 ? 4 : 5;
    const int max_text_w = max_w - kIconW - gap;

    char wind_buf[32] = {};
    const unsigned spd = state.wind_speed_kmh;
    const bool show_gust =
        (state.wind_gust_kmh != proto::kInvalidUint8) &&
        (state.wind_gust_kmh >= 15) &&
        (state.wind_gust_kmh >= spd + 5);
    const char* dir = Compass8(state.wind_dir_deg);
    if (spd == 0 && !show_gust) {
        std::snprintf(wind_buf, sizeof(wind_buf), "0 kph");
    } else if (show_gust) {
        const unsigned gust = state.wind_gust_kmh;
        if (dir != nullptr) {
            std::snprintf(wind_buf, sizeof(wind_buf), "%.2s %u/%u kph", dir, spd, gust);
        } else {
            std::snprintf(wind_buf, sizeof(wind_buf), "%u/%u kph", spd, gust);
        }
    } else if (dir != nullptr) {
        std::snprintf(wind_buf, sizeof(wind_buf), "%.2s %u kph", dir, spd);
    } else {
        std::snprintf(wind_buf, sizeof(wind_buf), "%u kph", spd);
    }

    const bool use_ui15 = canvas.MeasureText(assets::kFontUi15, wind_buf) <= max_text_w;
    if (!use_ui15) {
        if (!FormatWind(canvas, state, assets::kFontUi13, max_text_w, wind_buf, sizeof(wind_buf))) {
            return;
        }
    }
    const BitmapFont& font = use_ui15 ? assets::kFontUi15 : assets::kFontUi13;
    const int text_w = canvas.MeasureText(font, wind_buf);
    const int x0 = cx - (kIconW + gap + text_w) / 2;
    canvas.DrawWindIcon(x0, y_ui18 + 1, ink_black);
    canvas.DrawText(font, x0 + kIconW + gap, use_ui15 ? (y_ui18 + 1) : (y_ui18 + 2), wind_buf, ink_black);
}

void FormatClock(const DisplayState& state, char* out, size_t out_size) {
    if (state.time_valid) {
        std::snprintf(out, out_size, "%02u:%02u",
                      static_cast<unsigned>(state.hour),
                      static_cast<unsigned>(state.minute));
    } else {
        std::snprintf(out, out_size, "--:--");
    }
}

void FormatDate(const DisplayState& state, char* out, size_t out_size) {
    if (state.time_valid) {
        std::snprintf(out, out_size, "%s %02u %s",
                      WeekdayShort(state.weekday),
                      static_cast<unsigned>(state.day),
                      MonthShort(state.month));
    } else {
        std::snprintf(out, out_size, "WAITING FOR SYNC");
    }
}

void FormatSync(const DisplayState& state, char* out, size_t out_size) {
    if (!state.has_synced) {
        std::snprintf(out, out_size, "%s", state.sync_ok ? "SYNC --:--" : "NO SYNC");
    } else if (!state.sync_ok) {
        std::snprintf(out, out_size, "OFF %02u:%02u",
                      static_cast<unsigned>(state.last_sync_hour),
                      static_cast<unsigned>(state.last_sync_minute));
    } else {
        std::snprintf(out, out_size, "SYNC %02u:%02u",
                      static_cast<unsigned>(state.last_sync_hour),
                      static_cast<unsigned>(state.last_sync_minute));
    }
}

void DrawTopBar(Canvas1bpp& canvas,
                const DisplayState& state,
                int text_y,
                int left_x,
                int right_edge_x,
                bool ink_black,
                bool draw_dotted_rule,
                int rule_y) {
    // Left group: Date + next sunrise/sunset
    char date_buf[32] = {};
    FormatDate(state, date_buf, sizeof(date_buf));
    canvas.DrawText(assets::kFontUi13, left_x, text_y, date_buf, ink_black);

    if (state.next_sun_packed != proto::kInvalidUint16) {
        const int date_w = canvas.MeasureText(assets::kFontUi13, date_buf);
        const int sun_x = left_x + date_w + 12;
        const bool is_rise = proto::SunIsSunrise(state.next_sun_packed);
        canvas.DrawSunEventIcon(sun_x, text_y + 1, is_rise, ink_black);
        char sun_buf[12] = {};
        std::snprintf(sun_buf, sizeof(sun_buf), "%02u:%02u",
                      static_cast<unsigned>(proto::SunHour(state.next_sun_packed)),
                      static_cast<unsigned>(proto::SunMinute(state.next_sun_packed)));
        canvas.DrawText(assets::kFontUi13, sun_x + 17, text_y, sun_buf, ink_black);
    }

    // Right group: [NIGHT] + sync (icon + HH:MM when OK, text when offline) + battery
    char bat_buf[12] = {};
    FormatBatteryLabel(state.battery_valid, state.charging, state.charge_full,
                       state.battery_pct, bat_buf, sizeof(bat_buf));
    const int bat_text_w = canvas.MeasureText(assets::kFontUi13, bat_buf);
    int right_x = right_edge_x - bat_text_w;
    canvas.DrawText(assets::kFontUi13, right_x, text_y, bat_buf, ink_black);

    right_x -= 31;  // 26px total width + 5px gap
    canvas.DrawBatteryIcon(right_x, text_y,
                           state.charge_full ? 100 : state.battery_pct,
                           state.battery_valid || state.charge_full,
                           state.charging, ink_black);

    if (state.has_synced && state.sync_ok) {
        char sync_time[12] = {};
        std::snprintf(sync_time, sizeof(sync_time), "%02u:%02u",
                      static_cast<unsigned>(state.last_sync_hour),
                      static_cast<unsigned>(state.last_sync_minute));
        const int st_w = canvas.MeasureText(assets::kFontUi13, sync_time);
        right_x -= (st_w + 12);
        canvas.DrawText(assets::kFontUi13, right_x, text_y, sync_time, ink_black);
        right_x -= 14;  // 10px icon + 4px gap
        canvas.DrawSyncIcon(right_x, text_y + 1, ink_black);
    } else {
        char sync_buf[24] = {};
        FormatSync(state, sync_buf, sizeof(sync_buf));
        const int sync_w = canvas.MeasureText(assets::kFontUi13, sync_buf);
        right_x -= (sync_w + 12);
        canvas.DrawText(assets::kFontUi13, right_x, text_y, sync_buf, ink_black);
    }

    if (state.night_mode) {
        const char* night_lbl = "NIGHT";
        const int nw = canvas.MeasureText(assets::kFontUi13, night_lbl) + 10;
        right_x -= (nw + 10);
        canvas.FillRoundedRect(right_x, text_y - 3, nw, 17, 4, ink_black);
        canvas.DrawText(assets::kFontUi13, right_x + 5, text_y, night_lbl, !ink_black);
    }

    if (draw_dotted_rule) {
        canvas.DottedHLine(left_x - 2, right_edge_x + 1, rule_y, 2, ink_black);
    }
}

void DrawHeroRow(Canvas1bpp& canvas,
                 const DisplayState& state,
                 UiRect clock_rect,
                 bool ink_black) {
    char clock_buf[16] = {};
    FormatClock(state, clock_buf, sizeof(clock_buf));
    const int clock_cx = clock_rect.x + clock_rect.width / 2;
    const int clock_y = clock_rect.y + (clock_rect.height - assets::kFontClock84.line_height) / 2;
    canvas.DrawTextCentered(assets::kFontClock84, clock_cx, clock_y, clock_buf, ink_black);

    canvas.DottedVLine(258, 40, 160, 2, ink_black);

    constexpr int kWxCx = 326;
    canvas.DrawWeatherIcon(kWxCx - 32, 36, state.weather_code, ink_black);

    const char* cond = proto::WeatherLabel(state.weather_code);
    const BitmapFont& cond_font =
        canvas.MeasureText(assets::kFontUi18, cond) <= 122 ? assets::kFontUi18 : assets::kFontUi13;
    canvas.DrawTextCentered(cond_font, kWxCx, 107, cond, ink_black);

    DrawWindRow(canvas, state, kWxCx, 134, 130, ink_black);
}

void DrawTempOpticallyCentered(Canvas1bpp& canvas,
                               int cx,
                               int y,
                               const char* text,
                               int min_x,
                               int max_right,
                               bool black) {
    // Center on the digits (ignoring the lightweight trailing '°' glyph) so
    // humidity and Feels line up visually beneath the heavy numerals.
    const int full_w = canvas.MeasureText(assets::kFontTemp42, text);
    const int deg_w = canvas.MeasureText(assets::kFontTemp42, "°");
    const int core_w = std::max(0, full_w - deg_w);
    int x = cx - core_w / 2;
    x = std::min(x, max_right - full_w);
    x = std::max(x, min_x);
    canvas.DrawText(assets::kFontTemp42, x, y, text, black);
}

bool ShouldShowFeelsLike(const DisplayState& state) {
    if (state.feels_like_x10 == proto::kInvalidTempX10) {
        return false;
    }
    return state.outdoor_temp_x10 == proto::kInvalidTempX10 ||
           state.feels_like_x10 != state.outdoor_temp_x10;
}

void RenderMainScreen(const DisplayState& state, Canvas1bpp& canvas) {
    canvas.ClearWhite();
    DrawTopBar(canvas, state, 9, 14, kPanelWidth - 14, true, true, 29);
    DrawHeroRow(canvas, state, kClockPartialRect, true);

    // Ground line tying house and tree together
    canvas.DottedHLine(14, kPanelWidth - 14, 286, 3, true);

    // Left: Architectural house icon (no label)
    constexpr int kHouseX = 12;
    constexpr int kHouseY = 172;
    canvas.BlitHalftoneBitmap1bpp(kHouseX + 3, kHouseY + 3,
                                  assets::kHouseArtWidth, assets::kHouseArtHeight,
                                  assets::kHouseMask);
    canvas.BlitBitmap1bpp(kHouseX, kHouseY,
                          assets::kHouseArtWidth, assets::kHouseArtHeight,
                          assets::kHouseMask, false);
    canvas.BlitBitmap1bpp(kHouseX, kHouseY,
                          assets::kHouseArtWidth, assets::kHouseArtHeight,
                          assets::kHouseStroke, true);

    constexpr int kInCx = 104;
    char in_temp[16] = {};
    FormatTemp(state.indoor_temp_x10, in_temp, sizeof(in_temp));
    DrawTempOpticallyCentered(canvas, kInCx, 218, in_temp, 20, 188, true);

    char in_hum[16] = {};
    FormatHum(state.indoor_hum_x10, in_hum, sizeof(in_hum));
    const int in_sw = canvas.MeasureText(assets::kFontUi18, in_hum);
    const int in_sx = kInCx - (9 + 5 + in_sw) / 2;
    canvas.DrawDropletIcon(in_sx, 260, true);
    canvas.DrawText(assets::kFontUi18, in_sx + 14, 258, in_hum, true);

    // Right: Stylized tree + outdoor readings on pure white (no label, no inverted box)
    constexpr int kTreeX = 206;
    constexpr int kTreeY = 180;
    canvas.BlitHalftoneBitmap1bpp(kTreeX + 3, kTreeY + 3,
                                  assets::kTreeArtWidth, assets::kTreeArtHeight,
                                  assets::kTreeMask);
    canvas.BlitBitmap1bpp(kTreeX, kTreeY,
                          assets::kTreeArtWidth, assets::kTreeArtHeight,
                          assets::kTreeMask, false);
    canvas.BlitBitmap1bpp(kTreeX, kTreeY,
                          assets::kTreeArtWidth, assets::kTreeArtHeight,
                          assets::kTreeStroke, true);

    constexpr int kOutCx = 326;
    const bool show_feels = ShouldShowFeelsLike(state);
    const int out_temp_y = show_feels ? 206 : 218;
    const int out_hum_y = show_feels ? 246 : 258;

    char out_temp[16] = {};
    FormatTemp(state.outdoor_temp_x10, out_temp, sizeof(out_temp));
    DrawTempOpticallyCentered(canvas, kOutCx, out_temp_y, out_temp, 271, 392, true);

    char out_hum[16] = {};
    FormatHum(state.outdoor_hum_x10, out_hum, sizeof(out_hum));
    const int out_sw = canvas.MeasureText(assets::kFontUi18, out_hum);
    const int out_sx = kOutCx - (9 + 5 + out_sw) / 2;
    canvas.DrawDropletIcon(out_sx, out_hum_y + 2, true);
    canvas.DrawText(assets::kFontUi18, out_sx + 14, out_hum_y, out_hum, true);

    if (show_feels) {
        char feels_buf[16] = {};
        FormatTemp(state.feels_like_x10, feels_buf, sizeof(feels_buf));
        char f_line[32] = {};
        std::snprintf(f_line, sizeof(f_line), "Feels %s", feels_buf);
        canvas.DrawTextCentered(assets::kFontUi15, kOutCx, 266, f_line, true);
    }
}

}  // namespace

void RenderFull(const DisplayState& state, uint8_t out_frame[kFrameBytes]) {
    Canvas1bpp canvas(out_frame);
    RenderMainScreen(state, canvas);
}

void RenderForecast(const DisplayState& state, uint8_t out_frame[kFrameBytes]) {
    Canvas1bpp canvas(out_frame);
    canvas.ClearWhite();

    // -------------------------------------------------------------------------
    // 1. Top status bar (y = 0..29)
    // -------------------------------------------------------------------------
    constexpr int kTopTextY = 9;
    canvas.DrawText(assets::kFontUi13, 14, kTopTextY, "FORECAST", true);

    char bat_buf[12] = {};
    FormatBatteryLabel(state.battery_valid, state.charging, state.charge_full,
                       state.battery_pct, bat_buf, sizeof(bat_buf));
    const int bat_text_w = canvas.MeasureText(assets::kFontUi13, bat_buf);
    int right_x = kPanelWidth - 14 - bat_text_w;
    canvas.DrawText(assets::kFontUi13, right_x, kTopTextY, bat_buf, true);

    right_x -= 31;
    canvas.DrawBatteryIcon(right_x, kTopTextY,
                           state.charge_full ? 100 : state.battery_pct,
                           state.battery_valid || state.charge_full,
                           state.charging);

    if (state.time_valid) {
        char dt_buf[32] = {};
        std::snprintf(dt_buf, sizeof(dt_buf), "%s %02u %s  %02u:%02u",
                      WeekdayShort(state.weekday),
                      static_cast<unsigned>(state.day),
                      MonthShort(state.month),
                      static_cast<unsigned>(state.hour),
                      static_cast<unsigned>(state.minute));
        const int dw = canvas.MeasureText(assets::kFontUi13, dt_buf);
        right_x -= (dw + 12);
        canvas.DrawText(assets::kFontUi13, right_x, kTopTextY, dt_buf, true);
    }

    canvas.DottedHLine(12, kPanelWidth - 13, 29, 2, true);

    // -------------------------------------------------------------------------
    // 2. Hourly forecast strip (5 slots in one halftone-shadowed card)
    // -------------------------------------------------------------------------
    canvas.DrawText(assets::kFontUi13, 14, 35, "HOURLY", true);

    constexpr int kHrX = 12;
    constexpr int kHrY = 49;
    constexpr int kHrW = 376;
    constexpr int kHrH = 108;
    canvas.FillHalftoneRoundedRect(kHrX + 3, kHrY + 3, kHrW, kHrH, 8);
    canvas.FillRoundedRect(kHrX, kHrY, kHrW, kHrH, 8, false);
    canvas.RoundedRectOutline(kHrX, kHrY, kHrW, kHrH, 8, true);

    if (!state.forecast_valid) {
        canvas.DrawTextCentered(assets::kFontUi13, kPanelWidth / 2, kHrY + 46,
                                "Waiting for forecast sync...", true);
    } else {
        constexpr int kColW = 75;
        for (size_t i = 0; i < proto::kHourlyForecastCount; ++i) {
            const int x0 = kHrX + static_cast<int>(i) * kColW;
            const int cx = x0 + kColW / 2;
            if (i > 0) {
                canvas.DottedVLine(x0, kHrY + 10, kHrY + kHrH - 11, 2, true);
            }
            const auto& slot = state.hourly[i];
            if (slot.hour == proto::kInvalidUint8) {
                canvas.DrawTextCentered(assets::kFontUi13, cx, kHrY + 46, "--", true);
                continue;
            }
            char hr_buf[12] = {};
            std::snprintf(hr_buf, sizeof(hr_buf), "%02u:00", static_cast<unsigned>(slot.hour));
            canvas.DrawTextCentered(assets::kFontUi13, cx, kHrY + 8, hr_buf, true);

            canvas.DrawWeatherIcon32(cx - 16, kHrY + 23,
                                     static_cast<proto::WeatherCode>(slot.weather_code));

            char t_buf[12] = {};
            if (slot.temp_c == proto::kInvalidInt8) {
                std::snprintf(t_buf, sizeof(t_buf), "--°");
            } else {
                std::snprintf(t_buf, sizeof(t_buf), "%d°", static_cast<int>(slot.temp_c));
            }
            canvas.DrawTextCentered(assets::kFontUi18, cx, kHrY + 61, t_buf, true);

            char p_buf[12] = {};
            if (slot.precip_prob_pct == proto::kInvalidUint8) {
                std::snprintf(p_buf, sizeof(p_buf), "--%%");
            } else {
                std::snprintf(p_buf, sizeof(p_buf), "%u%%", static_cast<unsigned>(slot.precip_prob_pct));
            }
            canvas.DrawTextCentered(assets::kFontUi13, cx, kHrY + 86, p_buf, true);
        }
    }

    // -------------------------------------------------------------------------
    // 3. 3-Day daily forecast cards
    // -------------------------------------------------------------------------
    canvas.DrawText(assets::kFontUi13, 14, 166, "3-DAY", true);

    constexpr int kDayY = 180;
    constexpr int kDayW = 118;
    constexpr int kDayH = 106;
    constexpr int kDayGap = 11;
    for (size_t i = 0; i < proto::kDailyForecastCount; ++i) {
        const int dx = 12 + static_cast<int>(i) * (kDayW + kDayGap);
        const int cx = dx + kDayW / 2;
        canvas.FillHalftoneRoundedRect(dx + 3, kDayY + 3, kDayW, kDayH, 8);
        canvas.FillRoundedRect(dx, kDayY, kDayW, kDayH, 8, false);
        canvas.RoundedRectOutline(dx, kDayY, kDayW, kDayH, 8, true);

        const auto& dslot = state.daily[i];
        if (!state.forecast_valid || dslot.weekday == proto::kInvalidUint8) {
            canvas.DrawTextCentered(assets::kFontUi13, cx, kDayY + 46, "--", true);
            continue;
        }

        canvas.DrawText(assets::kFontUi13, dx + 11, kDayY + 10, WeekdayShort(dslot.weekday), true);
        if (dslot.precip_prob_pct != proto::kInvalidUint8) {
            char rp[12] = {};
            std::snprintf(rp, sizeof(rp), "%u%%", static_cast<unsigned>(dslot.precip_prob_pct));
            const int rw = canvas.MeasureText(assets::kFontUi13, rp);
            canvas.DrawText(assets::kFontUi13, dx + kDayW - 11 - rw, kDayY + 10, rp, true);
        }

        canvas.DrawWeatherIcon32(cx - 16, kDayY + 28,
                                 static_cast<proto::WeatherCode>(dslot.weather_code));

        char hl[24] = {};
        if (dslot.temp_high_c != proto::kInvalidInt8 && dslot.temp_low_c != proto::kInvalidInt8) {
            std::snprintf(hl, sizeof(hl), "%d° / %d°",
                          static_cast<int>(dslot.temp_high_c),
                          static_cast<int>(dslot.temp_low_c));
        } else {
            std::snprintf(hl, sizeof(hl), "--° / --°");
        }
        const BitmapFont& hl_font =
            canvas.MeasureText(assets::kFontUi18, hl) <= (kDayW - 12)
                ? assets::kFontUi18
                : assets::kFontUi13;
        canvas.DrawTextCentered(hl_font, cx, kDayY + 70, hl, true);
    }
}

void RenderOtaScreen(const OtaScreenState& state, uint8_t out_frame[kFrameBytes]) {
    Canvas1bpp canvas(out_frame);
    canvas.ClearWhite();

    // Header bar
    canvas.FillRect(0, 0, kPanelWidth, 34, true);
    canvas.DrawText(assets::kFontUi18, 16, 8, "FIRMWARE UPDATE (OTA)", false);

    char bat_buf[16] = {};
    FormatBatteryLabel(state.battery_valid, state.charging, state.charge_full,
                       state.battery_pct, bat_buf, sizeof(bat_buf));
    const int bw = canvas.MeasureText(assets::kFontUi13, bat_buf);
    canvas.DrawText(assets::kFontUi13, kPanelWidth - 16 - bw, 11, bat_buf, false);

    // Outer info frame
    canvas.RectOutline(16, 48, kPanelWidth - 32, 188, 1, true);

    canvas.DrawText(assets::kFontUi13, 28, 60, "UPLOAD URL", true);
    char url_buf[80] = {};
    std::snprintf(url_buf, sizeof(url_buf), "http://%s/ota", state.hostname);
    canvas.DrawText(assets::kFontUi18, 28, 78, url_buf, true);

    char ip_line[64] = {};
    std::snprintf(ip_line, sizeof(ip_line), "IP: %s    FW: %s", state.ip_addr, state.fw_version);
    canvas.DrawText(assets::kFontUi13, 28, 108, ip_line, true);

    canvas.HLine(28, kPanelWidth - 29, 134, 1, true);

    canvas.DrawText(assets::kFontUi13, 28, 146, "STATUS", true);
    canvas.DrawText(assets::kFontUi18, 28, 166, state.status_line, true);

    if (state.progress_pct >= 0) {
        const int clamped = std::clamp(state.progress_pct, 0, 100);
        const int bar_w = kPanelWidth - 56;
        canvas.RectOutline(28, 200, bar_w, 16, 1, true);
        const int fill_w = (bar_w - 4) * clamped / 100;
        if (fill_w > 0) {
            canvas.FillRect(30, 202, fill_w, 12, true);
        }
    }

    // Footer hint
    canvas.HLine(16, kPanelWidth - 17, 256, 1, true);
    canvas.DrawTextCentered(assets::kFontUi13, kPanelWidth / 2, 268,
                            "curl --data-binary @build/zectrix_weather.bin <url>", true);
}

void RenderAwayScreen(const DisplayState& state, uint8_t out_frame[kFrameBytes]) {
    Canvas1bpp canvas(out_frame);
    canvas.ClearWhite();

    // Top status bar matching Home & Garden / Forecast
    constexpr int kTopTextY = 9;
    canvas.DrawText(assets::kFontUi13, 14, kTopTextY, "AWAY MODE", true);

    char bat_buf[12] = {};
    FormatBatteryLabel(state.battery_valid, state.charging, state.charge_full,
                       state.battery_pct, bat_buf, sizeof(bat_buf));
    const int bat_text_w = canvas.MeasureText(assets::kFontUi13, bat_buf);
    int right_x = kPanelWidth - 14 - bat_text_w;
    canvas.DrawText(assets::kFontUi13, right_x, kTopTextY, bat_buf, true);

    right_x -= 31;
    canvas.DrawBatteryIcon(right_x, kTopTextY,
                           state.charge_full ? 100 : state.battery_pct,
                           state.battery_valid || state.charge_full,
                           state.charging);

    canvas.DottedHLine(12, kPanelWidth - 13, 29, 2, true);

    // Centered suitcase vector art with subtle halftone drop shadow
    const int sx = (kPanelWidth - assets::kSuitcaseArtWidth) / 2;
    constexpr int kSuitcaseY = 68;
    canvas.BlitHalftoneBitmap1bpp(sx + 3, kSuitcaseY + 3,
                                  assets::kSuitcaseArtWidth, assets::kSuitcaseArtHeight,
                                  assets::kSuitcaseMask);
    canvas.BlitBitmap1bpp(sx, kSuitcaseY,
                          assets::kSuitcaseArtWidth, assets::kSuitcaseArtHeight,
                          assets::kSuitcaseMask, false);
    canvas.BlitBitmap1bpp(sx, kSuitcaseY,
                          assets::kSuitcaseArtWidth, assets::kSuitcaseArtHeight,
                          assets::kSuitcaseStroke, true);

    // Heading & since timestamp
    canvas.DrawTextCentered(assets::kFontUi18, kPanelWidth / 2, 152, "AWAY", true);

    char since_buf[48] = {};
    if (state.time_valid) {
        std::snprintf(since_buf, sizeof(since_buf), "Since %02u %s  %02u:%02u",
                      static_cast<unsigned>(state.day),
                      MonthShort(state.month),
                      static_cast<unsigned>(state.hour),
                      static_cast<unsigned>(state.minute));
    } else {
        std::snprintf(since_buf, sizeof(since_buf), "Sleeping to save battery");
    }
    canvas.DrawTextCentered(assets::kFontUi15, kPanelWidth / 2, 182, since_buf, true);

    // Bottom footer
    canvas.DottedHLine(16, kPanelWidth - 17, 258, 2, true);
    canvas.DrawTextCentered(assets::kFontUi13, kPanelWidth / 2, 271,
                            "Press OK to resume", true);
}

void RenderWeatherIconSheet(uint8_t out_frame[kFrameBytes]) {
    Canvas1bpp canvas(out_frame);
    canvas.ClearWhite();

    struct Item {
        proto::WeatherCode code;
        const char* label;
    };
    static constexpr Item kItems[12] = {
        {proto::WeatherCode::kSunny, "SUNNY"},
        {proto::WeatherCode::kClearNight, "CLEAR"},
        {proto::WeatherCode::kPartlyCloudy, "P.CLOUDY"},
        {proto::WeatherCode::kPartlyCloudyNight, "P.CLD NIGHT"},
        {proto::WeatherCode::kCloudy, "CLOUDY"},
        {proto::WeatherCode::kFog, "FOG"},
        {proto::WeatherCode::kRainy, "RAIN"},
        {proto::WeatherCode::kPouring, "HEAVY RAIN"},
        {proto::WeatherCode::kSnowy, "SNOW"},
        {proto::WeatherCode::kLightning, "STORM"},
        {proto::WeatherCode::kWindy, "WINDY"},
        {proto::WeatherCode::kUnknown, "UNKNOWN"},
    };

    // 4 columns x 3 rows inside 400x300 (100x100 per cell)
    for (int i = 0; i < 12; ++i) {
        const int col = i % 4;
        const int row = i / 4;
        const int cx = col * 100 + 50;
        const int y0 = row * 100;
        if (col > 0) {
            canvas.DottedVLine(col * 100, 6, kPanelHeight - 7, 3, true);
        }
        if (row > 0) {
            canvas.DottedHLine(6, kPanelWidth - 7, row * 100, 3, true);
        }
        canvas.DrawWeatherIcon(cx - 32, y0 + 8, kItems[i].code);
        canvas.DrawTextCentered(assets::kFontUi13, cx, y0 + 78, kItems[i].label, true);
    }
}

bool ExtractRect1bpp(const uint8_t frame[kFrameBytes],
                     UiRect rect,
                     uint8_t* out_patch,
                     size_t out_size) {
    if (frame == nullptr || out_patch == nullptr || rect.x < 0 || rect.y < 0 ||
        rect.width <= 0 || rect.height <= 0 ||
        rect.x + rect.width > kPanelWidth || rect.y + rect.height > kPanelHeight) {
        return false;
    }
    const size_t dst_stride = static_cast<size_t>((rect.width + 7) / 8);
    if (out_size != dst_stride * static_cast<size_t>(rect.height)) {
        return false;
    }
    std::memset(out_patch, 0xFF, out_size);
    for (int r = 0; r < rect.height; ++r) {
        for (int c = 0; c < rect.width; ++c) {
            const int sx = rect.x + c;
            const int sy = rect.y + r;
            const uint8_t bit = static_cast<uint8_t>(
                (frame[static_cast<size_t>(sy) * kFrameStride + (sx >> 3)] >> (7 - (sx & 7))) & 1U);
            uint8_t& dst = out_patch[static_cast<size_t>(r) * dst_stride + (c >> 3)];
            const uint8_t mask = static_cast<uint8_t>(1U << (7 - (c & 7)));
            if (bit != 0) {
                dst |= mask;
            } else {
                dst &= static_cast<uint8_t>(~mask);
            }
        }
    }
    return true;
}

}  // namespace zectrix::ui
