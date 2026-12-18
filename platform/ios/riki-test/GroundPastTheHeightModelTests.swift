import MapLibre
import XCTest

/// A height model whose bounds end east of the view: the camera looks at ground it does not
/// cover. A snapshot, since drawHierarchy captures no Metal on the simulator.
final class GroundPastTheHeightModelTests: XCTestCase {
    private static let latitude = 49.18
    private static let modelEdge = 20.2
    /// The style's ground colour, which the drape lays wherever the mesh stands.
    private static let ground = "#d8e4c8"

    /// 296 bug: panned past the height model's bounds, 3D drew only the sky there
    func testTheMapLiesFlatPastTheHeightModel() throws {
        let past = try groundShare(in: snapshot(at: 20.05, bounds: [Self.modelEdge, 49.0, 20.5, 49.4]))
        XCTAssertGreaterThan(past, 0.3, "past the height model the ground was not drawn")
    }

    /// 296 the ground over the height model is drawn as before
    func testTheMapStandsOverTheHeightModel() throws {
        let over = try groundShare(in: snapshot(at: 20.3, bounds: [Self.modelEdge, 49.0, 20.5, 49.4]))
        XCTAssertGreaterThan(over, 0.3, "over the height model the ground was not drawn")
    }

    private func snapshot(at longitude: Double, bounds: [Double]) throws -> MLNMapSnapshot {
        let folder = FileManager.default.temporaryDirectory
            .appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        let dem = folder.appendingPathComponent("dem.png")
        try TerrainMapTestCase.writeFlatHeightModel(to: dem)
        let url = folder.appendingPathComponent("style.json")
        try Self.style(dem: dem, bounds: bounds).write(to: url)

        let centre = CLLocationCoordinate2D(latitude: Self.latitude, longitude: longitude)
        let camera = MLNMapCamera(lookingAtCenter: centre, acrossDistance: 6000, pitch: 55, heading: 0)
        let options = MLNMapSnapshotOptions(styleURL: url, camera: camera, size: CGSize(width: 400, height: 400))
        options.zoomLevel = 12.3
        let snapshotter = MLNMapSnapshotter(options: options)
        var result: MLNMapSnapshot?
        let done = expectation(description: "snapshot")
        snapshotter.start { snapshot, _ in
            result = snapshot
            done.fulfill()
        }
        wait(for: [done], timeout: 60)
        return try XCTUnwrap(result)
    }

    /// The share of pixels in the style's ground green, which neither the sky nor the clay is.
    private func groundShare(in snapshot: MLNMapSnapshot) throws -> Double {
        let image = try XCTUnwrap(snapshot.image.cgImage)
        let width = image.width, height = image.height
        var rgba = [UInt8](repeating: 0, count: width * height * 4)
        let context = CGContext(data: &rgba, width: width, height: height, bitsPerComponent: 8,
                                bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        context?.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        let green = stride(from: 0, to: rgba.count, by: 4).filter {
            let r = Int(rgba[$0]), g = Int(rgba[$0 + 1]), b = Int(rgba[$0 + 2])
            return g >= r && g > b + 12 && g > 150
        }.count
        return Double(green) / Double(width * height)
    }

    private static func style(dem: URL, bounds: [Double]) throws -> Data {
        let style: [String: Any] = [
            "version": 8,
            "sources": [
                "dem": ["type": "raster-dem", "tiles": [dem.absoluteString], "tileSize": 256, "maxzoom": 12,
                        "bounds": bounds],
            ],
            "layers": [["id": "background", "type": "background", "paint": ["background-color": ground]]],
            "terrain": ["source": "dem", "exaggeration": 1],
        ]
        return try JSONSerialization.data(withJSONObject: style)
    }
}
