package org.maplibre.android.maps

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

// 366 a pinch was counted only from where the system recognised it
class PinchCatchUpTest {

    private val catchUp = PinchCatchUp()

    private fun taken(steps: Int, apart: Double = 158.0) = (1..steps).fold(1.0) { all, _ -> all * catchUp.step(apart) }

    @Test
    fun fingersTwiceAsFarApartZoomTwice() {
        catchUp.begin(150.0, 158.0)
        assertEquals(2.0, 300.0 / 158 * taken(40), 1e-9)
    }

    @Test
    fun fingersHalfAsFarApartZoomHalf() {
        catchUp.begin(300.0, 292.0)
        assertEquals(0.5, 150.0 / 292 * taken(40), 1e-9)
    }

    @Test
    fun nothingJumpsAtTheRecognition() {
        catchUp.begin(150.0, 158.0)
        repeat(PinchCatchUp.STEPS) { assertTrue(catchUp.step(158.0) in 1.0001..1.01) }
        assertEquals(1.0, catchUp.step(158.0), 0.0)
    }

    // 366 a quick pinch has fewer steps than the catch-up
    @Test
    fun quickFingersZoomTwiceInThreeSteps() {
        catchUp.begin(150.0, 175.0)
        assertEquals(2.0, 300.0 / 175 * catchUp.step(210.0) * catchUp.step(255.0) * catchUp.step(300.0), 1e-9)
    }

    @Test
    fun withoutADistanceTheScaleIsTheDetectors() {
        for ((touched, now) in listOf(0.0 to 158.0, 150.0 to 0.0, Double.NaN to 158.0, 150.0 to Double.NaN)) {
            catchUp.begin(touched, now)
            assertEquals(1.0, taken(10), 0.0)
        }
    }

    @Test
    fun aFarLeadIsHeld() {
        catchUp.begin(10.0, 500.0)
        assertEquals(2.0, taken(10), 1e-9)
    }

    @Test
    fun aResetForgetsThePinch() {
        catchUp.begin(150.0, 158.0)
        catchUp.step(158.0)
        catchUp.reset()
        assertEquals(1.0, taken(10), 0.0)
    }
}
