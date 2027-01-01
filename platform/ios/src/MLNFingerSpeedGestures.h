#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// A pan that tells the finger's own speed as it lifts; the system tells down to half of it.
@interface MLNMeasuredPanGestureRecognizer : UIPanGestureRecognizer
@end

/// A pinch counted from where the fingers touched, that tells their own speed as they lift.
@interface MLNMeasuredPinchGestureRecognizer : UIPinchGestureRecognizer
@end

NS_ASSUME_NONNULL_END
