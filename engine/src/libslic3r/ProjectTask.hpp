#ifndef slic3r_ProjectTask_hpp_
#define slic3r_ProjectTask_hpp_

#include <functional>
#include <map>
#include <vector>
#include <string>
#include <memory>
#include <boost/thread.hpp>
#include <boost/filesystem/fstream.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/filesystem.hpp>

namespace Slic3r {

enum MachineBedType {
    BED_TYPE_PC = 0,
    BED_TYPE_PE,
    BED_TYPE_PEI,
    BED_TYPE_PTE,
    BED_TYPE_COUNT,
};

enum MappingResult {
    MAPPING_RESULT_DEFAULT = 0,
    MAPPING_RESULT_TYPE_MISMATCH = 1,
    MAPPING_RESULT_EXCEED = 2
};

struct FilamentInfo
{
    int         id{0};
    std::string type;
    std::string color;
    std::string filament_id;
    std::string brand;
    float       used_m{0.f};
    float       used_g{0.f};
    int         tray_id{0};
    float       distance{0.f};
    int         ctype = 0;
    std::vector<std::string> colors = std::vector<std::string>();
    int         mapping_result = 0;
    bool        used_for_support{false};
    bool        used_for_object{false};
    std::vector<int> group_id;
    double      nozzle_diameter{0.0};
    std::string nozzle_volume_type;

    std::string ams_id;
    std::string slot_id;

public:
    int get_ams_id() const
    {
        if (ams_id.empty()) { return -1; };

        try
        {
            return stoi(ams_id);
        }
        catch (...) {};

        return -1;
    };

    int get_slot_id() const
    {
        if (slot_id.empty()) { return -1; };

        try {
            return stoi(slot_id);
        } catch (...) {};

        return -1;
    };

    std::string get_display_filament_type() const
    {
        if (type == "PLA-S")
            return "Sup.PLA";
        else if (type == "PA-S")
            return "Sup.PA";
        else if (type == "ABS-S")
            return "Sup.ABS";
        else
            return type;
        return type;
    }
};

class BBLProject {
public:
    BBLProject() {
        project_name = "Untitled";
    }
    BBLProject(std::string name) {
        project_name = name;
    }

    std::string     project_id;
    std::string     project_model_id;
    std::string     project_design_id;
    std::string     project_status;
    std::string     project_create_time;
    std::string     project_url;
    std::string     project_url_md5;
    std::string     project_name;
    std::string     project_3mf_file;
    boost::filesystem::path project_path;
    std::string     project_content;
    std::string     project_country_code;


    void set_name(std::string name) { project_name = name; }
};

}

#endif
