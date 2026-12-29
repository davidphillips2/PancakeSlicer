#ifndef slic3r_CoolingBuffer_hpp_
#define slic3r_CoolingBuffer_hpp_

#include "../Point.hpp"
#include "GentleMoves.hpp"
#include <array>
#include <cstddef>
#include <deque>
#include <mutex>
#include <map>
#include <string>
#include <string_view>
#include <cfloat>
#include <memory>
#include <vector>

namespace Slic3r {

class GCode;
class Layer;
class PrintConfig;
struct PerExtruderAdjustments;

class CoolingBuffer {
    struct Scratch;
    struct Lines;
public:
    struct Fans
    {
        int speed{ -1 };
        int additional{ -1 };
        int current{ -1 };
    };
    struct Feeds
    {
        bool   found{ false };
        double nominal{ 0. };
        double emitted{ 0. };
    };
    struct Job
    {
        std::string          gcode;
        std::string          out;
        size_t               layer_id{ 0 };
        size_t               layers{ 0 };
        bool                 flush{ false };
        bool                 last_layer{ false };
        bool                 drain{ false };
        bool                 written{ false };
        std::array<bool, 5>  position_seen{};
        std::array<float, 5> last_position{};
        int                  last_extruder{ -1 };
        std::array<float, 7> position{};
        std::array<float, 7> end_position{};
        std::array<bool, 2>  center_seen{};
        bool                 reads_old_center{ false };
        bool                 bare_start{ false };
        bool                 whole_fan_speed{ true };
        bool                 belt_band_active{ false };
        bool                 inverse_time{ false };
        bool                 capped{ false };
        unsigned int         extruder{ 0 };
        unsigned int         extruder_after{ 0 };
        Fans                 first_fans;
        Fans                 fans;
        Feeds                feeds;
        float                layer_time{ 0.f };
        float                fan_layer_time{ 0.f };
        float                share{ 1.f };
        float                full_wait{ 0.f };
        float                pace{ 1.f };
        float                cooled_time{ 0.f };
        float                stretched_time{ 0.f };
        bool                 continues_below{ false };
        bool                 continues_above{ false };
        std::shared_ptr<Lines> lines;
        std::shared_ptr<Lines> lines_below;
    };

    static constexpr const char *CoolingShareTag = ";_COOLING_SHARE:";
    static constexpr const char *ZaaMaxFeedTag = ";_ZAA_MAX_FEED:";
    static constexpr std::string_view SameSpeedLine = ";_S\n";
    CoolingBuffer(GCode &gcodegen);
    ~CoolingBuffer();
    void        reset(const Vec3d &position);
    void        set_current_extruder(unsigned int extruder_id, unsigned int nozzle_id);
    Job         scan(std::string &&gcode, size_t layer_id, bool flush, bool last_layer) const;
    void        chain(Job &job);
    void        read(Job &job) const;
    void        link(Job &job);
    void        touch(Job &job) const;
    std::vector<Job> smooth(Job job, bool drains);
    size_t      lookahead() const { return m_lookahead; }
    void        write(std::vector<Job> &jobs) const;
    std::string finish(std::vector<Job> jobs);

private:
	CoolingBuffer& operator=(const CoolingBuffer&) = delete;
    void        read_lines(Job &job) const;
    void        write_layer(Job &job, const Fans *fans) const;
    void        soften_layer(Job &job, const Fans &fans);
    void        connect_walls();
    Job         release_layer();
    std::vector<PerExtruderAdjustments> parse_layer_gcode(Job &job, Scratch &scratch) const;
    float       calculate_layer_slowdown(std::vector<PerExtruderAdjustments> &per_extruder_adjustments) const;
    float       apply_nonplanar_pass_time(std::vector<PerExtruderAdjustments> &per_extruder_adjustments) const;
    std::string apply_layer_cooldown(Job &job, const Fans *known_fans, std::vector<PerExtruderAdjustments> &per_extruder_adjustments,
                                     Scratch &scratch) const;

    std::string apply_zaa_feed_limits(std::string &&gcode, bool capped, const Feeds &feeds);
    double m_nominal_feed = 0.;
    double m_emitted_feed = 0.;

    std::unique_ptr<Scratch> take_scratch() const;
    void                     give_scratch(std::unique_ptr<Scratch> scratch) const;
    mutable std::mutex                            m_scratch_mutex;
    mutable std::vector<std::unique_ptr<Scratch>> m_scratch;

    float                       m_wall_speed_ratio;
    float                       m_layer_time_ratio;
    size_t                      m_lookahead;
    std::deque<Job>             m_waiting;
    std::shared_ptr<Lines>      m_linked;
    float                       m_fan_layer_time;
    float                       m_min_layer_time;

    Job                         m_pending;
    std::array<float, 7>        m_next_pos{};
    unsigned int                m_next_extruder{ 0 };
    std::array<float, 7>        m_current_pos{};
    bool                        m_inverse_time = false;
    Fans                        m_fans;
    std::vector<unsigned int>   m_extruder_ids;
    unsigned int                m_num_extruders { 0 };
    const std::string           m_toolchange_prefix;
    const PrintConfig          &m_config;
    const GCode                &m_gcodegen;
    unsigned int                m_current_extruder;
    unsigned int                m_current_nozzle;
    bool                        m_belt_band_active = false;
    GentleMoves                 m_gentle_moves;
};

}

#endif
