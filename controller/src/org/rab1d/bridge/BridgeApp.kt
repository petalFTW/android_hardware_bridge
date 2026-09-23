/*
 * Persistent app entry — the system starts us at boot; kick off the controller.
 * SPDX-License-Identifier: Apache-2.0
 */
package org.rab1d.bridge

import android.app.Application
import android.content.Intent
import android.util.Log

class BridgeApp : Application() {
    override fun onCreate() {
        super.onCreate()
        Log.i("BridgeController", "app created, starting controller")
        startService(Intent(this, BridgeControllerService::class.java))
    }
}
