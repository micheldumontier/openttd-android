/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

package org.openttd.android;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.widget.Toast;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Locale;

/**
 * The app settings as a screen of their own, for the launcher shortcut
 * (long-press the app icon). In game they are shown as a dialog instead.
 */
public class StorageActivity extends Activity implements AppSettings.Host {
    private AppSettings settings;
    private static final int IMPORT = 501, EXPORT = 502;
    private File exporting;

    private File saves() {
        return new File(StorageLocation.getEffectiveDir(this), "save");
    }

    void importSave() {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), IMPORT);
    }

    void exportSave() {
        File[] list = saves().listFiles();
        exporting = null;
        if (list != null) for (File file : list) {
            if (file.isFile() && file.getName().toLowerCase(Locale.ROOT).endsWith(".sav") &&
                    (exporting == null || file.lastModified() > exporting.lastModified())) exporting = file;
        }
        if (exporting == null) {
            Toast.makeText(this, "No saved game in the main save folder", Toast.LENGTH_LONG).show();
            return;
        }
        startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType("application/octet-stream")
                .putExtra(Intent.EXTRA_TITLE, exporting.getName()), EXPORT);
    }

    private String importFile(Uri uri) throws IOException {
        String name;
        try (android.database.Cursor cursor = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor == null || !cursor.moveToFirst()) throw new IOException("Missing filename");
            name = cursor.getString(0);
        }
        if (name == null || !name.toLowerCase(Locale.ROOT).endsWith(".sav") ||
                name.startsWith(".") || !new File(name).getName().equals(name)) throw new IOException("Choose a .sav file");
        File folder = saves();
        Files.createDirectories(folder.toPath());
        File dest = new File(folder, name);
        if (dest.exists()) throw new IOException("This save already exists");
        File tmp = File.createTempFile(".import", ".part", folder);
        try {
            try (InputStream input = getContentResolver().openInputStream(uri);
                 OutputStream out = Files.newOutputStream(tmp.toPath())) {
                if (input == null) throw new IOException("Cannot open save");
                byte[] buf = new byte[65536];
                long total = 0;
                for (int n; (n = input.read(buf)) != -1;) {
                    total += n;
                    if (total > 536870912L) throw new IOException("Save exceeds 512 MB");
                    out.write(buf, 0, n);
                }
                if (total < 8) throw new IOException("Empty save");
            }
            Files.move(tmp.toPath(), dest.toPath());
        } finally {
            tmp.delete();
        }
        return "Imported " + name;
    }

    private void transfer(int action, Uri uri) {
        File source = exporting;
        new Thread(() -> {
            String result;
            try {
                if (action == IMPORT) {
                    result = importFile(uri);
                } else {
                    if (source == null) throw new IOException("Choose Export again");
                    try (OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                        if (out == null) throw new IOException("Cannot open destination");
                        Files.copy(source.toPath(), out);
                    }
                    result = "Exported " + source.getName();
                }
            } catch (IOException | SecurityException e) {
                result = "Transfer failed. " + e.getMessage();
            }
            String message = result;
            runOnUiThread(() -> Toast.makeText(getApplicationContext(), message, Toast.LENGTH_LONG).show());
        }, "diorama-transfer").start();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setTitle(R.string.app_settings_title);
        settings = new AppSettings(this, this);
        setContentView(settings.createView());
    }

    @Override
    protected void onResume() {
        super.onResume();
        settings.onResume();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == IMPORT || requestCode == EXPORT) {
            if (resultCode == RESULT_OK && data != null && data.getData() != null) transfer(requestCode, data.getData());
            return;
        }
        settings.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    public boolean isGameRunning() {
        return OpenTTDActivity.isRunning();
    }

    @Override
    public void restartGame() {
        /* The game is in the background, and was saved when it went there. */
        RestartActivity.restart(this);
        android.os.Process.killProcess(android.os.Process.myPid());
    }

    @Override
    public void close() {
        finish();
    }
}
