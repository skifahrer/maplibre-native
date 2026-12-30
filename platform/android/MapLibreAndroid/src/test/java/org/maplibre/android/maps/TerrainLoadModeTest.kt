package org.maplibre.android.maps

import org.junit.Assert.assertEquals
import org.junit.Test

class TerrainLoadModeTest {
    // 347 the core's fourth mode had no name here, and reading it back threw
    @Test
    fun ordinalsAreTheCoresOwn() {
        assertEquals(
            listOf("QUALITY", "BALANCED", "PERFORMANCE", "CLOSE_UP"),
            TerrainLoadMode.values().map { it.name }
        )
    }
}
