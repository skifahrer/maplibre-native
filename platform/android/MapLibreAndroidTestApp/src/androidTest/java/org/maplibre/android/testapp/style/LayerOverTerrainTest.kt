package org.maplibre.android.testapp.style

import androidx.test.internal.runner.junit4.AndroidJUnit4ClassRunner
import androidx.test.rule.ActivityTestRule
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.maplibre.android.AppCenter
import org.maplibre.android.maps.Style
import org.maplibre.android.style.layers.LineLayer
import org.maplibre.android.testapp.activity.espresso.DeviceIndependentTestActivity
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** 369: a line over the terrain had a call on iOS and none on Android. */
@RunWith(AndroidJUnit4ClassRunner::class)
class LayerOverTerrainTest : AppCenter() {
    @Rule
    @JvmField
    var rule = ActivityTestRule(DeviceIndependentTestActivity::class.java)

    private lateinit var style: Style

    @Before
    fun setup() {
        val done = CountDownLatch(1)
        rule.runOnUiThread {
            rule.activity.mapView.getMapAsync { map ->
                map.setStyle(Style.Builder().fromJson("""{"version":8,"sources":{},"layers":[]}""")) {
                    style = it
                    done.countDown()
                }
            }
        }
        assertTrue(done.await(30, TimeUnit.SECONDS))
    }

    // 369
    @Test
    fun aLayerKeepsWhatIsSetApartFromEachOther() {
        rule.runOnUiThread {
            val road = LineLayer("road", "none")
            assertFalse(road.isDrawnOverTerrain || road.isHiddenByTerrain)
            road.isDrawnOverTerrain = true
            assertTrue(road.isDrawnOverTerrain)
            assertFalse(road.isHiddenByTerrain)
            style.addLayer(road)
            val added = checkNotNull(style.getLayer("road"))
            added.isHiddenByTerrain = true
            assertTrue(added.isDrawnOverTerrain && added.isHiddenByTerrain)
            added.isDrawnOverTerrain = false
            assertFalse(added.isDrawnOverTerrain)
            assertTrue(added.isHiddenByTerrain)
        }
    }
}
