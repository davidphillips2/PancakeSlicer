#pragma once

namespace Slic3r {

class ExPolygon;
class PrintObject;
class PrintObjectConfig;
struct SlicingParameters;

enum class FlatInterface { Off, Fill, Keep };

FlatInterface flat_interface(const PrintObject &object);
bool          has_thin_slot(const PrintObject &object);
bool          takes_flat_interface(const ExPolygon &underside);
void          lay_flat_interface(PrintObject &object, FlatInterface mode);

class PlainSupport
{
public:
    PlainSupport(PrintObjectConfig &config, SlicingParameters &slicing);
    PlainSupport(const PlainSupport &) = delete;
    PlainSupport &operator=(const PlainSupport &) = delete;
    ~PlainSupport();

private:
    PrintObjectConfig &m_config;
    SlicingParameters &m_slicing;
    int                m_filament;
    double             m_spacing, m_bottom_spacing, m_top_distance, m_bottom_distance, m_top_gap, m_bottom_gap;
    bool               m_zero_top, m_zero_bottom, m_strips;
};

} // namespace Slic3r
