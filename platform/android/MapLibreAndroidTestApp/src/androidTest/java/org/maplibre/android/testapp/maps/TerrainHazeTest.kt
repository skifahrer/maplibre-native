package org.maplibre.android.testapp.maps

import android.graphics.Bitmap
import android.graphics.Color
import android.os.Handler
import android.os.Looper
import android.view.PixelCopy
import android.view.SurfaceView
import androidx.test.internal.runner.junit4.AndroidJUnit4ClassRunner
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.rule.ActivityTestRule
import org.json.JSONArray
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.maplibre.android.AppCenter
import org.maplibre.android.camera.CameraPosition
import org.maplibre.android.geometry.LatLng
import org.maplibre.android.maps.MapLibreMap
import org.maplibre.android.maps.Style
import org.maplibre.android.testapp.activity.espresso.DeviceIndependentTestActivity
import java.io.File
import java.io.FileOutputStream
import java.util.UUID
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.math.abs

/** 350: the haze was drawn by Metal alone, and Android had no call for it. */
@RunWith(AndroidJUnit4ClassRunner::class)
class TerrainHazeTest : AppCenter() {

    @Rule
    @JvmField
    var rule = ActivityTestRule(DeviceIndependentTestActivity::class.java)

    private lateinit var directory: File
    private lateinit var map: MapLibreMap

    @Before
    fun setup() {
        val cache = InstrumentationRegistry.getInstrumentation().targetContext.cacheDir
        directory = File(cache, "terrain-haze-" + UUID.randomUUID())
        assertTrue(directory.mkdirs())
        val latch = CountDownLatch(1)
        rule.runOnUiThread {
            rule.activity.mapView.getMapAsync {
                map = it
                latch.countDown()
            }
        }
        assertTrue(latch.await(30, TimeUnit.SECONDS))
        loadRedPlateau()
    }

    @After
    fun tearDownDirectory() {
        directory.deleteRecursively()
    }

    // 1000 m of ground everywhere, under a red background
    private fun loadRedPlateau() {
        val bitmap = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.rgb(1, 0xAD, 0xB0))
        for (z in 0..2) for (x in 0 until (1 shl z)) for (y in 0 until (1 shl z)) {
            FileOutputStream(File(directory, "$z-$x-$y.png")).use {
                bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)
            }
        }
        val dem = JSONObject().put("type", "raster-dem").put("encoding", "mapbox").put("maxzoom", 2)
            .put("tileSize", 64)
            .put("tiles", JSONArray().put("file://" + directory.absolutePath + "/{z}-{x}-{y}.png"))
        val red = JSONObject().put("id", "red").put("type", "background")
            .put("paint", JSONObject().put("background-color", "#ff0000"))
        val style = JSONObject().put("version", 8).put("sources", JSONObject().put("dem", dem))
            .put("terrain", JSONObject().put("source", "dem")).put("layers", JSONArray().put(red))
        val latch = CountDownLatch(1)
        rule.runOnUiThread {
            map.cameraPosition = CameraPosition.Builder().target(PLACE).zoom(2.0).build()
            map.setStyle(Style.Builder().fromJson(style.toString())) { latch.countDown() }
        }
        assertTrue(latch.await(30, TimeUnit.SECONDS))
        val deadline = System.currentTimeMillis() + 20_000
        var height: Double? = null
        while (height == null && System.currentTimeMillis() < deadline) {
            Thread.sleep(50)
            rule.runOnUiThread { height = map.getTerrainElevation(PLACE) }
        }
        assertEquals(1000.0, height!!, 1.0)
    }

    // the surface's own pixels: a snapshot waits for a frame, which a map at rest never draws
    private fun middle(): Int {
        val latch = CountDownLatch(1)
        lateinit var picture: Bitmap
        rule.runOnUiThread {
            map.triggerRepaint()
            val surface = rule.activity.mapView.renderView as SurfaceView
            picture = Bitmap.createBitmap(surface.width, surface.height, Bitmap.Config.ARGB_8888)
            PixelCopy.request(surface, picture, { latch.countDown() }, Handler(Looper.getMainLooper()))
        }
        assertTrue(latch.await(20, TimeUnit.SECONDS))
        return picture.getPixel(picture.width / 2, picture.height / 2)
    }

    // the surface may still show the frame before the change
    private fun assertMiddleTurns(red: Int, green: Int, blue: Int) {
        val deadline = System.currentTimeMillis() + 15_000
        var seen = middle()
        while (System.currentTimeMillis() < deadline && !near(seen, red, green, blue)) {
            Thread.sleep(100)
            seen = middle()
        }
        assertTrue("the middle is #" + Integer.toHexString(seen), near(seen, red, green, blue))
    }

    private fun near(seen: Int, red: Int, green: Int, blue: Int) = abs(Color.red(seen) - red) <= 4 &&
        abs(Color.green(seen) - green) <= 4 && abs(Color.blue(seen) - blue) <= 4

    // 350
    @Test
    fun hazeCoversTheGroundByItsDistanceAndAlpha() {
        assertMiddleTurns(255, 0, 0)

        rule.runOnUiThread { map.setFog(Color.BLUE, 1.0, 2.0) }
        assertMiddleTurns(0, 0, 255)

        rule.runOnUiThread { map.setFog(Color.argb(128, 0, 0, 255), 1.0, 2.0) }
        assertMiddleTurns(127, 0, 128)

        rule.runOnUiThread { map.setFog(Color.BLUE, 1.0e9, 2.0e9) }
        assertMiddleTurns(255, 0, 0)

        rule.runOnUiThread { map.setFog(Color.TRANSPARENT, 1.0, 2.0) }
        assertMiddleTurns(255, 0, 0)
    }

    // 350
    @Test
    fun distancesReadBack() {
        rule.runOnUiThread {
            assertEquals(0.0, map.drawDistance, 0.0)
            map.setDrawDistance(12_000.0)
            map.setFog(Color.BLUE, 4_800.0, 9_600.0)
            map.setSkyColor(Color.argb(1, 0, 0, 0))
            map.setPastModelColor(Color.GRAY)
            assertEquals(12_000.0, map.drawDistance, 0.0)
            assertEquals(4_800.0, map.fogStart, 0.0)
            assertEquals(9_600.0, map.fogEnd, 0.0)
            map.setDrawDistance(0.0)
            assertEquals(0.0, map.drawDistance, 0.0)
        }
    }

    // 350
    @Test
    fun anOrderedCameraTiltsAsFarAsTheMapMay() {
        fun tilt(asked: Double): Double {
            map.cameraPosition = CameraPosition.Builder().target(PLACE).zoom(12.0).tilt(asked).build()
            return map.cameraPosition.tilt
        }
        rule.runOnUiThread {
            assertEquals(60.0, tilt(75.0), 0.01)
            map.setMaxPitchPreference(80.0)
            assertEquals(75.0, tilt(75.0), 0.01)
            assertEquals(80.0, tilt(100.0), 0.01)
        }
    }

    companion object {
        private val PLACE = LatLng(47.2692, 11.4041)
    }
}
