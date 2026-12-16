import MapLibre
import XCTest

/// A pinch recogniser whose state and scale the test writes.
private final class ReplayPinch: UIPinchGestureRecognizer {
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
private final class ReplayTiltDrag: UIPanGestureRecognizer {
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

final class GestureReplayTests: TerrainMapTestCase {
    /// 291 TNV-008M a pinch on a tilted map keeps the ground between the fingers there
    /// and leaves the pitch alone, below and above the old 60° switch.
    func testAPinchKeepsTheGroundBetweenTheFingersAndThePitch() throws {
        try loadMap()
        mapView.maximumPitch = 85
        for pitch: CGFloat in [45, 70] {
            tilt(pitch)
            waitUntilFullyRendered()
            let at = CGPoint(x: mapView.bounds.midX * 0.8, y: mapView.bounds.height * 0.65)
            let before = ground(under: at)
            let perPoint = distance(before, ground(under: CGPoint(x: at.x, y: at.y + 1)))
            let zoom = mapView.zoomLevel

            let gesture = ReplayPinch()
            gesture.at = at
            for (state, scale) in [(UIGestureRecognizer.State.began, 1.0), (.changed, 1.5), (.changed, 2.0),
                                   (.ended, 2.0)]
            {
                gesture.scripted = state
                gesture.scale = scale
                mapView.perform(NSSelectorFromString("handlePinchGesture:"), with: gesture)
            }
            waitUntilFullyRendered()

            XCTAssertGreaterThan(mapView.zoomLevel, zoom + 0.5, "pitch \(pitch): the pinch zoomed in")
            XCTAssertLessThan(distance(before, ground(under: at)), 3 * perPoint + 1, "pitch \(pitch)")
            XCTAssertEqual(mapView.camera.pitch, pitch, accuracy: 0.5, "the pinch tilted, pitch \(pitch)")
        }
    }

    /// 291 TNV-008M a tilt orbits the ground where the fingers landed, up to the pitch asked.
    func testATiltKeepsTheGroundWhereTheFingersLanded() throws {
        try loadMap()
        mapView.maximumPitch = 85
        tilt(30)
        waitUntilFullyRendered()
        let drag = ReplayTiltDrag()
        drag.at = CGPoint(x: mapView.bounds.midX, y: mapView.bounds.height * 0.65)
        let before = ground(under: drag.at)
        let perPoint = distance(before, ground(under: CGPoint(x: drag.at.x, y: drag.at.y + 1)))

        for (step, state) in [UIGestureRecognizer.State.began, .changed, .changed, .changed, .ended].enumerated() {
            drag.scripted = state
            drag.travel = CGFloat(step) * 20
            mapView.perform(NSSelectorFromString("handleTwoFingerDragGesture:"), with: drag)
        }
        waitUntilFullyRendered()

        XCTAssertEqual(mapView.camera.pitch, 60, accuracy: 1, "30° and 60 points up at 0.5° a point")
        XCTAssertLessThan(distance(before, ground(under: drag.at)), 3 * perPoint + 1, "the fingers' ground slid")
    }

    private func ground(under point: CGPoint) -> CLLocationCoordinate2D {
        mapView.convert(point, toCoordinateFrom: mapView)
    }

    private func distance(_ one: CLLocationCoordinate2D, _ other: CLLocationCoordinate2D) -> CLLocationDistance {
        CLLocation(latitude: one.latitude, longitude: one.longitude)
            .distance(from: CLLocation(latitude: other.latitude, longitude: other.longitude))
    }
}
