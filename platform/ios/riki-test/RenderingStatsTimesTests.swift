import MapLibre
import XCTest

/// 142 the stats tell the wait for a drawable and the GPU's time apart from the CPU's work.
final class RenderingStatsTimesTests: TerrainMapTestCase {
    /// 151 the map view hands one stats object over and over, so each frame's times are copied
    private var frames: [(wait: Double, gpu: Double)] = []
    /// 197 the last frame's terrain counters, which are totals
    private var counters: (made: Int32, freed: Int32, drapes: Int32, vertices: Int64) = (0, 0, 0, 0)
    /// 209 6CA1 the resizes among the targets made, and the texels the drapes painted
    private var drapeCost: (resized: Int32, texels: Int64) = (0, 0)
    /// 226 the bytes raster tiles' textures hold, beside every texture's
    private var textureBytes: (raster: Int64, all: Int) = (0, 0)
    /// 230 6CA3 the drape re-renders, summed over their causes
    private var repaintsByCause: Int32 = 0

    func mapViewDidFinishRenderingFrame(_: MLNMapView, fullyRendered _: Bool,
                                        renderingStats: MLNRenderingStats)
    {
        frames.append((renderingStats.drawableWaitTime, renderingStats.gpuTime))
        counters = (renderingStats.numDrapeTargetsMade, renderingStats.numDrapeTargetsFreed,
                    renderingStats.numDrapeTargetsRendered, renderingStats.numTerrainVertices)
        drapeCost = (renderingStats.numDrapeTargetsResized, renderingStats.drapeTexelsRendered)
        textureBytes = (renderingStats.memRasterTextures, Int(renderingStats.memTextures))
        repaintsByCause = renderingStats.numDrapeRepaintsNew + renderingStats.numDrapeRepaintsForZoom
            + renderingStats.numDrapeRepaintsForFar + renderingStats.numDrapeRepaintsForRevision
            + renderingStats.numDrapeRepaintsForTiles + renderingStats.numDrapeRepaintsForData
            + renderingStats.numDrapeRepaintsForUpgrade
    }

    /// 142 after a few frames the GPU has a time, and neither is a second or more
    func testFramesReportTheirWaitAndGpuTime() throws {
        try loadMap(terrain: false)
        for step in 0 ..< 12 {
            mapView.setCenter(CLLocationCoordinate2D(latitude: Self.center.latitude,
                                                     longitude: Self.center.longitude + Double(step) * 0.002),
                              zoomLevel: 12, animated: false)
            waitUntilFullyRendered()
        }
        XCTAssertGreaterThan(frames.count, 3, "too few frames to read a GPU time from")
        XCTAssertTrue(frames.contains { $0.gpu > 0 }, "no frame reported the GPU's time")
        for frame in frames {
            XCTAssertGreaterThanOrEqual(frame.wait, 0)
            XCTAssertLessThan(frame.wait, 1)
            XCTAssertLessThan(frame.gpu, 1)
        }
    }

    /// 151 frames drawn back to back each bring a GPU time, not one held over many frames
    func testGpuTimeFollowsFramesDrawnBackToBack() throws {
        try loadMap()
        tilt(70)
        frames.removeAll()
        for step in 0 ..< 90 {
            mapView.setCenter(CLLocationCoordinate2D(latitude: Self.center.latitude,
                                                     longitude: Self.center.longitude + Double(step) * 0.0005),
                              zoomLevel: 13, animated: false)
            RunLoop.main.run(until: Date(timeIntervalSinceNow: 1.0 / 60))
        }
        let times = frames.map(\.gpu).filter { $0 > 0 }
        XCTAssertGreaterThan(times.count, 20, "too few frames with a GPU time")
        // 356 CI's slow simulator rightly repeats one over 22 of 90; a stuck one lasts the whole run
        XCTAssertLessThanOrEqual(Self.longestRun(times), times.count / 2, "the GPU time stayed one value")
        XCTAssertGreaterThanOrEqual(Set(times).count, 5, "the GPU time took too few values")
    }

    /// The most frames in a row that report the same value.
    static func longestRun(_ values: [Double]) -> Int {
        var longest = 0, run = 0, last: Double?
        for value in values {
            run = value == last ? run + 1 : 1
            last = value
            longest = max(longest, run)
        }
        return longest
    }

    /// 275 the run counted is of one value in a row, not of a value seen anywhere
    func testLongestRunCountsEqualValuesInARow() {
        XCTAssertEqual(Self.longestRun([]), 0)
        XCTAssertEqual(Self.longestRun([1, 1, 2, 2, 2, 1]), 3)
        XCTAssertEqual(Self.longestRun([1, 2, 1, 2]), 1)
        XCTAssertEqual(Self.longestRun(Array(repeating: 0.004, count: 12)), 12)
    }

    /// 197 a tilted terrain map hands the app its drape targets, re-renders and vertices
    func testTerrainCountersReachTheApp() throws {
        try loadMap()
        tilt(60)
        waitUntilFullyRendered()
        XCTAssertGreaterThan(counters.made, 0, "no drape target was counted")
        XCTAssertGreaterThan(counters.drapes, 0, "no drape re-render was counted")
        XCTAssertGreaterThan(counters.vertices, 0, "no terrain vertex was counted")
        XCTAssertLessThanOrEqual(counters.freed, counters.made, "more targets freed than made")
        // 209 6CA1
        XCTAssertLessThanOrEqual(drapeCost.resized, counters.made, "more targets resized than made")
        XCTAssertGreaterThanOrEqual(drapeCost.texels, Int64(counters.drapes) * 512 * 512,
                                    "a painted drape counted fewer texels than the smallest target has")
        // 230 6CA3
        XCTAssertEqual(repaintsByCause, counters.drapes, "the causes do not add up to the re-renders")
    }

    /// 226 raster tiles' textures are counted apart, whole tiles of RGBA, and let go with their source
    func testRasterTileTexturesAreCountedApart() throws {
        try loadMap(terrain: false)
        let tile = FileManager.default.temporaryDirectory.appendingPathComponent("\(UUID().uuidString).png")
        defer { try? FileManager.default.removeItem(at: tile) }
        try Self.writeFlatHeightModel(to: tile)
        let style = try XCTUnwrap(mapView.style)
        let source = MLNRasterTileSource(identifier: "photos", tileURLTemplates: [tile.absoluteString],
                                         options: [.tileSize: 256])
        style.addSource(source)
        style.addLayer(MLNRasterStyleLayer(identifier: "photos", source: source))
        waitUntilFullyRendered()

        let tileBytes: Int64 = 256 * 256 * 4
        XCTAssertGreaterThan(textureBytes.raster, 0, "no raster tile texture was counted")
        XCTAssertEqual(textureBytes.raster % tileBytes, 0, "the count is not whole RGBA tiles")
        XCTAssertLessThanOrEqual(textureBytes.raster, Int64(textureBytes.all), "more than every texture")

        try style.removeLayer(XCTUnwrap(style.layer(withIdentifier: "photos")))
        style.removeSource(source)
        waitUntilFullyRendered()
        XCTAssertEqual(textureBytes.raster, 0, "the tiles' textures outlived their source")
    }
}
