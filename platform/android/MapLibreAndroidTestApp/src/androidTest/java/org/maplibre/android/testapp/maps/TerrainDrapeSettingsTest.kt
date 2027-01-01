package org.maplibre.android.testapp.maps

import androidx.test.internal.runner.junit4.AndroidJUnit4ClassRunner
import androidx.test.rule.ActivityTestRule
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.maplibre.android.AppCenter
import org.maplibre.android.maps.MapLibreMap
import org.maplibre.android.maps.Style
import org.maplibre.android.maps.TileLodMode
import org.maplibre.android.style.terrain.Terrain
import org.maplibre.android.testapp.activity.espresso.DeviceIndependentTestActivity
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** 359: the drapes' settings and the terrain's plane had no Java call. */
@RunWith(AndroidJUnit4ClassRunner::class)
class TerrainDrapeSettingsTest : AppCenter() {
    @Rule
    @JvmField
    var rule = ActivityTestRule(DeviceIndependentTestActivity::class.java)

    private lateinit var map: MapLibreMap
    private lateinit var style: Style

    @Before
    fun setup() {
        val done = CountDownLatch(1)
        rule.runOnUiThread {
            rule.activity.mapView.getMapAsync { loaded ->
                map = loaded
                loaded.setStyle(Style.Builder().fromJson("""{"version":8,"sources":{},"layers":[]}""")) {
                    style = it
                    done.countDown()
                }
            }
        }
        assertTrue(done.await(30, TimeUnit.SECONDS))
    }

    // 359
    @Test
    fun theCoreKeepsWhatIsSet() {
        rule.runOnUiThread {
            assertFalse(map.drapesHalvedWhileMoving)
            assertEquals(1.0, map.drapeTexelShare, 0.0)
            map.tileLodMode = TileLodMode.ADAPTIVE
            map.farDrapeLevels = 300
            map.drapesHalvedWhileMoving = true
            map.drapesFromChildrenWhileMoving = true
            map.drapesAheadAtRest = true
            map.drapeTexelShare = 0.25
            assertEquals(TileLodMode.ADAPTIVE, map.tileLodMode)
            assertEquals(255, map.farDrapeLevels)
            assertTrue(map.drapesHalvedWhileMoving)
            assertTrue(map.drapesFromChildrenWhileMoving)
            assertTrue(map.drapesAheadAtRest)
            assertEquals(0.25, map.drapeTexelShare, 0.0)
            map.drapeTexelShare = 0.0
            assertEquals(1.0, map.drapeTexelShare, 0.0)
        }
    }

    // 359 without its plane a range ended in a wall down to the sea, painted with the map
    @Test
    fun theTerrainKeepsItsPlane() {
        rule.runOnUiThread {
            style.setTerrain(Terrain("heights", 1.5f, -500f))
            assertEquals(Terrain("heights", 1.5f, -500f), style.terrain)
            style.setTerrain(Terrain("heights", 1.5f, 0f))
            assertEquals(0f, style.terrain?.plane)
            style.setTerrain(Terrain("heights"))
            assertNull(style.terrain?.plane)
        }
    }
}
