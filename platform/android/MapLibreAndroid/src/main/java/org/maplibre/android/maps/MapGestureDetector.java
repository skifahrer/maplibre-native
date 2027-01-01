package org.maplibre.android.maps;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ValueAnimator;
import android.content.Context;
import android.content.res.Resources;
import android.graphics.PointF;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.Interpolator;
import android.view.animation.LinearInterpolator;
import android.view.animation.PathInterpolator;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import org.maplibre.android.gestures.AndroidGesturesManager;
import org.maplibre.android.gestures.MoveGestureDetector;
import org.maplibre.android.gestures.MultiFingerTapGestureDetector;
import org.maplibre.android.gestures.RotateGestureDetector;
import org.maplibre.android.gestures.ShoveGestureDetector;
import org.maplibre.android.gestures.StandardGestureDetector;
import org.maplibre.android.gestures.StandardScaleGestureDetector;
import org.maplibre.android.R;
import org.maplibre.android.constants.MapLibreConstants;
import org.maplibre.android.log.Logger;
import org.maplibre.android.utils.MathUtils;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArrayList;

import static org.maplibre.android.constants.MapLibreConstants.QUICK_ZOOM_MAX_ZOOM_CHANGE;
import static org.maplibre.android.constants.MapLibreConstants.ZOOM_RATE;
import static org.maplibre.android.maps.MapLibreMap.OnCameraMoveStartedListener.REASON_API_GESTURE;
import static org.maplibre.android.utils.MathUtils.normalize;

/**
 * Manages gestures events on a MapView.
 */
final class MapGestureDetector {
  private static final String TAG = "MapGestureDetector";

  // Doublings and degrees a second below which the fingers meant to stop
  private static final double MINIMUM_ZOOM_GLIDE_SPEED = 0.3;
  private static final double MINIMUM_TURN_GLIDE_SPEED = 15;
  // The last finger of a pinch slips as it lifts, which is no flick
  private static final double MINIMUM_FLING_SPEED_AFTER_TWO_FINGERS = 1000;
  private static final long TAP_ZOOM_DURATION = 700;
  // GestureGlide's restSpeed and just under its flickSpeed, in dp a second: between, a drag settles
  private static final double MINIMUM_SETTLE_SPEED = 12;
  private static final double MAXIMUM_SETTLE_SPEED = 99;

  private final Transform transform;
  private final Projection projection;
  private final UiSettings uiSettings;
  private final AnnotationManager annotationManager;
  private final CameraChangeDispatcher cameraChangeDispatcher;

  // new map touch API
  private final CopyOnWriteArrayList<MapLibreMap.OnMapClickListener> onMapClickListenerList
    = new CopyOnWriteArrayList<>();

  private final CopyOnWriteArrayList<MapLibreMap.OnMapLongClickListener> onMapLongClickListenerList
    = new CopyOnWriteArrayList<>();

  private final CopyOnWriteArrayList<MapLibreMap.OnFlingListener> onFlingListenerList
    = new CopyOnWriteArrayList<>();

  private final CopyOnWriteArrayList<MapLibreMap.OnMoveListener> onMoveListenerList
    = new CopyOnWriteArrayList<>();

  private final CopyOnWriteArrayList<MapLibreMap.OnRotateListener> onRotateListenerList
    = new CopyOnWriteArrayList<>();

  private final CopyOnWriteArrayList<MapLibreMap.OnScaleListener> onScaleListenerList
    = new CopyOnWriteArrayList<>();

  private final CopyOnWriteArrayList<MapLibreMap.OnShoveListener> onShoveListenerList
    = new CopyOnWriteArrayList<>();

  /**
   * User-set focal point.
   */
  @Nullable
  private PointF constantFocalPoint;

  @NonNull
  private PointF doubleTapFocalPoint = new PointF();

  private AndroidGesturesManager gesturesManager;

  private Animator scaleAnimator;
  private Animator rotateAnimator;
  private final List<Animator> scheduledAnimators = new ArrayList<>();

  /**
   * Cancels scheduled velocity animations if user doesn't lift fingers within
   * {@link MapLibreConstants#SCHEDULED_ANIMATION_TIMEOUT}
   */
  @NonNull
  private Handler animationsTimeoutHandler = new Handler(Looper.getMainLooper());

  private boolean doubleTapRegistered;

  private final GestureSpeed zoomSpeed = new GestureSpeed();

  /**
   * How far apart two fingers came down, until their pinch takes it; 0 for any other fingers.
   */
  private double touchedSpan;
  private final GestureSpeed turnSpeed = new GestureSpeed();

  /**
   * Where the ground a pan holds is on the screen, null until the pan has moved.
   */
  @Nullable
  private PointF panFinger;

  /**
   * Where the pivot of a two-finger gesture is on the screen, null without such a gesture.
   */
  @Nullable
  private PointF pivotPixel;
  private int pivotFingers;
  // False without terrain and over the sky, where a gesture goes round the pixel instead
  private boolean pivotOnGround;

  private int runningGlides;
  private boolean touchedByMoreFingers;
  private boolean flung;
  @NonNull
  private PointF panVelocity = new PointF();
  private long touchTime;
  private long panStepTime;

  MapGestureDetector(@Nullable Context context, Transform transform, Projection projection, UiSettings uiSettings,
                     AnnotationManager annotationManager, CameraChangeDispatcher cameraChangeDispatcher) {
    this.annotationManager = annotationManager;
    this.transform = transform;
    this.projection = projection;
    this.uiSettings = uiSettings;
    this.cameraChangeDispatcher = cameraChangeDispatcher;

    // Checking for context != null for testing purposes
    if (context != null) {
      // Initialize gestures manager
      AndroidGesturesManager androidGesturesManager = new AndroidGesturesManager(context);
      initializeGesturesManager(androidGesturesManager, true);

      // Initialize gesture listeners
      initializeGestureListeners(context, true);
    }
  }

  private void initializeGestureListeners(@NonNull Context context, boolean attachDefaultListeners) {
    if (attachDefaultListeners) {
      StandardGestureListener standardGestureListener = new StandardGestureListener(
        context.getResources().getDimension(
          org.maplibre.android.gestures.R.dimen.mapbox_defaultScaleSpanSinceStartThreshold));
      MoveGestureListener moveGestureListener = new MoveGestureListener();
      ScaleGestureListener scaleGestureListener = new ScaleGestureListener(
        context.getResources().getDimension(R.dimen.maplibre_minimum_angled_scale_speed)
      );
      RotateGestureListener rotateGestureListener = new RotateGestureListener(
        context.getResources().getDimension(R.dimen.maplibre_minimum_scale_span_when_rotating),
        context.getResources().getDimension(
          org.maplibre.android.gestures.R.dimen.mapbox_defaultScaleSpanSinceStartThreshold));
      ShoveGestureListener shoveGestureListener = new ShoveGestureListener();
      TapGestureListener tapGestureListener = new TapGestureListener();

      gesturesManager.setStandardGestureListener(standardGestureListener);
      gesturesManager.setMoveGestureListener(moveGestureListener);
      gesturesManager.setStandardScaleGestureListener(scaleGestureListener);
      gesturesManager.setRotateGestureListener(rotateGestureListener);
      gesturesManager.setShoveGestureListener(shoveGestureListener);
      gesturesManager.setMultiFingerTapGestureListener(tapGestureListener);
    }
  }

  private void initializeGesturesManager(@NonNull AndroidGesturesManager androidGesturesManager,
                                         boolean setDefaultMutuallyExclusives) {
    if (setDefaultMutuallyExclusives) {
      Set<Integer> shoveScaleSet = new HashSet<>();
      shoveScaleSet.add(AndroidGesturesManager.GESTURE_TYPE_SHOVE);
      shoveScaleSet.add(AndroidGesturesManager.GESTURE_TYPE_SCALE);

      Set<Integer> shoveRotateSet = new HashSet<>();
      shoveRotateSet.add(AndroidGesturesManager.GESTURE_TYPE_SHOVE);
      shoveRotateSet.add(AndroidGesturesManager.GESTURE_TYPE_ROTATE);

      Set<Integer> ScaleLongPressSet = new HashSet<>();
      ScaleLongPressSet.add(AndroidGesturesManager.GESTURE_TYPE_SCALE);
      ScaleLongPressSet.add(AndroidGesturesManager.GESTURE_TYPE_LONG_PRESS);

      androidGesturesManager.setMutuallyExclusiveGestures(shoveScaleSet, shoveRotateSet, ScaleLongPressSet);
    }

    // If this was 0°, every shove gesture (for tilting the map) would be detected as also a rotate
    androidGesturesManager.getRotateGestureDetector().setAngleThreshold(3f);

    // If this was 0 (the default), a simple tap would also be detected as a move. A (very) small
    // move threshold solves this issue, while not making the map feel "sticky". (See #2792)
    androidGesturesManager.getMoveGestureDetector().setMoveThresholdResource(R.dimen.maplibre_minimum_move_threshold);

    gesturesManager = androidGesturesManager;

  }

  /**
   * Set the gesture focal point.
   * <p>
   * This is the center point used for calculate transformations from gestures, value is
   * overridden if end user provides his own through {@link UiSettings#setFocalPoint(PointF)}.
   * </p>
   *
   * @param focalPoint the center point for gestures
   */
  void setFocalPoint(@Nullable PointF focalPoint) {
    if (focalPoint == null) {
      // resetting focal point,
      if (uiSettings.getFocalPoint() != null) {
        // using user provided one to reset
        focalPoint = uiSettings.getFocalPoint();
      }
    }
    this.constantFocalPoint = focalPoint;
  }

  /**
   * Called when user touches the screen, all positions are absolute.
   * <p>
   * Forwards event to the related gesture detectors.
   * </p>
   *
   * @param motionEvent the MotionEvent
   * @return True if touch event is handled
   */
  boolean onTouchEvent(@Nullable MotionEvent motionEvent) {
    // Framework can return null motion events in edge cases #9432
    if (motionEvent == null) {
      return false;
    }

    // Check and ignore non touch or left clicks
    if ((motionEvent.getButtonState() != 0) && (motionEvent.getButtonState() != MotionEvent.BUTTON_PRIMARY)) {
      return false;
    }

    if (motionEvent.getActionMasked() == MotionEvent.ACTION_DOWN) {
      cancelAnimators();
      touchedByMoreFingers = false;
      flung = false;
      panVelocity.set(0, 0);
      transform.setGestureInProgress(true);
    } else if (motionEvent.getActionMasked() == MotionEvent.ACTION_POINTER_DOWN) {
      touchedByMoreFingers = true;
    }
    if (motionEvent.getActionMasked() != MotionEvent.ACTION_MOVE) {
      touchedSpan = touchedSpan(motionEvent);
    }

    touchTime = motionEvent.getEventTime();
    boolean result = gesturesManager.onTouchEvent(motionEvent);

    switch (motionEvent.getActionMasked()) {
      case MotionEvent.ACTION_POINTER_DOWN:
        doubleTapFinished();
        break;

      case MotionEvent.ACTION_UP:
        doubleTapFinished();
        settleAfterSlowDrag();
        releaseGround();
        transform.setGestureInProgress(false);

        if (!scheduledAnimators.isEmpty()) {
          // Start all awaiting velocity animations
          animationsTimeoutHandler.removeCallbacksAndMessages(null);
          for (Animator animator : scheduledAnimators) {
            animator.start();
          }
          scheduledAnimators.clear();
        }
        break;

      case MotionEvent.ACTION_CANCEL:
        scheduledAnimators.clear();
        releaseGround();
        transform.setGestureInProgress(false);
        doubleTapFinished();
        break;
    }
    releaseGesturePivotOnceGesturesEnd();

    return result;
  }

  private static double touchedSpan(@NonNull MotionEvent event) {
    if (event.getActionMasked() != MotionEvent.ACTION_POINTER_DOWN || event.getPointerCount() != 2) {
      return 0;
    }
    // The scale detector calls twice the distance of two fingers their span
    return 2 * Math.hypot(event.getX(0) - event.getX(1), event.getY(0) - event.getY(1));
  }

  void cancelAnimators() {
    animationsTimeoutHandler.removeCallbacksAndMessages(null);
    scheduledAnimators.clear();

    cancelAnimator(scaleAnimator);
    cancelAnimator(rotateAnimator);
    releaseGesturePivotOnceGesturesEnd();

    dispatchCameraIdle();
  }

  private void panBy(@NonNull PointF finger, float distanceX, float distanceY) {
    if (panFinger == null) {
      holdGround(new PointF(finger.x + distanceX, finger.y + distanceY));
    }
    panFinger.offset(-distanceX, -distanceY);
    panStepTime = touchTime;
    if (!transform.panHoldingGround(panFinger)) {
      transform.moveBy(-distanceX, -distanceY, 0 /*no duration*/);
    }
  }

  /**
   * Stops the map softly where the finger was too slow to fling it.
   */
  private void settleAfterSlowDrag() {
    double speed = Math.hypot(panVelocity.x, panVelocity.y) / uiSettings.getPixelRatio();
    boolean rested = touchTime - panStepTime > GestureSpeed.REST_MS;
    if (panFinger == null || flung || rested || speed < MINIMUM_SETTLE_SPEED || !scheduledAnimators.isEmpty()
      || touchedByMoreFingers || !uiSettings.isFlingVelocityAnimationEnabled()) {
      return;
    }
    double share = Math.min(1, MAXIMUM_SETTLE_SPEED / speed);
    transform.fling(panFinger, panVelocity.x * share, panVelocity.y * share);
  }

  private void holdGround(@NonNull PointF finger) {
    panFinger = finger;
    transform.holdGround(finger);
  }

  private void releaseGround() {
    if (panFinger != null) {
      panFinger = null;
      transform.releaseGround();
    }
  }

  /**
   * Picks what a two-finger gesture goes round as it begins, and keeps it under the fingers.
   */
  @NonNull
  private PointF followGesturePivot(@NonNull PointF pixel, int fingers) {
    boolean picks = pivotPixel == null || fingers != pivotFingers;
    pivotPixel = new PointF(pixel.x, pixel.y);
    if (picks) {
      pivotFingers = fingers;
      pivotOnGround = transform.pickGesturePivot(pivotPixel);
      // The gesture moves the ground from under the pan, which holds it anew afterwards
      releaseGround();
    }
    return pivotPixel;
  }

  private void releaseGesturePivotOnceGesturesEnd() {
    if (pivotPixel != null && runningGlides == 0 && scheduledAnimators.isEmpty()
      && !gesturesManager.getStandardScaleGestureDetector().isInProgress()
      && !gesturesManager.getRotateGestureDetector().isInProgress()
      && !gesturesManager.getShoveGestureDetector().isInProgress()) {
      pivotPixel = null;
      pivotOnGround = false;
      transform.releaseGesturePivot();
    }
  }

  /**
   * A zoom (in doublings) or a turn (in degrees) that goes on at the fingers' speed and fades.
   */
  private Animator createGlide(final boolean turns, final double speed, @NonNull final PointF pixel) {
    final float seconds = (float) transform.getGlideDuration(turns);
    ValueAnimator animator = ValueAnimator.ofFloat(0f, seconds);
    animator.setDuration((long) (seconds * 1000));
    animator.setInterpolator(new LinearInterpolator());

    AnimatorListenerAdapter glide = new GlideListener(turns, speed, pixel);
    animator.addListener(glide);
    animator.addUpdateListener((ValueAnimator.AnimatorUpdateListener) glide);
    return animator;
  }

  private final class GlideListener extends AnimatorListenerAdapter implements ValueAnimator.AnimatorUpdateListener {
    private final boolean turns;
    private final double speed;
    private final PointF pixel;
    private double startBearing;
    private double travelled;

    GlideListener(boolean turns, double speed, @NonNull PointF pixel) {
      this.turns = turns;
      this.speed = speed;
      this.pixel = pixel;
    }

    @Override
    public void onAnimationStart(Animator animation) {
      runningGlides++;
      transform.cancelTransitions();
      cameraChangeDispatcher.onCameraMoveStarted(REASON_API_GESTURE);
      // Still the gesture for the map, so the ground is kept clear of as under the fingers
      transform.setGestureInProgress(true);
      startBearing = transform.getRawBearing();
    }

    @Override
    public void onAnimationUpdate(@NonNull ValueAnimator animation) {
      double reached = transform.getGlideTravelled(turns, speed, (float) animation.getAnimatedValue());
      if (turns) {
        transform.turnAroundGesturePivot(startBearing + reached, pixel);
      } else {
        transform.zoomAroundGesturePivot(reached - travelled, pixel);
      }
      travelled = reached;
    }

    @Override
    public void onAnimationCancel(Animator animation) {
      transform.cancelTransitions();
    }

    @Override
    public void onAnimationEnd(Animator animation) {
      runningGlides--;
      if (runningGlides == 0) {
        transform.setGestureInProgress(false);
        releaseGesturePivotOnceGesturesEnd();
        dispatchCameraIdle();
      }
    }
  }

  private void cancelAnimator(@Nullable Animator animator) {
    if (animator != null && animator.isStarted()) {
      animator.cancel();
    }
  }

  /**
   * Posted on main thread with {@link #animationsTimeoutHandler}. Cancels all scheduled animators if needed.
   */
  @NonNull
  private final Runnable cancelAnimatorsRunnable = new Runnable() {
    @Override
    public void run() {
      cancelAnimators();
    }
  };

  /**
   * Schedules a velocity animator to be executed when user lifts fingers,
   * unless canceled by the {@link #cancelAnimatorsRunnable}.
   *
   * @param animator animator ot be scheduled
   */
  private void scheduleAnimator(Animator animator) {
    scheduledAnimators.add(animator);
    animationsTimeoutHandler.removeCallbacksAndMessages(null);
    animationsTimeoutHandler.postDelayed(cancelAnimatorsRunnable, MapLibreConstants.SCHEDULED_ANIMATION_TIMEOUT);
  }

  /**
   * Called for events that don't fit the other handlers.
   * <p>
   * Examples of such events are mouse scroll events, mouse moves, joystick & trackpad.
   * </p>
   *
   * @param event The MotionEvent occurred
   * @return True is the event is handled
   */
  boolean onGenericMotionEvent(MotionEvent event) {
    // Mouse events
    // if (event.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) { // this is not available before API 18
    if ((event.getSource() & InputDevice.SOURCE_CLASS_POINTER) == InputDevice.SOURCE_CLASS_POINTER) {
      // Choose the action
      switch (event.getActionMasked()) {
        // Mouse scrolls
        case MotionEvent.ACTION_SCROLL:
          if (!uiSettings.isZoomGesturesEnabled()) {
            return false;
          }

          // Cancel any animation
          transform.cancelTransitions();

          // Get the vertical scroll amount, one click = 1
          float scrollDist = event.getAxisValue(MotionEvent.AXIS_VSCROLL);

          // Scale the map by the appropriate power of two factor
          transform.zoomBy(scrollDist, new PointF(event.getX(), event.getY()));

          return true;

        default:
          // We are not interested in this event
          return false;
      }
    }

    // We are not interested in this event
    return false;
  }

  private final class StandardGestureListener extends StandardGestureDetector.SimpleStandardOnGestureListener {
    private final float doubleTapMovementThreshold;

    StandardGestureListener(float doubleTapMovementThreshold) {
      this.doubleTapMovementThreshold = doubleTapMovementThreshold;
    }

    @Override
    public boolean onDown(MotionEvent motionEvent) {
      return true;
    }

    @Override
    public boolean onSingleTapUp(MotionEvent motionEvent) {
      transform.cancelTransitions();
      return true;
    }

    @Override
    public boolean onSingleTapConfirmed(MotionEvent motionEvent) {
      PointF tapPoint = new PointF(motionEvent.getX(), motionEvent.getY());
      boolean tapHandled = annotationManager.onTap(tapPoint);

      if (!tapHandled) {
        if (uiSettings.isDeselectMarkersOnTap()) {
          // deselect any selected marker
          annotationManager.deselectMarkers();
        }

        notifyOnMapClickListeners(tapPoint);
      }

      return true;
    }

    @Override
    public boolean onDoubleTapEvent(MotionEvent motionEvent) {
      int action = motionEvent.getActionMasked();
      if (action == MotionEvent.ACTION_DOWN) {
        doubleTapFocalPoint = new PointF(motionEvent.getX(), motionEvent.getY());
        doubleTapStarted();
      }

      if (motionEvent.getActionMasked() == MotionEvent.ACTION_UP) {
        float diffX = Math.abs(motionEvent.getX() - doubleTapFocalPoint.x);
        float diffY = Math.abs(motionEvent.getY() - doubleTapFocalPoint.y);
        if (diffX > doubleTapMovementThreshold || diffY > doubleTapMovementThreshold) {
          // Ignore double-tap event because we've started the quick-zoom. See #14013.
          return false;
        }

        if (!uiSettings.isZoomGesturesEnabled() || !uiSettings.isDoubleTapGesturesEnabled()) {
          return false;
        }

        // Single finger double tap
        if (constantFocalPoint != null) {
          // User provided focal point
          doubleTapFocalPoint = constantFocalPoint;
        }

        zoomInAnimated(doubleTapFocalPoint, false);

        return true;
      }

      return super.onDoubleTapEvent(motionEvent);
    }

    @Override
    public void onLongPress(MotionEvent motionEvent) {
      PointF longClickPoint = new PointF(motionEvent.getX(), motionEvent.getY());
      notifyOnMapLongClickListeners(longClickPoint);
    }

    @Override
    public boolean onFling(MotionEvent e1, MotionEvent e2, float velocityX, float velocityY) {
      if (!uiSettings.isScrollGesturesEnabled()) {
        // don't allow a fling if scroll is disabled
        return false;
      }

      if (!uiSettings.isFlingVelocityAnimationEnabled()) {
        return false;
      }

      if (!scheduledAnimators.isEmpty()) {
        // the zoom or the turn glides on instead
        return false;
      }

      float screenDensity = uiSettings.getPixelRatio();

      // calculate velocity vector for xy dimensions, independent from screen size
      double velocityXY = Math.hypot(velocityX / screenDensity, velocityY / screenDensity);
      if (velocityXY < uiSettings.getFlingThreshold()
        || (touchedByMoreFingers && velocityXY < MINIMUM_FLING_SPEED_AFTER_TWO_FINGERS)) {
        // ignore short flings, these can occur when other gestures just have finished executing
        return false;
      }

      if (!uiSettings.isHorizontalScrollGesturesEnabled()) {
        // determine if angle of fling is valid for performing a vertical fling
        double angle = Math.abs(Math.toDegrees(Math.atan(velocityX / velocityY)));
        if (angle > MapLibreConstants.ANGLE_THRESHOLD_IGNORE_VERTICAL_FLING) {
          return false;
        }
        velocityX = 0;
      }

      transform.cancelTransitions();
      notifyOnFlingListeners();
      cameraChangeDispatcher.onCameraMoveStarted(REASON_API_GESTURE);

      if (panFinger == null) {
        holdGround(new PointF(e2.getX(), e2.getY()));
      }
      if (!transform.fling(panFinger, velocityX, velocityY)) {
        dispatchCameraIdle();
        return false;
      }
      flung = true;
      return true;
    }
  }

  private void doubleTapStarted() {
    // disable the move detector in preparation for the quickzoom,
    // so that we don't move the map's center slightly before the quickzoom is started (see #14227)
    gesturesManager.getMoveGestureDetector().setEnabled(false);
    doubleTapRegistered = true;
  }

  private void doubleTapFinished() {
    if (doubleTapRegistered) {
      // re-enable the move detector in case of double tap
      gesturesManager.getMoveGestureDetector().setEnabled(true);
      doubleTapRegistered = false;
    }
  }

  private final class MoveGestureListener extends MoveGestureDetector.SimpleOnMoveGestureListener {
    @Override
    public boolean onMoveBegin(@NonNull MoveGestureDetector detector) {
      if (!uiSettings.isScrollGesturesEnabled()) {
        return false;
      }

      cancelTransitionsIfRequired();
      // With terrain, drag the ground being looked at, not a sea-level plane under it.
      transform.anchorCenterOnTerrain();
      notifyOnMoveBeginListeners(detector);
      return true;
    }

    @Override
    public boolean onMove(@NonNull MoveGestureDetector detector, float distanceX, float distanceY) {
      if (Float.isNaN(distanceX) || Float.isNaN(distanceY)) {
        Logger.e(TAG, String.format("Could not call onMove with parameters %s,%s", distanceX, distanceY));
      } else if (distanceX != 0 || distanceY != 0) {  // first move event is often delivered with no displacement
        // dispatching camera start event only when the movement actually occurred
        cameraChangeDispatcher.onCameraMoveStarted(CameraChangeDispatcher.REASON_API_GESTURE);

        // Disable scrolling horizontal if not allowed
        if (!uiSettings.isHorizontalScrollGesturesEnabled()) {
          distanceX = 0;
        }

        // A pivot on the ground follows the fingers by itself
        if (!pivotOnGround) {
          panBy(detector.getFocalPoint(), distanceX, distanceY);
        }

        notifyOnMoveListeners(detector);
      }
      return true;
    }

    @Override
    public void onMoveEnd(@NonNull MoveGestureDetector detector, float velocityX, float velocityY) {
      panVelocity.set(uiSettings.isHorizontalScrollGesturesEnabled() ? velocityX : 0, velocityY);
      dispatchCameraIdle();
      notifyOnMoveEndListeners(detector);
    }
  }

  private final class ScaleGestureListener extends StandardScaleGestureDetector.SimpleStandardOnScaleGestureListener {

    private final float minimumAngledGestureSpeed;
    private boolean quickZoom;
    private double screenHeight;
    private double startZoom;
    private final PinchCatchUp catchUp = new PinchCatchUp();

    ScaleGestureListener(float minimumAngledGestureSpeed) {
      this.minimumAngledGestureSpeed = minimumAngledGestureSpeed;
    }

    @Override
    public boolean onScaleBegin(@NonNull StandardScaleGestureDetector detector) {
      quickZoom = detector.getPointersCount() == 1;

      if (!uiSettings.isZoomGesturesEnabled()) {
        return false;
      }

      if (quickZoom) {
        if (!uiSettings.isQuickZoomGesturesEnabled()) {
          return false;
        }
        // re-try disabling the move detector in case double tap has been interrupted before quickzoom started
        gesturesManager.getMoveGestureDetector().setEnabled(false);
      } else {
        if (detector.getPreviousSpan() > 0) {
          float currSpan = detector.getCurrentSpan();
          float prevSpan = detector.getPreviousSpan();
          double currTime = detector.getCurrentEvent().getEventTime();
          double prevTime = detector.getPreviousEvent().getEventTime();
          if (currTime == prevTime) {
            return false;
          }
          double speed = Math.abs(currSpan - prevSpan) / (currTime - prevTime);
          if (!gesturesManager.getRotateGestureDetector().isInProgress()) {
            float rotationDeltaSinceLast = gesturesManager.getRotateGestureDetector().getDeltaSinceLast();
            if (Math.abs(rotationDeltaSinceLast) > 0.4 && speed < minimumAngledGestureSpeed) {
              // do not scale in case we're preferring to start rotation
              return false;
            }

            if (uiSettings.isDisableRotateWhenScaling()) {
              // disable rotate gesture when scale is detected first
              gesturesManager.getRotateGestureDetector().setEnabled(false);
            }
          }
        } else {
          return false;
        }
      }

      cancelTransitionsIfRequired();
      // With terrain, turn round the ground being looked at, not a sea-level point behind it.
      // Before startZoom is read: anchoring changes the zoom (the view stays the same).
      transform.anchorCenterOnTerrain();

      screenHeight = Resources.getSystem().getDisplayMetrics().heightPixels;
      startZoom = transform.getRawZoom();
      zoomSpeed.reset();
      catchUp.reset();
      if (!quickZoom) {
        // The detector's own start span is of the first movement, not of the touch
        catchUp.begin(touchedSpan, detector.getCurrentSpan());
        touchedSpan = 0;
        followGesturePivot(getScaleFocalPoint(detector), detector.getPointersCount());
      }

      notifyOnScaleBeginListeners(detector);

      return true;
    }

    @Override
    public boolean onScale(@NonNull StandardScaleGestureDetector detector) {
      // dispatching camera start event only when the movement actually occurred
      cameraChangeDispatcher.onCameraMoveStarted(CameraChangeDispatcher.REASON_API_GESTURE);

      PointF focalPoint = getScaleFocalPoint(detector);
      if (quickZoom) {
        double pixelDeltaChange = Math.abs(detector.getCurrentEvent().getY() - doubleTapFocalPoint.y);
        boolean zoomedOut = detector.getCurrentEvent().getY() < doubleTapFocalPoint.y;

        // normalize the pixel delta change, ranging from 0 to screen height, to a constant zoom change range
        double normalizedDeltaChange = normalize(pixelDeltaChange, 0, screenHeight, 0, QUICK_ZOOM_MAX_ZOOM_CHANGE);

        // calculate target zoom and adjust for a multiplier
        double targetZoom = (zoomedOut ? startZoom - normalizedDeltaChange : startZoom + normalizedDeltaChange);
        targetZoom *= uiSettings.getZoomRate();

        zoomSpeed.add(detector.getCurrentEvent().getEventTime(), targetZoom - transform.getRawZoom());
        transform.setZoom(targetZoom, focalPoint);
      } else {
        double rate = ZOOM_RATE * uiSettings.getZoomRate() / Math.log(Math.PI / 2);
        zoomSpeed.add(detector.getCurrentEvent().getEventTime(), Math.log(detector.getScaleFactor()) * rate);
        double zoomBy = Math.log(detector.getScaleFactor() * catchUp.step(detector.getCurrentSpan())) * rate;
        transform.zoomAroundGesturePivot(zoomBy, followGesturePivot(focalPoint, detector.getPointersCount()));
      }

      notifyOnScaleListeners(detector);

      return true;
    }

    @Override
    public void onScaleEnd(@NonNull StandardScaleGestureDetector detector, float velocityX, float velocityY) {
      if (quickZoom) {
        // re-enabled the move detector if the quickzoom happened
        gesturesManager.getMoveGestureDetector().setEnabled(true);
      } else {
        // re-enable rotation in case it's been disabled
        gesturesManager.getRotateGestureDetector().setEnabled(true);
      }

      notifyOnScaleEndListeners(detector);

      double speed = zoomSpeed.perSecond(detector.getCurrentEvent().getEventTime());
      if (!uiSettings.isScaleVelocityAnimationEnabled() || Math.abs(speed) < MINIMUM_ZOOM_GLIDE_SPEED) {
        // notifying listeners that camera is idle only if there is no follow-up animation
        dispatchCameraIdle();
        return;
      }

      // Once a finger lifts the focal point jumps to the other
      PointF focalPoint = quickZoom || pivotPixel == null ? getScaleFocalPoint(detector) : pivotPixel;
      scaleAnimator = createGlide(false, speed, focalPoint);
      scheduleAnimator(scaleAnimator);
    }

    @NonNull
    private PointF getScaleFocalPoint(@NonNull StandardScaleGestureDetector detector) {
      if (constantFocalPoint != null) {
        // around user provided focal point
        return constantFocalPoint;
      } else if (quickZoom) {
        // around center
        return new PointF(uiSettings.getWidth() / 2, uiSettings.getHeight() / 2);
      } else {
        // around gesture
        return detector.getFocalPoint();
      }
    }
  }

  private final class RotateGestureListener extends RotateGestureDetector.SimpleOnRotateGestureListener {
    private final float minimumScaleSpanWhenRotating;
    private final float defaultSpanSinceStartThreshold;

    RotateGestureListener(float minimumScaleSpanWhenRotating, float defaultSpanSinceStartThreshold) {
      this.minimumScaleSpanWhenRotating = minimumScaleSpanWhenRotating;
      this.defaultSpanSinceStartThreshold = defaultSpanSinceStartThreshold;
    }

    @Override
    public boolean onRotateBegin(@NonNull RotateGestureDetector detector) {
      if (!uiSettings.isRotateGesturesEnabled()) {
        return false;
      }

      float deltaSinceLast = Math.abs(detector.getDeltaSinceLast());
      double currTime = detector.getCurrentEvent().getEventTime();
      double prevTime = detector.getPreviousEvent().getEventTime();
      if (currTime == prevTime) {
        return false;
      }
      double speed = deltaSinceLast / (currTime - prevTime);
      float deltaSinceStart = Math.abs(detector.getDeltaSinceStart());

      // adjust the responsiveness of a rotation gesture - the higher the speed, the bigger the threshold
      if (speed < 0.04
        || (speed > 0.07 && deltaSinceStart < 5)
        || (speed > 0.15 && deltaSinceStart < 7)
        || (speed > 0.5 && deltaSinceStart < 15)
      ) {
        return false;
      }

      if (uiSettings.isIncreaseScaleThresholdWhenRotating()) {
        // when rotation starts, interrupting scale and increasing the threshold
        // to make rotation without scaling easier
        gesturesManager.getStandardScaleGestureDetector().setSpanSinceStartThreshold(minimumScaleSpanWhenRotating);
        gesturesManager.getStandardScaleGestureDetector().interrupt();
      }

      cancelTransitionsIfRequired();
      // With terrain, turn round the ground being looked at, not a sea-level point behind it.
      transform.anchorCenterOnTerrain();

      turnSpeed.reset();
      followGesturePivot(getRotateFocalPoint(detector), detector.getPointersCount());

      notifyOnRotateBeginListeners(detector);

      return true;
    }

    @Override
    public boolean onRotate(@NonNull RotateGestureDetector detector, float rotationDegreesSinceLast,
                            float rotationDegreesSinceFirst) {
      // dispatching camera start event only when the movement actually occurred
      cameraChangeDispatcher.onCameraMoveStarted(CameraChangeDispatcher.REASON_API_GESTURE);

      // Calculate map bearing value
      double bearing = transform.getRawBearing() + rotationDegreesSinceLast;

      // Rotate the map
      turnSpeed.add(detector.getCurrentEvent().getEventTime(), rotationDegreesSinceLast);
      transform.turnAroundGesturePivot(
        bearing, followGesturePivot(getRotateFocalPoint(detector), detector.getPointersCount()));

      notifyOnRotateListeners(detector);

      return true;
    }

    @Override
    public void onRotateEnd(@NonNull RotateGestureDetector detector, float velocityX,
                            float velocityY, float angularVelocity) {
      if (uiSettings.isIncreaseScaleThresholdWhenRotating()) {
        // resetting default scale threshold values
        gesturesManager.getStandardScaleGestureDetector().setSpanSinceStartThreshold(defaultSpanSinceStartThreshold);
      }

      notifyOnRotateEndListeners(detector);

      double speed = turnSpeed.perSecond(detector.getCurrentEvent().getEventTime());
      if (!uiSettings.isRotateVelocityAnimationEnabled() || Math.abs(speed) < MINIMUM_TURN_GLIDE_SPEED) {
        // notifying listeners that camera is idle only if there is no follow-up animation
        dispatchCameraIdle();
        return;
      }

      rotateAnimator = createGlide(true, speed, pivotPixel == null ? getRotateFocalPoint(detector) : pivotPixel);
      scheduleAnimator(rotateAnimator);
    }

    @NonNull
    private PointF getRotateFocalPoint(@NonNull RotateGestureDetector detector) {
      if (constantFocalPoint != null) {
        // User provided focal point
        return constantFocalPoint;
      } else {
        // around gesture
        return detector.getFocalPoint();
      }
    }
  }

  private final class ShoveGestureListener extends ShoveGestureDetector.SimpleOnShoveGestureListener {
    @Override
    public boolean onShoveBegin(@NonNull ShoveGestureDetector detector) {
      if (!uiSettings.isTiltGesturesEnabled()) {
        return false;
      }

      cancelTransitionsIfRequired();
      // With terrain, tilt round the ground being looked at, not a sea-level point behind it.
      transform.anchorCenterOnTerrain();

      followGesturePivot(
        constantFocalPoint != null ? constantFocalPoint : detector.getFocalPoint(), detector.getPointersCount());

      // disabling move gesture during shove
      gesturesManager.getMoveGestureDetector().setEnabled(false);

      notifyOnShoveBeginListeners(detector);

      return true;
    }

    @Override
    public boolean onShove(@NonNull ShoveGestureDetector detector,
                           float deltaPixelsSinceLast, float deltaPixelsSinceStart) {
      // dispatching camera start event only when the movement actually occurred
      cameraChangeDispatcher.onCameraMoveStarted(CameraChangeDispatcher.REASON_API_GESTURE);

      // Get tilt value (scale and clamp to the map's pitch bounds, so a raised
      // maxPitchPreference — e.g. for 3D terrain — is reachable by gesture)
      double pitch = transform.getTilt();
      pitch -= MapLibreConstants.SHOVE_PIXEL_CHANGE_FACTOR * deltaPixelsSinceLast;
      pitch = MathUtils.clamp(pitch, transform.getMinPitch(), transform.getMaxPitch());

      // Tilt the map
      if (pivotPixel == null) {
        transform.setTilt(pitch);
      } else {
        transform.pitchAroundGesturePivot(pitch, pivotPixel);
      }

      notifyOnShoveListeners(detector);

      return true;
    }

    @Override
    public void onShoveEnd(@NonNull ShoveGestureDetector detector, float velocityX, float velocityY) {
      dispatchCameraIdle();

      // re-enabling move gesture
      gesturesManager.getMoveGestureDetector().setEnabled(true);

      notifyOnShoveEndListeners(detector);
    }
  }

  private final class TapGestureListener implements MultiFingerTapGestureDetector.OnMultiFingerTapGestureListener {
    @Override
    public boolean onMultiFingerTap(@NonNull MultiFingerTapGestureDetector detector, int pointersCount) {
      if (!uiSettings.isZoomGesturesEnabled() || pointersCount != 2) {
        return false;
      }

      transform.cancelTransitions();
      cameraChangeDispatcher.onCameraMoveStarted(REASON_API_GESTURE);

      PointF zoomFocalPoint;
      // Single finger double tap
      if (constantFocalPoint != null) {
        // User provided focal point
        zoomFocalPoint = constantFocalPoint;
      } else {
        // Zoom in on gesture
        zoomFocalPoint = detector.getFocalPoint();
      }

      zoomOutAnimated(zoomFocalPoint, false);

      return true;
    }
  }

  private Animator createScaleAnimator(double currentZoom, double zoomAddition,
                                       @NonNull final PointF animationFocalPoint, long animationTime,
                                       @NonNull Interpolator interpolator) {
    ValueAnimator animator = ValueAnimator.ofFloat((float) currentZoom, (float) (currentZoom + zoomAddition));
    animator.setDuration(animationTime);
    animator.setInterpolator(interpolator);
    animator.addUpdateListener(new ValueAnimator.AnimatorUpdateListener() {

      @Override
      public void onAnimationUpdate(@NonNull ValueAnimator animation) {
        transform.setZoom((Float) animation.getAnimatedValue(), animationFocalPoint);
      }
    });

    animator.addListener(new AnimatorListenerAdapter() {

      @Override
      public void onAnimationStart(Animator animation) {
        transform.cancelTransitions();
        cameraChangeDispatcher.onCameraMoveStarted(REASON_API_GESTURE);
      }

      @Override
      public void onAnimationCancel(Animator animation) {
        transform.cancelTransitions();
      }

      @Override
      public void onAnimationEnd(Animator animation) {
        dispatchCameraIdle();
      }
    });
    return animator;
  }

  /**
   * Zoom in by 1.
   *
   * @param zoomFocalPoint focal point of zoom animation
   * @param runImmediately if true, animation will be started right away, otherwise it will wait until
   *                       {@link MotionEvent#ACTION_UP} is registered.
   */
  void zoomInAnimated(@NonNull PointF zoomFocalPoint, boolean runImmediately) {
    zoomAnimated(true, zoomFocalPoint, runImmediately);
  }

  /**
   * Zoom out by 1.
   *
   * @param zoomFocalPoint focal point of zoom animation
   * @param runImmediately if true, animation will be started right away, otherwise it will wait until
   *                       {@link MotionEvent#ACTION_UP} is registered.
   */
  void zoomOutAnimated(@NonNull PointF zoomFocalPoint, boolean runImmediately) {
    zoomAnimated(false, zoomFocalPoint, runImmediately);
  }

  private void zoomAnimated(boolean zoomIn, @NonNull PointF zoomFocalPoint, boolean runImmediately) {
    //canceling here as well, because when using a button it will not be canceled automatically by onDown()
    cancelAnimator(scaleAnimator);

    double currentZoom = transform.getRawZoom();
    scaleAnimator = createScaleAnimator(
      currentZoom,
      zoomIn ? 1 : -1,
      zoomFocalPoint,
      runImmediately ? MapLibreConstants.ANIMATION_DURATION : TAP_ZOOM_DURATION,
      runImmediately ? new DecelerateInterpolator() : new PathInterpolator(0.25f, 0.46f, 0.45f, 0.94f));
    if (runImmediately) {
      scaleAnimator.start();
    } else {
      scheduleAnimator(scaleAnimator);
    }
  }

  private void dispatchCameraIdle() {
    // we need to dispatch camera idle callback only if there is no other gestures in progress
    if (noGesturesInProgress()) {
      // invalidate the camera position, so that it's valid when fetched from the #onIdle event
      // and doesn't rely on the last frame being rendered
      transform.invalidateCameraPosition();
      cameraChangeDispatcher.onCameraIdle();
    }
  }

  private void cancelTransitionsIfRequired() {
    // we need to cancel core transitions only if there is no started gesture yet
    if (noGesturesInProgress()) {
      transform.cancelTransitions();
    }
  }

  private boolean noGesturesInProgress() {
    return (!uiSettings.isScrollGesturesEnabled() || !gesturesManager.getMoveGestureDetector().isInProgress())
      && (!uiSettings.isZoomGesturesEnabled() || !gesturesManager.getStandardScaleGestureDetector().isInProgress())
      && (!uiSettings.isRotateGesturesEnabled() || !gesturesManager.getRotateGestureDetector().isInProgress())
      && (!uiSettings.isTiltGesturesEnabled() || !gesturesManager.getShoveGestureDetector().isInProgress());
  }

  void notifyOnMapClickListeners(@NonNull PointF tapPoint) {
    for (MapLibreMap.OnMapClickListener listener : onMapClickListenerList) {
      if (listener.onMapClick(projection.fromScreenLocation(tapPoint))) {
        return;
      }
    }
  }

  void notifyOnMapLongClickListeners(@NonNull PointF longClickPoint) {
    for (MapLibreMap.OnMapLongClickListener listener : onMapLongClickListenerList) {
      if (listener.onMapLongClick(projection.fromScreenLocation(longClickPoint))) {
        return;
      }
    }
  }

  void notifyOnFlingListeners() {
    for (MapLibreMap.OnFlingListener listener : onFlingListenerList) {
      listener.onFling();
    }
  }

  void notifyOnMoveBeginListeners(@NonNull MoveGestureDetector detector) {
    for (MapLibreMap.OnMoveListener listener : onMoveListenerList) {
      listener.onMoveBegin(detector);
    }
  }

  void notifyOnMoveListeners(@NonNull MoveGestureDetector detector) {
    for (MapLibreMap.OnMoveListener listener : onMoveListenerList) {
      listener.onMove(detector);
    }
  }

  void notifyOnMoveEndListeners(@NonNull MoveGestureDetector detector) {
    for (MapLibreMap.OnMoveListener listener : onMoveListenerList) {
      listener.onMoveEnd(detector);
    }
  }

  void notifyOnRotateBeginListeners(@NonNull RotateGestureDetector detector) {
    for (MapLibreMap.OnRotateListener listener : onRotateListenerList) {
      listener.onRotateBegin(detector);
    }
  }

  void notifyOnRotateListeners(@NonNull RotateGestureDetector detector) {
    for (MapLibreMap.OnRotateListener listener : onRotateListenerList) {
      listener.onRotate(detector);
    }
  }

  void notifyOnRotateEndListeners(@NonNull RotateGestureDetector detector) {
    for (MapLibreMap.OnRotateListener listener : onRotateListenerList) {
      listener.onRotateEnd(detector);
    }
  }

  void notifyOnScaleBeginListeners(@NonNull StandardScaleGestureDetector detector) {
    for (MapLibreMap.OnScaleListener listener : onScaleListenerList) {
      listener.onScaleBegin(detector);
    }
  }

  void notifyOnScaleListeners(@NonNull StandardScaleGestureDetector detector) {
    for (MapLibreMap.OnScaleListener listener : onScaleListenerList) {
      listener.onScale(detector);
    }
  }

  void notifyOnScaleEndListeners(@NonNull StandardScaleGestureDetector detector) {
    for (MapLibreMap.OnScaleListener listener : onScaleListenerList) {
      listener.onScaleEnd(detector);
    }
  }

  void notifyOnShoveBeginListeners(@NonNull ShoveGestureDetector detector) {
    for (MapLibreMap.OnShoveListener listener : onShoveListenerList) {
      listener.onShoveBegin(detector);
    }
  }

  void notifyOnShoveListeners(@NonNull ShoveGestureDetector detector) {
    for (MapLibreMap.OnShoveListener listener : onShoveListenerList) {
      listener.onShove(detector);
    }
  }

  void notifyOnShoveEndListeners(@NonNull ShoveGestureDetector detector) {
    for (MapLibreMap.OnShoveListener listener : onShoveListenerList) {
      listener.onShoveEnd(detector);
    }
  }

  void addOnMapClickListener(MapLibreMap.OnMapClickListener onMapClickListener) {
    onMapClickListenerList.add(onMapClickListener);
  }

  void removeOnMapClickListener(MapLibreMap.OnMapClickListener onMapClickListener) {
    onMapClickListenerList.remove(onMapClickListener);
  }

  void addOnMapLongClickListener(MapLibreMap.OnMapLongClickListener onMapLongClickListener) {
    onMapLongClickListenerList.add(onMapLongClickListener);
  }

  void removeOnMapLongClickListener(MapLibreMap.OnMapLongClickListener onMapLongClickListener) {
    onMapLongClickListenerList.remove(onMapLongClickListener);
  }

  void addOnFlingListener(MapLibreMap.OnFlingListener onFlingListener) {
    onFlingListenerList.add(onFlingListener);
  }

  void removeOnFlingListener(MapLibreMap.OnFlingListener onFlingListener) {
    onFlingListenerList.remove(onFlingListener);
  }

  void addOnMoveListener(MapLibreMap.OnMoveListener listener) {
    onMoveListenerList.add(listener);
  }

  void removeOnMoveListener(MapLibreMap.OnMoveListener listener) {
    onMoveListenerList.remove(listener);
  }

  void addOnRotateListener(MapLibreMap.OnRotateListener listener) {
    onRotateListenerList.add(listener);
  }

  void removeOnRotateListener(MapLibreMap.OnRotateListener listener) {
    onRotateListenerList.remove(listener);
  }

  void addOnScaleListener(MapLibreMap.OnScaleListener listener) {
    onScaleListenerList.add(listener);
  }

  void removeOnScaleListener(MapLibreMap.OnScaleListener listener) {
    onScaleListenerList.remove(listener);
  }

  void addShoveListener(MapLibreMap.OnShoveListener listener) {
    onShoveListenerList.add(listener);
  }

  void removeShoveListener(MapLibreMap.OnShoveListener listener) {
    onShoveListenerList.remove(listener);
  }

  AndroidGesturesManager getGesturesManager() {
    return gesturesManager;
  }

  void setGesturesManager(@NonNull Context context, @NonNull AndroidGesturesManager gesturesManager,
                          boolean attachDefaultListeners, boolean setDefaultMutuallyExclusives) {
    initializeGesturesManager(gesturesManager, setDefaultMutuallyExclusives);
    initializeGestureListeners(context, attachDefaultListeners);
  }
}
