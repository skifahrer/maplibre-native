import MapLibre
import XCTest

/// 262 the app lets go of the drapes before iOS warns, and keeps fewer while memory is short.
final class DrapeMemoryTests: TerrainMapTestCase {
    /// The last frame's totals: drape targets made and freed, and every texture's bytes.
    private var made: Int32 = 0
    private var freed: Int32 = 0
    private var textureBytes = 0

    func mapViewDidFinishRenderingFrame(_: MLNMapView, fullyRendered _: Bool,
                                        renderingStats: MLNRenderingStats)
    {
        made = renderingStats.numDrapeTargetsMade
        freed = renderingStats.numDrapeTargetsFreed
        textureBytes = Int(renderingStats.memTextures)
    }

    /// 262 every drape held is freed, and the next frames draw the view's drapes again
    func testReducingMemoryFreesTheDrapesAndDrawsThemAgain() throws {
        try loadMap()
        tilt(70)
        waitUntilFullyRendered()
        let held = made - freed
        XCTAssertGreaterThan(held, 0, "no drape target was held")
        let before = (made: made, freed: freed)

        mapView.reduceMemoryUse()
        waitUntilFullyRendered()

        XCTAssertGreaterThanOrEqual(freed - before.freed, held, "a drape outlived the release")
        XCTAssertGreaterThan(made, before.made, "the view's drapes were not drawn again")
    }

    /// 262 a small share holds fewer texture bytes than the whole budget, on the same view
    func testASmallShareHoldsFewerTextureBytes() throws {
        try loadMap()
        tilt(70)
        waitUntilFullyRendered()
        let whole = textureBytes
        XCTAssertGreaterThan(whole, 0, "no texture was counted")

        mapView.drapeTexelShare = 0.02
        // Retired targets are freed a few a frame, so give them frames to go.
        for _ in 0 ..< 12 where textureBytes >= whole {
            waitUntilFullyRendered()
        }
        XCTAssertLessThan(textureBytes, whole, "a small share held as many bytes as the whole")
    }

    /// 262 the whole budget by default; a share outside (0, 1] is read as all of it
    func testTheShareIsAllUnlessSet() throws {
        try loadMap()
        XCTAssertEqual(mapView.drapeTexelShare, 1)
        mapView.drapeTexelShare = 0.5
        XCTAssertEqual(mapView.drapeTexelShare, 0.5)
        for whole in [0.0, -1, 2, .nan] {
            mapView.drapeTexelShare = whole
            XCTAssertEqual(mapView.drapeTexelShare, 1, "\(whole)")
        }
    }
}
