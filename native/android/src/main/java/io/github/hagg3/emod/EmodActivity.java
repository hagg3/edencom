package io.github.hagg3.emod;

import android.app.AlertDialog;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Rect;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.InputMethodManager;
import android.widget.RelativeLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** SDL's activity, plus what the engine needs before main(): its assets as real files, and a debug build's arguments. */
public class EmodActivity extends SDLActivity {
    private static final String TAG = "emod";
    private static final String ASSETS = "assets/bundle/";   // inside the APK
    private static final String STAMP = "apk-stamp";         // inside the extracted bundle: the install it came from
    private static final long MESSAGE_DELAY_MS = 1000;       // a copy faster than this shows nothing
    private static final long ENGINE_END_MS = 3000;          // the engine's time to save and stop when the app is closed
    private static final int COMMAND_GRAPHICS_LOST = COMMAND_USER + 1;   // from the engine (harness/core.cpp)
    private static final int COMMAND_LIFT = COMMAND_USER + 2;            // from seam/Input_native.cpp: pixels to move the picture up
    private static final int COMMAND_PLAYING = COMMAND_USER + 3;         // same file: 1 in play, 0 over a menu
    private static final int COMMAND_KEYBOARD = COMMAND_USER + 4;        // same file: show the keyboard for the field again

    static final String RESTARTED = "restarted";             // why RestartActivity started the app:
    private static final int GRAPHICS_LOST = 1;
    private static final int GRAPHICS_LOST_NOT_SAVED = 2;

    private final Handler mUi = new Handler(Looper.getMainLooper());
    private TextView mProgress;   // the UI thread's; null unless shown

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final int reason = getIntent().getIntExtra(RESTARTED, 0);
        if (reason == 0 || savedInstanceState != null) return;   // with a saved state it was said before
        // Android 12 and later cut a toast off after two lines: what happened to the world comes first, and short.
        Toast.makeText(this, reason == GRAPHICS_LOST_NOT_SAVED
                ? "Last changes not saved. Eden CE had to restart."
                : "World saved. Eden CE had to restart.",
                Toast.LENGTH_LONG).show();
    }

    /** Runs on SDL's thread, the engine's main thread, so the screen stays responsive while assets are copied. */
    @Override
    protected void main() {
        try {
            installBundle();
        } catch (IOException | PackageManager.NameNotFoundException e) {
            Log.e(TAG, "bundle install failed", e);
            showErrorAndWait("Eden CE could not unpack its files. Free some storage space and try again.\n\n" + e.getMessage());
            return;   // SDL finishes the activity
        }
        // Test options, parsed by the engine's main(). The activity is exported, so any app could send them:
        // a release build must ignore them.
        String args = getIntent().getStringExtra("args");
        if (args != null && (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            nativeSetenv("EDEN_ARGS", args);
        }
        super.main();
    }

    /**
     * The manifest alone sets the orientation. SDL would take it from the window's shape when the window is made, and
     * lock the app in portrait if the screen had not turned yet.
     */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {}

    /** Android sends this one every time the app is left, when the engine has already saved. The rest are real warnings. */
    @Override
    public void onTrimMemory(int level) {
        if (level != TRIM_MEMORY_UI_HIDDEN) super.onTrimMemory(level);
    }

    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        final int value = param instanceof Integer ? (Integer) param : 0;
        switch (command) {
            case COMMAND_GRAPHICS_LOST:
                // The GL context was gone when the app came back, and every texture with it. The engine has stopped drawing.
                RestartActivity.start(this, value == 0 ? GRAPHICS_LOST : GRAPHICS_LOST_NOT_SAVED);
                return true;
            case COMMAND_LIFT:   // touches follow the view, so they still land where the picture shows
                if (mSurface != null) mSurface.setTranslationY(-value);
                return true;
            case COMMAND_PLAYING:   // a drag that starts at the edge looks around; over a menu it is Back
                if (mSurface != null) {
                    mSurface.setSystemGestureExclusionRects(value == 0 ? Collections.emptyList()
                            : Collections.singletonList(new Rect(0, 0, mSurface.getWidth(), mSurface.getHeight())));
                }
                return true;
            case COMMAND_KEYBOARD:
                if (mTextEdit != null) getSystemService(InputMethodManager.class).showSoftInput(mTextEdit, 0);
                return true;
            default:
                return super.onUnhandledMessage(command, param);
        }
    }

    /** Back usually reaches the engine as a key; this is the way round it, which would close the app. */
    @Override
    public void onBackPressed() {
        onNativeKeyDown(KeyEvent.KEYCODE_BACK);
        onNativeKeyUp(KeyEvent.KEYCODE_BACK);
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new EmodSurface(context);
    }

    private static native void nativeKeyboard(int cover);   // seam/Input_native.cpp

    /**
     * SDL counts every gesture zone as unsafe, also with the system bars hidden. The strips along the top and bottom
     * would cost a phone in landscape a sixth of its height, so there only the camera cutout counts. The sides keep
     * SDL's rule: they hold the Back gesture and the screen's round corners.
     */
    private static class EmodSurface extends SDLSurface {
        private static final int SIDES = WindowInsets.Type.systemBars() | WindowInsets.Type.systemGestures()
                | WindowInsets.Type.mandatorySystemGestures() | WindowInsets.Type.tappableElement()
                | WindowInsets.Type.displayCutout();
        private Insets mSafe = Insets.NONE;
        private int mCover;

        EmodSurface(Context context) {
            super(context);
        }

        @Override
        public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
            final boolean typing = insets.isVisible(WindowInsets.Type.ime());
            if (!typing) {   // the keyboard can bring the navigation bar with it: nothing should move for that
                final Insets sides = insets.getInsets(SIDES), cutout = insets.getInsets(WindowInsets.Type.displayCutout());
                mSafe = Insets.of(sides.left, cutout.top, sides.right, cutout.bottom);
            }
            final int cover = typing ? insets.getInsets(WindowInsets.Type.ime()).bottom : 0;
            if (cover != mCover) {
                mCover = cover;
                nativeKeyboard(cover);
            }
            super.onApplyWindowInsets(v, new WindowInsets.Builder()
                    .setInsets(WindowInsets.Type.systemBars(), mSafe)
                    .setVisible(WindowInsets.Type.ime(), typing)
                    .build());
            return insets;
        }
    }

    /**
     * The process ends with the activity, whoever closed it: the engine can't start twice in one, and SDL would leave it
     * for the next launch to trip over. SDL's own onDestroy waits one second and then frees what the engine's thread
     * uses, so it runs only once that thread has ended; a save gets longer than that here.
     * If Android wants the activity made again (a theme or overlay changed), the app is opened again.
     */
    @Override
    protected void onDestroy() {
        final Thread engine = mSDLThread;
        if (engine != null) {
            nativeSendQuit();
            try {
                engine.join(ENGINE_END_MS);
            } catch (InterruptedException ignored) {
                // the process ends below
            }
        }
        final boolean ended = engine == null || !engine.isAlive();
        Log.i(TAG, "closing: engine " + (ended ? "ended" : "still busy") + (isChangingConfigurations() ? ", opening again" : ""));
        if (ended) super.onDestroy();
        if (isChangingConfigurations()) RestartActivity.start(this, 0);
        Process.killProcess(Process.myPid());
    }

    /**
     * Copies the APK's assets to files/bundle, on the first launch and after every install. The copy is made beside it
     * and renamed, so one that was cut short is never used.
     */
    private void installBundle() throws IOException, PackageManager.NameNotFoundException {
        final long start = System.currentTimeMillis();
        final File bundle = new File(getFilesDir(), "bundle");
        final File partial = new File(getFilesDir(), "bundle.partial");
        final String stamp = Long.toString(getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime);
        try (ZipFile apk = new ZipFile(getPackageCodePath())) {
            List<ZipEntry> assets = new ArrayList<>();
            long total = 0;
            for (ZipEntry e : Collections.list(apk.entries())) {
                if (!e.getName().startsWith(ASSETS) || e.isDirectory()) continue;
                assets.add(e);
                total += e.getSize();
            }
            if (assets.isEmpty()) throw new IOException("the app contains no assets");
            if (isCurrent(bundle, stamp, assets)) {
                Log.i(TAG, "bundle: current, " + assets.size() + " files");
                return;
            }

            final Runnable show = this::showProgress;
            mUi.postDelayed(show, MESSAGE_DELAY_MS);
            try {
                copyAssets(apk, assets, total, partial);
            } finally {
                mUi.removeCallbacks(show);
                mUi.post(this::removeProgress);
            }
            Files.write(new File(partial, STAMP).toPath(), stamp.getBytes(StandardCharsets.UTF_8));
            deleteTree(bundle);
            if (!partial.renameTo(bundle)) throw new IOException("could not rename " + partial);
            Log.i(TAG, "bundle: installed " + assets.size() + " files, " + total + " bytes in "
                    + (System.currentTimeMillis() - start) + " ms");
        }
    }

    private void copyAssets(ZipFile apk, List<ZipEntry> assets, long total, File dest) throws IOException {
        deleteTree(dest);
        byte[] buffer = new byte[1 << 16];
        long done = 0;
        int shownPercent = -1;
        for (ZipEntry e : assets) {
            File out = new File(dest, e.getName().substring(ASSETS.length()));
            Files.createDirectories(out.getParentFile().toPath());
            try (InputStream in = apk.getInputStream(e); OutputStream os = new FileOutputStream(out)) {
                for (int n; (n = in.read(buffer)) > 0; ) {
                    os.write(buffer, 0, n);
                    done += n;
                }
            }
            final int percent = (int) (done * 100 / total);
            if (percent != shownPercent) {
                shownPercent = percent;
                mUi.post(() -> {
                    if (mProgress != null) mProgress.setText("Preparing Eden CE: " + percent + "%");
                });
            }
        }
    }

    private void showProgress() {
        if (mLayout == null) return;
        mProgress = new TextView(this);
        mProgress.setTextColor(Color.WHITE);
        mProgress.setTextSize(20);
        RelativeLayout.LayoutParams p = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.addRule(RelativeLayout.CENTER_IN_PARENT);
        mLayout.addView(mProgress, p);
    }

    private void removeProgress() {
        if (mProgress != null && mLayout != null) mLayout.removeView(mProgress);
        mProgress = null;
    }

    private void showErrorAndWait(String text) {
        final CountDownLatch closed = new CountDownLatch(1);
        mUi.post(() -> new AlertDialog.Builder(this)
                .setTitle("Eden CE")
                .setMessage(text)
                .setPositiveButton("Close", null)
                .setOnDismissListener(d -> closed.countDown())
                .show());
        try {
            closed.await();
        } catch (InterruptedException ignored) {
            // the activity is closing anyway
        }
    }

    /** Sizes too, not only the stamp: a power cut can leave a renamed file empty. */
    private static boolean isCurrent(File bundle, String stamp, List<ZipEntry> assets) throws IOException {
        File f = new File(bundle, STAMP);
        if (!f.isFile() || !stamp.equals(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8))) return false;
        for (ZipEntry e : assets) {
            if (new File(bundle, e.getName().substring(ASSETS.length())).length() != e.getSize()) return false;
        }
        return true;
    }

    private static void deleteTree(File f) throws IOException {
        File[] children = f.listFiles();
        if (children != null) for (File c : children) deleteTree(c);
        Files.deleteIfExists(f.toPath());
    }
}
