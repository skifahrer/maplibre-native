#import <MapLibre.h>
#import <XCTest/XCTest.h>

@interface UITouch (Scripted)
- (void)setWindow:(UIWindow *)window;
- (void)setView:(UIView *)view;
- (void)setPhase:(UITouchPhase)phase;
- (void)setTimestamp:(NSTimeInterval)timestamp;
- (void)_setLocationInWindow:(CGPoint)at resetPrevious:(BOOL)reset;
@end

/// The event of two fingers that the test moves.
@interface MLNScriptedEvent : UIEvent
@property (nonatomic) NSSet<UITouch *> *fingers;
@property (nonatomic) NSTimeInterval at;
@end

@implementation MLNScriptedEvent
- (NSTimeInterval)timestamp {
  return self.at;
}
- (NSSet<UITouch *> *)allTouches {
  return self.fingers;
}
- (NSSet<UITouch *> *)touchesForGestureRecognizer:(UIGestureRecognizer *)gesture {
  return self.fingers;
}
@end

// 366 bug: an iPad zoomed 1.90 times for fingers that went twice as far apart
@interface MLNPinchFromTheTouchTests : XCTestCase
@end

@implementation MLNPinchFromTheTouchTests

- (NSArray<NSNumber *> *)scalesFrom:(CGFloat)start to:(CGFloat)end turning:(CGFloat)angle {
  UIWindow *window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
  MLNMapView *map = [[MLNMapView alloc] initWithFrame:window.bounds];
  [window addSubview:map];
  window.hidden = NO;
  UIPinchGestureRecognizer *pinch = nil;
  for (UIGestureRecognizer *gesture in map.gestureRecognizers) {
    if ([gesture isKindOfClass:UIPinchGestureRecognizer.class]) pinch = (id)gesture;
  }
  XCTAssertNotNil(pinch);

  UITouch *one = [UITouch new], *other = [UITouch new];
  MLNScriptedEvent *event = [MLNScriptedEvent new];
  event.fingers = [NSSet setWithObjects:one, other, nil];
  const CGPoint middle = CGPointMake(CGRectGetMidX(window.bounds), CGRectGetMidY(window.bounds));
  NSMutableArray<NSNumber *> *scales = [NSMutableArray array];
  const int steps = 60;
  for (int i = 0; i <= steps; ++i) {
    const CGFloat half = (start + (end - start) * i / steps) / 2;
    const CGFloat turned = angle * i / steps;
    const CGVector arm = CGVectorMake(half * cos(turned), half * sin(turned));
    event.at = 100 + i / 60.0;
    for (UITouch *finger in @[ one, other ]) {
      const CGFloat side = finger == one ? 1 : -1;
      finger.window = window;
      finger.view = map;
      finger.phase = i == 0 ? UITouchPhaseBegan : UITouchPhaseMoved;
      finger.timestamp = event.at;
      [finger _setLocationInWindow:CGPointMake(middle.x + side * arm.dx, middle.y + side * arm.dy)
                     resetPrevious:i == 0];
    }
    if (i == 0) {
      [pinch touchesBegan:event.fingers withEvent:event];
    } else {
      [pinch touchesMoved:event.fingers withEvent:event];
    }
    const BOOL seen = pinch.state == UIGestureRecognizerStateBegan ||
                      pinch.state == UIGestureRecognizerStateChanged;
    if (seen) [scales addObject:@(pinch.scale)];
  }
  return scales;
}

- (void)testFingersTwiceAsFarApartZoomTwice {
  NSArray<NSNumber *> *scales = [self scalesFrom:150 to:300 turning:0];
  XCTAssertEqualWithAccuracy(scales.lastObject.doubleValue, 2, 0.01);
}

- (void)testFingersHalfAsFarApartZoomHalf {
  NSArray<NSNumber *> *scales = [self scalesFrom:300 to:150 turning:0];
  XCTAssertEqualWithAccuracy(scales.lastObject.doubleValue, 0.5, 0.005);
}

- (void)testNothingJumpsAtTheRecognition {
  NSArray<NSNumber *> *scales = [self scalesFrom:150 to:300 turning:0];
  XCTAssertGreaterThan(scales.count, 20u);
  XCTAssertEqualWithAccuracy(scales.firstObject.doubleValue, 1, 0.02);
  for (NSUInteger i = 1; i < scales.count; ++i) {
    XCTAssertLessThan(scales[i].doubleValue / scales[i - 1].doubleValue, 1.035);
  }
}

- (void)testATurnOfTwoFingersIsNoZoom {
  for (NSNumber *scale in [self scalesFrom:200 to:200 turning:M_PI_2]) {
    XCTAssertEqualWithAccuracy(scale.doubleValue, 1, 0.01);
  }
}

@end
