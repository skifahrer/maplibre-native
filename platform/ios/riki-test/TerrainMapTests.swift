import MapLibre
import XCTest

/// What our patches promise the app, drawn on a simulator.
final class TerrainMapTests: TerrainMapTestCase {
    func testTerrainRendersFullyInEveryLoadAndLodMode() throws {
        try loadMap()
        let loads: [MLNTerrainLoadMode] = [.quality, .balanced, .performance, .closeUp]
        let lods: [MLNTileLodMode] = [.default, .distance, .adaptive]
        for (index, load) in loads.enumerated() {
            for lod in lods {
                mapView.terrainLoadMode = load
                mapView.tileLodMode = lod
                tilt(CGFloat(45 + index * 10))
                waitUntilFullyRendered()
                XCTAssertEqual(mapView.terrainLoadMode, load)
                XCTAssertEqual(mapView.tileLodMode, lod)
            }
        }
    }

    /// 203 far drapes keep the levels they are given and the tipped map still draws fully
    func testFarDrapeLevelsKeepTheirValueAndDraw() throws {
        try loadMap()
        XCTAssertEqual(mapView.farDrapeLevels, 0)
        mapView.farDrapeLevels = 2
        tilt(70)
        waitUntilFullyRendered()
        XCTAssertEqual(mapView.farDrapeLevels, 2)
        mapView.farDrapeLevels = 0
        waitUntilFullyRendered()
        XCTAssertEqual(mapView.farDrapeLevels, 0)
    }

    /// 284 FTR-003C halving drapes in motion is off by default, keeps its value and the map draws fully
    func testHalvedDrapesKeepTheirValueAndDraw() throws {
        try loadMap()
        XCTAssertFalse(mapView.halvesDrapesWhileMoving)
        mapView.halvesDrapesWhileMoving = true
        tilt(70)
        mapView.direction = 120
        waitUntilFullyRendered()
        XCTAssertTrue(mapView.halvesDrapesWhileMoving)
        mapView.halvesDrapesWhileMoving = false
        waitUntilFullyRendered()
        XCTAssertFalse(mapView.halvesDrapesWhileMoving)
    }

    // 289 FTR-004C
    /// Drapes made from their children in motion are off by default; on, a zoom-out still draws fully.
    func testDrapesFromChildrenKeepTheirValueAndDraw() throws {
        try loadMap()
        XCTAssertFalse(mapView.makesDrapesFromChildrenWhileMoving)
        mapView.makesDrapesFromChildrenWhileMoving = true
        tilt(60)
        mapView.zoomLevel -= 1
        waitUntilFullyRendered()
        XCTAssertTrue(mapView.makesDrapesFromChildrenWhileMoving)
        mapView.makesDrapesFromChildrenWhileMoving = false
        waitUntilFullyRendered()
        XCTAssertFalse(mapView.makesDrapesFromChildrenWhileMoving)
    }

    func testSightMeetsTheGroundOnlyWithTerrain() throws {
        try loadMap()
        tilt(0)
        waitUntilFullyRendered()
        waitUntilFullyRendered()
        let ground = mapView.sightGroundDistance
        XCTAssertTrue(ground.isFinite, "no ground under the centre: \(ground)")
        XCTAssertGreaterThan(ground, 0)
        XCTAssertLessThan(ground, mapView.camera.altitude)
    }

    func testSightMeetsNoGroundWithoutTerrain() throws {
        try loadMap(terrain: false)
        tilt(0)
        waitUntilFullyRendered()
        XCTAssertTrue(mapView.sightGroundDistance.isNaN)
    }

    // 132: an app grows the relief in while the map tilts, without loading another style
    func testTerrainIsAddedRaisedAndRemovedOnALoadedStyle() throws {
        try loadMap(terrain: false)
        let style = try XCTUnwrap(mapView.style)
        XCTAssertNil(style.terrainSourceIdentifier)
        XCTAssertEqual(style.terrainExaggeration, 0)
        style.terrainExaggeration = 2
        XCTAssertEqual(style.terrainExaggeration, 0)

        style.setTerrain(sourceIdentifier: "dem", exaggeration: 0.5, plane: nil)
        tilt(0)
        waitUntilFullyRendered()
        waitUntilFullyRendered()
        XCTAssertEqual(style.terrainSourceIdentifier, "dem")
        XCTAssertEqual(style.terrainExaggeration, 0.5)
        XCTAssertTrue(mapView.sightGroundDistance.isFinite)
        let low = mapView.sightGroundDistance

        style.terrainExaggeration = 1
        waitUntilFullyRendered()
        XCTAssertEqual(style.terrainExaggeration, 1)
        XCTAssertLessThan(mapView.sightGroundDistance, low)

        style.removeTerrain()
        waitUntilFullyRendered()
        XCTAssertNil(style.terrainSourceIdentifier)
        XCTAssertTrue(mapView.sightGroundDistance.isNaN)
    }

    func testAnchoringTheCentreOnTerrainMovesNothingOnScreen() throws {
        try loadMap()
        tilt(55)
        waitUntilFullyRendered()
        waitUntilFullyRendered()
        let corner = CGPoint(x: mapView.bounds.width * 0.2, y: mapView.bounds.height * 0.8)
        let before = mapView.convert(corner, toCoordinateFrom: mapView)
        let zoom = mapView.zoomLevel

        mapView.anchorCenterOnTerrain()
        waitUntilFullyRendered()

        let after = mapView.convert(corner, toCoordinateFrom: mapView)
        XCTAssertEqual(after.latitude, before.latitude, accuracy: 1e-4)
        XCTAssertEqual(after.longitude, before.longitude, accuracy: 1e-4)
        XCTAssertGreaterThanOrEqual(mapView.zoomLevel, zoom - 1e-6)
    }

    // 67: projected from sea level, the user's location fell off the screen on high ground
    func testThePointLookedAtIsInTheMiddleOnHighGround() throws {
        try loadMap()
        mapView.isCenterClampedToGround = true
        tilt(60, distance: 600)
        waitUntilFullyRendered()
        waitUntilFullyRendered()
        XCTAssertEqual(mapView.centerAltitude, Self.groundHeight, accuracy: 5)

        let middle = mapView.convert(mapView.centerCoordinate, toPointTo: mapView)
        XCTAssertEqual(middle.x, mapView.bounds.midX, accuracy: 2)
        XCTAssertEqual(middle.y, mapView.bounds.midY, accuracy: 2)
        let looked = mapView.convert(CGPoint(x: mapView.bounds.midX, y: mapView.bounds.midY),
                                     toCoordinateFrom: mapView)
        XCTAssertEqual(looked.latitude, mapView.centerCoordinate.latitude, accuracy: 1e-5)
        XCTAssertEqual(looked.longitude, mapView.centerCoordinate.longitude, accuracy: 1e-5)
    }

    func testTheSkyColourKeepsItsValueAndDraws() throws {
        try loadMap()
        XCTAssertNil(mapView.skyColor)
        mapView.skyColor = UIColor(red: 0.3, green: 0.55, blue: 0.9, alpha: 1)
        mapView.drawDistance = 3000
        tilt(85, distance: 1500)
        waitUntilFullyRendered()

        // The simulator's drawHierarchy captures no Metal, so the colour is read, not seen.
        assertColor(mapView.skyColor, 0.3, 0.55, 0.9)

        mapView.skyColor = nil
        XCTAssertNil(mapView.skyColor)
    }

    func testACentreInTheAirLooksAboveTheHorizon() throws {
        try loadMap()
        mapView.maximumPitch = 150
        let altitude = Self.groundHeight + 120
        mapView.setCenter(Self.center, altitude: altitude, zoomLevel: 17, direction: 30, pitch: 120)
        waitUntilFullyRendered()

        XCTAssertEqual(mapView.centerAltitude, altitude, accuracy: 0.5)
        XCTAssertEqual(mapView.camera.pitch, 120, accuracy: 0.01)
        XCTAssertEqual(mapView.direction, 30, accuracy: 0.01)
        XCTAssertEqual(mapView.zoomLevel, 17, accuracy: 1e-6)
        XCTAssertEqual(mapView.centerCoordinate.latitude, Self.center.latitude, accuracy: 1e-6)
    }

    // 94: past the horizon the camera keeps its distance, so the map takes it.
    func testACameraPastTheHorizonKeepsItsZoom() throws {
        try loadMap()
        mapView.maximumPitch = 120
        tilt(60)
        waitUntilFullyRendered()
        let zoom = mapView.zoomLevel
        let camera = mapView.camera
        camera.pitch = 110
        XCTAssertGreaterThan(camera.viewingDistance, 0)
        mapView.setCamera(camera, animated: false)
        XCTAssertEqual(mapView.camera.pitch, 110, accuracy: 0.01)
        XCTAssertEqual(mapView.zoomLevel, zoom, accuracy: 1e-6)
    }

    // 94: tipped back around the eye, the centre rises and the picture still draws.
    func testTiltingAroundTheEyeLooksPastTheHorizon() throws {
        try loadMap()
        mapView.maximumPitch = 120
        tilt(80)
        waitUntilFullyRendered()
        let zoom = mapView.zoomLevel
        XCTAssertTrue(mapView.setPitchKeepingEye(110))
        waitUntilFullyRendered()
        XCTAssertEqual(mapView.camera.pitch, 110, accuracy: 0.01)
        XCTAssertEqual(mapView.zoomLevel, zoom, accuracy: 1e-6)
        XCTAssertGreaterThan(mapView.centerAltitude, 0)
        XCTAssertFalse(mapView.setPitchKeepingEye(130), "past maximumPitch nothing moves")
    }

    // 94: from afar the tilt moves the centre across latitudes; tipped back, it is where it was.
    func testTiltingAroundTheEyeAndBackReturnsTheCentre() throws {
        try loadMap()
        mapView.maximumPitch = 120
        tilt(80, distance: 80000)
        waitUntilFullyRendered()
        let altitude = mapView.centerAltitude
        let latitude = mapView.centerCoordinate.latitude
        XCTAssertTrue(mapView.setPitchKeepingEye(120))
        XCTAssertNotEqual(mapView.centerCoordinate.latitude, latitude, accuracy: 1e-4)
        XCTAssertTrue(mapView.setPitchKeepingEye(80))
        XCTAssertEqual(mapView.centerAltitude, altitude, accuracy: 0.5)
        XCTAssertEqual(mapView.centerCoordinate.latitude, latitude, accuracy: 1e-6)
    }

    func testDrawDistanceFogAndClayKeepTheirValuesAndDraw() throws {
        try loadMap()
        XCTAssertEqual(mapView.drawDistance, 0)
        XCTAssertNil(mapView.fogColor)
        XCTAssertNil(mapView.clayColor)

        mapView.drawDistance = 20000
        mapView.fogColor = UIColor(red: 0.8, green: 0.85, blue: 0.9, alpha: 1)
        mapView.fogStartDistance = 5000
        mapView.fogEndDistance = 20000
        mapView.clayColor = UIColor(red: 0.3, green: 0.25, blue: 0.2, alpha: 1)
        tilt(75, distance: 3000)
        waitUntilFullyRendered()

        XCTAssertEqual(mapView.drawDistance, 20000, accuracy: 0.5)
        XCTAssertEqual(mapView.fogStartDistance, 5000, accuracy: 0.5)
        XCTAssertEqual(mapView.fogEndDistance, 20000, accuracy: 0.5)
        assertColor(mapView.fogColor, 0.8, 0.85, 0.9)
        assertColor(mapView.clayColor, 0.3, 0.25, 0.2)

        mapView.fogColor = nil
        mapView.drawDistance = 0
        waitUntilFullyRendered()
        XCTAssertNil(mapView.fogColor)
        XCTAssertEqual(mapView.drawDistance, 0)
    }

    /// 155 under a sky the model's edge stood as a table with walls
    func testPastTheModelTakesItsColourOnlyWhenGivenOne() throws {
        try loadMap()
        XCTAssertNil(mapView.pastModelColor)
        mapView.pastModelColor = UIColor(red: 0.1, green: 0.12, blue: 0.2, alpha: 1)
        tilt(80, distance: 3000)
        waitUntilFullyRendered()
        assertColor(mapView.pastModelColor, 0.1, 0.12, 0.2)
        mapView.pastModelColor = nil
        waitUntilFullyRendered()
        XCTAssertNil(mapView.pastModelColor)
    }

    private func assertColor(_ color: UIColor?, _ red: CGFloat, _ green: CGFloat, _ blue: CGFloat,
                             file: StaticString = #filePath, line: UInt = #line)
    {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        guard let color, color.getRed(&r, green: &g, blue: &b, alpha: &a) else {
            return XCTFail("no colour", file: file, line: line)
        }
        XCTAssertEqual(r, red, accuracy: 0.01, file: file, line: line)
        XCTAssertEqual(g, green, accuracy: 0.01, file: file, line: line)
        XCTAssertEqual(b, blue, accuracy: 0.01, file: file, line: line)
    }
}
