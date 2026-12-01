#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "variant_mine.hpp"

namespace Variant39Tests {

struct Result {
    std::string name;
    bool passed;
    std::string expected;
    std::string actual;
};

struct SuccessCase {
    const char* name;
    const char* body;
    long double total;
    long double rate;
    const char* tariff_label;
    const char* json_total;
    const char* json_rate;
    const char* display_total;
    const char* display_rate;
};

struct ErrorCase {
    const char* name;
    const char* body;
    const char* error;
};

inline Result check_success(const SuccessCase& test) {
    // The expected JSON comes from the test data, independently of to_json().
    const std::string expected_json =
        std::string("{\"total_rub\":") + test.json_total +
        ",\"cost_per_km_rub\":" + test.json_rate +
        ",\"tariff_label\":\"" + test.tariff_label +
        u8"\",\"total_text\":\"Общая стоимость: " + test.display_total +
        u8" руб.\",\"cost_per_km_text\":\"Стоимость км: " + test.display_rate +
        u8" руб.\",\"tariff_text\":\"Тариф: " + test.tariff_label + "\"}";

    const auto input = TaskVariant::parse(test.body);
    const auto error = TaskVariant::validate(input);
    if (!error.empty()) {
        return {test.name, false, "Valid input", error};
    }

    const auto output = TaskVariant::calculate(input);
    constexpr long double tolerance = 1e-9L;
    if (!(std::abs(output.total_rub - test.total) < tolerance &&
          std::abs(output.cost_per_km_rub - test.rate) < tolerance &&
          output.tariff_label == test.tariff_label)) {
        const auto describe = [](long double total, long double rate, const std::string& label) {
            return "total_rub=" + std::to_string(total) +
                   ", cost_per_km_rub=" + std::to_string(rate) +
                   ", tariff_label=" + label;
        };
        return {test.name, false, describe(test.total, test.rate, test.tariff_label),
                describe(output.total_rub, output.cost_per_km_rub, output.tariff_label)};
    }

    const auto json = TaskVariant::to_json(output);
    return {test.name, json == expected_json, expected_json, json};
}

inline std::vector<Result> run() {
    const SuccessCase success_cases[] = {
        {u8"Контрольный пример 1",
         R"({"distance_km":15,"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         850, 50, u8"базовый", "850.00", "50.00", "850", "50"},
        {u8"Контрольный пример 2",
         R"({"distance_km":5,"rate_rub_per_km":100,"boarding_fee_rub":50,"tariff_type":"city"})",
         550, 100, u8"минимальный", "550.00", "100.00", "550", "100"},
        {u8"Специальный тариф",
         R"({"distance_km":10,"rate_rub_per_km":70,"boarding_fee_rub":120,"tariff_type":"special"})",
         820, 70, u8"специальный", "820.00", "70.00", "820", "70"},
        {u8"Дробные значения и округление",
         R"({"distance_km":2.5,"rate_rub_per_km":4.25,"boarding_fee_rub":1,"tariff_type":"special"})",
         11.625L, 4.25L, u8"специальный", "11.63", "4.25", "11,63", "4,25"},
        {u8"Нулевое расстояние с посадочным тарифом",
         R"({"distance_km":0,"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         100, 50, u8"базовый", "100.00", "50.00", "100", "50"},
        {u8"Нижние допустимые границы",
         R"({"distance_km":0,"rate_rub_per_km":1,"boarding_fee_rub":0,"tariff_type":"city"})",
         0, 1, u8"минимальный", "0.00", "1.00", "0", "1"},
        {u8"Верхние допустимые границы",
         R"({"distance_km":10000,"rate_rub_per_km":1000,"boarding_fee_rub":5000,"tariff_type":"special"})",
         10005000, 1000, u8"специальный", "10005000.00", "1000.00", "10005000", "1000"},
    };

    const ErrorCase error_cases[] = {
        {u8"Расстояние ниже минимума",
         R"({"distance_km":-1,"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "distance_km must be in [0, 10000]"},
        {u8"Расстояние выше максимума",
         R"({"distance_km":10001,"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "distance_km must be in [0, 10000]"},
        {u8"Ставка ниже минимума",
         R"({"distance_km":15,"rate_rub_per_km":0,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "rate_rub_per_km must be in [1, 1000]"},
        {u8"Ставка выше максимума",
         R"({"distance_km":15,"rate_rub_per_km":1001,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "rate_rub_per_km must be in [1, 1000]"},
        {u8"Посадочный тариф ниже минимума",
         R"({"distance_km":15,"rate_rub_per_km":50,"boarding_fee_rub":-1,"tariff_type":"intercity"})",
         "boarding_fee_rub must be in [0, 5000]"},
        {u8"Посадочный тариф выше максимума",
         R"({"distance_km":15,"rate_rub_per_km":50,"boarding_fee_rub":5001,"tariff_type":"intercity"})",
         "boarding_fee_rub must be in [0, 5000]"},
        {u8"Нет расстояния",
         R"({"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "Missing field: distance_km"},
        {u8"Нет ставки за километр",
         R"({"distance_km":15,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "Missing field: rate_rub_per_km"},
        {u8"Нет посадочного тарифа",
         R"({"distance_km":15,"rate_rub_per_km":50,"tariff_type":"intercity"})",
         "Missing field: boarding_fee_rub"},
        {u8"Нет типа тарифа",
         R"({"distance_km":15,"rate_rub_per_km":50,"boarding_fee_rub":100})",
         "Missing field: tariff_type"},
        {u8"Неизвестный тип тарифа",
         R"({"distance_km":15,"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"unknown"})",
         "tariff_type must be city, intercity or special"},
        {u8"Строка вместо числа",
         R"({"distance_km":"15","rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity"})",
         "distance_km must be a JSON number"},
        {u8"Повреждённый JSON",
         R"({"distance_km":15,"rate_rub_per_km":50,"boarding_fee_rub":100,"tariff_type":"intercity")",
         "Expected '}'"},
    };

    std::vector<Result> results;
    for (const auto& test : success_cases) {
        results.push_back(check_success(test));
    }
    for (const auto& test : error_cases) {
        const auto error = TaskVariant::validate(TaskVariant::parse(test.body));
        results.push_back({test.name, error == test.error, test.error, error});
    }
    return results;
}

} // namespace Variant39Tests
