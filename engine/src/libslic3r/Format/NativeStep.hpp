#pragma once

#include "../ExPolygon.hpp"
#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

class Model;
class Print;
class PrintObject;
class ExtrusionPath;
namespace Nonplanar { class HeightField; }

class NativeStep
{
public:
    NativeStep(Model &model, const std::string &path, bool mesh_guide, double linear, double angular);
    ~NativeStep();
    void bind(Print &print);
    static NativeStep *find(const PrintObject *object);
    std::vector<ExPolygons> slice(const std::vector<float> &zs, const std::function<void()> &cancel, bool keep_curves);
    void restore_wall(ExtrusionPath &path, double z, bool hole, double gap);
    bool top_at(double x, double y, double &z, Vec3d &normal);
    Nonplanar::HeightField top_surface(const Nonplanar::HeightField &grid, double z_offset, const std::function<void()> &cancel);
    std::string summary() const;

private:
    struct Data;
    std::unique_ptr<Data> data;
};

}
