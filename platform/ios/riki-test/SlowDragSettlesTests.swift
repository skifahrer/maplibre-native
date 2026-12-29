import MapLibre
import XCTest

/// One finger whose travel and speed the test writes.
private final class SlowDrag: UIPanGestureRecognizer {
    var scripted: UIGestureRecognizer.State = .possible
    var at: CGPoint = .zero
    var moved: CGPoint = .zero
    var speed: CGPoint = .zero

    override var state: UIGestureRecognizer.State {
        get { scripted }
        set { scripted = newValue }
    }

    override func location(in _: UIView?) -> CGPoint {
        at
    }

    override func translation(in _: UIView?) -> CGPoint {
        moved
    }

    override func setTranslation(_ translation: CGPoint, in _: UIView?) {
        moved = translation
    }

    override func velocity(in _: UIView?) -> CGPoint {
        speed
    }
}

/// 343 bug: after a slow drag the map stopped dead as the finger lifted.
final class SlowDragSettlesTests: TerrainMapTestCase {
    func testASlowDragSettlesOverTheGround() throws {
        try loadTilted()
        XCTAssertEqual(movedAfterLifting(at: 90), 3.6, accuracy: 1)
    }

    func testAFlickStillGlides() throws {
        try loadTilted()
        XCTAssertGreaterThan(movedAfterLifting(at: 600), 60)
    }

    func testAFingerAtRestLeavesTheMapWhereItIs() throws {
        try loadTilted()
        XCTAssertEqual(movedAfterLifting(at: 5), 0, accuracy: 0.2)
    }

    func testAMapThatMayNotGlideStops() throws {
        try loadTilted()
        mapView.decelerationRate = MLNMapViewDecelerationRate.immediate.rawValue
        XCTAssertEqual(movedAfterLifting(at: 90), 0, accuracy: 0.2)
    }

    private func loadTilted() throws {
        try loadMap()
        tilt(50)
        waitUntilFullyRendered()
    }

    /// How far across the screen the ground under the finger goes on once it lifts.
    private func movedAfterLifting(at speed: CGFloat) -> CGFloat {
        let drag = SlowDrag()
        drag.at = CGPoint(x: mapView.bounds.midX, y: mapView.bounds.height * 0.6)
        send(drag, .began, by: 0)
        for _ in 1 ... 5 {
            send(drag, .changed, by: 4)
        }
        let ground = mapView.convert(drag.at, toCoordinateFrom: mapView)
        drag.speed = CGPoint(x: speed, y: 0)
        send(drag, .ended, by: 0)
        RunLoop.current.run(until: Date(timeIntervalSinceNow: 2))
        return mapView.convert(ground, toPointTo: mapView).x - drag.at.x
    }

    private func send(_ drag: SlowDrag, _ state: UIGestureRecognizer.State, by step: CGFloat) {
        drag.scripted = state
        drag.at.x += step
        drag.moved = CGPoint(x: step, y: 0)
        mapView.perform(NSSelectorFromString("handlePanGesture:"), with: drag)
    }
}
