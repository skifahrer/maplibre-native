#include <mln/renderer/buckets/line_bucket.hpp>
#include <mln/renderer/bucket_parameters.hpp>
#include <mln/style/layers/line_layer_impl.hpp>
#include <mln/util/math.hpp>
#include <mln/util/constants.hpp>
#include <mln/gfx/polyline_generator.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <utility>

namespace mln {

using namespace style;

LineBucket::LineBucket(LineBucket::PossiblyEvaluatedLayoutProperties layout_,
                       const std::map<std::string, Immutable<LayerProperties>>& layerPaintProperties,
                       const float zoom_,
                       const uint32_t overscaling_)
    : layout(std::move(layout_)),
      zoom(zoom_),
      overscaling(overscaling_) {
    for (const auto& pair : layerPaintProperties) {
        overTerrain = overTerrain || pair.second->baseImpl->drawnOverTerrain;
        paintPropertyBinders.emplace(std::piecewise_construct,
                                     std::forward_as_tuple(pair.first),
                                     std::forward_as_tuple(getEvaluated<LineLayerProperties>(pair.second), zoom));
    }
}

LineBucket::~LineBucket() {
    sharedVertices->release();
}

void LineBucket::addFeature(const GeometryTileFeature& feature,
                            const GeometryCollection& geometryCollection,
                            const ImagePositions& patternPositions,
                            const PatternLayerMap& patternDependencies,
                            std::size_t index,
                            const CanonicalTileID& canonical) {
    const auto vertexOffset = vertices.elements();

    const double step = groundStep(overscaling);
    for (auto& line : geometryCollection) {
        addGeometry(overTerrain ? followingTheGround(line, step) : line, feature, canonical);
    }

    if (retainFeaturesById) {
        if (const auto vertexCount = vertices.elements() - vertexOffset; vertexCount > 0) {
            retainFeature(feature, vertexOffset, vertexCount);
        }
    }

    for (auto& pair : paintPropertyBinders) {
        const auto it = patternDependencies.find(pair.first);
        if (it != patternDependencies.end()) {
            pair.second.populateVertexVectors(
                feature, vertices.elements(), index, patternPositions, it->second, canonical);
        } else {
            pair.second.populateVertexVectors(feature, vertices.elements(), index, patternPositions, {}, canonical);
        }
    }
}

double LineBucket::groundStep(uint32_t overscaling) {
    return static_cast<double>(util::EXTENT) / 128.0 / std::max<uint32_t>(overscaling, 1);
}

GeometryCoordinates LineBucket::followingTheGround(const GeometryCoordinates& line, double step) {
    if (line.size() < 2 || step <= 0.0) {
        return line;
    }
    GeometryCoordinates out;
    out.reserve(line.size());
    out.push_back(line.front());
    for (std::size_t i = 1; i < line.size(); ++i) {
        const auto& a = line[i - 1];
        const auto& b = line[i];
        const auto pieces = static_cast<int>(std::ceil(util::dist<double>(a, b) / step));
        for (int k = 1; k < pieces; ++k) {
            const double t = static_cast<double>(k) / pieces;
            const GeometryCoordinate cut{static_cast<int16_t>(std::lround(a.x + (b.x - a.x) * t)),
                                         static_cast<int16_t>(std::lround(a.y + (b.y - a.y) * t))};
            // Rounding to the grid can land on the last point, which the generator would drop
            if (cut != out.back()) {
                out.push_back(cut);
            }
        }
        out.push_back(b);
    }
    return out;
}

namespace {

// Only an edge the tile was cut along lies wholly beyond one side; drawn, a wide line or a 3D
// drape shows it as a band along the tile's border.
bool beyondOneSide(const GeometryCoordinate& a, const GeometryCoordinate& b) {
    return (a.x < 0 && b.x < 0) || (a.x > util::EXTENT && b.x > util::EXTENT) || (a.y < 0 && b.y < 0) ||
           (a.y > util::EXTENT && b.y > util::EXTENT);
}

} // namespace

LineBucket::PolygonRuns LineBucket::drawnRuns(const GeometryCoordinates& ring) {
    GeometryCoordinates closed = ring;
    if (closed.front() != closed.back()) {
        closed.push_back(closed.front());
    }
    const std::size_t edges = closed.size() - 1;
    std::vector<bool> drawn(edges);
    std::size_t kept = 0;
    for (std::size_t i = 0; i < edges; ++i) {
        drawn[i] = !beyondOneSide(closed[i], closed[i + 1]);
        kept += drawn[i] ? 1 : 0;
    }
    if (kept == edges) {
        return std::nullopt;
    }

    std::vector<GeometryCoordinates> runs;
    if (kept == 0) {
        return runs;
    }
    std::size_t start = 0;
    while (drawn[start] || !drawn[(start + 1) % edges]) {
        ++start;
    }
    for (std::size_t step = 1; step <= edges; ++step) {
        const std::size_t edge = (start + step) % edges;
        if (!drawn[edge]) {
            continue;
        }
        if (!drawn[(edge + edges - 1) % edges]) {
            runs.push_back({closed[edge]});
        }
        runs.back().push_back(closed[edge + 1]);
    }
    return runs;
}

void LineBucket::addGeometry(const GeometryCoordinates& coordinates,
                             const GeometryTileFeature& feature,
                             const CanonicalTileID& canonical) {
    // Ignore empty coordinates.
    if (coordinates.empty()) {
        return;
    }
    gfx::PolylineGenerator<LineLayoutVertex, SegmentBase> generator(
        vertices,
        LineBucket::layoutVertex,
        segments,
        [](std::size_t vertexOffset, std::size_t indexOffset) -> SegmentBase {
            return SegmentBase(vertexOffset, indexOffset);
        },
        [](auto& seg) -> SegmentBase& { return seg; },
        triangles);

    gfx::PolylineGeneratorOptions options;

    options.type = feature.getType();
    const std::size_t len = [&coordinates] {
        std::size_t l = coordinates.size();
        // If the line has duplicate vertices at the end, adjust length to remove them.
        while (l >= 2 && coordinates[l - 1] == coordinates[l - 2]) {
            l--;
        }
        return l;
    }();

    const std::size_t first = [&coordinates, &len] {
        std::size_t i = 0;
        // If the line has duplicate vertices at the start, adjust index to remove them.
        while (i + 1 < len && coordinates[i] == coordinates[i + 1]) {
            i++;
        }
        return i;
    }();

    // Ignore invalid geometry.
    const std::size_t minLen = (options.type == FeatureType::Polygon ? 3 : 2);
    if (len < minLen) {
        // Warn once, but only if the source geometry is invalid, not if de-duplication made it invalid.
        // This happens, e.g., when attempting to use a GeoJSON `MultiPoint`
        // or `MLNPointCollectionFeature` as the source for a line layer.
        // Unfortunately, we cannot show the layer or source name from here.
        if (coordinates.size() < minLen) {
            static bool warned = false; // not thread-safe, there's a small chance of warning more than once
            if (!warned) {
                warned = true;
                Log::Warning(Event::General, "Invalid geometry in line layer");
            }
        }
        return;
    }

    const auto clip_start = feature.getValue("mapbox_clip_start");
    if (clip_start) {
        const auto clip_end = feature.getValue("mapbox_clip_end");
        if (clip_end) {
            const auto startValue = numericValue<double>(*clip_start);
            const auto endValue = numericValue<double>(*clip_end);
            if (startValue && endValue && *startValue < *endValue) {
                double total_length = 0.0;
                for (std::size_t i = first; i < len - 1; ++i) {
                    total_length += util::dist<double>(coordinates[i], coordinates[i + 1]);
                }

                options.clipDistances = gfx::PolylineGeneratorDistances{*startValue, *endValue, total_length};
            }
        }
    }

    options.joinType = layout.evaluate<LineJoin>(zoom, feature, canonical);
    options.miterLimit = options.joinType == LineJoinType::Bevel ? 1.05f : layout.get<LineMiterLimit>();
    options.beginCap = layout.get<LineCap>();
    options.endCap = options.type == FeatureType::Polygon ? LineCapType::Butt : layout.get<LineCap>();
    options.roundLimit = layout.get<LineRoundLimit>();
    options.overscaling = overscaling;

    if (options.type == FeatureType::Polygon) {
        if (auto runs = drawnRuns(coordinates)) {
            options.type = FeatureType::LineString;
            options.beginCap = LineCapType::Butt;
            for (const auto& run : *runs) {
                generator.generate(run, options);
            }
            return;
        }
    }
    generator.generate(coordinates, options);
}

void LineBucket::upload([[maybe_unused]] gfx::UploadPass& uploadPass) {
    uploaded = true;
    // Layout is final: once these are in GPU buffers the CPU copies are dropped, unless the map
    // reads them back to report rendered features.
    if (retainFeaturesById) {
        return;
    }
    sharedVertices->release();
    sharedTriangles->release();
    for (auto& pair : paintPropertyBinders) {
        pair.second.release();
    }
}

bool LineBucket::hasData() const {
    return !segments.empty();
}

namespace {
template <class Property>
float get(const LinePaintProperties::PossiblyEvaluated& evaluated,
          const std::string& id,
          const std::map<std::string, LineBinders>& paintPropertyBinders) {
    auto it = paintPropertyBinders.find(id);
    if (it == paintPropertyBinders.end() || !it->second.statistics<Property>().max()) {
        return evaluated.get<Property>().constantOr(Property::defaultValue());
    } else {
        return *it->second.statistics<Property>().max();
    }
}
} // namespace

float LineBucket::getQueryRadius(const RenderLayer& layer) const {
    const auto& evaluated = getEvaluated<LineLayerProperties>(layer.evaluatedProperties);
    const std::array<float, 2>& translate = evaluated.get<LineTranslate>();
    float offset = get<LineOffset>(evaluated, layer.getID(), paintPropertyBinders);
    float lineWidth = get<LineWidth>(evaluated, layer.getID(), paintPropertyBinders);
    float gapWidth = get<LineGapWidth>(evaluated, layer.getID(), paintPropertyBinders);
    if (gapWidth) {
        lineWidth = gapWidth + 2 * lineWidth;
    }

    return lineWidth / 2.0f + std::abs(offset) + util::length(translate[0], translate[1]);
}

void LineBucket::update(const FeatureStates& states,
                        const GeometryTileLayer& layer,
                        const std::string& layerID,
                        const ImagePositions& imagePositions) {
    auto it = paintPropertyBinders.find(layerID);
    if (it != paintPropertyBinders.end()) {
        it->second.updateVertexVectors(states, layer, imagePositions);
        uploaded = false;

        sharedVertices->updateModified();
    }
}

} // namespace mln
