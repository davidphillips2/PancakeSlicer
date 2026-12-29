#ifndef slic3r_SpiralVase_hpp_
#define slic3r_SpiralVase_hpp_

#include "../GCodeReader.hpp"
#include "libslic3r/DynamicPrintConfig.hpp"
#include <cstddef>
#include <string>
#include <vector>
#include "libslic3r/Config.hpp"

namespace Slic3r {

namespace Nonplanar { class WaveVase; }

class SpiralVase
{
public:
    class SpiralPoint
    {
    public:
        SpiralPoint(float paramx, float paramy) : x(paramx), y(paramy) {}

    public:
        float x, y;
    };
    SpiralVase(const PrintConfig &config) : m_config(config)
    {
        m_reader.z() = (float)m_config.z_offset;
        GCodeConfig reader_config = config;
        reader_config.use_relative_e_distances.value = true;
        m_reader.apply_config(reader_config);
        m_previous_layer = NULL;
        m_smooth_spiral = config.spiral_mode_smooth;
    };

    void 		enable(bool en) {
   		m_transition_layer = en && ! m_enabled;
        if (m_transition_layer) {
            delete m_previous_layer;
            m_previous_layer = nullptr;
        }
    	m_enabled 		   = en;
    }

    std::string process_layer(const std::string &gcode, bool last_layer, bool level_end = false);
    struct WaveLimits { Vec2d origin { Vec2d::Zero() }; double speed_z = 0., flow_rate = 0., filament_area = 0.; };
    std::string process_wave_layer(const std::string &gcode, const Nonplanar::WaveVase &wave, const WaveLimits &limits, size_t layer_id);
    void set_max_xy_smoothing(float max) {
        m_max_xy_smoothing = max;
    }
private:
    std::string process_spiral_layer(const std::string &gcode, bool last_layer, bool level_end);
    std::string passthrough(const std::string &gcode);
    std::string restore_e();
    double              m_input_e = 0.;
    double              m_output_e = 0.;
    const PrintConfig  &m_config;
    GCodeReader 		m_reader;
    float               m_max_xy_smoothing = 0.f;

    bool 				m_enabled = false;
    bool 				m_transition_layer = false;
    bool                m_smooth_spiral = false;
    std::vector<SpiralPoint> * m_previous_layer;
    double              m_wave_start = 0.;
};
}

#endif
