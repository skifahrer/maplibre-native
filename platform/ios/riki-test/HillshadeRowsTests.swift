import ImageIO
import MapLibre
import XCTest

/// A snapshot, since drawHierarchy captures no Metal on the simulator.
final class HillshadeRowsTests: XCTestCase {
    private static let zoom = 12.0
    private static let column = 2276.0
    private static let row = 1408.0

    /// 224 bug: on Metal each tile's hillshade was mirrored north to south, a slope shaded where flat
    func testTheHillshadeFallsWhereTheSlopeIs() throws {
        let rgba = try pixels(of: snapshot())
        let north = shaded(rgba, rows: 20 ..< 180)
        let south = shaded(rgba, rows: 220 ..< 380)
        XCTAssertGreaterThan(north, 20000, "the sloping north half is not shaded")
        XCTAssertLessThan(south, north / 10, "the flat south half is shaded: the tile is mirrored")
    }

    /// 320 bug: level ground took a trace of shade, so a height tile stood out as a square
    func testLevelGroundTakesNoShade() throws {
        let rgba = try pixels(of: snapshot())
        XCTAssertEqual(shaded(rgba, rows: 220 ..< 380, under: 255), 0, "level ground is shaded")
    }

    /// The middle of one z12 tile at z13, so the snapshot's top half is the tile's north half.
    private func snapshot() throws -> MLNMapSnapshot {
        let folder = FileManager.default.temporaryDirectory
            .appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        let dem = folder.appendingPathComponent("dem.png")
        try Self.writeNorthSlopeModel(to: dem)
        let url = folder.appendingPathComponent("style.json")
        try Self.style(dem: dem).write(to: url)

        let tiles = pow(2, Self.zoom)
        let longitude = (Self.column + 0.5) / tiles * 360 - 180
        let latitude = atan(sinh(Double.pi * (1 - 2 * (Self.row + 0.5) / tiles))) * 180 / .pi
        let centre = CLLocationCoordinate2D(latitude: latitude, longitude: longitude)
        let camera = MLNMapCamera(lookingAtCenter: centre, acrossDistance: 6000, pitch: 0, heading: 0)
        let options = MLNMapSnapshotOptions(styleURL: url, camera: camera, size: CGSize(width: 400, height: 400))
        options.zoomLevel = Self.zoom + 1
        options.showsLogo = false
        options.showsAttribution = false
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

    private func pixels(of snapshot: MLNMapSnapshot) throws -> (rgba: [UInt8], width: Int, height: Int) {
        let image = try XCTUnwrap(snapshot.image.cgImage)
        let width = image.width, height = image.height
        var rgba = [UInt8](repeating: 0, count: width * height * 4)
        let context = CGContext(data: &rgba, width: width, height: height, bitsPerComponent: 8,
                                bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        context?.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        return (rgba, width, height)
    }

    /// Pixels the hillshade moved off the white background, in rows given at 400 points tall.
    private func shaded(_ image: (rgba: [UInt8], width: Int, height: Int), rows: Range<Int>,
                        under limit: UInt8 = 235) -> Int
    {
        let scale = image.height / 400
        var count = 0
        for row in (rows.lowerBound * scale) ..< (rows.upperBound * scale) {
            for column in 0 ..< image.width {
                let at = (row * image.width + column) * 4
                let darkest = min(image.rgba[at], image.rgba[at + 1], image.rgba[at + 2])
                if darkest < limit {
                    count += 1
                }
            }
        }
        return count
    }

    private static func style(dem: URL) throws -> Data {
        let style: [String: Any] = [
            "version": 8,
            "sources": [
                "dem": ["type": "raster-dem", "tiles": [dem.absoluteString], "tileSize": 256, "maxzoom": 12],
            ],
            "layers": [
                ["id": "background", "type": "background", "paint": ["background-color": "#ffffff"]],
                ["id": "hillshade", "type": "hillshade", "source": "dem",
                 "paint": ["hillshade-exaggeration": 1, "hillshade-highlight-color": "#ffffff"]],
            ],
        ]
        return try JSONSerialization.data(withJSONObject: style)
    }

    /// mapbox terrain-rgb: height = -10000 + (r * 65536 + g * 256 + b) / 10
    private static func writeNorthSlopeModel(to url: URL) throws {
        let side = 256
        var bytes = [UInt8]()
        for row in 0 ..< side {
            let metres = row < side / 2 ? 1000 + Double(side / 2 - row) * 40 : 1000
            let value = Int((metres + 10000) * 10)
            for _ in 0 ..< side {
                bytes += [UInt8(value >> 16), UInt8((value >> 8) & 255), UInt8(value & 255), 255]
            }
        }
        let image = bytes.withUnsafeMutableBytes { buffer -> CGImage? in
            CGContext(data: buffer.baseAddress, width: side, height: side, bitsPerComponent: 8,
                      bytesPerRow: side * 4, space: CGColorSpaceCreateDeviceRGB(),
                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)?.makeImage()
        }
        guard let image,
              let png = CGImageDestinationCreateWithURL(url as CFURL, "public.png" as CFString, 1, nil)
        else { throw CocoaError(.fileWriteUnknown) }
        CGImageDestinationAddImage(png, image, nil)
        guard CGImageDestinationFinalize(png) else { throw CocoaError(.fileWriteUnknown) }
    }
}
