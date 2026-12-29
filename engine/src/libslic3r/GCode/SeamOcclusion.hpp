#ifndef slic3r_SeamOcclusion_hpp_
#define slic3r_SeamOcclusion_hpp_

#include <functional>
#include <future>

namespace Slic3r {

class Print;

std::future<void> prepare_seam_occlusion(const Print &print, std::function<void(void)> throw_if_canceled);
void              clear_seam_occlusion();

}

#endif
