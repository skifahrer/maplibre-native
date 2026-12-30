import MapLibre
import XCTest

/// What two scripted fingers report, written by the test.
private struct Pair {
    var state: UIGestureRecognizer.State = .possible
    var count = 2
    var at: CGPoint = .zero
    var speed: CGFloat = 0
}

private final class GlidingPinch: UIPinchGestureRecognizer {
    var pair = Pair()
    override var state: UIGestureRecognizer.State {
        get { pair.state }
        set { pair.state = newValue }
    }

    override var numberOfTouches: Int {
        pair.count
    }

    override var velocity: CGFloat {
        pair.speed
    }

    override func location(in _: UIView?) -> CGPoint {
        pair.at
    }
}

private final class GlidingTurn: UIRotationGestureRecognizer {
    var pair = Pair()
    override var state: UIGestureRecognizer.State {
        get { pair.state }
        set { pair.state = newValue }
    }

    override var numberOfTouches: Int {
        pair.count
    }

    override var velocity: CGFloat {
        pair.speed
    }

    override func location(in _: UIView?) -> CGPoint {
        pair.at
    }
}

/// 340 bug: over terrain a pinch and a turn stopped dead as the fingers lifted.
final class GlideAfterTwoFingersTests: TerrainMapTestCase {
    private var ended = 0
    /// 344 bug: GitHub's Mac drew no frame in time, so the tests make the frames themselves.
    private var now: CFTimeInterval = 100

    private var between: CGPoint {
        CGPoint(x: mapView.bounds.midX, y: mapView.bounds.height * 0.6)
    }

    func mapView(_: MLNMapView, regionDidChangeAnimated _: Bool) {
        ended += 1
    }

    func testAPinchGlidesOnRoundItsGround() throws {
        try loadTilted()
        let ground = mapView.convert(between, toCoordinateFrom: mapView)
        let pinch = pinched(to: 1.3, speed: 2.6)
        let lifted = mapView.zoomLevel
        ended = 0
        send(pinch, .ended, 1.3)
        draw(0.2)
        XCTAssertGreaterThan(mapView.zoomLevel, lifted + 0.15, "it glides on")
        XCTAssertEqual(ended, 0, "the move is not over yet")
        draw(0.8)
        // 2.6 / 1.3 a second is 2.9 doublings a second, for 0.14 s
        XCTAssertEqual(mapView.zoomLevel - lifted, 0.4, accuracy: 0.08)
        XCTAssertEqual(ended, 1, "the end is told once, as it comes to rest")
        let now = mapView.convert(ground, toPointTo: mapView)
        XCTAssertLessThan(hypot(now.x - between.x, now.y - between.y), 4, "round the same ground")
    }

    /// 344 bug: a frame after the glide's end was thrown away, and the map stopped short
    func testAGlideWithLateFramesGoesItsWholeWay() throws {
        try loadTilted()
        let pinch = pinched(to: 1.3, speed: 2.6)
        let zoom = mapView.zoomLevel
        ended = 0
        send(pinch, .ended, 1.3)
        frame(after: 0.1)
        frame(after: 5)
        XCTAssertEqual(mapView.zoomLevel - zoom, 0.404, accuracy: 0.01)
        frame(after: 1)
        XCTAssertEqual(ended, 1)
        let turn = turned(to: 0.5, speed: 2.8)
        let heading = mapView.camera.heading
        send(turn, .ended, 0.5)
        frame(after: 5)
        let further = (heading - mapView.camera.heading + 360).truncatingRemainder(dividingBy: 360)
        XCTAssertEqual(further, 27.6, accuracy: 0.5)
    }

    /// 344
    func testTheScreensOwnFramesDriveTheGlide() throws {
        try loadTilted()
        let pinch = pinched(to: 1.3, speed: 2.6)
        let zoom = mapView.zoomLevel
        let sides = [-20.0, 20].map {
            mapView.convert(CGPoint(x: between.x + $0, y: between.y), toCoordinateFrom: mapView)
        }
        ended = 0
        send(pinch, .ended, 1.3)
        let lifted = CACurrentMediaTime(), start = now
        let clock: @convention(block) () -> CFTimeInterval = { start + CACurrentMediaTime() - lifted }
        mapView.setValue(unsafeBitCast(clock, to: AnyObject.self), forKey: "gestureClock")
        let over = expectation(for: NSPredicate { [unowned self] _, _ in ended == 1 }, evaluatedWith: nil)
        wait(for: [over], timeout: 60)
        // Drawn frames move the centre onto its ground, which changes the zoom but not the view
        let ends = sides.map { mapView.convert($0, toPointTo: mapView) }
        let grown = log2(hypot(ends[1].x - ends[0].x, ends[1].y - ends[0].y) / 40)
        XCTAssertEqual(grown, 0.404, accuracy: 0.03, "the zoom by \(mapView.zoomLevel - zoom)")
    }

    func testATurnGlidesOn() throws {
        try loadTilted()
        let turn = turned(to: 0.5, speed: 2.8)
        let lifted = mapView.camera.heading
        send(turn, .ended, 0.5)
        draw(2)
        let further = (lifted - mapView.camera.heading + 360).truncatingRemainder(dividingBy: 360)
        XCTAssertEqual(further, 27.6, accuracy: 3)
    }

    func testBothLiftedTogetherGlideTogetherInEitherOrder() throws {
        for pinchFirst in [true, false] {
            if mapView == nil {
                try loadTilted()
            }
            let turn = turned(to: 0.5, speed: 2.8), pinch = pinched(to: 1.3, speed: 2.6)
            let zoom = mapView.zoomLevel, heading = mapView.camera.heading
            turn.pair.state = .ended
            pinch.pair.state = .ended
            ended = 0
            for isPinch in [pinchFirst, !pinchFirst] {
                if isPinch {
                    send(pinch, .ended, 1.3)
                } else {
                    send(turn, .ended, 0.5)
                }
            }
            draw(2)
            XCTAssertGreaterThan(mapView.zoomLevel, zoom + 0.2, "zooms on, pinch first \(pinchFirst)")
            XCTAssertGreaterThan(abs(mapView.camera.heading - heading), 10, "turns on, pinch first \(pinchFirst)")
            XCTAssertEqual(ended, 1)
        }
    }

    func testATouchCatchesTheGlide() throws {
        try loadTilted()
        let pinch = pinched(to: 1.3, speed: 2.6)
        let lifted = mapView.zoomLevel
        send(pinch, .ended, 1.3)
        draw(0.05)
        XCTAssertGreaterThan(mapView.zoomLevel, lifted + 0.05, "it was gliding")
        mapView.touchesBegan([], with: nil)
        let caught = mapView.zoomLevel
        draw(0.5)
        XCTAssertEqual(mapView.zoomLevel, caught, accuracy: 0.001)
    }

    func testRestedOrSlowFingersLeaveTheMapWhereItIs() throws {
        try loadTilted()
        let rested = pinched(to: 1.3, speed: 2.6)
        now += 0.2
        assertStays { send(rested, .ended, 1.3) }
        let slow = pinched(to: 1.1, speed: 0.1)
        assertStays { send(slow, .ended, 1.1) }
        let broken = pinched(to: 1.1, speed: .nan)
        assertStays { send(broken, .ended, 1.1) }
        mapView.decelerationRate = MLNMapViewDecelerationRate.immediate.rawValue
        let quick = pinched(to: 1.3, speed: 2.6)
        assertStays { send(quick, .ended, 1.3) }
    }

    private func assertStays(line: UInt = #line, _ lift: () -> Void) {
        let zoom = mapView.zoomLevel
        lift()
        draw(0.3)
        XCTAssertEqual(mapView.zoomLevel, zoom, accuracy: 0.001, line: line)
    }

    private func loadTilted() throws {
        try loadMap()
        tilt(50)
        waitUntilFullyRendered()
        let clock: @convention(block) () -> CFTimeInterval = { [unowned self] in now }
        mapView.setValue(unsafeBitCast(clock, to: AnyObject.self), forKey: "gestureClock")
    }

    /// Sixty frames a second, whatever the machine manages.
    private func draw(_ seconds: TimeInterval) {
        for _ in 0 ..< Int((seconds * 60).rounded()) {
            frame(after: 1 / 60)
        }
    }

    private func frame(after seconds: TimeInterval) {
        now += seconds
        mapView.perform(NSSelectorFromString("stepGestureGlide"))
    }

    private func pinched(to scale: CGFloat, speed: CGFloat) -> GlidingPinch {
        let pinch = GlidingPinch()
        pinch.pair = Pair(at: between, speed: speed)
        send(pinch, .began, 1)
        send(pinch, .changed, scale)
        return pinch
    }

    private func turned(to angle: CGFloat, speed: CGFloat) -> GlidingTurn {
        let turn = GlidingTurn()
        turn.pair = Pair(at: between, speed: speed)
        send(turn, .began, 0)
        send(turn, .changed, angle)
        return turn
    }

    private func send(_ pinch: GlidingPinch, _ state: UIGestureRecognizer.State, _ scale: CGFloat) {
        pinch.pair.state = state
        pinch.scale = scale
        mapView.perform(NSSelectorFromString("handlePinchGesture:"), with: pinch)
    }

    private func send(_ turn: GlidingTurn, _ state: UIGestureRecognizer.State, _ angle: CGFloat) {
        turn.pair.state = state
        turn.rotation = angle
        mapView.perform(NSSelectorFromString("handleRotateGesture:"), with: turn)
    }
}
