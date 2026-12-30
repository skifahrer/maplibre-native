import MapLibre
import XCTest

/// 341 hang: a cold start waited 0.45 s for its first map view, a quarter of it for hidden parts.
final class FirstMapTests: XCTestCase {
    private var window: UIWindow!
    private var mapView: MLNMapView!

    override func setUp() {
        super.setUp()
        window = UIWindow(frame: CGRect(x: 0, y: 0, width: 390, height: 844))
        mapView = MLNMapView(frame: window.bounds)
    }

    override func tearDown() {
        window.isHidden = true
        window = nil
        mapView = nil
        super.tearDown()
    }

    func testPartsTurnedOffAreNeverMade() {
        mapView.showsLogoView = false
        mapView.showsAttributionButton = false
        show()
        mapView.contentInset = UIEdgeInsets(top: 10, left: 10, bottom: 10, right: 10)
        mapView.logoViewMargins = CGPoint(x: 20, y: 20)
        mapView.attributionButtonPosition = .topLeft
        window.layoutIfNeeded()
        XCTAssertNil(logo)
        XCTAssertNil(button)
    }

    func testBothPartsShowUnlessTurnedOff() throws {
        XCTAssertNil(logo, "a map outside a window has no part to show")
        show()
        try assertShown()
    }

    func testAPartTurnedOnLaterStandsInItsPlace() throws {
        mapView.showsLogoView = false
        mapView.showsAttributionButton = false
        show()
        mapView.showsAttributionButton = true
        XCTAssertNil(logo, "only the part turned on is made")
        mapView.showsLogoView = true
        window.layoutIfNeeded()
        try assertShown()
        mapView.showsLogoView = false
        XCTAssertEqual(logo?.isHidden, true)
    }

    func testAPartAskedForWhileOffIsHidden() {
        mapView.showsLogoView = false
        mapView.showsAttributionButton = false
        XCTAssertTrue(mapView.logoView.isHidden)
        XCTAssertTrue(mapView.attributionButton.isHidden)
        XCTAssertTrue(mapView.attributionButton === mapView.attributionButton)
        show()
        XCTAssertEqual(button?.isHidden, true)
    }

    /// 341 bug: a part asked for after the map's layout stood at 0, 0 until the next one.
    func testAPartAskedForLateStandsInItsPlaceAtOnce() {
        mapView.showsLogoView = false
        mapView.showsAttributionButton = false
        show()
        let logo = mapView.logoView, button = mapView.attributionButton
        let bottom = mapView.bounds.maxY - mapView.safeAreaInsets.bottom - 8
        XCTAssertEqual(logo.frame.minX, 8, accuracy: 0.01)
        XCTAssertEqual(logo.frame.maxY, bottom, accuracy: 0.01)
        XCTAssertEqual(button.frame.maxX, mapView.bounds.maxX - 8, accuracy: 0.01)
        XCTAssertEqual(button.frame.maxY, bottom, accuracy: 0.01)
        XCTAssertTrue(logo.isHidden && button.isHidden, "asking does not show them")
    }

    func testAPartAskedForLateWithoutAWindowStandsInItsPlaceAtOnce() {
        let host = UIView(frame: window.bounds)
        host.addSubview(mapView)
        host.layoutIfNeeded()
        XCTAssertEqual(mapView.logoView.frame.minX, 8, accuracy: 0.01)
        XCTAssertEqual(mapView.attributionButton.frame.maxX, mapView.bounds.maxX - 8, accuracy: 0.01)
        XCTAssertFalse(mapView.logoView.isHidden || mapView.attributionButton.isHidden)
    }

    func testPreparingIsSafeFromAnyThreadAndMoreThanOnce() {
        DispatchQueue.concurrentPerform(iterations: 4) { _ in MLNMapView.prepareForFirstMap() }
        let first = MLNMapView(frame: window.bounds)
        XCTAssertEqual(first.bounds, window.bounds)
        show()
    }

    private var logo: UIView? {
        mapView.subviews.first { $0.accessibilityLabel == "Mapbox" }
    }

    private var button: UIView? {
        mapView.subviews.first { $0.accessibilityLabel == "About this map" }
    }

    private func show() {
        window.addSubview(mapView)
        window.makeKeyAndVisible()
        window.layoutIfNeeded()
    }

    private func assertShown(line: UInt = #line) throws {
        let logo = try XCTUnwrap(logo, line: line), button = try XCTUnwrap(button, line: line)
        XCTAssertFalse(logo.isHidden, line: line)
        XCTAssertFalse(button.isHidden, line: line)
        XCTAssertLessThan(logo.frame.maxX, mapView.bounds.midX, "bottom left", line: line)
        XCTAssertGreaterThan(logo.frame.minY, mapView.bounds.midY, "bottom left", line: line)
        XCTAssertGreaterThan(button.frame.minX, mapView.bounds.midX, "bottom right", line: line)
        XCTAssertGreaterThan(button.frame.minY, mapView.bounds.midY, "bottom right", line: line)
        XCTAssertGreaterThan(button.frame.width, 0, line: line)
    }
}
