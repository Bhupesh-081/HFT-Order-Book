#include "../include/orderbook.hpp"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <iterator>
#include <sstream>
#include <string>

namespace {

constexpr int minimumWidth = 960;
constexpr int minimumHeight = 640;
constexpr int margin = 28;
constexpr int ticketWidth = 300;
constexpr int rowHeight = 31;
constexpr int firstRow = 190;

enum class Control { buy, sell, limit, market, quantity, price, submit, none };

struct Rect {
    int x, y, width, height;

    bool contains(int px, int py) const {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
};

struct Palette {
    unsigned long background, panel, field, line, text, muted, green, red,
                  bidBar, askBar, accent, ink;
};

std::string number(double value) {
    std::ostringstream out;
    if (value == 0.0 || (std::abs(value) >= 0.01 && std::abs(value) < 1e7)) {
        out << std::fixed << std::setprecision(2);
    } else {
        out << std::setprecision(8);
    }
    out << value;
    return out.str();
}

template<class T>
bool parsePositive(const std::string& input, T& result) {
    const char* end = input.data() + input.size();
    const auto parsed = std::from_chars(input.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end && result > 0;
}

class Desktop {
public:
    explicit Desktop(Display* display, bool demo) : display(display), book(demo) {
        const int screen = DefaultScreen(display);
        const auto color = [this, screen](const char* hex) {
            XColor actual{}, exact{};
            if (XAllocNamedColor(this->display, DefaultColormap(this->display, screen),
                                 hex, &actual, &exact)) {
                return actual.pixel;
            }
            return WhitePixel(this->display, screen);
        };
        colors = {color("#10141d"), color("#191f2b"), color("#121722"), color("#313a4c"),
                  color("#edf2fb"), color("#a6b2c7"), color("#61deb2"), color("#ffa2ab"),
                  color("#23483f"), color("#50323e"), color("#a8bcff"), color("#10141d")};
        window = XCreateSimpleWindow(display, RootWindow(display, screen), 0, 0,
                                     width, height, 0, colors.background, colors.background);
        XStoreName(display, window, "Limit Order Book");
        XSizeHints hints{};
        hints.flags = PMinSize;
        hints.min_width = minimumWidth;
        hints.min_height = minimumHeight;
        XSetWMNormalHints(display, window, &hints);
        closeMessage = XInternAtom(display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display, window, &closeMessage, 1);
        XSelectInput(display, window, ExposureMask | StructureNotifyMask | ButtonPressMask |
                     KeyPressMask);
        gc = XCreateGC(display, window, 0, nullptr);
        body = XLoadQueryFont(display, "-misc-fixed-medium-r-normal--15-140-75-75-c-90-iso8859-1");
        heading = XLoadQueryFont(display, "-misc-fixed-bold-r-normal--18-120-100-100-c-90-iso8859-1");
        XMapWindow(display, window);
    }

    ~Desktop() {
        if (frame) XFreePixmap(display, frame);
        if (body) XFreeFont(display, body);
        if (heading) XFreeFont(display, heading);
        XFreeGC(display, gc);
        XCloseDisplay(display);
    }

    void run() {
        XEvent event{};
        while (true) {
            XNextEvent(display, &event);
            switch (event.type) {
                case ClientMessage:
                    if (static_cast<Atom>(event.xclient.data.l[0]) == closeMessage) return;
                    break;
                case DestroyNotify:
                    return;
                case ConfigureNotify:
                    if (width != event.xconfigure.width || height != event.xconfigure.height) {
                        width = event.xconfigure.width;
                        height = event.xconfigure.height;
                        if (frame) XFreePixmap(display, frame);
                        frame = 0;
                    }
                    break;
                case Expose:
                    if (event.xexpose.count != 0) continue;
                    break;
                case ButtonPress:
                    click(event.xbutton);
                    break;
                case KeyPress:
                    key(event.xkey);
                    break;
                default:
                    continue;
            }
            draw();
        }
    }

private:
    Display* display;
    Window window{};
    Atom closeMessage{};
    GC gc{};
    Pixmap frame{};
    XFontStruct* body{};
    XFontStruct* heading{};
    Palette colors{};
    Orderbook book;
    int width = 1080;
    int height = 680;
    std::size_t bidOffset = 0;
    std::size_t askOffset = 0;
    Side side = Side::buy;
    OrderType type = OrderType::limit;
    Control focus = Control::quantity;
    std::string quantity;
    std::string price;
    std::string status = "Ready for an order";
    std::string detail;
    bool error = false;

    int ticketX() const { return width - margin - ticketWidth; }
    int depthWidth() const { return (ticketX() - 3 * margin) / 2; }
    int rows() const { return std::max(1, (height - firstRow - 76) / rowHeight); }

    Rect control(Control item) const {
        const int x = ticketX() + 20;
        const int half = 124;
        switch (item) {
            case Control::buy: return {x, 193, half, 36};
            case Control::sell: return {x + 136, 193, half, 36};
            case Control::limit: return {x, 267, half, 36};
            case Control::market: return {x + 136, 267, half, 36};
            case Control::quantity: return {x, 341, 260, 38};
            case Control::price: return {x, 417, 260, 38};
            case Control::submit: return {x, 477, 260, 41};
            default: return {};
        }
    }

    void fill(Rect rect, unsigned long color) const {
        XSetForeground(display, gc, color);
        XFillRectangle(display, frame, gc, rect.x, rect.y, rect.width, rect.height);
    }

    void label(int x, int y, const std::string& value, unsigned long color,
               bool bold = false, bool right = false) const {
        auto* font = bold && heading ? heading : body;
        if (font) XSetFont(display, gc, font->fid);
        if (right) x -= font ? XTextWidth(font, value.data(), value.size()) : 6 * value.size();
        XSetForeground(display, gc, color);
        XDrawString(display, frame, gc, x, y, value.data(), value.size());
    }

    template<class Levels>
    void drawDepth(const Levels& levels, std::size_t& offset, int x, bool bids) const {
        const int w = depthWidth();
        const auto accent = bids ? colors.green : colors.red;
        fill({x, 106, w, height - 134}, colors.panel);
        label(x + 16, 139, bids ? "Bids" : "Asks", accent, true);
        label(x + 16, 174, "Price ($)", colors.muted);
        label(x + w - 16, 174, "Quantity", colors.muted, false, true);

        const auto visible = static_cast<std::size_t>(rows());
        offset = std::min(offset, levels.size() > visible ? levels.size() - visible : 0);
        auto first = std::next(levels.begin(), offset);
        auto volume = [](const auto& orders) {
            long long total = 0;
            for (const auto& order : orders) total += order->quantity;
            return total;
        };
        long long largest = 1;
        auto it = first;
        for (int index = 0; it != levels.end() && index < rows(); ++it, ++index) {
            largest = std::max(largest, volume(it->second));
        }

        int shown = 0;
        for (auto it = first; it != levels.end() && shown < rows(); ++it, ++shown) {
            const int y = firstRow + shown * rowHeight;
            const auto quantity = volume(it->second);
            const int bar = static_cast<int>(static_cast<double>(quantity) / largest * (w - 16));
            fill({x + 8, y, w - 16, rowHeight - 2}, colors.field);
            fill({x + w - 8 - bar, y, bar, rowHeight - 2}, bids ? colors.bidBar : colors.askBar);
            label(x + 16, y + 20, number(it->first), accent);
            label(x + w - 16, y + 20, std::to_string(quantity), colors.text, false, true);
        }
        if (levels.empty()) {
            label(x + 16, firstRow + 20, "No resting orders", colors.muted);
        } else {
            label(x + 16, height - 44, std::to_string(offset + 1) + "-" +
                  std::to_string(offset + shown) + " of " + std::to_string(levels.size()) +
                  " levels", colors.muted);
        }
    }

    void drawControl(Control item, const std::string& text, unsigned long background,
                     unsigned long foreground) const {
        const auto rect = control(item);
        fill(rect, focus == item ? colors.accent : colors.line);
        fill({rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2}, background);
        label(rect.x + 12, rect.y + rect.height / 2 + 5, text, foreground);
    }

    void draw() {
        if (width < minimumWidth || height < minimumHeight) return;
        if (!frame) {
            frame = XCreatePixmap(display, window, width, height,
                                  DefaultDepth(display, DefaultScreen(display)));
        }
        fill({0, 0, width, height}, colors.background);
        label(margin, 47, "Limit Order Book", colors.text, true);
        const double bid = book.best_quote(BookSide::bid);
        const double ask = book.best_quote(BookSide::ask);
        label(margin, 78, "Best bid  " + (bid > 0 ? "$" + number(bid) : "--") +
              "     Best ask  " + (ask > 0 ? "$" + number(ask) : "--") +
              "     Spread  " + (bid > 0 && ask > 0 ? "$" + number(ask - bid) : "--"), colors.muted);

        drawDepth(book.get_bids(), bidOffset, margin, true);
        drawDepth(book.get_asks(), askOffset, 2 * margin + depthWidth(), false);

        const int x = ticketX() + 20;
        fill({ticketX(), 106, ticketWidth, height - 134}, colors.panel);
        label(x, 139, "Order ticket", colors.text, true);
        label(x, 181, "Side", colors.muted);
        label(x, 255, "Order type", colors.muted);
        label(x, 329, "Quantity", colors.muted);
        label(x, 405, "Limit price ($)", colors.muted);
        drawControl(Control::buy, "Buy", side == Side::buy ? colors.bidBar : colors.field, colors.green);
        drawControl(Control::sell, "Sell", side == Side::sell ? colors.askBar : colors.field, colors.red);
        drawControl(Control::limit, "Limit", type == OrderType::limit ? colors.line : colors.field, colors.text);
        drawControl(Control::market, "Market", type == OrderType::market ? colors.line : colors.field, colors.text);
        drawControl(Control::quantity, quantity.empty() ? "Units" : quantity, colors.field,
                    quantity.empty() ? colors.muted : colors.text);
        const bool market = type == OrderType::market;
        drawControl(Control::price, market ? "Market price" : price.empty() ? "Price" : price,
                    market ? colors.panel : colors.field, market || price.empty() ? colors.muted : colors.text);
        drawControl(Control::submit, "Submit order", colors.accent, colors.ink);
        label(x, 554, status, error ? colors.red : colors.text);
        label(x, 578, detail, colors.muted);
        XCopyArea(display, frame, window, gc, 0, 0, width, height, 0, 0);
    }

    void submit() {
        int units{};
        double limit{};
        detail.clear();
        error = true;
        if (!parsePositive(quantity, units)) {
            status = "Use a positive whole quantity";
            focus = Control::quantity;
            return;
        }
        if (type == OrderType::limit &&
            (!parsePositive(price, limit) || !std::isfinite(limit) ||
             limit > std::numeric_limits<double>::max() / std::numeric_limits<int>::max() / 2)) {
            status = "Enter a valid positive price";
            focus = Control::price;
            return;
        }

        auto [filled, value] = book.handle_order(type, units, side, limit);
        status = "Filled " + std::to_string(filled) + " of " + std::to_string(units);
        if (filled) detail = "Avg $" + number(value / filled);
        if (filled < units) {
            if (!detail.empty()) detail += "  |  ";
            detail += std::to_string(units - filled);
            detail += type == OrderType::limit ? " resting" : " unfilled";
        }
        error = false;
        quantity.clear();
        focus = Control::quantity;
        bidOffset = askOffset = 0;
    }

    void activate(Control item) {
        if (item == Control::price && type == OrderType::market) return;
        focus = item;
        switch (item) {
            case Control::buy: side = Side::buy; break;
            case Control::sell: side = Side::sell; break;
            case Control::limit: type = OrderType::limit; break;
            case Control::market: type = OrderType::market; break;
            case Control::submit: submit(); break;
            default: break;
        }
    }

    void click(const XButtonEvent& event) {
        if (event.button == Button4 || event.button == Button5) {
            const Rect bids{margin, 106, depthWidth(), height - 134};
            const Rect asks{2 * margin + depthWidth(), 106, depthWidth(), height - 134};
            if (bids.contains(event.x, event.y) || asks.contains(event.x, event.y)) {
                auto& offset = bids.contains(event.x, event.y) ? bidOffset : askOffset;
                if (event.button == Button5) ++offset;
                else if (offset > 0) --offset;
            }
        }
        if (event.button != Button1) return;
        for (auto item : {Control::buy, Control::sell, Control::limit, Control::market,
                          Control::quantity, Control::price, Control::submit}) {
            if (control(item).contains(event.x, event.y)) {
                activate(item);
                return;
            }
        }
    }

    void key(XKeyEvent& event) {
        KeySym symbol{};
        char input[16]{};
        const int length = XLookupString(&event, input, sizeof(input), &symbol, nullptr);
        if (symbol == XK_Tab || symbol == XK_ISO_Left_Tab) {
            const bool backwards = (event.state & ShiftMask) != 0;
            do {
                constexpr int count = static_cast<int>(Control::none);
                focus = static_cast<Control>((static_cast<int>(focus) + count +
                                              (backwards ? -1 : 1)) % count);
            } while (focus == Control::price && type == OrderType::market);
            return;
        }
        const bool editing = focus == Control::quantity || focus == Control::price;
        if (symbol == XK_Return || symbol == XK_KP_Enter) {
            activate(editing ? Control::submit : focus);
        } else if (symbol == XK_space && !editing) {
            activate(focus);
        } else if (editing) {
            auto& value = focus == Control::quantity ? quantity : price;
            if (symbol == XK_BackSpace && !value.empty()) {
                value.pop_back();
            } else if (symbol == XK_Delete) {
                value.clear();
            } else if (length == 1 && value.size() < 24 &&
                       ((input[0] >= '0' && input[0] <= '9') ||
                        (focus == Control::price && input[0] == '.' && value.find('.') == std::string::npos))) {
                value += input[0];
            }
        }
    }
};

} // namespace

int main(int argc, char** argv) {
    const bool empty = argc == 2 && std::string(argv[1]) == "--empty";
    if (argc != 1 && !empty) {
        std::cerr << "Usage: " << argv[0] << " [--empty]\n";
        return 1;
    }
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        std::cerr << "Could not open the display. Run from an X11 or XWayland desktop.\n";
        return 1;
    }
    Desktop(display, !empty).run();
}
