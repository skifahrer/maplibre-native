package org.maplibre.android.maps;

/**
 * How the zoom of each tile is picked, set via {@link MapLibreMap#setTileLodMode(TileLodMode)}.
 *
 * <p>The enum ordinals must stay in sync with the native {@code mln::TileLodMode}.</p>
 */
public enum TileLodMode {

  /**
   * One zoom near the camera and coarser ones past a pitch and a distance. Default.
   */
  DEFAULT,

  /**
   * By the tile's distance from the camera alone.
   */
  DISTANCE,

  /**
   * By the field of view and a tile-count budget: finer near the camera, coarser toward the
   * horizon, as MapLibre GL JS picks the tiles of a terrain map.
   */
  ADAPTIVE
}
