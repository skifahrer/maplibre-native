package org.maplibre.android.maps

import io.mockk.every
import io.mockk.mockk
import io.mockk.verify
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 359: these had no call on Android, so its 3D painted every drape whole while it moved. */
class DrapeSettingsTest {
    private val native = mockk<NativeMap>(relaxed = true)
    private val map = MapLibreMap(native, null, null, null, null, null, emptyList())

    // 359
    @Test
    fun eachReachesTheCore() {
        map.setTileLodMode(TileLodMode.ADAPTIVE)
        map.setFarDrapeLevels(2)
        map.setDrapesHalvedWhileMoving(true)
        map.setDrapesFromChildrenWhileMoving(true)
        map.setDrapesAheadAtRest(true)
        map.setDrapeTexelShare(0.25)
        verify {
            native.setTileLodMode(2)
            native.setFarDrapeLevels(2)
            native.setDrapesHalvedWhileMoving(true)
            native.setDrapesFromChildrenWhileMoving(true)
            native.setDrapesAheadAtRest(true)
            native.setDrapeTexelShare(0.25)
        }
    }

    // 359
    @Test
    fun eachIsReadBack() {
        every { native.tileLodMode } returns 2
        every { native.farDrapeLevels } returns 3
        every { native.drapesHalvedWhileMoving } returns true
        every { native.drapesFromChildrenWhileMoving } returns false
        every { native.drapesAheadAtRest } returns true
        every { native.drapeTexelShare } returns 0.5
        assertEquals(TileLodMode.ADAPTIVE, map.tileLodMode)
        assertEquals(3, map.farDrapeLevels)
        assertTrue(map.drapesHalvedWhileMoving)
        assertFalse(map.drapesFromChildrenWhileMoving)
        assertTrue(map.drapesAheadAtRest)
        assertEquals(0.5, map.drapeTexelShare, 0.0)
    }

    // 359
    @Test
    fun ordinalsAreTheCoresOwn() {
        assertEquals(listOf("DEFAULT", "DISTANCE", "ADAPTIVE"), TileLodMode.values().map { it.name })
    }
}
