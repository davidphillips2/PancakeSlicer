#include "RepeatedLayers.hpp"

#include "Layer.hpp"
#include "Print.hpp"
#include "WaveOverhangs/WaveOverhangs.hpp"

#include <algorithm>
#include <numeric>

#include <tbb/parallel_for.h>

namespace Slic3r {

static bool can_copy_layers(const PrintObject &object)
{
    if (object.print()->config().spiral_mode.value || object.config().interface_shells.value)
        return false;
    for (size_t i = 0; i < object.num_printing_regions(); ++i) {
        const PrintRegionConfig &config = object.printing_region(i).config();
        if (config.fuzzy_skin.value != FuzzySkinType::None || config.alternate_extra_wall.value || config.overhang_reverse.value ||
            config.counterbore_hole_bridging.value == chbFilled || WaveOverhangs::enabled(config, object))
            return false;
    }
    return true;
}

static bool same_surfaces(const Surfaces &a, const Surfaces &b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Surface &x, const Surface &y) {
        return !x.is_nonplanar() && x.surface_type == y.surface_type && x.extra_perimeters == y.extra_perimeters && x.thickness == y.thickness &&
               x.thickness_layers == y.thickness_layers && x.bridge_angle == y.bridge_angle && x.expolygon == y.expolygon;
    });
}

static bool same_slices(const Layer &layer, const Layer &below)
{
    if (layer.regions().size() != below.regions().size())
        return false;
    size_t used = 0;
    for (size_t i = 0; i < layer.regions().size(); ++i) {
        const Surfaces &here = layer.regions()[i]->slices.surfaces;
        used += !here.empty();
        if (used > 1 || &layer.regions()[i]->region() != &below.regions()[i]->region() || !same_surfaces(here, below.regions()[i]->slices.surfaces))
            return false;
    }
    return used == 1;
}

std::vector<size_t> find_layer_sources(const PrintObject &object)
{
    const auto          layers = object.layers();
    std::vector<size_t> sources(layers.size());
    std::iota(sources.begin(), sources.end(), size_t(0));
    if (layers.size() < 4 || !can_copy_layers(object))
        return sources;

    const size_t               raft = size_t(std::max(0, object.config().raft_layers.value));
    std::vector<unsigned char> same_outline(layers.size(), false), same_layer(layers.size(), false);
    tbb::parallel_for(size_t(1), layers.size(), [&](size_t i) {
        const Layer &layer = *layers[i], &below = *layers[i - 1];
        same_outline[i] = layer.lslices == below.lslices;
        same_layer[i]   = same_outline[i] && below.id() > raft && layer.height == below.height && same_slices(layer, below);
    });
    for (size_t i = 2; i + 1 < layers.size(); ++i)
        if (same_layer[i] && same_outline[i - 1] && same_outline[i + 1])
            sources[i] = sources[i - 1];
    return sources;
}

static void finish_copy(ExtrusionEntity &copy, const ExtrusionEntity &source, size_t layer_id)
{
    copy.inset_idx = source.inset_idx;
    const auto finish_paths = [layer_id](ExtrusionPaths &paths, const ExtrusionPaths &sources) {
        for (size_t i = 0; i < paths.size(); ++i)
            finish_copy(paths[i], sources[i], layer_id);
    };
    if (auto *path = dynamic_cast<ExtrusionPath *>(&copy)) {
        path->source_layer_id = layer_id;
        path->source_path_id  = next_nonplanar_path_id();
    } else if (auto *loop = dynamic_cast<ExtrusionLoop *>(&copy))
        finish_paths(loop->paths, static_cast<const ExtrusionLoop &>(source).paths);
    else if (auto *multi = dynamic_cast<ExtrusionMultiPath *>(&copy))
        finish_paths(multi->paths, static_cast<const ExtrusionMultiPath &>(source).paths);
    else if (auto *collection = dynamic_cast<ExtrusionEntityCollection *>(&copy))
        for (size_t i = 0; i < collection->entities.size(); ++i)
            finish_copy(*collection->entities[i], *static_cast<const ExtrusionEntityCollection &>(source).entities[i], layer_id);
}

void copy_perimeters(Layer &layer, const Layer &same)
{
    for (size_t i = 0; i < layer.regions().size(); ++i) {
        LayerRegion       &to   = *layer.regions()[i];
        const LayerRegion &from = *same.regions()[i];
        to.perimeters.clear();
        to.thin_fills.clear();
        if (to.slices.empty()) {
            to.fills.clear();
            continue;
        }
        for (auto member : { &LayerRegion::perimeters, &LayerRegion::thin_fills }) {
            (to.*member).append((from.*member).entities);
            finish_copy(to.*member, from.*member, layer.id());
        }
        to.fill_surfaces              = from.fill_surfaces;
        to.fill_expolygons            = from.fill_expolygons;
        to.fill_no_overlap_expolygons = from.fill_no_overlap_expolygons;
    }
}

}
