package io.github.hagg3.emod;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;

/**
 * Starts the game again in a fresh process, for the two cases it can't go on in the old one: the engine starts once per
 * process. It runs in a process of its own, ends the old one, and opens EmodActivity.
 */
public class RestartActivity extends Activity {
    private static final String OLD_PID = "oldPid";
    private static final long OLD_PROCESS_GONE_MS = 300;   // Android has to notice, or it hands the start to the dead one

    /** @param reason what EmodActivity tells the player (its RESTARTED extra); 0 is nothing */
    static void start(Context context, int reason) {
        Log.i("emod", "starting again, reason " + reason);
        context.startActivity(new Intent(context, RestartActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                .putExtra(OLD_PID, Process.myPid())
                .putExtra(EmodActivity.RESTARTED, reason));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final int reason = getIntent().getIntExtra(EmodActivity.RESTARTED, 0);
        Process.killProcess(getIntent().getIntExtra(OLD_PID, -1));
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            startActivity(new Intent(this, EmodActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK)
                    .putExtra(EmodActivity.RESTARTED, reason));
            finish();
            Process.killProcess(Process.myPid());
        }, OLD_PROCESS_GONE_MS);
    }
}
