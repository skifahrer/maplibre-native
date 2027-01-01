#import <MapLibre.h>
#import <XCTest/XCTest.h>
#import <objc/runtime.h>

@interface UITouch (Scripted)
- (void)setWindow:(UIWindow *)window;
- (void)setView:(UIView *)view;
- (void)setPhase:(UITouchPhase)phase;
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
- (NSSet<UITouch *> *)touchesForGestureRecognizer:(UIGestureRecognizer *)gesture {
  return self.fingers;
}
@end

// 366 bug: an iPad zoomed 1.90 times for fingers that went twice as far apart
@interface MLNPinchFromTheTouchTests : XCTestCase
@end

@implementation MLNPinchFromTheTouchTests {
  UIWindow *_window;
  MLNMapView *_map;
  UIPinchGestureRecognizer *_pinch;
  UITouch *_one, *_other;
  MLNScriptedEvent *_event;
  CGFloat _touched, _recognised;
  UIGestureRecognizerState _state;
  NSMutableArray<void (^)(void)> *_restore;
}

- (void)setUp {
  _window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
  _map = [[MLNMapView alloc] initWithFrame:_window.bounds];
  [_window addSubview:_map];
  for (UIGestureRecognizer *gesture in _map.gestureRecognizers) {
    if ([gesture isKindOfClass:UIPinchGestureRecognizer.class]) _pinch = (id)gesture;
  }
  XCTAssertNotNil(_pinch);
  _one = [UITouch new];
  _other = [UITouch new];
  _event = [MLNScriptedEvent new];
  _event.fingers = [NSSet setWithObjects:_one, _other, nil];
  _restore = [NSMutableArray array];
  [self actAsTheSystem];
}

- (void)tearDown {
  for (void (^restore)(void) in _restore) restore();
  _restore = nil;
}

- (CGFloat)apart {
  const CGPoint a = [_one locationInView:nil], b = [_other locationInView:nil];
  return hypot(a.x - b.x, a.y - b.y);
}

// UIKit takes no touches made by a test: what it does with them is played here, 8 points late
- (void)actAsTheSystem {
  __weak MLNPinchFromTheTouchTests *test = self;
  [self replace:@selector(touchesBegan:withEvent:)
           with:^(id pinch, NSSet *touches, UIEvent *event) {
             [test systemSawFingers:YES];
           }];
  [self replace:@selector(touchesMoved:withEvent:)
           with:^(id pinch, NSSet *touches, UIEvent *event) {
             [test systemSawFingers:NO];
           }];
  [self replace:@selector(touchesEnded:withEvent:)
           with:^(id pinch, NSSet *touches, UIEvent *event){
           }];
  [self replace:@selector(state)
           with:^UIGestureRecognizerState(id pinch) {
             return [test systemState];
           }];
  [self replace:@selector(scale)
           with:^CGFloat(id pinch) {
             return [test systemScale];
           }];
}

- (void)replace:(SEL)selector with:(id)block {
  Class pinch = UIPinchGestureRecognizer.class;
  const char *types = method_getTypeEncoding(class_getInstanceMethod(pinch, selector));
  // Its own copy of an inherited method, so that no other gesture is changed
  class_addMethod(pinch, selector, class_getMethodImplementation(pinch, selector), types);
  Method method = class_getInstanceMethod(pinch, selector);
  const IMP before = method_setImplementation(method, imp_implementationWithBlock(block));
  [_restore addObject:^{
    method_setImplementation(method, before);
  }];
}

- (void)systemSawFingers:(BOOL)down {
  if (down) {
    _touched = [self apart];
    _state = UIGestureRecognizerStatePossible;
  } else if (_state != UIGestureRecognizerStatePossible) {
    _state = UIGestureRecognizerStateChanged;
  } else if (fabs([self apart] - _touched) >= 8) {
    _recognised = [self apart];
    _state = UIGestureRecognizerStateBegan;
  }
}

- (UIGestureRecognizerState)systemState {
  return _state;
}

- (CGFloat)systemScale {
  return _state == UIGestureRecognizerStatePossible ? 1 : [self apart] / _recognised;
}

- (NSArray<NSNumber *> *)scalesFrom:(CGFloat)start
                                 to:(CGFloat)end
                            turning:(CGFloat)angle
                                 in:(int)steps {
  const CGPoint middle = CGPointMake(CGRectGetMidX(_window.bounds), CGRectGetMidY(_window.bounds));
  NSMutableArray<NSNumber *> *scales = [NSMutableArray array];
  for (int i = 0; i <= steps; ++i) {
    const CGFloat half = (start + (end - start) * i / steps) / 2;
    const CGFloat turned = angle * i / steps;
    _event.at = 100 + i / 60.0;
    for (UITouch *finger in @[ _one, _other ]) {
      const CGFloat side = finger == _one ? half : -half;
      finger.window = _window;
      finger.view = _map;
      finger.phase = i == 0 ? UITouchPhaseBegan : UITouchPhaseMoved;
      [finger _setLocationInWindow:CGPointMake(middle.x + side * cos(turned),
                                               middle.y + side * sin(turned))
                     resetPrevious:i == 0];
    }
    if (i == 0) {
      [_pinch touchesBegan:_event.fingers withEvent:_event];
    } else {
      [_pinch touchesMoved:_event.fingers withEvent:_event];
    }
    if (_state != UIGestureRecognizerStatePossible) [scales addObject:@(_pinch.scale)];
  }
  return scales;
}

- (void)testFingersTwiceAsFarApartZoomTwice {
  NSArray<NSNumber *> *scales = [self scalesFrom:150 to:300 turning:0 in:60];
  XCTAssertEqualWithAccuracy(scales.lastObject.doubleValue, 2, 0.001);
  XCTAssertEqualWithAccuracy(scales.firstObject.doubleValue, 1, 0.001, @"no jump as it is seen");
  for (NSUInteger i = 1; i < scales.count; ++i) {
    XCTAssertLessThan(scales[i].doubleValue / scales[i - 1].doubleValue, 1.035);
  }
}

- (void)testFingersHalfAsFarApartZoomHalf {
  NSArray<NSNumber *> *scales = [self scalesFrom:300 to:150 turning:0 in:60];
  XCTAssertEqualWithAccuracy(scales.lastObject.doubleValue, 0.5, 0.001);
}

- (void)testAQuickPinchZoomsAsFar {
  NSArray<NSNumber *> *scales = [self scalesFrom:150 to:300 turning:0 in:5];
  XCTAssertEqualWithAccuracy(scales.lastObject.doubleValue, 2, 0.001);
}

- (void)testATurnOfTwoFingersIsNoZoom {
  XCTAssertEqual([self scalesFrom:200 to:200 turning:M_PI_2 in:60].count, 0u);
  XCTAssertEqualWithAccuracy(_pinch.scale, 1, 0.001);
}

- (void)testFingersThatRestedHaveNoSpeedAsTheyLift {
  [self scalesFrom:150 to:300 turning:0 in:15];
  XCTAssertGreaterThan(_pinch.velocity, 2);
  _event.at += 0.5;
  _event.fingers = [NSSet setWithObject:_one];
  [_pinch touchesMoved:_event.fingers withEvent:_event];
  [_pinch touchesEnded:_event.fingers withEvent:_event];
  XCTAssertEqualWithAccuracy(_pinch.velocity, 0, 0.001);
}

@end
