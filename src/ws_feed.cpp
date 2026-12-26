#include "order_book.hpp"
#include <sstream>
#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <nlohmann/json.hpp>
#include <ctime>
#include <chrono>
#include <cmath>
#include <deque>
#include <future>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>
#include <fstream>
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;
using json = nlohmann::json;

struct ParsedUrl {
    std::string host;
    std::string port;
    std::string target;
};

ParsedUrl parse_url(const std::string& url) {
    ParsedUrl out;
    const auto scheme_pos = url.find("://");
    const bool is_secure = (url.rfind("wss://", 0) == 0 || url.rfind("https://", 0) == 0);
    const std::size_t host_start = (scheme_pos == std::string::npos) ? 0 : scheme_pos + 3;

    const auto path_pos = url.find('/', host_start);
    const std::string host_port = (path_pos == std::string::npos)
                                      ? url.substr(host_start)
                                      : url.substr(host_start, path_pos - host_start);
    out.target = (path_pos == std::string::npos) ? "/" : url.substr(path_pos);

    const auto colon_pos = host_port.find(':');
    if (colon_pos == std::string::npos) {
        out.host = host_port;
        out.port = is_secure ? "443" : "80";
    } else {
        out.host = host_port.substr(0, colon_pos);
        out.port = host_port.substr(colon_pos + 1);
    }
    return out;
}

json fetch_https_json(const std::string& snapshot_url) {
    const ParsedUrl u = parse_url(snapshot_url);

    net::io_context ioc;
    ssl::context ctx{ssl::context::tlsv12_client};
    ctx.set_default_verify_paths();

    tcp::resolver resolver{ioc};
    beast::ssl_stream<beast::tcp_stream> stream{ioc, ctx};
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(5));

    if (!SSL_set_tlsext_host_name(stream.native_handle(), u.host.c_str())) {
        throw beast::system_error(
            beast::error_code(static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()));
    }

    const auto results = resolver.resolve(u.host, u.port);
    beast::get_lowest_layer(stream).connect(results);
    stream.handshake(ssl::stream_base::client);

    http::request<http::string_body> req{http::verb::get, u.target, 11};
    req.set(http::field::host, u.host);
    req.set(http::field::user_agent, "cpp-lob-client/1.0");
    http::write(stream, req);

    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    http::read(stream, buffer, res);

    beast::error_code ec;
    stream.shutdown(ec);

    return json::parse(res.body());
}

int64_t to_fixed(const std::string& val_str, double scale) {
    return static_cast<int64_t>(std::llround(std::stod(val_str) * scale));
}

void apply_json_levels(lob::OrderBook& book, const json& levels, lob::Side side,
                       double price_scale, double qty_scale) {
    for (const auto& entry : levels) {
        const int64_t px = to_fixed(entry[0].get<std::string>(), price_scale);
        const uint64_t qty = static_cast<uint64_t>(
            std::llround(std::stod(entry[1].get<std::string>()) * qty_scale));
        book.apply_level_delta(side, px, qty);
    }
}
std::string get_currency_symbol(const std::string& ccy) {
    static const std::unordered_map<std::string, std::string> symbols = {
        {"USD", "$"},    {"INR", "₹"},    {"EUR", "€"},    {"GBP", "£"},
        {"JPY", "¥"},    {"CNY", "¥"},    {"KRW", "₩"},    {"AUD", "A$"},
        {"CAD", "C$"},   {"CHF", "CHF "}, {"SGD", "S$"},   {"HKD", "HK$"},
        {"NZD", "NZ$"},  {"AED", "AED "}, {"SAR", "SAR "}, {"RUB", "₽"},
        {"TRY", "₺"},    {"BRL", "R$"},   {"ZAR", "R"},    {"MXN", "Mex$"},
        {"SEK", "kr "},  {"NOK", "kr "},  {"PLN", "zł"},   {"THB", "฿"},
        {"IDR", "Rp"},   {"VND", "₫"},    {"PHP", "₱"},    {"MYR", "RM"},
        {"BTC", "₿"},    {"ETH", "Ξ"}
    };
    const auto it = symbols.find(ccy);
    return (it != symbols.end()) ? it->second : (ccy + " ");
}
std::string format_currency(double amount, const std::string& quote_ccy) {
    const bool is_neg = amount < 0.0;
    amount = std::abs(amount);

    // Zero-decimal currencies (JPY, KRW, VND, IDR) look cleaner without .00
    const bool zero_dec = (quote_ccy == "JPY" || quote_ccy == "KRW" ||
                           quote_ccy == "VND" || quote_ccy == "IDR");
    const int decimals = zero_dec ? 0 : 2;

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(decimals) << amount;
    std::string raw = oss.str();

    const auto dot_pos = raw.find('.');
    std::string int_part = (dot_pos == std::string::npos) ? raw : raw.substr(0, dot_pos);
    const std::string dec_part = (dot_pos == std::string::npos) ? "" : raw.substr(dot_pos);

    std::string grouped;
    const int n = static_cast<int>(int_part.size());

    if (quote_ccy == "INR" && n > 3) {
        // Indian numbering: 1,46,466.22
        grouped = int_part.substr(n - 3);
        int i = n - 3;
        while (i > 0) {
            const int take = std::min(2, i);
            grouped = int_part.substr(i - take, take) + "," + grouped;
            i -= take;
        }
    } else if (n > 3) {
        // International grouping: 1,578.60
        int count = 0;
        for (int i = n - 1; i >= 0; --i) {
            if (count > 0 && count % 3 == 0) {
                grouped.push_back(',');
            }
            grouped.push_back(int_part[i]);
            ++count;
        }
        std::reverse(grouped.begin(), grouped.end());
    } else {
        grouped = int_part;
    }

    return (is_neg ? "-" : "") + get_currency_symbol(quote_ccy) + grouped + dec_part;
}
double fetch_fx_rate(const std::string& quote_ccy) {
    if (quote_ccy == "USD" || quote_ccy == "USDT") {
        return 1.0;
    }

    const std::string host = std::string("open") + ".er-api.com";
    const std::string path = "/v6/latest/USD";
    const std::string full_url = "https://" + host + path;

    std::cout << "[0/3] Fetching FX rate from " << full_url << "...\n";
    const json fx = fetch_https_json(full_url);

    const auto& rates = fx.at("rates");
    if (!rates.contains(quote_ccy)) {
        throw std::runtime_error("Unsupported currency code: " + quote_ccy);
    }
    return rates.at(quote_ccy).get<double>();
}
void log_market_event(uint64_t epoch_ms,
                      const std::string& venue,
                      const std::string& symbol,
                      const std::string& side,   // "SOLD (Hit Bid)", "BOUGHT (Lifted Ask)", or "BOOK"
                      double price,
                      double qty,
                      const std::string& quote_ccy) {
    const std::time_t sec = static_cast<std::time_t>(epoch_ms / 1000);
    const uint64_t ms     = epoch_ms % 1000;
    std::tm tm_local{};
    localtime_r(&sec, &tm_local);

    std::cout << "[" << std::put_time(&tm_local, "%H:%M:%S") << "."
              << std::setw(3) << std::setfill('0') << ms << std::setfill(' ') << "] "
              << "[" << venue << " | " << symbol << "] "
              << side << " | Qty: " << std::fixed << std::setprecision(5) << qty
              << " @ " << format_currency(price, quote_ccy)
              << " | Total: " << format_currency(price * qty, quote_ccy)
              << "\n";
}
bool is_csv_file(const std::string& path) {
    return path.size() >= 4 && path.substr(path.size() - 4) == ".csv";
}

void run_orderbook_stream(const std::string& ws_url,
                          const std::string& snapshot_url,
                          double price_scale,
                          double qty_scale,
                          double fx_multiplier = 1.0,
                          const std::string& quote_ccy = "USD",
                          uint64_t max_events = 0,
                          const std::string& out_file = "") {
    const ParsedUrl ws = parse_url(ws_url);
    uint64_t printed_events = 0;

    const bool write_csv = is_csv_file(out_file);
    std::ofstream csv_out;
    if (write_csv) {
        csv_out.open(out_file);
        if (!csv_out.is_open()) {
            throw std::runtime_error("Failed to open output CSV file: " + out_file);
        }
        csv_out << "timestamp_ms,time_ist,event_type,venue,symbol,side,currency,"
                   "bid_price,bid_qty,ask_price,ask_qty,spread,trade_price,trade_qty,total_value\n";
    }

    std::cout << "[1/3] Connecting to WebSocket: " << ws.host << ":" << ws.port << ws.target << "\n";

    net::io_context ioc;
    ssl::context ctx{ssl::context::tlsv12_client};
    ctx.set_default_verify_paths();

    tcp::resolver resolver{ioc};
    websocket::stream<beast::ssl_stream<beast::tcp_stream>> stream{ioc, ctx};
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(5));

    if (!SSL_set_tlsext_host_name(stream.next_layer().native_handle(), ws.host.c_str())) {
        throw beast::system_error(
            beast::error_code(static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()));
    }

    const auto results = resolver.resolve(ws.host, ws.port);
    beast::get_lowest_layer(stream).connect(results);
    stream.next_layer().handshake(ssl::stream_base::client);
    stream.handshake(ws.host, ws.target);
    beast::get_lowest_layer(stream).expires_never();

    std::cout << "[2/3] WS connected. Fetching REST snapshot: " << snapshot_url << "\n";

    std::deque<json> event_buffer;
    auto snapshot_future = std::async(std::launch::async, fetch_https_json, snapshot_url);

    lob::OrderBook book(100'000);
    bool synced = false;
    beast::flat_buffer rx_buf;

    auto format_ist = [](uint64_t epoch_ms) {
        const std::time_t sec = static_cast<std::time_t>(epoch_ms / 1000);
        const uint64_t ms     = epoch_ms % 1000;
        std::tm tm_local{};
        localtime_r(&sec, &tm_local);
        std::ostringstream oss;
        oss << std::put_time(&tm_local, "%H:%M:%S") << "."
            << std::setw(3) << std::setfill('0') << ms;
        return oss.str();
    };

    while (true) {
        if (max_events > 0 && printed_events >= max_events) {
            if (write_csv) {
                csv_out.flush();
                csv_out.close();
                std::cout << "[DONE] Reached limit of " << max_events
                          << " events. Saved CSV to " << out_file << "\n";
            } else {
                std::cout << "[DONE] Reached limit of " << max_events << " events.\n";
            }
            break;
        }

        rx_buf.consume(rx_buf.size());
        stream.read(rx_buf);

        json msg = json::parse(beast::buffers_to_string(rx_buf.data()));
        if (msg.contains("data")) {
            msg = std::move(msg["data"]);
        }

        if (msg.value("e", "") == "aggTrade") {
            if (synced) {
                const uint64_t ts_ms        = msg.at("T").get<uint64_t>();
                const std::string sym       = msg.at("s").get<std::string>();
                const bool seller_initiated = msg.at("m").get<bool>();
                const double fill_price     = std::stod(msg.at("p").get<std::string>()) * fx_multiplier;
                const double fill_qty       = std::stod(msg.at("q").get<std::string>());
                const std::string side_str  = seller_initiated ? "SELL" : "BUY";

                log_market_event(
                    ts_ms,
                    "Binance Spot",
                    sym,
                    seller_initiated ? "SOLD (Hit Bid)" : "BOUGHT (Lifted Ask)",
                    fill_price,
                    fill_qty,
                    quote_ccy);

                if (write_csv) {
                    csv_out << std::fixed
                            << ts_ms << "," << format_ist(ts_ms) << ",TRADE,Binance Spot,"
                            << sym << "," << side_str << "," << quote_ccy << ",,,,,"
                            << std::setprecision(4) << fill_price << ","
                            << std::setprecision(6) << fill_qty << ","
                            << std::setprecision(4) << (fill_price * fill_qty) << "\n";
                }
                ++printed_events;
            }
            continue;
        }

        if (!synced) {
            event_buffer.push_back(std::move(msg));

            if (snapshot_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                json snap = snapshot_future.get();
                const uint64_t snap_id = snap.at("lastUpdateId").get<uint64_t>();

                while (!event_buffer.empty() &&
                       event_buffer.front().at("u").get<uint64_t>() <= snap_id) {
                    event_buffer.pop_front();
                }

                if (event_buffer.empty() ||
                    event_buffer.front().at("U").get<uint64_t>() > snap_id + 1) {
                    snapshot_future = std::async(std::launch::async, fetch_https_json, snapshot_url);
                    continue;
                }

                book.clear();
                apply_json_levels(book, snap.at("bids"), lob::Side::Buy, price_scale, qty_scale);
                apply_json_levels(book, snap.at("asks"), lob::Side::Sell, price_scale, qty_scale);
                book.set_last_update_id(snap_id);

                for (const auto& ev : event_buffer) {
                    const uint64_t u = ev.at("u").get<uint64_t>();
                    apply_json_levels(book, ev.at("b"), lob::Side::Buy, price_scale, qty_scale);
                    apply_json_levels(book, ev.at("a"), lob::Side::Sell, price_scale, qty_scale);
                    book.set_last_update_id(u);
                }
                event_buffer.clear();
                synced = true;
                std::cout << "[3/3] SYNCED (lastUpdateId=" << snap_id << ")\n";
            }
            continue;
        }

        const uint64_t ts_ms    = msg.at("E").get<uint64_t>();
        const std::string sym   = msg.at("s").get<std::string>();
        const uint64_t U        = msg.at("U").get<uint64_t>();
        const uint64_t u        = msg.at("u").get<uint64_t>();
        const uint64_t local_id = book.last_update_id();

        if (u <= local_id) {
            continue;
        }
        if (U > local_id + 1) {
            std::cerr << "[GAP] expected U<=" << (local_id + 1)
                      << " got U=" << U << " -> resyncing...\n";
            synced = false;
            event_buffer.clear();
            event_buffer.push_back(std::move(msg));
            snapshot_future = std::async(std::launch::async, fetch_https_json, snapshot_url);
            continue;
        }

        apply_json_levels(book, msg.at("b"), lob::Side::Buy, price_scale, qty_scale);
        apply_json_levels(book, msg.at("a"), lob::Side::Sell, price_scale, qty_scale);
        book.set_last_update_id(u);

        const double best_bid = (static_cast<double>(book.best_bid()) / price_scale) * fx_multiplier;
        const double best_ask = (static_cast<double>(book.best_ask()) / price_scale) * fx_multiplier;
        const double bid_qty  = static_cast<double>(book.best_bid_qty()) / qty_scale;
        const double ask_qty  = static_cast<double>(book.best_ask_qty()) / qty_scale;
        const double spread   = best_ask - best_bid;

        std::cout << std::fixed << std::setprecision(5)
                  << "BID: " << format_currency(best_bid, quote_ccy)
                  << " (" << bid_qty << ") | "
                  << "ASK: " << format_currency(best_ask, quote_ccy)
                  << " (" << ask_qty << ") | "
                  << "Spread: " << format_currency(spread, quote_ccy) << "\n";

        if (write_csv) {
            csv_out << std::fixed
                    << ts_ms << "," << format_ist(ts_ms) << ",BOOK,Binance Spot,"
                    << sym << ",QUOTE," << quote_ccy << ","
                    << std::setprecision(4) << best_bid << ","
                    << std::setprecision(6) << bid_qty << ","
                    << std::setprecision(4) << best_ask << ","
                    << std::setprecision(6) << ask_qty << ","
                    << std::setprecision(4) << spread << ",,,\n";
        }
        ++printed_events;
    }
}

int main(int argc, char* argv[]) {
    // Usage: ./live_lob [SYMBOL] [QUOTE_CCY] [MAX_EVENTS] [OUT_FILE.csv] [DEPTH_LIMIT]
    // Example: ./live_lob BTCUSDT INR 100 stocktest.csv
    const std::string symbol   = (argc > 1) ? argv[1] : "BTCUSDT";
    std::string quote_ccy      = (argc > 2) ? argv[2] : "INR";
    uint64_t max_events        = 0;
    std::string out_file       = "";
    int depth_limit            = 1000;

    // Parse remaining arguments flexibly (so order of 100 and stocktest.csv never crashes)
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (is_csv_file(arg)) {
            out_file = arg;
        } else if (max_events == 0) {
            max_events = std::stoull(arg);
        } else {
            depth_limit = std::stoi(arg);
        }
    }

    std::string upper_sym = symbol;
    std::string lower_sym = symbol;
    std::transform(upper_sym.begin(), upper_sym.end(), upper_sym.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    std::transform(lower_sym.begin(), lower_sym.end(), lower_sym.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(quote_ccy.begin(), quote_ccy.end(), quote_ccy.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

    const std::string ws_host   = "data-stream.binance.vision";
    const std::string rest_host = "data-api.binance.vision";

    const std::string ws_url = "wss://" + ws_host + "/stream?streams=" +
                               lower_sym + "@depth@100ms/" + lower_sym + "@aggTrade";
    const std::string snapshot_url = "https://" + rest_host + "/api/v3/depth?symbol=" +
                                     upper_sym + "&limit=" + std::to_string(depth_limit);

    try {
        const double fx_multiplier = fetch_fx_rate(quote_ccy);
        run_orderbook_stream(ws_url, snapshot_url,
                             /*price_scale=*/100.0,
                             /*qty_scale=*/100000.0,
                             fx_multiplier,
                             quote_ccy,
                             max_events,
                             out_file);
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}

