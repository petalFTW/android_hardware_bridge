/*
 * Starts the Bridge controller after boot.
 * SPDX-License-Identifier: Apache-2.0
 */
package org.rab1d.bridge

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log

class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action == Intent.ACTION_BOOT_COMPLETED) {
            Log.i("BridgeController", "boot: starting controller")
            context.startService(Intent(context, BridgeControllerService::class.java))
        }
    }
}
