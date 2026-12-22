import MapLibre
import XCTest

/// What a scripted recogniser reports, written by the test.
private struct Fingers {
    var state: UIGestureRecognizer.State = .possible
    var count = 2
    var at: CGPoint = .zero
}

private final class LiftedTurn: UIRotationGestureRecognizer {
    var fingers = Fingers()

    override var state: UIGestureRecognizer.State {
        get { fingers.state }
        set { fingers.state = newValue }
    }

    override var numberOfTouches: Int {
        fingers.count
    }

    override func location(in _: UIView?) -> CGPoint {
        fingers.at
    }
}

private final class LiftedPinch: UIPinchGestureRecognizer {
    var fingers = Fingers()

    override var state: UIGestureRecognizer.State {
        get { fingers.state }
        set { fingers.state = newValue }
    }

    override var numberOfTouches: Int {
        fingers.count
    }

    override var velocity: CGFloat {
        0
    }

    override func location(in _: UIView?) -> CGPoint {
        fingers.at
    }
}

/// 302 bug: one finger lifts first, the recogniser then reports the other's place, and the map
/// jumped there, the camera dropping as every turn ended.
final class LiftedFingerTests: TerrainMapTestCase {
    private var between: CGPoint {
        CGPoint(x: mapView.bounds.midX, y: mapView.bounds.height * 0.6)
    }

    private var lastDown: CGPoint {
        CGPoint(x: between.x + 85, y: between.y - 115)
    }

    func testATurnStaysAsOneFingerLiftsFirst() throws {
        try loadTilted()
        let turn = LiftedTurn()
        send(turn, .began, 2, between, angle: 0)
        send(turn, .changed, 2, between, angle: .pi / 6)
        let released = mapView.convert(between, toCoordinateFrom: mapView)

        send(turn, .changed, 1, lastDown, angle: .pi / 6)
        assertStays(released, at: between, "one finger lifted")
        send(turn, .ended, 0, lastDown, angle: .pi / 6)
        waitUntilFullyRendered()
        assertStays(released, at: between, "both lifted")
    }

    func testAPinchStaysAsOneFingerLiftsFirst() throws {
        try loadTilted()
        let pinch = LiftedPinch()
        send(pinch, .began, 2, between, scale: 1)
        send(pinch, .changed, 2, between, scale: 1.5)
        let released = mapView.convert(between, toCoordinateFrom: mapView)

        send(pinch, .changed, 1, lastDown, scale: 1.5)
        assertStays(released, at: between, "one finger lifted")
        send(pinch, .ended, 0, lastDown, scale: 1.5)
        waitUntilFullyRendered()
        assertStays(released, at: between, "both lifted")
    }

    func testAFingerPutBackHoldsTheGroundItLandsOn() throws {
        try loadTilted()
        let turn = LiftedTurn()
        send(turn, .began, 2, between, angle: 0)
        send(turn, .changed, 2, between, angle: .pi / 6)
        send(turn, .changed, 1, lastDown, angle: .pi / 6)
        let landed = CGPoint(x: between.x + 60, y: between.y - 40)
        let ground = mapView.convert(landed, toCoordinateFrom: mapView)

        send(turn, .changed, 2, landed, angle: .pi / 6)
        assertStays(ground, at: landed, "the finger is back")
        let heading = mapView.camera.heading
        send(turn, .changed, 2, landed, angle: .pi / 3)
        assertStays(ground, at: landed, "the turn goes on")
        XCTAssertNotEqual(mapView.camera.heading, heading, accuracy: 10, "it still turns")
        send(turn, .ended, 0, landed, angle: .pi / 3)
    }

    func testTwoFingersStillCarryTheGroundAlong() throws {
        try loadTilted()
        let pinch = LiftedPinch()
        let ground = mapView.convert(between, toCoordinateFrom: mapView)
        send(pinch, .began, 2, between, scale: 1)
        let moved = CGPoint(x: between.x + 50, y: between.y + 30)
        send(pinch, .changed, 2, moved, scale: 1)
        assertStays(ground, at: moved, "the ground follows both fingers")
        send(pinch, .ended, 0, moved, scale: 1)
    }

    private func loadTilted() throws {
        try loadMap()
        tilt(60)
        waitUntilFullyRendered()
    }

    private func assertStays(_ ground: CLLocationCoordinate2D, at point: CGPoint, _ when: String,
                             line: UInt = #line)
    {
        let now = mapView.convert(ground, toPointTo: mapView)
        XCTAssertLessThan(hypot(now.x - point.x, now.y - point.y), 3, when, line: line)
    }

    private func send(_ turn: LiftedTurn, _ state: UIGestureRecognizer.State, _ count: Int, _ at: CGPoint,
                      angle: CGFloat)
    {
        turn.fingers = Fingers(state: state, count: count, at: at)
        turn.rotation = angle
        mapView.perform(NSSelectorFromString("handleRotateGesture:"), with: turn)
    }

    private func send(_ pinch: LiftedPinch, _ state: UIGestureRecognizer.State, _ count: Int, _ at: CGPoint,
                      scale: CGFloat)
    {
        pinch.fingers = Fingers(state: state, count: count, at: at)
        pinch.scale = scale
        mapView.perform(NSSelectorFromString("handlePinchGesture:"), with: pinch)
    }
}
