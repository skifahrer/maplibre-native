package org.maplibre.android.maps;

/**
 * The way two fingers went before the system saw a pinch, added evenly over its first steps,
 * or over as much way again where quick fingers make fewer.
 * The same rule as the core's mln::util::PinchCatchUp.
 */
final class PinchCatchUp {

  static final int STEPS = 6;

  private double lead = 1;
  private double begun = 1;
  private double share;

  /**
   * The fingers were `touched` apart when they came down and are `now` at the recognition.
   */
  void begin(double touched, double now) {
    reset();
    double ratio = now / touched;
    if (touched > 0 && now > 0 && !Double.isInfinite(ratio)) {
      // Farther off it is no late recognition but a finger put down anew
      lead = Math.min(Math.max(ratio, 0.5), 2);
      begun = now;
    }
  }

  void reset() {
    lead = 1;
    share = 0;
  }

  /**
   * What the scale of one more movement, to fingers `now` apart, is multiplied by.
   */
  double step(double now) {
    double before = share;
    share = Math.min(share + 1.0 / STEPS, 1);
    if (now > 0 && lead != 1) {
      share = Math.min(Math.max(Math.log(now / begun) / Math.log(lead), share), 1);
    }
    return Math.pow(lead, share - before);
  }
}
