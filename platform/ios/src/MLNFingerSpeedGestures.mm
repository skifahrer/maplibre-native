#import "MLNFingerSpeedGestures.h"

#include <mln/map/finger_speed.hpp>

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
  NSTimeInterval _seen;
}

- (void)reset {
  [super reset];
  _fingers.reset();
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  NSArray<UITouch *> *both = [event touchesForGestureRecognizer:self].allObjects;
  if (both.count == 2) {
    const CGPoint a = [both[0] locationInView:nil];
    const CGPoint b = [both[1] locationInView:nil];
    const double apart = std::hypot(a.x - b.x, a.y - b.y);
    if (apart > 0) {
      _seen = event.timestamp;
      _fingers.add(_seen, {std::log(apart), 0});
    }
  } else {
    _fingers.reset();
  }
  [super touchesMoved:touches withEvent:event];
}

- (CGFloat)velocity {
  if (!_fingers.measures()) return [super velocity];
  return _fingers.whenLifted(_seen).x * self.scale;
}

@end
