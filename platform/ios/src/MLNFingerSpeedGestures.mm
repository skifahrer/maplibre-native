#import "MLNFingerSpeedGestures.h"

#include <mln/map/finger_speed.hpp>
#include <mln/util/pinch_catch_up.hpp>

#include <cmath>

@implementation MLNMeasuredPanGestureRecognizer {
  mln::FingerSpeed _fingers;
  NSTimeInterval _seen;
  NSUInteger _count;
}

- (void)reset {
  [super reset];
  _fingers.reset();
  _count = 0;
}

- (void)see:(UIEvent *)event {
  NSUInteger count = 0;
  CGPoint sum = CGPointZero;
  for (UITouch *touch in [event touchesForGestureRecognizer:self]) {
    if (touch.phase == UITouchPhaseEnded || touch.phase == UITouchPhaseCancelled) continue;
    CGPoint at = [touch locationInView:self.view];
    sum = CGPointMake(sum.x + at.x, sum.y + at.y);
    ++count;
  }
  _seen = event.timestamp;
  if (count == 0) return;
  // Another finger moves the middle without any of them having moved
  if (count != _count) _fingers.reset();
  _count = count;
  _fingers.add(event.timestamp, {sum.x / count, sum.y / count});
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  [self see:event];
  [super touchesBegan:touches withEvent:event];
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  [self see:event];
  [super touchesMoved:touches withEvent:event];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  [self see:event];
  [super touchesEnded:touches withEvent:event];
}

- (CGPoint)velocityInView:(UIView *)view {
  // A trackpad's scroll has no touches
  if (view != self.view || !_fingers.measures()) return [super velocityInView:view];
  const auto speed = _fingers.whenLifted(_seen);
  return CGPointMake(speed.x, speed.y);
}

@end

@implementation MLNMeasuredPinchGestureRecognizer {
  mln::FingerSpeed _fingers;
  mln::util::PinchCatchUp _catchUp;
  NSTimeInterval _seen;
  double _touched;
  BOOL _recognised;
}

- (void)reset {
  [super reset];
  _fingers.reset();
  _catchUp.reset();
  _touched = 0;
  _recognised = NO;
}

/// How far apart the two fingers are, 0 with any other number of them.
- (double)apart:(UIEvent *)event {
  NSArray<UITouch *> *both = [event touchesForGestureRecognizer:self].allObjects;
  if (both.count != 2) return 0;
  const CGPoint a = [both[0] locationInView:nil];
  const CGPoint b = [both[1] locationInView:nil];
  return std::hypot(a.x - b.x, a.y - b.y);
}

// UIKit counts from where it recognises the pinch, some points after the fingers touched
- (CGFloat)scale {
  return [super scale] * _catchUp.factor();
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  if (!_recognised) _touched = [self apart:event];
  [super touchesBegan:touches withEvent:event];
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  const double apart = [self apart:event];
  if (apart > 0) {
    _seen = event.timestamp;
    _fingers.add(_seen, {std::log(apart), 0});
  } else if ([event touchesForGestureRecognizer:self].count > 2) {
    // With one finger left the speed of both is kept: the system's own is many times too high
    _fingers.reset();
  }
  [super touchesMoved:touches withEvent:event];
  if (_recognised) {
    _catchUp.step(apart);
  } else if (self.state == UIGestureRecognizerStateBegan ||
             self.state == UIGestureRecognizerStateChanged) {
    _recognised = YES;
    _catchUp.begin(_touched * [super scale], apart);
  }
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  // Fingers that rested before they lift have no speed left
  _seen = event.timestamp;
  [super touchesEnded:touches withEvent:event];
}

- (CGFloat)velocity {
  if (!_fingers.measures()) return [super velocity];
  return _fingers.whenLifted(_seen).x * self.scale;
}

@end
