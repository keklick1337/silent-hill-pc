// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.keklick1337.silenthillpc;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;

import java.io.File;

/**
 * Starts the game again after it ended itself for a restart (src/engine/app/restart.cpp: a multiplayer session with
 * the host's mods). It runs in a process of its own, waits until the game's process is gone, and starts the game's
 * activity with the intent it was started with. An app cannot start an activity from the background, but this one is
 * on screen (transparent) while it does.
 */
public class RestartActivity extends Activity {
    static final String EXTRA_PID = "restart.pid";
    static final String EXTRA_INTENT = "restart.intent";
    private static final String TAG = "SilentHillPC";
    // The game ends within a second once it asked for this; a game that hangs on its way out is ended here.
    private static final long WAIT_MS = 5000;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final int pid = getIntent().getIntExtra(EXTRA_PID, 0);
        final Intent game = getIntent().getParcelableExtra(EXTRA_INTENT);
        new Thread(() -> {
            long waited = 0;
            while (pid > 0 && new File("/proc/" + pid).exists() && waited < WAIT_MS) {
                try {
                    Thread.sleep(50);
                } catch (InterruptedException e) {
                    break;
                }
                waited += 50;
            }
            if (pid > 0 && new File("/proc/" + pid).exists()) {
                Log.w(TAG, "restart: the game did not end in time; ending it");
                Process.killProcess(pid);
            }
            runOnUiThread(() -> {
                Intent next = game != null ? game : new Intent(this, SilentHillActivity.class);
                next.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                startActivity(next);
                finish();
                // Nothing of this process is needed any more; the game runs in its own.
                Process.killProcess(Process.myPid());
            });
        }).start();
    }
}
