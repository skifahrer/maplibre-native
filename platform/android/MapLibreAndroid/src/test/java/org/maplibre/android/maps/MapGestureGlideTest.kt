package org.maplibre.android.maps

import android.os.Looper.getMainLooper
import android.view.InputDevice
import android.view.MotionEvent
import io.mockk.every
import io.mockk.mockk
import io.mockk.verify
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.maplibre.android.BaseTest
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.util.concurrent.TimeUnit
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

// 342 what the fingers do reaches the map, and the map goes on when they lift
// The detectors ignore fingers at the screen's edge, so it must be larger than the default
@RunWith(RobolectricTestRunner::class)
@Config(qualifiers = "w1000dp-h1000dp-mdpi")
class MapGestureGlideTest : BaseTest() {

    private lateinit var transform: Transform
    private lateinit var settings: UiSettings
    private lateinit var detector: MapGestureDetector
    private var time = 1000L
    private var downTime = 0L

    @Before
    fun setUp() {
        transform = mockk(relaxed = true)
        every { transform.getGlideDuration(any()) } returns 0.7
        every { transform.getGlideTravelled(any(), any(), any()) } answers { secondArg<Double>() * thirdArg<Double>() }
        every { transform.panHoldingGround(any()) } returns true
        every { transform.fling(any(), any(), any()) } returns true
        every { transform.pickGesturePivot(any()) } returns true
        settings = mockk(relaxed = true)
        every { settings.isScrollGesturesEnabled } returns true
        every { settings.isHorizontalScrollGesturesEnabled } returns true
        every { settings.isZoomGesturesEnabled } returns true
        every { settings.isRotateGesturesEnabled } returns true
        every { settings.isTiltGesturesEnabled } returns true
        every { settings.isFlingVelocityAnimationEnabled } returns true
        every { settings.isScaleVelocityAnimationEnabled } returns true
        every { settings.isRotateVelocityAnimationEnabled } returns true
        every { settings.pixelRatio } returns 1f
        every { settings.zoomRate } returns 1f
        every { settings.flingThreshold } returns 100
        detector = MapGestureDetector(
            RuntimeEnvironment.getApplication(),
            transform,
            mockk(relaxed = true),
            settings,
            mockk(relaxed = true),
            mockk(relaxed = true)
        )
    }

    @Test
    fun aSlowFlickGlidesOn() {
        drag(pixelsPerStep = 4f)
        verify(exactly = 1) { transform.fling(any(), range(300.0, 500.0), any()) }
        verify(exactly = 1) { transform.releaseGround() }
    }

    // 343 a drag slower than a flick settles at less than the engine's flick speed
    @Test
    fun aDragUnderTheThresholdSettles() {
        every { settings.flingThreshold } returns 1000
        drag(pixelsPerStep = 4f)
        verify(exactly = 1) { transform.fling(any(), range(90.0, 99.01), any()) }
        verify(exactly = 1) { transform.releaseGround() }
    }

    // 343
    @Test
    fun aSlowDragSettlesAtItsOwnSpeed() {
        drag(pixelsPerStep = 0.5f)
        verify(exactly = 1) { transform.fling(any(), range(30.0, 70.0), any()) }
    }

    // 343
    @Test
    fun aDragThatRestsOrMayNotGlideStops() {
        drag(pixelsPerStep = 0.5f, restMs = 300)
        every { settings.isFlingVelocityAnimationEnabled } returns false
        drag(pixelsPerStep = 0.5f)
        verify(exactly = 0) { transform.fling(any(), any(), any()) }
    }

    @Test
    fun aPanHoldsTheGroundItTouched() {
        drag(pixelsPerStep = 4f)
        verify(exactly = 1) { transform.holdGround(any()) }
        verify(atLeast = 5) { transform.panHoldingGround(any()) }
        verify(exactly = 0) { transform.moveBy(any(), any(), any()) }
    }

    @Test
    fun aPanWithoutGroundMovesTheFlatMap() {
        every { transform.panHoldingGround(any()) } returns false
        drag(pixelsPerStep = 4f)
        verify(exactly = 1) { transform.holdGround(any()) }
        verify(atLeast = 5) { transform.moveBy(any(), any(), 0) }
    }

    @Test
    fun aPinchGlidesOnRoundItsPivot() {
        twoFingers(spanPerStep = 20f)
        liftBoth()
        shadowOf(getMainLooper()).idleFor(1, TimeUnit.SECONDS)

        verify(exactly = 1) { transform.pickGesturePivot(any()) }
        verify(atLeast = 2) { transform.getGlideTravelled(false, more(MINIMUM_ZOOM_SPEED), any()) }
        verify(exactly = 0) { transform.getGlideTravelled(true, any(), any()) }
        verify(exactly = 0) { transform.fling(any(), any(), any()) }
        verify(exactly = 1) { transform.releaseGesturePivot() }
    }

    // 366 a Redmi zoomed 1.91 times for a quick pinch twice as far apart: its first step was lost
    @Test
    fun fingersTwiceAsFarApartZoomTwice() {
        every { settings.isScaleVelocityAnimationEnabled } returns false
        for (spanPerStep in listOf(15f, 15f, -7.5f)) {
            val steps = mutableListOf<Double>()
            every { transform.zoomAroundGesturePivot(capture(steps), any()) } returns Unit
            twoFingers(spanPerStep = spanPerStep)
            liftBoth()
            assertEquals(if (spanPerStep > 0) 1.0 else -1.0, steps.sum(), 0.01)
            // at most twice the fingers' own widest step
            assertTrue("a jump of ${steps.maxOf(::abs)}", steps.maxOf(::abs) < 0.14)
        }
    }

    // 366
    @Test
    fun aTwistIsNoZoom() {
        twoFingers(degreesPerStep = 2f)
        liftBoth()
        verify(exactly = 0) { transform.zoomAroundGesturePivot(or(more(0.01), less(-0.01)), any()) }
    }

    @Test
    fun aTwistGlidesOnRoundItsPivot() {
        twoFingers(degreesPerStep = 2f)
        liftBoth()
        shadowOf(getMainLooper()).idleFor(3, TimeUnit.SECONDS)

        verify(atLeast = 2) { transform.getGlideTravelled(true, any(), any()) }
        verify(exactly = 0) { transform.getGlideTravelled(false, any(), any()) }
        verify(exactly = 1) { transform.releaseGesturePivot() }
    }

    @Test
    fun fingersThatRestBeforeTheyLiftStopTheMap() {
        twoFingers(spanPerStep = 20f)
        time += 200
        liftBoth()
        shadowOf(getMainLooper()).idleFor(1, TimeUnit.SECONDS)

        verify(exactly = 0) { transform.getGlideTravelled(any(), any(), any()) }
        verify(exactly = 1) { transform.releaseGesturePivot() }
    }

    @Test
    fun aGlideSwitchedOffDoesNotStart() {
        every { settings.isScaleVelocityAnimationEnabled } returns false
        twoFingers(spanPerStep = 20f)
        liftBoth()
        shadowOf(getMainLooper()).idleFor(1, TimeUnit.SECONDS)
        verify(exactly = 0) { transform.getGlideTravelled(any(), any(), any()) }
    }

    @Test
    fun aTouchStopsTheGlide() {
        twoFingers(spanPerStep = 20f)
        liftBoth()
        verify(exactly = 0) { transform.releaseGesturePivot() }

        down(500f, 500f)
        verify(exactly = 1) { transform.releaseGesturePivot() }
        send(MotionEvent.ACTION_UP, 500f to 500f)
    }

    private fun down(x: Float, y: Float) {
        downTime = time
        send(MotionEvent.ACTION_DOWN, x to y)
    }

    private fun drag(pixelsPerStep: Float, restMs: Long = 0) {
        down(300f, 500f)
        for (step in 1..20) {
            send(MotionEvent.ACTION_MOVE, 300f + step * pixelsPerStep to 500f)
        }
        time += restMs
        send(MotionEvent.ACTION_UP, 300f + 20 * pixelsPerStep to 500f)
    }

    private var fingers = emptyArray<Pair<Float, Float>>()

    private fun twoFingers(spanPerStep: Float = 0f, degreesPerStep: Float = 0f) {
        for (step in 0..20) {
            val radius = 150 + step * spanPerStep / 2
            val angle = Math.toRadians((step * degreesPerStep).toDouble())
            val x = (radius * cos(angle)).toFloat()
            val y = (radius * sin(angle)).toFloat()
            fingers = arrayOf(500f + x to 500f + y, 500f - x to 500f - y)
            if (step == 0) {
                down(fingers[0].first, fingers[0].second)
                send(SECOND_POINTER_DOWN, *fingers)
            } else {
                send(MotionEvent.ACTION_MOVE, *fingers)
            }
        }
    }

    private fun liftBoth() {
        send(SECOND_POINTER_UP, *fingers)
        send(MotionEvent.ACTION_UP, fingers[0])
    }

    private fun send(action: Int, vararg points: Pair<Float, Float>) {
        val properties = Array(points.size) { index ->
            MotionEvent.PointerProperties().apply {
                id = index
                toolType = MotionEvent.TOOL_TYPE_FINGER
            }
        }
        val coordinates = Array(points.size) { index ->
            MotionEvent.PointerCoords().apply {
                x = points[index].first
                y = points[index].second
                pressure = 1f
                size = 1f
            }
        }
        val event = MotionEvent.obtain(
            downTime, time, action, points.size, properties, coordinates,
            0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0
        )
        detector.onTouchEvent(event)
        event.recycle()
        time += STEP_MS
    }

    private companion object {
        const val STEP_MS = 10L
        const val MINIMUM_ZOOM_SPEED = 0.3
        const val SECOND_POINTER_DOWN = MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)
        const val SECOND_POINTER_UP = MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)
    }
}
