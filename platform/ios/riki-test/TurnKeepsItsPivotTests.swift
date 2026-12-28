import MapLibre
import XCTest

/// A rotation recogniser whose state and angle the test writes.
private final class ScriptedTurn: UIRotationGestureRecognizer {
    var scripted: UIGestureRecognizer.State = .possible
    var at: CGPoint = .zero

    override var state: UIGestureRecognizer.State {
        get { scripted }
        set { scripted = newValue }
    }

    override var numberOfTouches: Int {
        2
    }

    override func location(in _: UIView?) -> CGPoint {
        at
    }
}

final class TurnKeepsItsPivotTests: TerrainMapTestCase {
    /// 286 TNV-005C, 138 and 182 bugs: tilted, a turn swung the camera round ground far off.
    /// Now it turns round the ground between the fingers, at every pitch.
    func testATiltedTurnKeepsTheGroundBetweenTheFingers() throws {
        try loadMap()
        // 286 riki-test maps stop at 60° unless told otherwise
        mapView.maximumPitch = 85
        for pitch: CGFloat in [0, 45, 70, 80] {
            tilt(pitch)
            waitUntilFullyRendered()
            let at = CGPoint(x: mapView.bounds.midX * 0.8, y: mapView.bounds.height * 0.65)
            let before = mapView.convert(at, toCoordinateFrom: mapView)
            let pointBelow = mapView.convert(CGPoint(x: at.x, y: at.y + 1), toCoordinateFrom: mapView)
            let perPoint = distance(before, pointBelow)

            let gesture = ScriptedTurn()
            gesture.at = at
            send(gesture, .began, 0)
            send(gesture, .changed, .pi / 4)
            send(gesture, .changed, .pi / 2)
            send(gesture, .ended, .pi / 2)
            waitUntilFullyRendered()

            let after = mapView.convert(at, toCoordinateFrom: mapView)
            XCTAssertLessThan(distance(before, after), 3 * perPoint + 1, "pitch \(pitch)")
            XCTAssertEqual(mapView.camera.pitch, pitch, accuracy: 0.5, "the turn tilted, pitch \(pitch)")
        }
    }

    /// 333 bug: tilted without terrain, a turn swung the ground round the eye in a wide circle.
    func testATurnWithoutTerrainStaysUnderTheFingers() throws {
        try loadMap(terrain: false)
        for pitch: CGFloat in [0, 8, 45, 60] {
            tilt(pitch)
            waitUntilFullyRendered()
            let at = CGPoint(x: mapView.bounds.midX * 0.8, y: mapView.bounds.height * 0.65)
            let held = mapView.convert(at, toCoordinateFrom: mapView)
            let gesture = ScriptedTurn()
            gesture.at = at
            send(gesture, .began, 0)
            send(gesture, .changed, .pi / 4)
            send(gesture, .changed, .pi / 2)
            send(gesture, .ended, .pi / 2)
            let after = mapView.convert(held, toPointTo: mapView)
            XCTAssertLessThan(hypot(after.x - at.x, after.y - at.y), 2, "pitch \(pitch)")
        }
    }

    /// 286 TNV-005C the switches for the old turn are gone; a turn still turns.
    func testATurnTurns() throws {
        try loadMap()
        tilt(60)
        waitUntilFullyRendered()
        let heading = mapView.camera.heading
        let gesture = ScriptedTurn()
        gesture.at = CGPoint(x: mapView.bounds.midX, y: mapView.bounds.midY)
        send(gesture, .began, 0)
        send(gesture, .changed, .pi / 2)
        send(gesture, .ended, .pi / 2)
        let turned = (mapView.camera.heading - heading + 360).truncatingRemainder(dividingBy: 360)
        XCTAssertEqual(turned, 270, accuracy: 1)
    }

    private func send(_ gesture: ScriptedTurn, _ state: UIGestureRecognizer.State, _ angle: CGFloat) {
        gesture.scripted = state
        gesture.rotation = angle
        mapView.perform(NSSelectorFromString("handleRotateGesture:"), with: gesture)
    }

    private func distance(_ a: CLLocationCoordinate2D, _ b: CLLocationCoordinate2D) -> CLLocationDistance {
        CLLocation(latitude: a.latitude, longitude: a.longitude)
            .distance(from: CLLocation(latitude: b.latitude, longitude: b.longitude))
    }
}
