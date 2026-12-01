#pragma once

#include <cmath>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "../../json.hpp"

namespace TaskVariant {

struct Input {
    std::optional<long double> distance_km;
    std::optional<long double> rate_rub_per_km;
    std::optional<long double> boarding_fee_rub;
    std::optional<std::string> tariff_type;
    std::string parse_error;
};

struct Output {
    long double total_rub;
    long double cost_per_km_rub;
};

namespace Detail {

// The request is a flat JSON object with three numbers and one string.
class RequestReader {
public:
    explicit RequestReader(std::string_view text) : text_(text) {}

    Input read() {
        Input input;
        require('{');
        if (!consume('}')) {
            do {
                const auto key = read_string();
                require(':');
                if (key == "distance_km") {
                    read_field(input.distance_km, key);
                } else if (key == "rate_rub_per_km") {
                    read_field(input.rate_rub_per_km, key);
                } else if (key == "boarding_fee_rub") {
                    read_field(input.boarding_fee_rub, key);
                } else if (key == "tariff_type") {
                    if (input.tariff_type) fail("Duplicate field: " + key);
                    input.tariff_type = read_string();
                } else {
                    fail("Unknown request field");
                }
            } while (consume(','));
            require('}');
        }
        skip_whitespace();
        if (pos_ != text_.size()) fail("Unexpected content after the JSON object");
        return input;
    }

private:
    [[noreturn]] static void fail(const std::string& message) {
        throw std::invalid_argument(message);
    }

    char peek() const {
        return pos_ < text_.size() ? text_[pos_] : '\0';
    }

    void skip_whitespace() {
        while (peek() == ' ' || peek() == '\t' || peek() == '\r' || peek() == '\n') {
            ++pos_;
        }
    }

    bool take(char expected) {
        if (peek() != expected) return false;
        ++pos_;
        return true;
    }

    bool consume(char expected) {
        skip_whitespace();
        return take(expected);
    }

    void require(char expected) {
        if (!consume(expected)) fail(std::string("Expected '") + expected + "'");
    }

    static int hex_value(char ch) {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        fail("Invalid Unicode escape");
    }

    char read_ascii_escape() {
        unsigned value = 0;
        for (int digit = 0; digit < 4; ++digit) {
            value = value * 16 + hex_value(peek());
            ++pos_;
        }
        // Field names and tariff codes in this request contract are ASCII.
        if (value > 0x7f) fail("Expected an ASCII field name or tariff code");
        return static_cast<char>(value);
    }

    std::string read_string() {
        require('"');
        std::string result;
        while (pos_ < text_.size()) {
            const char ch = text_[pos_++];
            if (ch == '"') return result;
            if (static_cast<unsigned char>(ch) < 0x20) fail("Invalid character in JSON string");
            if (ch != '\\') {
                result += ch;
                continue;
            }

            const char escape = peek();
            if (pos_ == text_.size()) fail("Incomplete JSON escape");
            ++pos_;
            switch (escape) {
                case '"': case '\\': case '/': result += escape; break;
                case 'b': result += '\b'; break;
                case 'f': result += '\f'; break;
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                case 'u': result += read_ascii_escape(); break;
                default: fail("Invalid JSON escape");
            }
        }
        fail("Unterminated JSON string");
    }

    void require_digits(const std::string& key) {
        const auto start = pos_;
        while (peek() >= '0' && peek() <= '9') ++pos_;
        if (start == pos_) fail(key + " must be a JSON number");
    }

    void read_field(std::optional<long double>& field, const std::string& key) {
        if (field) fail("Duplicate field: " + key);
        skip_whitespace();
        const auto start = pos_;
        take('-');
        if (!take('0')) require_digits(key);
        if (take('.')) require_digits(key);
        if (take('e') || take('E')) {
            if (!take('+')) take('-');
            require_digits(key);
        }
        std::istringstream number{std::string(text_.substr(start, pos_ - start))};
        number.imbue(std::locale::classic());
        long double value;
        if (!(number >> value) || !number.eof() || !std::isfinite(value)) {
            fail(key + " must be a representable finite number");
        }
        // Reject nonzero tokens that underflowed during conversion.
        const auto token = text_.substr(start, pos_ - start);
        if (value == 0 && token.substr(0, token.find_first_of("eE")).find_first_of("123456789")
                              != std::string_view::npos) {
            fail(key + " must be a representable finite number");
        }
        field = value;
    }

    std::string_view text_;
    std::size_t pos_ = 0;
};

inline std::string check_range(const std::optional<long double>& field,
                               const char* name, int min, int max) {
    if (!field) return std::string("Missing field: ") + name;
    if (!std::isfinite(*field) || *field < min || *field > max) {
        return std::string(name) + " must be in [" + std::to_string(min) +
               ", " + std::to_string(max) + "]";
    }
    return {};
}

} // namespace Detail

inline Input parse(const std::string& body) {
    try {
        return Detail::RequestReader(body).read();
    } catch (const std::invalid_argument& error) {
        Input input;
        input.parse_error = error.what();
        return input;
    }
}

inline std::string validate(const Input& input) {
    if (!input.parse_error.empty()) return input.parse_error;
    if (auto error = Detail::check_range(input.distance_km, "distance_km", 0, 10000);
        !error.empty()) return error;
    if (auto error = Detail::check_range(input.rate_rub_per_km, "rate_rub_per_km", 1, 1000);
        !error.empty()) return error;
    if (auto error = Detail::check_range(input.boarding_fee_rub, "boarding_fee_rub", 0, 5000);
        !error.empty()) return error;
    if (!input.tariff_type) return "Missing field: tariff_type";
    const auto& type = *input.tariff_type;
    if (type != "city" && type != "intercity" && type != "special") {
        return "tariff_type must be city, intercity or special";
    }
    return {};
}

inline Output calculate(const Input& input) {
    // The route calls calculate only after validate succeeds.
    const auto rate = input.rate_rub_per_km.value();
    return {input.boarding_fee_rub.value() + input.distance_km.value() * rate, rate};
}

inline std::string format_money(long double amount) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::fixed << std::setprecision(2) << (amount == 0 ? 0.0L : amount);
    return text.str();
}

inline std::string to_json(const Output& output) {
    JObj json;
    json.raw("total_rub", format_money(output.total_rub));
    json.raw("cost_per_km_rub", format_money(output.cost_per_km_rub));
    return json.str();
}

} // namespace TaskVariant
