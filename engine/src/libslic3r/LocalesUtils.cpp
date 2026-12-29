#include "LocalesUtils.hpp"
#include <locale.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <cstddef>
#include <string>
#include <ios>

#include <charconv>
#include <iomanip>
#include <sstream>
#include <system_error>

#include <fast_float/fast_float.h>
#include <clocale>

#if defined(_LIBCPP_VERSION)
    #if defined(_LIBCPP_AVAILABILITY_HAS_TO_CHARS_FLOATING_POINT) && _LIBCPP_AVAILABILITY_HAS_TO_CHARS_FLOATING_POINT
        #define SLIC3R_FLOAT_TO_CHARS
    #endif
#elif defined(_WIN32) || defined(__cpp_lib_to_chars)
    #define SLIC3R_FLOAT_TO_CHARS
#endif


namespace Slic3r {


static thread_local int s_numeric_locale_depth = 0;

CNumericLocalesSetter::CNumericLocalesSetter()
{
    if (s_numeric_locale_depth > 0 && is_decimal_separator_point()) {
#ifdef __APPLE__
        m_original_locale = uselocale((locale_t)0);
#endif
        m_nested = true;
        ++ s_numeric_locale_depth;
        return;
    }
#ifdef _WIN32
    _configthreadlocale(_ENABLE_PER_THREAD_LOCALE);
    m_orig_numeric_locale = std::setlocale(LC_NUMERIC, nullptr);
    std::setlocale(LC_NUMERIC, "C");
#elif __APPLE__
    m_original_locale = uselocale((locale_t)0);
    if (const lconv *numbers = localeconv_l(m_original_locale);
        numbers != nullptr && numbers->decimal_point != nullptr && strcmp(numbers->decimal_point, ".") == 0 &&
        (numbers->thousands_sep == nullptr || *numbers->thousands_sep == '\0')) {
        m_nested = true;
        ++ s_numeric_locale_depth;
        return;
    }
    m_new_locale = newlocale(LC_NUMERIC_MASK, "C", m_original_locale);
    uselocale(m_new_locale);
#else
    m_original_locale = uselocale((locale_t)0);
    m_new_locale = duplocale(m_original_locale);
    m_new_locale = newlocale(LC_NUMERIC_MASK, "C", m_new_locale);
    uselocale(m_new_locale);
#endif
    ++ s_numeric_locale_depth;
}



CNumericLocalesSetter::~CNumericLocalesSetter()
{
    -- s_numeric_locale_depth;
    if (m_nested) {
#ifdef __APPLE__
        if (uselocale((locale_t)0) != m_original_locale)
            uselocale(m_original_locale);
#endif
        return;
    }
#ifdef _WIN32
    std::setlocale(LC_NUMERIC, m_orig_numeric_locale.data());
#else
    uselocale(m_original_locale);
    freelocale(m_new_locale);
#endif
}



bool is_decimal_separator_point()
{
#ifdef __APPLE__
    const lconv *numbers = localeconv_l(uselocale((locale_t)0));
    return numbers != nullptr && numbers->decimal_point != nullptr && *numbers->decimal_point == '.';
#else
    char str[5] = "";
    sprintf(str, "%.1f", 0.5f);
    return str[1] == '.';
#endif
}


double string_to_double_decimal_point(const std::string_view str, size_t* pos )
{
    double out = 0.;
    size_t p = fast_float::from_chars(str.data(), str.data() + str.size(), out).ptr - str.data();
    if (pos)
        *pos = p;
    return out;
}

double atof_decimal_point(std::string_view str)
{
    size_t i = 0;
    while (i < str.size() && (str[i] == ' ' || (str[i] >= '\t' && str[i] <= '\r')))
        ++i;
    if (i < str.size() && str[i] == '+') {
        ++i;
        if (i < str.size() && str[i] == '-')
            return 0.;
    }
    return string_to_double_decimal_point(str.substr(i));
}

char *format_general(char *out, float value)
{
    static constexpr double scales[] = { 1., 10., 100., 1000., 10000., 100000., 1000000., 10000000., 100000000., 1000000000. };
    static constexpr float  bounds[] = { 100000.f, 10000.f, 1000.f, 100.f, 10.f, 1.f, 0.1f, 0.01f, 0.001f };
    if (!(value >= 0.0001f && value < 999999.f))
        return out + sprintf(out, "%g", value);
    int decimals = 0;
    while (decimals < 9 && value < bounds[decimals])
        ++decimals;
    uint32_t digits = uint32_t(std::nearbyint(double(value) * scales[decimals]));
    for (; decimals > 0 && digits % 10 == 0; --decimals)
        digits /= 10;
    char  text[16];
    char *first = text + sizeof(text);
    for (int count = 0; digits != 0 || count <= decimals; digits /= 10) {
        *--first = char('0' + digits % 10);
        if (++count == decimals)
            *--first = '.';
    }
    const size_t length = text + sizeof(text) - first;
    memcpy(out, first, length);
    return out + length;
}

std::string float_to_string_decimal_point(double value, int precision )
{
    if (precision < 0 && value > 0. && value < 1000000. && value == std::floor(value))
        return std::to_string(int(value));
#if defined(SLIC3R_FLOAT_TO_CHARS)
    constexpr size_t SIZE = 20;
    char out[SIZE] = "";
    std::to_chars_result res;
    if (precision >=0)
        res = std::to_chars(out, out+SIZE, value, std::chars_format::fixed, precision);
    else
        res = std::to_chars(out, out+SIZE, value, std::chars_format::general, 6);
    if (res.ec == std::errc())
        return std::string(out, res.ptr - out);
#elif defined(__APPLE__)
    static const locale_t c_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t) 0);
    if (c_locale != (locale_t) 0) {
        constexpr size_t SIZE = 20;
        char           out[SIZE];
        const locale_t previous = uselocale(c_locale);
        const int      length   = precision >= 0 ? snprintf(out, SIZE, "%.*f", precision, value) : snprintf(out, SIZE, "%.*g", 6, value);
        uselocale(previous);
        if (length >= 0 && size_t(length) < SIZE)
            return std::string(out, length);
    }
#endif
    std::stringstream buf;
    if (precision >= 0)
        buf << std::fixed << std::setprecision(precision);
    buf << value;
    return buf.str();
}


}
