package org.maplibre.android.testapp.maps

import androidx.test.internal.runner.junit4.AndroidJUnit4ClassRunner
import androidx.test.rule.ActivityTestRule
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.maplibre.android.AppCenter
import org.maplibre.android.maps.MapLibreMap
import org.maplibre.android.maps.TileLodMode
import org.maplibre.android.testapp.activity.espresso.DeviceIndependentTestActivity
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** 359: the drapes' settings had no Java call. */
@RunWith(AndroidJUnit4ClassRunner::class)
class TerrainDrapeSettingsTest : AppCenter() {
    @Rule
    @JvmField
    var rule = ActivityTestRule(DeviceIndependentTestActivity::class.java)

    // 359
    @Test
    fun theCoreKeepsWhatIsSet() {
        val done = CountDownLatch(1)
        lateinit var map: MapLibreMap
        rule.runOnUiThread {
            rule.activity.mapView.getMapAsync {
                map = it
                done.countDown()
            }
        }
        assertTrue(done.await(30, TimeUnit.SECONDS))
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
}
