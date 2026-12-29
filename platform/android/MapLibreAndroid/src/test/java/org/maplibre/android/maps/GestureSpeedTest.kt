package org.maplibre.android.maps

import org.junit.Assert.assertEquals
import org.junit.Test

// 342 the speed a pinch or a twist glides on from
class GestureSpeedTest {

    private val speed = GestureSpeed()

    @Test
    fun steadyStepsGiveTheirSpeed() {
        for (time in 0L..100L step 10) {
            speed.add(time, 0.02)
        }
        assertEquals(2.0, speed.perSecond(105), 1e-9)
    }

    @Test
    fun onlyTheLastMomentsCount() {
        for (time in 0L..200L step 10) {
            speed.add(time, if (time <= 140) 1.0 else -0.02)
        }
        assertEquals(-2.0, speed.perSecond(200), 1e-9)
    }

    @Test
    fun theFrameRateDoesNotChangeTheSpeed() {
        val slow = GestureSpeed()
        for (time in 0L..96L step 8) {
            speed.add(time, 0.8)
        }
        for (time in 0L..96L step 16) {
            slow.add(time, 1.6)
        }
        assertEquals(speed.perSecond(96), slow.perSecond(96), 1e-9)
    }

    @Test
    fun fingersThatRestedHaveNoSpeed() {
        speed.add(0, 1.0)
        speed.add(10, 1.0)
        assertEquals(100.0, speed.perSecond(110), 1e-9)
        assertEquals(0.0, speed.perSecond(111), 0.0)
    }

    @Test
    fun tooLittleToMeasureHasNoSpeed() {
        assertEquals(0.0, speed.perSecond(0), 0.0)
        speed.add(10, 1.0)
        assertEquals(0.0, speed.perSecond(10), 0.0)
        speed.add(10, 1.0)
        assertEquals(0.0, speed.perSecond(10), 0.0)
    }

    @Test
    fun aStepThatIsNoNumberIsLeftOut() {
        speed.add(0, 1.0)
        speed.add(5, Double.NaN)
        speed.add(7, Double.NEGATIVE_INFINITY)
        speed.add(10, 1.0)
        assertEquals(100.0, speed.perSecond(10), 1e-9)
    }

    @Test
    fun aNewGestureStartsFromNothing() {
        speed.add(0, 1.0)
        speed.add(10, 1.0)
        speed.reset()
        assertEquals(0.0, speed.perSecond(10), 0.0)
    }
}
