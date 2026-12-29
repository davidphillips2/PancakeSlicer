#ifndef slic3r_GCode_SmallAreaInfillFlowCompensator_hpp_
#define slic3r_GCode_SmallAreaInfillFlowCompensator_hpp_

#include "../DynamicPrintConfig.hpp"
#include <memory>
#include <vector>
#include <cstdint>

class PchipInterpolatorHelper;
namespace Slic3r { enum ExtrusionRole : uint8_t; }

namespace Slic3r {

class SmallAreaInfillFlowCompensator
{
public:
    SmallAreaInfillFlowCompensator() = delete;
    explicit SmallAreaInfillFlowCompensator(const Slic3r::GCodeConfig& config);
    ~SmallAreaInfillFlowCompensator();

    double modify_flow(const double line_length, const double dE, const ExtrusionRole role);

private:
    std::vector<double> eLengths;
    std::vector<double> flowComps;

    std::unique_ptr<PchipInterpolatorHelper> flowModel;

    double flow_comp_model(const double line_length);

    double max_modified_length() { return eLengths.back(); }
};

}

#endif
