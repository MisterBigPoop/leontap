package com.app.memreader;

import android.os.Bundle;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import androidx.appcompat.app.AppCompatActivity;
import java.io.BufferedReader;
import java.io.File;
import java.io.InputStreamReader;

public class MainActivity extends AppCompatActivity {

    static {
        System.loadLibrary("injector");
    }

    public native String runInjector(String packageName, String cheatSoPath);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setPadding(32, 32, 32, 32);

        Button btnInject = new Button(this);
        btnInject.setText("INJECT INTERNAL (ROOT)");

        TextView logView = new TextView(this);
        logView.setText("Цель: com.b3bl1.standfade\nЗапусти игру, затем нажми кнопку.\n");
        logView.setPadding(0, 24, 0, 0);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(logView);

        layout.addView(btnInject);
        layout.addView(scroll);
        setContentView(layout);

        String nativeDir = getApplicationInfo().nativeLibraryDir;
        String cheatSoPath = nativeDir + "/libcheat.so";

        btnInject.setOnClickListener(v -> new Thread(() -> {
            String output = executeWithRoot(cheatSoPath);
            runOnUiThread(() -> logView.append("\n" + output));
        }).start());
    }

    private String findSuBinary() {
        String[] candidates = {
            "/system/bin/su",
            "/system/xbin/su",
            "/sbin/su",
            "/debug_ramdisk/su",
            "/data/adb/ksu/bin/su",
            "/data/adb/ap/bin/su",
            "/data/adb/magisk/su",
            "/data/local/tmp/su"
        };
        for (String path : candidates) {
            File f = new File(path);
            if (f.exists()) {
                return path;
            }
        }
        return null;
    }

    private String executeWithRoot(String cheatSo) {
        StringBuilder sb = new StringBuilder();
        String suBin = findSuBinary();
        sb.append("Detected su: ").append(suBin != null ? suBin : "NONE").append("\n");
        sb.append("PATH: ").append(System.getenv("PATH")).append("\n");

        String rootCmd = "setenforce 0; ps -A | grep -i standfade || echo 'NO_PROCESS'";
        try {
            Process p;
            if (suBin != null) {
                p = Runtime.getRuntime().exec(new String[]{suBin, "-c", rootCmd});
            } else {
                p = Runtime.getRuntime().exec(new String[]{"/system/bin/sh", "-c", "su -c \"" + rootCmd + "\""});
            }

            BufferedReader reader = new BufferedReader(new InputStreamReader(p.getInputStream()));
            BufferedReader errReader = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            String line;
            while ((line = reader.readLine()) != null) sb.append(line).append("\n");
            while ((line = errReader.readLine()) != null) sb.append("ERR: ").append(line).append("\n");
            p.waitFor();

            String jniRes = runInjector("com.b3bl1.standfade", cheatSo);
            sb.append(jniRes);
        } catch (Exception e) {
            sb.append("Exception: ").append(e.getMessage());
        }
        return sb.toString();
    }
}
