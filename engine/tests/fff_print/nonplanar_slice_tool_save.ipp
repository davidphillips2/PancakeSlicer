#pragma once
const char *const slice_config_entry = "Metadata/nonplanar_slice_tool.config";

bool load_slice_config(const std::string &path, DynamicPrintConfig &config, bool &project_settings)
{
    mz_zip_archive archive{};
    if (!open_zip_reader(&archive, path))
        throw std::runtime_error("cannot read " + path);
    ScopeGuard close([&] { close_zip_reader(&archive); });
    if (mz_zip_reader_locate_file(&archive, slice_config_entry, nullptr, 0) < 0)
        return false;
    size_t size = 0;
    void *data = mz_zip_reader_extract_file_to_heap(&archive, slice_config_entry, &size, 0);
    if (!data)
        throw std::runtime_error("cannot read saved slice configuration: " + path);
    ScopeGuard free([&] { mz_free(data); });
    const auto saved = nlohmann::json::parse(static_cast<const char *>(data), static_cast<const char *>(data) + size);
    if (saved.at("schema") != "orca.nonplanar_slice_tool.config.v1")
        throw std::runtime_error("unsupported saved slice configuration: " + path);
    DynamicPrintConfig loaded;
    for (const auto &[saved_key, saved_value] : saved.at("settings").items()) {
        std::string key = saved_key, value = saved_value.get<std::string>();
        PrintConfigDef::handle_legacy(key, value);
        if (key.empty())
            continue;
        ConfigOption *option = loaded.option(key, true);
        if (!option || !option->deserialize(value))
            throw std::runtime_error("invalid saved slice option: " + saved_key);
    }
    PrintConfigDef::handle_legacy_composite(loaded);
    config = std::move(loaded);
    project_settings = saved.at("project_settings").get<bool>();
    return true;
}

void repair_project_flush(DynamicPrintConfig &config)
{
    const size_t slots = config.option<ConfigOptionStrings>("filament_colour")->size();
    const size_t nozzles = config.option<ConfigOptionFloats>("nozzle_diameter")->size();
    auto *matrix = config.option<ConfigOptionFloats>("flush_volumes_matrix");
    auto *volumes = config.option<ConfigOptionFloats>("flush_volumes_vector");
    auto *multipliers = config.option<ConfigOptionFloats>("flush_multiplier");
    if (!slots || !nozzles)
        throw std::runtime_error("invalid project flush data: filament colours and nozzle diameters must not be empty");
    if (slots == 1 && !multipliers->values.empty())
        return;
    if (matrix->size() == slots * slots * nozzles && volumes->size() == 2 * slots && multipliers->size() == nozzles)
        return;
    PresetBundle repair;
    repair.printers.get_edited_preset().config = config;
    repair.filament_presets.assign(std::max(slots, nozzles), std::string());
    repair.project_config.apply_only(config, {"flush_volumes_matrix", "flush_volumes_vector", "flush_multiplier"});
    auto &values = repair.project_config.option<ConfigOptionFloats>("flush_volumes_vector")->values;
    const size_t old_size = values.size();
    const double unload = old_size > 0 ? values[0] : 140., load = old_size > 1 ? values[1] : 140.;
    values.resize(2 * slots);
    for (size_t i = old_size; i < values.size(); ++i)
        values[i] = i % 2 ? load : unload;
    auto &old_multipliers = repair.project_config.option<ConfigOptionFloats>("flush_multiplier")->values;
    if (old_multipliers.empty()) old_multipliers.assign(nozzles, 1.);
    repair.update_multi_material_filament_presets();
    config.apply_only(repair.project_config, {"flush_volumes_matrix", "flush_volumes_vector", "flush_multiplier"});
    config.set_num_filaments(unsigned(slots));
    std::cerr << "warning: resized invalid project flush data for " << slots << " filament slots\n";
}

void complete_project_ranges(Model &model, const DynamicPrintConfig &config)
{
    for (ModelObject *object : model.objects)
        for (auto &[range, settings] : object->layer_config_ranges)
            if (!settings.has("layer_height")) {
                const ConfigOption *height = object->config.option("layer_height");
                settings.set_key_value("layer_height", (height ? height : config.option("layer_height"))->clone());
            }
}

bool preserves_project_geometry(const Args &args)
{
    return boost::algorithm::iequals(fs::path(args.model).extension().string(), ".3mf") &&
           !args.center_set && !args.auto_orient && args.parts.empty() && args.paint.empty() &&
           args.events.empty() && args.layer_profile.empty() && args.calib.empty() && args.edit.empty();
}

std::string carried_cut_information(const std::string &source, const std::vector<ObjectID> &source_objects, const Model &saved)
{
    mz_zip_archive archive{};
    if (!open_zip_reader(&archive, source))
        return {};
    ScopeGuard close([&] { close_zip_reader(&archive); });
    size_t size = 0;
    void *data = mz_zip_reader_extract_file_to_heap(&archive, "Metadata/cut_information.xml", &size, 0);
    if (!data)
        return {};
    std::istringstream in(std::string(static_cast<const char *>(data), size));
    mz_free(data);
    namespace pt = boost::property_tree;
    pt::ptree tree, out, empty;
    pt::read_xml(in, tree, pt::xml_parser::trim_whitespace);
    for (const auto &[tag, object] : tree.get_child("objects", empty)) {
        const int index = object.get<int>("<xmlattr>.id", 0) - 1;
        if (tag != "object" || index < 0 || size_t(index) >= source_objects.size())
            continue;
        const auto it = std::find_if(saved.objects.begin(), saved.objects.end(),
                                     [&id = source_objects[size_t(index)]](const ModelObject *o) { return o->id() == id; });
        if (it == saved.objects.end())
            continue;
        pt::ptree &kept = out.add_child("objects.object", object);
        kept.put("<xmlattr>.id", int(it - saved.objects.begin()) + 1);
    }
    if (out.empty())
        return {};
    std::ostringstream xml;
    pt::write_xml(xml, out, pt::xml_writer_make_settings<std::string>(' ', 1));
    return xml.str();
}

nlohmann::json slice_settings(const DynamicPrintConfig &config)
{
    nlohmann::json settings = nlohmann::json::object();
    for (const std::string &key : config.keys())
        settings[key] = config.opt_serialize(key);
    for (const std::string key : {"wipe_tower_x", "wipe_tower_y"})
        if (const auto *option = config.option<ConfigOptionFloats>(key)) {
            std::string serialized;
            for (const double value : option->values) {
                if (!serialized.empty()) serialized += ',';
                serialized += nlohmann::json(value).dump();
            }
            settings[key] = std::move(serialized);
        }
    return settings;
}

void save_source_project(const Args &args, const DynamicPrintConfig &config, bool project_settings,
                         const std::string &cut_information = {})
{
    nlohmann::json settings = slice_settings(config);
    if (const auto *head = config.option<ConfigOptionString>("nonplanar_head"); head && !head->value.empty()) {
        PrintConfig printer;
        printer.apply(config, true);
        const std::string envelope = Nonplanar::save_head_envelope(Nonplanar::resolve_head_envelope(printer));
        const ConfigOptionString frozen(nlohmann::json{{"reference", head->value},
            {"envelope", nlohmann::json::parse(envelope)}}.dump());
        settings["nonplanar_head_snapshot"] = frozen.serialize();
    }
    const std::string snapshot = nlohmann::json{{"schema", "orca.nonplanar_slice_tool.config.v1"},
        {"project_settings", project_settings}, {"settings", std::move(settings)}}.dump() + "\n";
    mz_zip_archive source{}, target{};
    if (!open_zip_reader(&source, args.model))
        throw std::runtime_error("cannot read " + args.model);
    ScopeGuard close_source([&] { close_zip_reader(&source); });
    const fs::path temporary = fs::path(args.save_3mf).parent_path() / fs::unique_path(".nonplanar-save-%%%%%%%%.3mf");
    ScopeGuard remove_temporary([&] { boost::system::error_code ec; fs::remove(temporary, ec); });
    if (!open_zip_writer(&target, temporary.string()))
        throw std::runtime_error("cannot write " + args.save_3mf);
    ScopeGuard close_target([&] { close_zip_writer(&target); });
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&source); ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&source, i, &stat))
            throw std::runtime_error("cannot read project entry: " + args.model);
        if (std::string(stat.m_filename) == slice_config_entry)
            continue;
        if (!mz_zip_writer_add_from_zip_reader(&target, &source, i))
            throw std::runtime_error("cannot retain project entry: " + std::string(stat.m_filename));
    }
    MZ_TIME_T modified = 315619200;
    const char *cut_entry = "Metadata/cut_information.xml";
    if (!cut_information.empty() && mz_zip_reader_locate_file(&source, cut_entry, nullptr, 0) < 0 &&
        !mz_zip_writer_add_mem_ex_v2(&target, cut_entry, cut_information.data(), cut_information.size(), nullptr, 0,
                                     MZ_DEFAULT_COMPRESSION, 0, 0, &modified, nullptr, 0, nullptr, 0))
        throw std::runtime_error("cannot write " + std::string(cut_entry));
    if (!mz_zip_writer_add_mem_ex_v2(&target, slice_config_entry, snapshot.data(), snapshot.size(), nullptr, 0,
                                    MZ_DEFAULT_COMPRESSION, 0, 0, &modified, nullptr, 0, nullptr, 0) ||
        !mz_zip_writer_finalize_archive(&target))
        throw std::runtime_error("cannot finalize " + args.save_3mf);
    close_zip_writer(&target);
    close_target.reset();
    close_zip_reader(&source);
    close_source.reset();
    if (const std::error_code error = Slic3r::rename_file(temporary.string(), args.save_3mf))
        throw std::runtime_error("cannot replace " + args.save_3mf + ": " + error.message());
}
