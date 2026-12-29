#ifndef slic3r_Format_STEP_hpp_
#define slic3r_Format_STEP_hpp_
#include "XCAFDoc_DocumentTool.hxx"
#include "TDocStd_Application.hxx"
#include "XCAFDoc_ShapeTool.hxx"
#include <Standard_TypeDef.hxx>
#include <Standard_Handle.hxx>
#include <boost/filesystem/path.hpp>
#include <boost/filesystem.hpp>
#include <Message_ProgressIndicator.hxx>
#include <atomic>
#include <functional>
#include <string>
#include <iostream>
#include <ios>
#include <iomanip>
#include <ostream>
#include <vector>
#include "libslic3r/Model.hpp"

namespace Slic3r {

class TriangleMesh;

const int LOAD_STEP_STAGE_READ_FILE          = 0;
const int LOAD_STEP_STAGE_GET_SOLID          = 1;
const int LOAD_STEP_STAGE_GET_MESH           = 2;
const int LOAD_STEP_STAGE_NUM                = 3;
const int LOAD_STEP_STAGE_UNIT_NUM           = 5;


struct NamedSolid
{
    NamedSolid(const TopoDS_Shape& s,
               const std::string& n) : solid{ s }, name{ n } {
    }
    const TopoDS_Shape solid;
    const std::string  name;
    int tri_face_cout = 0;
};

extern bool load_step(const char *path, Model *model,
                      bool& is_cancel,
                      double linear_deflection = 0.003,
                      double angle_deflection = 0.5,
                      bool isSplitCompound = false,
                      ImportStepProgressFn proFn = nullptr,
                      StepIsUtf8Fn isUtf8Fn = nullptr,
                      long& mesh_face_num = *(new long(-1)));

class StepPreProcessor {
    enum class EncodedType : unsigned char
    {
        UTF8,
        GBK,
        OTHER
    };

public:
    bool preprocess(const char* path, std::string &output_path);
    static bool isUtf8File(const char* path);
    static bool isUtf8(const std::string str);
private:
    static bool isGBK(const std::string str);
    static int preNum(const unsigned char byte);
    EncodedType m_encode_type = EncodedType::UTF8;
};

class StepProgressIncdicator : public Message_ProgressIndicator
{
public:
    StepProgressIncdicator(std::atomic<bool>& stop_flag) : should_stop(stop_flag){}

    bool UserBreak() override { return should_stop.load(); }

    void Show(const Message_ProgressScope&, const bool) override {
        std::cout << "Progress: " << std::fixed << std::setprecision(2) << 100.0 * GetPosition() << "%" << std::endl;
    }
private:
    std::atomic<bool>& should_stop;
};

class Step
{
public:
    enum class Step_Status {
        LOAD_SUCCESS,
        LOAD_ERROR,
        CANCEL,
        MESH_SUCCESS,
        MESH_ERROR
    };
    Step(boost::filesystem::path path, ImportStepProgressFn stepFn = nullptr, StepIsUtf8Fn isUtf8Fn = nullptr);
    Step(std::string path, ImportStepProgressFn stepFn = nullptr, StepIsUtf8Fn isUtf8Fn = nullptr);
    ~Step();
    Step_Status load();
    const std::vector<NamedSolid> &solids() const { return m_name_solids; }
    unsigned int get_triangle_num(double linear_deflection, double angle_deflection);
    unsigned int get_triangle_num_tbb(double linear_deflection, double angle_deflection);
    void clean_mesh_data();
    Step_Status mesh(Model* model,
                     bool& is_cancel,
                     bool isSplitCompound,
                     double linear_deflection = 0.003,
                     double angle_deflection = 0.5);

    std::atomic<bool> m_stop_mesh{false};
    void update_process(int load_stage, int current, int total, bool& cancel);
private:
    std::string m_path;
    ImportStepProgressFn m_stepFn;
    StepIsUtf8Fn m_utf8Fn;
    Handle(TDocStd_Application) m_app = new TDocStd_Application;
    Handle(TDocStd_Document) m_doc;
    Handle(XCAFDoc_ShapeTool) m_shape_tool;
    std::vector<NamedSolid> m_name_solids;
};

};

#endif
