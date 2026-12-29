#pragma once
#include "HeightField.hpp"
#include "LayerField.hpp"
#include "libslic3r/Point.hpp"

#include <memory>
#include <string>

namespace Slic3r { class PrintObject; }

namespace Slic3r::Nonplanar {

struct HeadEnvelope;

struct SourceParams
{
    double h, first, nozzle;
    double z0;
    double cap;
    double min_ratio;
    double max_ratio;
    int    morph_layers;
    double ka() const { return 1. / min_ratio - 1.; }
    double kb() const { return 1. - 1. / max_ratio; }
};

SourceParams source_params(const PrintObject &object);
HeadEnvelope morph_body(const HeadEnvelope &head, double inflation, bool mirror);
double       banded_slope_cap(const HeadEnvelope &head, double inflation, double cap);

class OffsetLayerField : public LayerField
{
public:
    OffsetLayerField(HeightField S, double z0, double ramp);

    double phi(const Vec3d &p) const override;
    double z_at(const Vec2d &xy, double level) const override;
    Vec3d  gradient(const Vec3d &p) const override;
    double identity_below() const override { return m_z0; }
    double max_slope_near(const Vec2d &xy, double level) const override;

    double s(const Vec2d &xy) const;
    double ramp() const { return m_ramp; }

private:
    HeightField m_S;
    double      m_z0, m_ramp;
};

std::unique_ptr<LayerField> build_layer_source(const PrintObject &object, std::string *why = nullptr);

std::unique_ptr<LayerField> build_smooth_morph(const PrintObject &object, std::string *limit = nullptr);

}
