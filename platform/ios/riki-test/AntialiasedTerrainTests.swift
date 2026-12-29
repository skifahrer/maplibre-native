import MapLibre
import MetalKit
import XCTest

final class AntialiasedTerrainTests: TerrainMapTestCase {
    /// 337 one shader draws the multisampled view and the single-sampled drapes under it
    func testTerrainDrawsWithAndWithoutSamplesInTurn() throws {
        for samples in [UInt(4), 1, 4] {
            try loadMap(samples: samples)
            tilt(50)
            waitUntilFullyRendered()
            let view = try XCTUnwrap(mapView.subviews.compactMap { $0 as? MTKView }.first)
            let isOffered = view.device?.supportsTextureSampleCount(Int(samples)) == true
            XCTAssertEqual(view.sampleCount, isOffered ? Int(samples) : 1)
            mapView.removeFromSuperview()
        }
    }
}
