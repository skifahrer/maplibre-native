import MapLibre
import XCTest

/// Two fingers at one spot whose pinch scale the test writes.
private final class BoundsPinch: UIPinchGestureRecognizer {
    var scripted: UIGestureRecognizer.State = .possible
    var at: CGPoint = .zero

    override var state: UIGestureRecognizer.State {
        get { scripted }
        set { scripted = newValue }
    }

    override var numberOfTouches: Int {
        2
    }

    override var velocity: CGFloat {
        0
    }

    override func location(in _: UIView?) -> CGPoint {
        at
    }
}

/// Two fingers at one spot whose turn the test writes.
private final class BoundsTurn: UIRotationGestureRecognizer {
    var scripted: UIGestureRecognizer.State = .possible
    var at: CGPoint = .zero

    override var state: UIGestureRecognizer.State {
        get { scripted }
        set { scripted = newValue }
    }

    override var numberOfTouches: Int {
        2
    }

    override var velocity: CGFloat {
        0
    }

    override func location(in _: UIView?) -> CGPoint {
        at
    }
}

/// Two level fingers whose travel up the screen the test writes.
private final class BoundsTilt: UIPanGestureRecognizer {
    var scripted: UIGestureRecognizer.State = .possible
    var travel: CGFloat = 0
    var at: CGPoint = .zero

    override var state: UIGestureRecognizer.State {
        get { scripted }
        set { scripted = newValue }
    }

    override var numberOfTouches: Int {
        2
    }

    override func location(ofTouch touchIndex: Int, in _: UIView?) -> CGPoint {
        CGPoint(x: at.x + (touchIndex == 0 ? -80 : 80), y: at.y - travel)
    }

    override func location(in _: UIView?) -> CGPoint {
        CGPoint(x: at.x, y: at.y - travel)
    }

    override func translation(in _: UIView?) -> CGPoint {
        CGPoint(x: 0, y: -travel)
    }
}

/// rikimaps `.planning/3d-gestures.md`, "Done when", replayed through the map view's handlers.
final class GestureBoundsTests: TerrainMapTestCase {
    /// How far the ground under the fingers may slide, in screen pixels.
    static let mostDriftPixels: CGFloat = 2
    /// The map's `eyeClearanceMeters`.
    static let clearance: CLLocationDistance = 10

    /// 295 TNV-008M a pinch keeps the ground between the fingers within 2 px, pitch untouched
    func testAPinchHoldsItsGroundAndPitch() throws {
        try loadMapAsTheAppDoes()
        for pitch: CGFloat in [45, 70, 84] {
            try holdsTheGround(at: pitch, what: "pinch") { at in
                let pinch = BoundsPinch()
                pinch.at = at
                for (state, scale) in [(UIGestureRecognizer.State.began, 1.0), (.changed, 1.5),
                                       (.changed, 2.0), (.ended, 2.0)]
                {
                    pinch.scripted = state
                    pinch.scale = scale
                    mapView.perform(NSSelectorFromString("handlePinchGesture:"), with: pinch)
                }
            }
        }
    }

    /// 295 TNV-008M a twist turns round the ground between the fingers within 2 px
    func testATwistHoldsItsGroundAndPitch() throws {
        try loadMapAsTheAppDoes()
        for pitch: CGFloat in [45, 70, 84] {
            try holdsTheGround(at: pitch, what: "twist") { at in
                let turn = BoundsTurn()
                turn.at = at
                for (state, angle) in [(UIGestureRecognizer.State.began, 0.0), (.changed, Double.pi / 6),
                                       (.changed, Double.pi / 3), (.ended, Double.pi / 3)]
                {
                    turn.scripted = state
                    turn.rotation = angle
                    mapView.perform(NSSelectorFromString("handleRotateGesture:"), with: turn)
                }
            }
        }
    }

    /// 295 TNV-008M a tilt orbits the ground where the fingers landed, within 2 px
    func testATiltHoldsTheGroundWhereTheFingersLanded() throws {
        try loadMapAsTheAppDoes()
        for (from, to): (CGFloat, CGFloat) in [(30, 60), (45, 75)] {
            tilt(from)
            waitUntilFullyRendered()
            let tilt = BoundsTilt()
            tilt.at = CGPoint(x: mapView.bounds.midX, y: mapView.bounds.height * 0.65)
            let before = ground(under: tilt.at)
            let perPixel = metresPerPixel(at: tilt.at)
            let steps = Int((to - from) / 0.5 / 20)
            for step in 0 ... steps + 1 {
                tilt.scripted = step == 0 ? .began : step == steps + 1 ? .ended : .changed
                tilt.travel = CGFloat(min(step, steps)) * 20
                mapView.perform(NSSelectorFromString("handleTwoFingerDragGesture:"), with: tilt)
            }
            waitUntilFullyRendered()

            XCTAssertEqual(mapView.camera.pitch, to, accuracy: 1, "tilt \(from)° → \(to)°")
            let drift = distance(before, ground(under: tilt.at)) / perPixel
            XCTAssertLessThanOrEqual(drift, Self.mostDriftPixels, "tilt \(from)° → \(to)°: \(drift) px")
            assertTheEyeIsClear("tilt \(from)° → \(to)°")
        }
    }

    /// 295 TNV-008M pinching ever closer, tipped, never brings the eye inside the clearance
    func testPinchingInNeverTakesTheEyeIntoTheGround() throws {
        try loadMapAsTheAppDoes()
        tilt(70, distance: 600)
        waitUntilFullyRendered()
        let pinch = BoundsPinch()
        pinch.at = CGPoint(x: mapView.bounds.midX, y: mapView.bounds.height * 0.8)
        for round in 0 ..< 6 {
            for (state, scale) in [(UIGestureRecognizer.State.began, 1.0), (.changed, 2.0), (.ended, 2.0)] {
                pinch.scripted = state
                pinch.scale = scale
                mapView.perform(NSSelectorFromString("handlePinchGesture:"), with: pinch)
                assertTheEyeIsClear("pinch round \(round)")
            }
            waitUntilFullyRendered()
            assertTheEyeIsClear("pinch round \(round), rendered")
        }
    }

    // MARK: - Measures

    /// The app's 3D: tipped up to 85°, the centre riding the ground, so the eye is over it.
    private func loadMapAsTheAppDoes() throws {
        try loadMap()
        mapView.maximumPitch = 85
        mapView.isCenterClampedToGround = true
    }

    private func holdsTheGround(at pitch: CGFloat, what: String, gesture: (CGPoint) -> Void) throws {
        tilt(pitch)
        waitUntilFullyRendered()
        let at = CGPoint(x: mapView.bounds.midX * 0.8, y: mapView.bounds.height * 0.7)
        let before = ground(under: at)
        let perPixel = metresPerPixel(at: at)
        gesture(at)
        waitUntilFullyRendered()
        let drift = distance(before, ground(under: at)) / perPixel
        XCTAssertLessThanOrEqual(drift, Self.mostDriftPixels, "\(what) at \(pitch)°: \(drift) px")
        XCTAssertEqual(mapView.camera.pitch, pitch, accuracy: 0.5, "the \(what) tilted, pitch \(pitch)°")
        assertTheEyeIsClear("\(what) at \(pitch)°")
    }

    /// The ground a pixel spans below `point`, where the screen is steepest.
    private func metresPerPixel(at point: CGPoint) -> CLLocationDistance {
        let pixel = 1 / mapView.contentScaleFactor
        return distance(ground(under: point), ground(under: CGPoint(x: point.x, y: point.y + pixel)))
    }

    /// The eye's height over the drawn ground beneath it, from the centre, pitch and heading.
    private func assertTheEyeIsClear(_ what: String, file: StaticString = #filePath, line: UInt = #line) {
        let camera = mapView.camera
        let pitch = camera.pitch * .pi / 180
        let heading = camera.heading * .pi / 180
        let back = camera.viewingDistance * sin(pitch)
        let centre = camera.centerCoordinate
        let eye = CLLocationCoordinate2D(
            latitude: centre.latitude - back * cos(heading) / 111_320,
            longitude: centre.longitude - back * sin(heading) / (111_320 * cos(centre.latitude * .pi / 180))
        )
        let eyeAltitude = mapView.centerAltitude + camera.viewingDistance * cos(pitch)
        let ground = mapView.terrainElevation(at: eye)?.doubleValue ?? Self.groundHeight
        // A metre of slack for the eye worked out here rather than read from the map.
        XCTAssertGreaterThanOrEqual(eyeAltitude - ground, Self.clearance - 1,
                                    "\(what): the eye is \(eyeAltitude - ground) m over the ground",
                                    file: file, line: line)
    }

    private func ground(under point: CGPoint) -> CLLocationCoordinate2D {
        mapView.convert(point, toCoordinateFrom: mapView)
    }

    private func distance(_ one: CLLocationCoordinate2D, _ other: CLLocationCoordinate2D) -> CLLocationDistance {
        CLLocation(latitude: one.latitude, longitude: one.longitude)
            .distance(from: CLLocation(latitude: other.latitude, longitude: other.longitude))
    }
}
