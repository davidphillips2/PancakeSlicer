#ifndef slic3r_GCodeThumbnails_hpp_
#define slic3r_GCodeThumbnails_hpp_

#include "../Point.hpp"
#include "../DynamicPrintConfig.hpp"
#include "../enum_bitmask.hpp"
#include "ThumbnailData.hpp"
#include "../Utils.hpp"

#include <tbb/task_group.h>

#include <cstddef>
#include <deque>
#include <string>
#include <utility>
#include <vector>
#include <memory>
#include <string_view>

#include <boost/beast/core/detail/base64.hpp>

namespace Slic3r { class ConfigBase; }

namespace Slic3r {
    enum class ThumbnailError : int { InvalidVal, OutOfRange, InvalidExt };
    using ThumbnailErrors = enum_bitmask<ThumbnailError>;
    ENABLE_ENUM_BITMASK_OPERATORS(ThumbnailError);
}

namespace Slic3r::GCodeThumbnails {

struct CompressedImageBuffer
{
    void       *data { nullptr };
    size_t      size { 0 };
    virtual ~CompressedImageBuffer() {}
    virtual std::string_view tag() const = 0;
};

std::string get_hex(const unsigned int input);
std::string rjust(std::string input, unsigned int width, char fill_char);
std::unique_ptr<CompressedImageBuffer> compress_thumbnail(const ThumbnailData &data, GCodeThumbnailsFormat format);
std::string get_error_string(const ThumbnailErrors& errors);


typedef std::vector<std::pair<GCodeThumbnailsFormat, Vec2d>> GCodeThumbnailDefinitionsList;
std::pair<GCodeThumbnailDefinitionsList, ThumbnailErrors> make_and_check_thumbnail_list(const std::string& thumbnails_string, const std::string_view def_ext = "PNG");
std::pair<GCodeThumbnailDefinitionsList, ThumbnailErrors> make_and_check_thumbnail_list(const ConfigBase &config);


template<typename WriteToOutput, typename ThrowIfCanceledCallback>
inline void export_thumbnails_to_file(ThumbnailsGeneratorCallback&                                thumbnail_cb,
                                      int                                                         plate_id,
                                      const std::vector<std::pair<GCodeThumbnailsFormat, Vec2d>>& thumbnails_list,
                                      WriteToOutput                                               output,
                                      ThrowIfCanceledCallback                                     throw_if_canceled)
{
    if (thumbnail_cb == nullptr)
        return;
    struct Drawn
    {
        size_t                                 index;
        GCodeThumbnailsFormat                  format;
        ThumbnailData                          data;
        std::unique_ptr<CompressedImageBuffer> compressed;
    };
    std::deque<Drawn> drawn;
    {
        tbb::task_group  compressing;
        const ScopeGuard finish([&compressing]() {
            try {
                compressing.wait();
            } catch (...) {
            }
        });
        for (size_t index = 0; index < thumbnails_list.size(); ++index)
            for (ThumbnailData& data : thumbnail_cb(ThumbnailsParams{{thumbnails_list[index].second}, true, true, true, true, plate_id}))
                if (data.is_valid()) {
                    Drawn& image = drawn.emplace_back(Drawn{ index, thumbnails_list[index].first, std::move(data), nullptr });
                    compressing.run([&image]() { image.compressed = compress_thumbnail(image.data, image.format); });
                }
        compressing.wait();
    }
    bool first_ColPic = true;
    for (const auto& [index, format, data, compressed] : drawn) {
        static constexpr const size_t max_row_length = 78;
        if (!compressed->data || !compressed->size)
            continue;
        if (format == GCodeThumbnailsFormat::BTT_TFT) {
            output((";" + rjust(get_hex(data.width), 4, '0') + rjust(get_hex(data.height), 4, '0') + "\r\n").c_str());
            output((char *) compressed->data);
            if (index == (thumbnails_list.size() - 1))
                output("; bigtree thumbnail end\r\n\r\n");
        }
        else if (format == GCodeThumbnailsFormat::ColPic) {
            if (first_ColPic) {
                output((boost::format("\n\n;gimage:%s\n\n") % reinterpret_cast<char*>(compressed->data)).str().c_str());
            } else {
                output((boost::format("\n\n;simage:%s\n\n") % reinterpret_cast<char*>(compressed->data)).str().c_str());
            }
            first_ColPic = false;
        }
        else {
            output("; THUMBNAIL_BLOCK_START\n");
            std::string encoded;
            encoded.resize(boost::beast::detail::base64::encoded_size(compressed->size));
            encoded.resize(boost::beast::detail::base64::encode((void *) encoded.data(), (const void *) compressed->data, compressed->size));
            output((boost::format("\n;\n; %s begin %dx%d %d\n") % compressed->tag() % data.width % data.height % encoded.size()).str().c_str());
            std::string_view left = encoded;
            for (; left.size() > max_row_length; left.remove_prefix(max_row_length))
                output(("; " + std::string(left.substr(0, max_row_length)) + "\n").c_str());
            if (!left.empty())
                output(("; " + std::string(left) + "\n").c_str());
            output((boost::format("; %s end\n") % compressed->tag()).str().c_str());
            output("; THUMBNAIL_BLOCK_END\n\n");
        }
        throw_if_canceled();
    }
}

}

#endif
