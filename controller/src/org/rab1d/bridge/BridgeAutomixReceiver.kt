/*
 * Bridges the island's per-session Automix choice and queue-owning apps'
 * ownership claims to the controller service.
 * SPDX-License-Identifier: Apache-2.0
 */
package org.rab1d.bridge

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Binder
import android.os.Process
import android.util.Log

class BridgeAutomixReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.action) {
            BridgeControllerService.ACTION_SET_AUTOMIX -> forwardSetAutomix(context, intent)
            BridgeControllerService.ACTION_OWNER -> forwardOwner(context, intent)
        }
    }

    private fun forwardSetAutomix(context: Context, intent: Intent) {
        val svc = Intent(context, BridgeControllerService::class.java)
            .setAction(BridgeControllerService.ACTION_SET_AUTOMIX)
            .putExtra(BridgeControllerService.EXTRA_SESSION,
                intent.getStringExtra(BridgeControllerService.EXTRA_SESSION))
            .putExtra(BridgeControllerService.EXTRA_PACKAGE,
                intent.getStringExtra(BridgeControllerService.EXTRA_PACKAGE))
            .putExtra(BridgeControllerService.EXTRA_APPROVED,
                intent.getBooleanExtra(BridgeControllerService.EXTRA_APPROVED, false))
        context.startService(svc)
    }

    /**
     * A queue-owning player (PetalMusic) asks BridgeFX to stand down. Only a
     * platform-signed caller may claim the runtime, otherwise any app could
     * hijack the system audio effect.
     */
    private fun forwardOwner(context: Context, intent: Intent) {
        if (!isPlatformSigned(context)) {
            Log.w(BridgeControllerService.TAG, "ignoring owner claim from untrusted uid ${Binder.getCallingUid()}")
            return
        }
        val svc = Intent(context, BridgeControllerService::class.java)
            .setAction(BridgeControllerService.ACTION_OWNER)
            .putExtra(BridgeControllerService.EXTRA_PACKAGE,
                intent.getStringExtra(BridgeControllerService.EXTRA_PACKAGE))
            .putExtra(BridgeControllerService.EXTRA_OWNER,
                intent.getBooleanExtra(BridgeControllerService.EXTRA_OWNER, false))
        context.startService(svc)
    }

    private fun isPlatformSigned(context: Context): Boolean = runCatching {
        context.packageManager.checkSignatures(Binder.getCallingUid(), Process.myUid()) ==
            PackageManager.SIGNATURE_MATCH
    }.getOrDefault(false)
}
