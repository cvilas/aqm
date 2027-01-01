#pragma once

#include <charconv>
#include <concepts>
#include <cstdint>
#include <limits>
#include <meta>
#include <span>
#include <string>
#include <string_view>

namespace aqm {

/// Value of a field that has no measurement. Same convention as the SEN66 wire format
template <std::integral T>
inline constexpr T UNAVAILABLE = std::numeric_limits<T>::max();

/// Annotates a field with the number of counts per unit of measurement
struct CountsPerUnit {
  int value;
};

/// SEN66 measurements. Members are in wire order; see SEN66::read()
struct AirQuality {
  [[= CountsPerUnit{ 10 }]] std::uint16_t pm1_0{ UNAVAILABLE<std::uint16_t> };       // ug/m3
  [[= CountsPerUnit{ 10 }]] std::uint16_t pm2_5{ UNAVAILABLE<std::uint16_t> };       // ug/m3
  [[= CountsPerUnit{ 10 }]] std::uint16_t pm4_0{ UNAVAILABLE<std::uint16_t> };       // ug/m3
  [[= CountsPerUnit{ 10 }]] std::uint16_t pm10_0{ UNAVAILABLE<std::uint16_t> };      // ug/m3
  [[= CountsPerUnit{ 100 }]] std::int16_t humidity{ UNAVAILABLE<std::int16_t> };     // %RH
  [[= CountsPerUnit{ 200 }]] std::int16_t temperature{ UNAVAILABLE<std::int16_t> };  // deg C
  [[= CountsPerUnit{ 10 }]] std::int16_t voc_index{ UNAVAILABLE<std::int16_t> };
  [[= CountsPerUnit{ 10 }]] std::int16_t nox_index{ UNAVAILABLE<std::int16_t> };
  std::uint16_t co2{ UNAVAILABLE<std::uint16_t> };  // ppm

  auto operator==(const AirQuality&) const -> bool = default;
};

struct Battery {
  [[= CountsPerUnit{ 1000 }]] std::uint16_t battery_voltage{ UNAVAILABLE<std::uint16_t> };  // V
  [[= CountsPerUnit{ 1000 }]] std::int16_t battery_current{ UNAVAILABLE<std::int16_t> };    // A
  std::uint16_t battery_percent{ UNAVAILABLE<std::uint16_t> };
};

/// Everything known at an instant. Kept as raw counts: compact, and no floating point maths
struct Frame {
  std::uint32_t time{};  // seconds since Unix epoch
  AirQuality air;
  Battery battery;
  std::uint16_t pressure_hpa{ UNAVAILABLE<std::uint16_t> };
};

static_assert(sizeof(Frame) == 32);

/// Data members of T, for iteration with `template for`
template <typename T>
inline constexpr auto MEMBERS = std::define_static_array(
    std::meta::nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()));

/// Upper bound on the characters that appendJson() writes for a frame
inline constexpr auto MAX_FRAME_JSON_SIZE = 128UZ;

namespace detail {

template <typename T>
constexpr auto writeFields(char* out, char* end, const T& object) -> char* {
  static constexpr auto MAX_FIELD_SIZE = std::numeric_limits<std::uint32_t>::digits10 + 2;
  template for (constexpr auto MEMBER : MEMBERS<T>) {
    contract_assert(end - out >= MAX_FIELD_SIZE);
    const auto& value = object.[:MEMBER:];
    using Value = std::remove_cvref_t<decltype(value)>;
    if constexpr (std::integral<Value>) {
      if (value == UNAVAILABLE<Value>) {
        for (const auto c : std::string_view{ "null" }) {
          *out++ = c;
        }
      } else {
        out = std::to_chars(out, end - 1, value).ptr;
      }
      *out++ = ',';
    } else {
      out = writeFields(out, end, value);
    }
  }
  return out;
}

template <typename T>
consteval void appendSchema(std::string& out) {
  template for (constexpr auto MEMBER : MEMBERS<T>) {
    using Value = [:std::meta::type_of(MEMBER):];
    if constexpr (std::integral<Value>) {
      auto counts_per_unit = 1;
      for (const auto annotation : std::meta::annotations_of(MEMBER)) {
        counts_per_unit = std::meta::extract<CountsPerUnit>(annotation).value;
      }
      char digits[12]{};
      const auto* const digits_end =
          std::to_chars(digits, digits + sizeof(digits), counts_per_unit).ptr;
      out += out.empty() ? "[\"" : ",[\"";
      out += std::meta::identifier_of(MEMBER);
      out += "\",";
      out += std::string_view{ static_cast<const char*>(digits), digits_end };
      out += ']';
    } else {
      appendSchema<Value>(out);
    }
  }
}

consteval auto makeSchema() -> const char* {
  auto out = std::string{};
  appendSchema<Frame>(out);
  return std::define_static_string("[" + out + "]");
}

}  // namespace detail

/// JSON array of [name, counts per unit], in the order that appendJson() writes values
inline constexpr auto SCHEMA_JSON = std::string_view{ detail::makeSchema() };

/// Appends a frame as a JSON array of raw counts, with null for unavailable values
constexpr void appendJson(std::string& out, const Frame& frame) {
  char buffer[MAX_FRAME_JSON_SIZE];
  buffer[0] = '[';
  auto* const end = detail::writeFields(buffer + 1, buffer + sizeof(buffer), frame);
  *(end - 1) = ']';  // replaces the trailing comma
  out += std::string_view{ static_cast<const char*>(buffer), end };
}

}  // namespace aqm
