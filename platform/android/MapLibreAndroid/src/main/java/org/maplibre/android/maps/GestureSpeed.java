package org.maplibre.android.maps;

import java.util.ArrayDeque;

/**
 * The speed at which fingers zoom or turn, over their last moments on the screen.
 */
final class GestureSpeed {

  private static final long WINDOW_MS = 60;
  // Fingers still for this long before they lift have stopped the gesture
  private static final long REST_MS = 100;

  private static final class Step {
    final long time;
    final double by;

    Step(long time, double by) {
      this.time = time;
      this.by = by;
    }
  }

  private final ArrayDeque<Step> steps = new ArrayDeque<>();

  void reset() {
    steps.clear();
  }

  void add(long time, double by) {
    if (Double.isNaN(by) || Double.isInfinite(by)) {
      return;
    }
    steps.addLast(new Step(time, by));
    while (steps.size() > 2 && time - steps.peekFirst().time > WINDOW_MS) {
      steps.removeFirst();
    }
  }

  double perSecond(long now) {
    if (steps.size() < 2 || now - steps.peekLast().time > REST_MS) {
      return 0;
    }
    long elapsed = steps.peekLast().time - steps.peekFirst().time;
    if (elapsed <= 0) {
      return 0;
    }
    // The first step was made before the time measured
    double by = -steps.peekFirst().by;
    for (Step step : steps) {
      by += step.by;
    }
    return by * 1000 / elapsed;
  }
}
