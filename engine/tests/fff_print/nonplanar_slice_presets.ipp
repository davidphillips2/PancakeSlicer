#pragma once

#include "libslic3r/Nonplanar/Sha256.hpp"
#include <boost/dll/runtime_symbol_info.hpp>
#include <cereal/archives/binary.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>
#include <filesystem>

namespace {

fs::path preset_cache_dir()
{
    if (const char *dir = std::getenv("PANCAKE_PRESET_CACHE_DIR"))
        return fs::path(dir);
    if (const char *xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
        return fs::path(xdg) / "pancakeslicer" / "presets";
    if (const char *home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".cache" / "pancakeslicer" / "presets";
    return {};
}

bool is_preset_file(const std::string &name)
{
    return fs::path(name).extension() == ".json" && fs::is_regular_file(name);
}

struct PresetSnapshot
{
    fs::path path;
    std::string key;

    static PresetSnapshot locate(const Args &args)
    {
        try {
            const fs::path dir = preset_cache_dir();
            if (!dir.is_absolute())
                return {};
            std::ostringstream id;
            cereal::BinaryOutputArchive ar(id);
            ar(std::string("pancake.presets.v1 " SLIC3R_VERSION), args.printer, args.process, args.filaments, args.colours);
            auto stamp = [&](const std::filesystem::path &file) {
                ar(std::filesystem::absolute(file).u8string(), std::filesystem::file_size(file),
                   std::filesystem::last_write_time(file).time_since_epoch().count());
            };
            stamp(boost::dll::program_location().native());
            auto source = [&](const std::string &name, const char *kind) {
                stamp(std::filesystem::u8path(is_preset_file(name) ? name : catalog_file(args.catalog, kind).string()));
            };
            source(args.printer, "printers");
            source(args.process, "prints");
            for (const auto &name : args.filaments)
                source(name, "filaments");
            const std::string key = Nonplanar::sha256_hex(id.str());
            return {dir / (key.substr(0, 3) + ".bin"), key};
        } catch (const std::exception &) {
            return {};
        }
    }

    static constexpr size_t max_size = 4 * 1024 * 1024;

    bool load(DynamicPrintConfig &config) const
    {
        if (path.empty())
            return false;
        try {
            boost::nowide::ifstream file(path.string(), std::ios::binary | std::ios::ate);
            if (!file || file.tellg() <= 64 || file.tellg() > std::streamoff(max_size))
                return false;
            std::string bytes(size_t(file.tellg()) - 64, '\0'), digest(64, '\0');
            file.seekg(0);
            if (!file.read(digest.data(), digest.size()) || !file.read(bytes.data(), bytes.size()) ||
                Nonplanar::sha256_hex(key + bytes) != digest)
                return false;
            std::istringstream in(bytes);
            cereal::BinaryInputArchive ar(in);
            DynamicPrintConfig loaded;
            for (const auto &[name, def] : print_config_def.options) {
                uint8_t present;
                ar(present);
                if (!present)
                    continue;
                if (def.type == coEnum) {
                    int value;
                    ar(value);
                    const auto *opt = FullPrintConfig::defaults().option(name);
                    std::unique_ptr<ConfigOption> copy(opt ? opt->clone() : def.create_default_option());
                    copy->setInt(value);
                    loaded.set_key_value(name, copy.release());
                } else
                    loaded.set_key_value(name, def.load_option_from_archive(ar));
            }
            if (in.peek() != std::char_traits<char>::eof())
                return false;
            config = std::move(loaded);
            return true;
        } catch (const std::exception &) {
            return false;
        }
    }

    void save(const Args &args, const DynamicPrintConfig &config) const
    {
        if (path.empty())
            return;
        fs::path tmp;
        try {
            if (locate(args).key != key)
                return;
            std::ostringstream out;
            cereal::BinaryOutputArchive ar(out);
            auto opt = config.cbegin();
            for (const auto &[name, def] : print_config_def.options) {
                const bool present = opt != config.cend() && opt->first == name;
                ar(uint8_t(present));
                if (!present)
                    continue;
                if (def.type == coEnum)
                    ar(opt->second->getInt());
                else
                    def.save_option_to_archive(ar, opt->second.get());
                ++opt;
            }
            if (opt != config.cend())
                return;
            const std::string bytes = out.str();
            if (bytes.size() + 64 > max_size)
                return;
            fs::create_directories(path.parent_path());
            tmp = path.parent_path() / fs::unique_path("%%%%-%%%%-%%%%-%%%%.tmp");
            boost::nowide::ofstream file(tmp.string(), std::ios::binary | std::ios::trunc);
            file << Nonplanar::sha256_hex(key + bytes) << bytes;
            file.close();
            if (file) {
                fs::rename(tmp, path);
                return;
            }
        } catch (const std::exception &) {
        }
        boost::system::error_code ec;
        if (!tmp.empty())
            fs::remove(tmp, ec);
    }
};

}
