/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

package org.openttd.android;

import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Build;
import android.os.Bundle;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.RelativeLayout;

import org.libsdl.app.SDL;
import org.libsdl.app.SDLActivity;

/**
 * The game itself. The native code lives in libmain.so (built from the
 * OpenTTD CMake project); SDL's activity takes care of the surface, input,
 * audio and the native main thread.
 */
public class OpenTTDActivity extends SDLActivity {
    private static final ThreadLocal<DioramaCanvas> panels = ThreadLocal.withInitial(DioramaCanvas::new);

    public static int[] renderPanel(java.nio.ByteBuffer commands, int width, int height) {
        return panels.get().draw(commands, width, height);
    }

    /** Whether the game is running in this process. */
    private static volatile boolean running = false;

    static boolean isRunning() {
        return running;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        /* The process may be recreated straight into this activity, e.g. after
         * the app was updated; make sure the game data is in place first. */
        if (!DataInstaller.isInstalled(this)) {
            super.onCreate(savedInstanceState);
            startActivity(new Intent(this, LauncherActivity.class));
            finish();
            return;
        }
        /* Must be done before the native code starts. */
        StorageLocation.applyForNative(this);
        Controls.applyForNative(this);
        running = true;
        super.onCreate(savedInstanceState);
    }

    /** SDL's legacy fullscreen flags can leave the taskbar over the HUD on foldables. */
    private void enterFullscreen() {
        if (!running || !hasWindowFocus() || isInMultiWindowMode()) return;
        if (Build.VERSION.SDK_INT < 30) {
            SDLActivity.setWindowStyle(true);
            return;
        }
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller == null) return;
        controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        controller.hide(WindowInsets.Type.systemBars());
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) getWindow().getDecorView().post(this::enterFullscreen);
    }

    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        // Folding or rotating can replace the display without changing focus.
        getWindow().getDecorView().post(this::enterFullscreen);
    }

    @Override
    protected void onDestroy() {
        running = false;
        super.onDestroy();
    }

    /**
     * Command line arguments for OpenTTD can be passed for debugging, e.g.
     * {@code adb shell am start -n org.openttd.android/.LauncherActivity --es args "-d driver=3"}.
     */
    @Override
    protected String[] getArguments() {
        String args = getIntent().getStringExtra(LauncherActivity.EXTRA_ARGS);
        if (args == null || args.trim().isEmpty()) return new String[0];
        return args.trim().split("\\s+");
    }

    /** The app settings dialog, while shown. */
    private Dialog settings_dialog;
    private AppSettings settings;

    /** Called from the game's menus (ShowAndroidAppSettings in android_main.cpp), on the game thread. */
    public void openAppSettings() {
        runOnUiThread(this::showAppSettings);
    }

    /** Show the app settings as a full screen dialog over the game; the game pauses meanwhile. */
    private void showAppSettings() {
        if (settings_dialog != null) return;

        settings = new AppSettings(this, new AppSettings.Host() {
            @Override
            public boolean isGameRunning() {
                return true;
            }

            @Override
            public void restartGame() {
                /* The game saves and quits once it runs again; then android_main.cpp calls restartApp. */
                nativeRequestRestart();
                close();
            }

            @Override
            public void close() {
                if (settings_dialog != null) settings_dialog.dismiss();
            }

            @Override
            public boolean canEditControls() {
                return true;
            }

            @Override
            public void editControls() {
                close();
                if (controls != null) controls.startEditing();
            }
        });

        settings_dialog = new Dialog(this, R.style.AppSettingsDialog);
        settings_dialog.setContentView(settings.createView(settings_dialog.getContext()));
        settings_dialog.setOnDismissListener(d -> {
            settings_dialog = null;
            settings = null;
        });
        Window window = settings_dialog.getWindow();
        if (window != null) window.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
        settings_dialog.show();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (settings != null) settings.onResume();
        if (controls == null && mLayout instanceof RelativeLayout) controls = new OnScreenControls(this, (RelativeLayout)mLayout);
        if (controls != null) controls.refresh();
        if (running && Controls.getDirectTouch(this) && Controls.takeShowHelp(this)) {
            new AlertDialog.Builder(this)
                    .setTitle(R.string.touch_help_title)
                    .setMessage(R.string.touch_help)
                    .setPositiveButton(R.string.touch_help_ok, null)
                    .show();
        }
    }

    /** Called from the game (AndroidHapticTick in android_main.cpp), on the game thread. */
    public void hapticTick() {
        runOnUiThread(() -> {
            if (mLayout != null) mLayout.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
        });
    }

    /** The on-screen joystick and buttons over the game. */
    private OnScreenControls controls;

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (settings != null) settings.onActivityResult(requestCode, resultCode, data);
    }

    /** Ask the game to save and quit, so it can be restarted; see android_main.cpp. */
    private static native void nativeRequestRestart();

    /** Called from android_main.cpp, after the game quit because of #nativeRequestRestart. */
    public static void restartApp() {
        RestartActivity.restart(SDL.getContext());
    }

    @Override
    protected String[] getLibraries() {
        /* SDL2 and all other dependencies are linked statically into libmain.so. */
        return new String[] { "main" };
    }
}
