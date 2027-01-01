package org.maplibre.android.maps;

/**
 * The way two fingers went before the system saw a pinch, added evenly over its first steps.
 * The same rule as the core's mln::util::PinchCatchUp.
 */
final class PinchCatchUp {

  static final int STEPS = 6;

  private double perStep = 1;
  private int left;

  /**
   * The fingers were `touched` apart when they came down and are `now` at the recognition.
   */
  void begin(double touched, double now) {
    left = 0;
    double lead = now / touched;
    if (touched > 0 && now > 0 && !Double.isInfinite(lead)) {
      // Farther off it is no late recognition but a finger put down anew
      perStep = Math.pow(Math.min(Math.max(lead, 0.5), 2), 1.0 / STEPS);
      left = STEPS;
    }
  }

  void reset() {
    left = 0;
  }

  /**
   * What the scale of one more movement is multiplied by.
   */
  double step() {
    if (left == 0) {
      return 1;
    }
    left--;
    return perStep;
  }
}
