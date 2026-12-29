#include "GCodeReader.hpp"
#include "GCode/PlainDecimal.hpp"
#include <Shiny/ShinyMacros.h>
#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <boost/nowide/cstdio.hpp>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <limits>
#include <system_error>
#include "Exception.hpp"
#include "PrintConfig.hpp"
#include "Utils.hpp"

#include "LocalesUtils.hpp"
#include "libslic3r.h"

#include <Shiny/Shiny.h>
#include <fast_float/fast_float.h>
#include <memory>
#include <utility>
#include <vector>
#include <string_view>
#include <sstream>
#include "Config.hpp"

namespace Slic3r {

const GCodeConfig& GCodeReader::default_config()
{
    static const GCodeConfig config;
    return config;
}

void GCodeReader::apply_config(const GCodeConfig &config)
{
    m_config                   = std::make_shared<const GCodeConfig>(config);
    m_use_relative_e_distances = config.use_relative_e_distances.value;
}

void GCodeReader::apply_config(const DynamicPrintConfig &config)
{
    auto applied = std::make_shared<GCodeConfig>(m_config ? *m_config : default_config());
    applied->apply(config, true);
    m_use_relative_e_distances = applied->use_relative_e_distances.value;
    m_config                   = std::move(applied);
}

static float checked_gcode_float(double value, std::errc error = {})
{
    if (error != std::errc() || !std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        throw RuntimeError("G-code numeric parameter is non-finite or out of range.");
    return float(value);
}

const char* GCodeReader::parse_words(const char *ptr, const char *end, float *axes, uint32_t &mask, std::pair<const char*, const char*> &command)
{
    assert(is_decimal_separator_point());

    const char *c = ptr;
    {
        command.first = skip_whitespaces(c);
        c = command.second = skip_word(command.first);
		while (! is_end_of_gcode_line(*c)) {
            c = skip_whitespaces(c);
			if (is_end_of_gcode_line(*c))
				break;
            Axis axis = NUM_AXES_WITH_UNKNOWN;
            switch (*c) {
            case 'X': axis = X; break;
            case 'Y': axis = Y; break;
            case 'Z': axis = Z; break;
            case 'F': axis = F; break;
            case 'I': axis = I; break;
            case 'J': axis = J; break;
            case 'E': axis = E; break;
            case 'P': axis = P; break;
            default:
                if (*c >= 'A' && *c <= 'Z')
                	axis = UNKNOWN_AXIS;
                break;
            }
            if (axis != NUM_AXES_WITH_UNKNOWN) {
                double v = 0.;
                auto [pend, ec] = fast_float::from_chars(++ c, end, v);
                if (pend != c && is_end_of_word(*pend)) {
                    if (axis != UNKNOWN_AXIS)
                        axes[int(axis)] = checked_gcode_float(v, ec);
                    mask |= 1 << int(axis);
                    c = pend;
                } else
                    c = skip_word(c);
            } else
                c = skip_word(c);
        }
    }
    return c;
}

const char *GCodeReader::parse_plain_move(const char *ptr, ParsedBuffer::Line &line)
{
    if (ptr[0] != 'G' || (ptr[1] != '1' && ptr[1] != '0') || ptr[2] != ' ')
        return nullptr;
    for (const char *c = ptr + 3;;) {
        int axis;
        switch (*c) {
        case 'X': axis = X; break;
        case 'Y': axis = Y; break;
        case 'Z': axis = Z; break;
        case 'E': axis = E; break;
        case 'F': axis = F; break;
        default: return nullptr;
        }
        double value;
        c = read_plain_decimal(c + 1, value);
        if (c == nullptr || (*c != ' ' && *c != '\n'))
            return nullptr;
        line.axis[axis] = float(value);
        line.mask |= 1u << axis;
        if (*c == '\n')
            return c;
        ++c;
    }
}

GCodeReader::ParsedBuffer GCodeReader::parse(std::string text, std::vector<ParsedBuffer::Line> lines)
{
    ParsedBuffer out;
    out.text        = std::move(text);
    out.lines       = std::move(lines);
    out.lines.clear();
    out.text.resize(strlen(out.text.c_str()));
    out.lines.reserve(out.text.size() / 24);
    const char *const begin = out.text.c_str(), *const end = begin + out.text.size();
    std::pair<const char*, const char*> command;
    for (const char *ptr = begin; *ptr != 0;) {
        ParsedBuffer::Line &line = out.lines.emplace_back();
        line.mask = 0;
        memset(line.axis, 0, sizeof(line.axis));
        if (const char *line_end = parse_plain_move(ptr, line); line_end != nullptr) {
            line.move  = true;
            line.begin = ptr - begin;
            line.size  = line_end - ptr;
            ptr        = line_end + 1;
            continue;
        }
        line.mask = 0;
        memset(line.axis, 0, sizeof(line.axis));
        const char *c = parse_words(ptr, end, line.axis, line.mask, command);
        line.move     = command.second - command.first == 2 && command.first[0] == 'G' && (command.first[1] == '0' || command.first[1] == '1');
        for (; ! is_end_of_line(*c); ++ c);
        line.begin = ptr - begin;
        line.size  = c - ptr;
        if (*c == '\r')
            ++ c;
        if (*c == '\n')
            ++ c;
        ptr = c;
    }
    return out;
}

const char* GCodeReader::parse_line_internal(const char *ptr, const char *end, GCodeLine &gline, std::pair<const char*, const char*> &command)
{
    PROFILE_FUNC();

    const char *c = parse_words(ptr, end, gline.m_axis, gline.m_mask, command);

    if (gline.has(E) && m_use_relative_e_distances)
        m_position[E] = 0;

    for (; ! is_end_of_line(*c); ++ c);

    if (c > ptr) {
        PROFILE_BLOCK(copy_raw_string);
        gline.m_raw.assign(ptr, c);
    }

	if (*c == '\r')
		++ c;
	if (*c == '\n')
		++ c;

    if (m_verbose)
        std::cout << gline.m_raw << std::endl;

    return c;
}

void GCodeReader::update_coordinates(GCodeLine &gline, std::pair<const char*, const char*> &command)
{
    PROFILE_FUNC();
    if (*command.first == 'G') {
        int cmd_len = int(command.second - command.first);
        if ((cmd_len == 2 && (command.first[1] == '0' || command.first[1] == '1' || command.first[1] == '2' || command.first[1] == '3')) ||
            (cmd_len == 3 &&  command.first[1] == '9' && command.first[2] == '2')) {
            for (size_t i = 0; i < NUM_AXES; ++ i)
                if (gline.has(Axis(i)))
                    m_position[i] = gline.value(Axis(i));
        }
    }
}

template<typename ParseLineCallback, typename LineEndCallback>
bool GCodeReader::parse_file_raw_internal(const std::string &filename, ParseLineCallback parse_line_callback, LineEndCallback line_end_callback)
{
    FilePtr in{ boost::nowide::fopen(filename.c_str(), "rb") };
    if (in.f == nullptr)
        return false;

    std::vector<char> buffer(65536 * 10, 0);
    std::string gcode_line;
    size_t file_pos = 0;
    m_parsing = true;
    for (;;) {
        size_t cnt_read = ::fread(buffer.data(), 1, buffer.size(), in.f);
        if (::ferror(in.f))
            return false;
        bool eof       = cnt_read == 0;
        auto it        = buffer.begin();
        auto it_bufend = buffer.begin() + cnt_read;
        while (it != it_bufend || (eof && ! gcode_line.empty())) {
            bool eol    = false;
            auto it_end = it;
            for (; it_end != it_bufend && ! (eol = *it_end == '\r' || *it_end == '\n'); ++ it_end)
                if (*it_end == '\n')
                    line_end_callback(file_pos + (it_end - buffer.begin()) + 1);
            eol |= eof && it_end == it_bufend;
            if (eol) {
                if (gcode_line.empty())
                    parse_line_callback(&(*it), &(*it_end));
                else {
                    gcode_line.insert(gcode_line.end(), it, it_end);
                    parse_line_callback(gcode_line.c_str(), gcode_line.c_str() + gcode_line.size());
                    gcode_line.clear();
                }
                if (! m_parsing)
                    return true;
            } else
                gcode_line.insert(gcode_line.end(), it, it_end);
            it = it_end; 
            if (it != it_bufend && *it == '\r')
                ++ it;
            if (it != it_bufend && *it == '\n') {
                line_end_callback(file_pos + (it - buffer.begin()) + 1);
                ++ it;
            }
        }
        if (eof)
            break;
        file_pos += cnt_read;
    }
    return true;
}

template<typename ParseLineCallback, typename LineEndCallback>
bool GCodeReader::parse_file_internal(const std::string &filename, ParseLineCallback parse_line_callback, LineEndCallback line_end_callback)
{
    GCodeLine gline;    
    return this->parse_file_raw_internal(filename, 
        [this, &gline, parse_line_callback](const char *begin, const char *end) {
            gline.reset();

            const char* begin_new = begin;
            begin_new = skip_whitespaces(begin_new);
            if (std::toupper(static_cast<unsigned char>(*begin_new)) == 'N')
                begin_new = skip_word(begin_new);
            begin_new = skip_whitespaces(begin_new);
            this->parse_line(begin_new, end, gline, parse_line_callback);
        }, 
        line_end_callback);
}

bool GCodeReader::parse_file(const std::string &file, callback_t callback)
{
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  before parse_file %1%") % file.c_str();
    auto ret = this->parse_file_internal(file, callback, [](size_t) {});
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  finished parse_file %1%") % file.c_str();

    return ret;
}

bool GCodeReader::parse_file(const std::string &file, callback_t callback, std::vector<size_t> &lines_ends)
{
    lines_ends.clear();
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  before parse_file %1%") % file.c_str();
    auto ret = this->parse_file_internal(file, callback, [&lines_ends](size_t file_pos){ lines_ends.emplace_back(file_pos); });
    BOOST_LOG_TRIVIAL(info) << __FUNCTION__ << boost::format(":  finished parse_file %1%") % file.c_str();

    return ret;
}

bool GCodeReader::parse_file_raw(const std::string &filename, raw_line_callback_t line_callback)
{
    return this->parse_file_raw_internal(filename,
        [this, line_callback](const char *begin, const char *end) { line_callback(*this, begin, end); }, 
        [](size_t){});
}

const char* GCodeReader::axis_pos(const char *raw_str, char axis)
{
    const char *c = raw_str;
    c = skip_whitespaces(c);
    c = skip_word(c);
    while (! is_end_of_gcode_line(*c)) {
        c = skip_whitespaces(c);
        if (is_end_of_gcode_line(*c))
            break;
        if (*c == axis)
            return c;
        c = skip_word(c);
    }
    return nullptr;
}

bool GCodeReader::GCodeLine::has(char axis) const
{
    const char *c = m_raw.c_str();
    c = skip_whitespaces(c);
    c = skip_word(c);
    while (! is_end_of_gcode_line(*c)) {
        c = skip_whitespaces(c);
        if (is_end_of_gcode_line(*c))
            break;
        if (*c == axis)
            return true;
        c = skip_word(c);
    }
    return false;
}

std::string_view GCodeReader::GCodeLine::axis_pos(char axis) const
{
    const std::string &s = this->raw();
    const char *c = GCodeReader::axis_pos(this->raw().c_str(), axis);
    return c ? std::string_view{ c, s.size() - (c - s.data()) } : std::string_view();
}

bool GCodeReader::GCodeLine::has_value(std::string_view axis_pos, float &value)
{
    if (axis_pos.size() > 1) {
        double v = 0.;
        const char *c = axis_pos.data() + 1;
        const char *end = axis_pos.data() + axis_pos.size();
        auto [pend, ec] = fast_float::from_chars(c, end, v);
        if (pend != c && (pend == end || is_end_of_word(*pend))) {
            value = checked_gcode_float(v, ec);
            return true;
        }
    }
    return false;
}

bool GCodeReader::GCodeLine::has_value(char axis, float &value) const
{
    assert(is_decimal_separator_point());
    const char *c = m_raw.c_str();
    c = skip_whitespaces(c);
    c = skip_word(c);
    while (! is_end_of_gcode_line(*c)) {
        c = skip_whitespaces(c);
        if (is_end_of_gcode_line(*c))
            break;
        if (*c == axis) {
            char   *pend = nullptr;
            double  v = strtod(++ c, &pend);
            if (pend != c && is_end_of_word(*pend)) {
                value = checked_gcode_float(v);
                return true;
            }
        }
        c = skip_word(c);
    }
    return false;
}

void GCodeReader::GCodeLine::set(const Axis axis, const float new_value, const int decimal_digits)
{
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(decimal_digits) << new_value;

    char match[3] = " X";
    if (int(axis) < 3)
        match[1] += int(axis);
    else if (axis == F)
        match[1] = 'F';
    else if (axis == I)
        match[1] = 'I';
    else if (axis == J)
        match[1] = 'J';
    else {
        assert(axis == E);
        match[1] = 'E';
    }

    if (this->has(axis)) {
        size_t pos = m_raw.find(match)+2;
        size_t end = m_raw.find(' ', pos+1);
        m_raw = m_raw.replace(pos, end-pos, ss.str());
    } else {
        size_t pos = m_raw.find(' ');
        if (pos == std::string::npos)
            m_raw += std::string(match) + ss.str();
        else
            m_raw = m_raw.replace(pos, 0, std::string(match) + ss.str());
    }
    m_axis[axis] = new_value;
    m_mask |= 1 << int(axis);
}

}
