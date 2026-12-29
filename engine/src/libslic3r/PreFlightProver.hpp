#ifndef slic3r_PreFlightProver_hpp_
#define slic3r_PreFlightProver_hpp_

#include <cstddef>
#include <string>
#include <vector>

namespace Slic3r {

struct PreFlightFinding
{
    bool        error{ false };
    std::string code;
    std::string message;
    int         layer{ 0 };
    double      x{ 0. }, y{ 0. }, z{ 0. };
    size_t      line{ 0 };
    size_t      count{ 1 };
    double      score{ 0. };
};

struct PreFlightReport
{
    std::vector<PreFlightFinding> findings;
    size_t                        errors{ 0 }, warnings{ 0 }, moves{ 0 };
    int                           layers{ 0 }, passes{ 0 };
    double                        milliseconds{ 0. };
    bool                          curved{ false };

    std::string to_json() const;
};

PreFlightReport prove_gcode(const std::string &path);

}

#endif
