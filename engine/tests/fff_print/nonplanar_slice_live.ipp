#pragma once
#include "libslic3r/LiveLayer.hpp"
#include "libslic3r/ObjectID.hpp"

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>

namespace {

constexpr int LiveNotServed = 75;

class LiveSession
{
public:
    struct Request
    {
        std::string              id;
        std::vector<std::string> args;
        std::optional<double>    focus;
        nlohmann::json           files;
        bool                     canceled = false;
    };

    class Active
    {
    public:
        Active(LiveSession *session, Print *print) : m_session(session)
        {
            if (m_session == nullptr)
                return;
            std::lock_guard<std::mutex> lock(m_session->m_mutex);
            m_session->m_active = print;
            if (m_session->m_canceled)
                print->cancel();
        }
        ~Active()
        {
            if (m_session == nullptr)
                return;
            std::lock_guard<std::mutex> lock(m_session->m_mutex);
            m_session->m_active = nullptr;
        }
        Active(const Active &) = delete;
        Active &operator=(const Active &) = delete;

    private:
        LiveSession *m_session;
    };

    int serve(const char *program);

    static bool extruders_exist(const DynamicPrintConfig &config);
    static bool serves(const Args &args)
    {
        const std::string extension = boost::algorithm::to_lower_copy(fs::path(args.model).extension().string());
        return !args.native_step && args.preflight_gcode.empty() && args.stress_preview.empty() && args.strength_orient.empty() &&
               !args.output.empty() && args.calib.empty() && args.project.empty() && args.edit.empty() && args.cut.empty() &&
               args.arrange_only.empty() && args.wipe_tower_only.empty() && args.confirm_up.empty() && args.patch_preview.empty() &&
               args.plan_tops.empty() && args.save_3mf.empty() && args.project_out.empty() && args.paint.empty() && args.parts.empty() &&
               args.layer_profile.empty() && args.dump_field.empty() && args.tip_out.empty() && args.planned_out.empty() &&
               args.verify_gcode.empty() && args.detect_regions.empty() && args.dump_options.empty() && args.flatten_catalog.empty() &&
               args.explode_3mf.empty() && args.inspect_frd.empty() && args.mesh_operation.empty() && !args.text_fonts && !args.auto_orient &&
               !args.orient_scores && !args.verify && !args.floating && !args.stiffness && !args.low_memory && !args.explain &&
               (!args.plate.empty() || extension == ".stl" || extension == ".obj" || extension == ".step" || extension == ".stp");
    }

    Model  load(const Args &args, PlateLayout &layout, const DynamicPrintConfig &config);
    Print &print(const Model &model, const DynamicPrintConfig &config);
    void   show_draft(Print &print);
    void   show_layer(const Print &print);

private:
    void read_requests();
    void forget_plate();
    bool keeps_print(const Model &model, const DynamicPrintConfig &config);

    static bool           flat(const Model &model, const DynamicPrintConfig &config);
    nlohmann::json        file_identity(const fs::path &file) const;

    std::mutex              m_mutex;
    std::condition_variable m_arrived;
    std::deque<Request>     m_requests;
    bool                    m_closed   = false;
    bool                    m_canceled = false;
    std::string             m_running;
    Print                  *m_active   = nullptr;

    std::string                                          m_key;
    Model                                                m_loaded;
    PlateLayout                                          m_layout;
    std::unique_ptr<Print>                               m_print;
    DynamicPrintConfig                                   m_config;
    std::vector<std::pair<ObjectID, DynamicPrintConfig>> m_object_configs;
    std::set<std::string>                                m_changed;
    std::optional<double>                                m_focus;
    bool                                                 m_layers_change = true;
    nlohmann::json                                       m_files;
    size_t                                               m_first_id = 0, m_request_id = 0;
};

nlohmann::json LiveSession::file_identity(const fs::path &file) const
{
    const std::string name = file.filename().string();
    if (m_files.is_object() && m_files.contains(name))
        return nlohmann::json::array({ name, m_files.at(name) });
    boost::system::error_code error;
    const auto                size = fs::file_size(file, error), time = error ? 0 : uintmax_t(fs::last_write_time(file, error));
    if (error)
        throw std::runtime_error("cannot read " + file.string());
#ifdef _WIN32
    return nlohmann::json::array({ name, size, time });
#else
    struct stat info;
    if (::stat(file.string().c_str(), &info) != 0)
        throw std::runtime_error("cannot read " + file.string());
    return nlohmann::json::array({ name, size, time, uint64_t(info.st_dev), uint64_t(info.st_ino) });
#endif
}

void LiveSession::forget_plate()
{
    m_print.reset();
    m_key.clear();
    m_loaded = Model();
    m_layout = PlateLayout();
    m_object_configs.clear();
    plate_layer_profiles.clear();
    ObjectBase::rewind_ids(m_first_id + (ObjectBase::last_id() - m_request_id));
}

Model LiveSession::load(const Args &args, PlateLayout &layout, const DynamicPrintConfig &config)
{
    static const std::set<std::string> with_value = { "--datadir", "--json", "--preflight-json", "-o", "--output", "--moves-out", "--gcode-3mf", "--set-file", "--plate",
                                                      "--stage-cache", "--stage-cache-max-mb", "--process", "--config-out", "--head-out", "--set" };
    static const std::set<std::string> plain      = { "--progress", "--moves-extended", "--surface-grid" };
    nlohmann::json                     key;
    for (size_t i = 0; i < args.argv.size(); ++i)
        if (with_value.count(args.argv[i]) != 0)
            ++i;
        else if (plain.count(args.argv[i]) == 0 && args.argv[i] != args.model)
            key["args"].push_back(args.argv[i]);
    nlohmann::json plate;
    if (args.plate.empty())
        key["files"].push_back(file_identity(args.model));
    else {
        plate = read_plate(args.plate);
        nlohmann::json shape = plate;
        std::set<std::string> files;
        const auto add_file = [&files](const nlohmann::json &entry) {
            for (const char *name : { "file", "mesh" })
                if (entry.is_object() && entry.contains(name) && entry.at(name).is_string())
                    files.insert(entry.at(name).get<std::string>());
        };
        bool sized_by_settings = false;
        for (nlohmann::json &entry : shape.at("objects")) {
            sized_by_settings |= entry.contains("brim_ears");
            entry.erase("settings");
            add_file(entry);
            for (const nlohmann::json &volume : entry.value("volumes", nlohmann::json::array()))
                add_file(volume);
        }
        if (!sized_by_settings)
            shape.erase("settings");
        else
            for (const char *name : { "initial_layer_line_width", "nozzle_diameter" })
                key["sizes"].push_back(config.opt_serialize(name));
        key["native"] = plate.contains("settings");
        key["plate"]  = std::move(shape);
        for (const std::string &file : files)
            key["files"].push_back(file_identity(fs::path(file).is_relative() ? fs::path(args.plate).parent_path() / file : fs::path(file)));
    }
    const std::string text = key.dump();
    if (text != m_key) {
        this->forget_plate();
        Model model = args.plate.empty() ? read_input(args.model) : load_plate(args.plate, plate, layout, config);
        m_loaded    = model;
        m_layout    = layout;
        m_key       = text;
        return model;
    }
    layout = m_layout;
    if (args.plate.empty())
        return m_loaded;
    layout.settings.reset();
    read_plate_settings(plate, layout);
    Model model = m_loaded;
    for (size_t i = 0; i < model.objects.size(); ++i) {
        ModelConfig wanted;
        wanted.assign_config(layout.object_configs.at(i));
        if (const auto &entry = plate.at("objects").at(i); entry.contains("settings"))
            apply_plate_settings(wanted, entry.at("settings"));
        model.objects[i]->config.assign_config(wanted.get());
    }
    return model;
}

bool LiveSession::extruders_exist(const DynamicPrintConfig &config)
{
    const int  count  = int(config.option<ConfigOptionFloats>("nozzle_diameter")->values.size());
    const auto exists = [count](int extruder) { return extruder >= 1 && extruder <= count; };
    const auto *master = config.option<ConfigOptionInt>("master_extruder_id");
    const auto *mode   = config.option<ConfigOptionEnum<FilamentMapMode>>("filament_map_mode");
    const auto *map    = config.option<ConfigOptionInts>("filament_map");
    return (master == nullptr || exists(master->value)) &&
           (mode == nullptr || is_auto_filament_map_mode(mode->value) || map == nullptr || std::all_of(map->values.begin(), map->values.end(), exists));
}

bool LiveSession::flat(const Model &model, const DynamicPrintConfig &config)
{
    const auto plain = [](const auto &values) {
        const auto *mode = values.template option<ConfigOptionEnum<NonplanarMode>>("nonplanar_mode");
        const auto *wave = values.template option<ConfigOptionEnum<NonplanarWave>>("nonplanar_wave");
        return (mode == nullptr || mode->value == NonplanarMode::Off) && (wave == nullptr || wave->value == NonplanarWave::Off);
    };
    const auto off = [&config](const char *key) {
        const auto *option = config.option<ConfigOptionBool>(key);
        return option == nullptr || !option->value;
    };
    const auto unscaled = [&config](const char *key) {
        const auto *option = config.option<ConfigOptionPercents>(key);
        return option == nullptr || std::all_of(option->values.begin(), option->values.end(), [](double value) { return value == 100.; });
    };
    const auto *map_mode = config.option<ConfigOptionEnum<FilamentMapMode>>("filament_map_mode");
    return plain(config) && unscaled("filament_shrink") && unscaled("filament_shrinkage_compensation_z") &&
           (map_mode == nullptr || is_auto_filament_map_mode(map_mode->value)) && off("belt_printer") &&
           off("enable_pre_heating") && off("spiral_mode") && off("fewer_filament_changes") &&
           config.option<ConfigOptionEnum<RotaryLayout>>("nonplanar_kinematics")->value == RotaryLayout::None &&
           std::all_of(model.objects.begin(), model.objects.end(), [&plain](const ModelObject *object) {
               return plain(object->config.get()) && std::all_of(object->volumes.begin(), object->volumes.end(), [&plain](const ModelVolume *volume) {
                          return plain(volume->config.get());
                      });
           });
}

bool LiveSession::keeps_print(const Model &model, const DynamicPrintConfig &config)
{
    m_changed.clear();
    if (!m_print || !flat(model, config) || !flat(model, m_config) || model.objects.size() != m_object_configs.size() ||
        std::any_of(m_print->objects().begin(), m_print->objects().end(), [](const PrintObject *object) { return object->num_printing_regions() > 1; }))
        return false;
    const auto compare = [this](const DynamicPrintConfig &before, const DynamicPrintConfig &after) {
        for (const std::string &key : before.keys())
            if (const ConfigOption *option = after.option(key); option == nullptr || *option != *before.option(key))
                m_changed.insert(key);
        for (const std::string &key : after.keys())
            if (!before.has(key))
                m_changed.insert(key);
    };
    compare(m_config, config);
    for (size_t i = 0; i < model.objects.size(); ++i) {
        if (m_object_configs[i].first != model.objects[i]->id())
            return false;
        compare(m_object_configs[i].second, model.objects[i]->config.get());
    }
    if (research_switch("NP_LIVE_ALL") != nullptr)
        return true;
    return std::all_of(m_changed.begin(), m_changed.end(), [](const std::string &key) { return live_setting(key); });
}

Print &LiveSession::print(const Model &model, const DynamicPrintConfig &config)
{
    if (!this->keeps_print(model, config))
        m_print.reset();
    const bool kept = bool(m_print);
    if (!m_print)
        m_print = std::make_unique<Print>();
    m_print->restart();
    m_config = config;
    m_object_configs.clear();
    for (const ModelObject *object : model.objects)
        m_object_configs.emplace_back(object->id(), object->config.get());
    std::cout << "live_print " << (kept ? "kept" : "new") << std::endl;
    return *m_print;
}

void LiveSession::show_draft(Print &print)
{
    m_layers_change = !live_layers_ready(print);
    if (!m_focus || m_changed.empty())
        return;
    if (const std::string frame = live_draft(print, *m_focus, m_changed); !frame.empty() && frame.size() <= (4u << 20))
        std::cout << "live_frame draft " << frame << std::endl;
}

void LiveSession::show_layer(const Print &print)
{
    if (!m_focus || !m_layers_change)
        return;
    if (const std::string frame = live_layer(print, *m_focus); !frame.empty() && frame.size() <= (4u << 20))
        std::cout << "live_frame layer " << frame << std::endl;
}

void LiveSession::read_requests()
{
    for (std::string line; std::getline(std::cin, line);) {
        const nlohmann::json message = nlohmann::json::parse(line, nullptr, false);
        if (!message.is_object())
            continue;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (const std::string cancel = message.value("cancel", std::string()); !cancel.empty()) {
            if (cancel == m_running) {
                m_canceled = true;
                if (m_active != nullptr)
                    m_active->cancel();
            } else
                for (Request &request : m_requests)
                    request.canceled |= request.id == cancel;
            continue;
        }
        Request request;
        request.id   = message.value("id", std::string());
        request.args = message.value("args", std::vector<std::string>());
        if (message.contains("focus") && message.at("focus").is_number())
            request.focus = message.at("focus").get<double>();
        request.files = message.value("files", nlohmann::json());
        m_requests.push_back(std::move(request));
        m_arrived.notify_one();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_closed = true;
    m_canceled = true;
    if (m_active != nullptr)
        m_active->cancel();
    m_arrived.notify_one();
}

}

int run_tool(int argc, char **argv, LiveSession *live);

namespace {

int LiveSession::serve(const char *program)
{
    m_first_id = ObjectBase::last_id();
    std::thread reader([this]() { this->read_requests(); });
    std::cout << "live_ready" << std::endl;
    for (;;) {
        Request request;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_running.clear();
            m_canceled = false;
            m_arrived.wait(lock, [this]() { return m_closed || !m_requests.empty(); });
            if (m_closed)
                break;
            request = std::move(m_requests.front());
            m_requests.pop_front();
            m_running = request.id;
        }
        if (request.canceled) {
            std::cerr << "live_done " << request.id << std::endl;
            std::cout << "live_done " << request.id << " 1" << std::endl;
            continue;
        }
        std::vector<char *> argv{ const_cast<char *>(program) };
        for (std::string &arg : request.args)
            argv.push_back(arg.data());
        m_focus      = request.focus;
        m_files      = request.files;
        m_request_id = ObjectBase::last_id();
        m_changed.clear();
        const int code = run_tool(int(argv.size()), argv.data(), this);
        bool canceled = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            canceled = m_canceled;
        }
        if (code != 0 && !canceled)
            this->forget_plate();
        std::cerr << "live_done " << request.id << std::endl;
        std::cout << "live_done " << request.id << " " << code << std::endl;
    }
    std::cout.flush();
    reader.join();
    return 0;
}

}
