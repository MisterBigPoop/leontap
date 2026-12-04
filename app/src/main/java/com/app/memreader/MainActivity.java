package com.app.memreader;

import android.os.Bundle;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import androidx.appcompat.app.AppCompatActivity;
import java.io.BufferedReader;
import java.io.DataOutputStream;
import java.io.File;
import java.io.InputStreamReader;

public class MainActivity extends AppCompatActivity {

    static {
        System.loadLibrary("injector");
    }

    public native String runInjector(int pid, String cheatSoPath);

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

        String cheatSoPath = getApplicationInfo().nativeLibraryDir + "/libcheat.so";

        btnInject.setOnClickListener(v -> new Thread(() -> {
            String out = runRootAndInject(cheatSoPath);
            runOnUiThread(() -> logView.append("\n" + out));
        }).start());
    }

    private String findSu() {
        String[] paths = {
            "/adb/ksu/bin/su",
            "/data/adb/ksu/bin/su",
            "/data/adb/ap/bin/su",
            "/data/adb/magisk/su",
            "/system/bin/su",
            "/system/xbin/su",
            "/sbin/su",
            "/debug_ramdisk/su"
        };
        for (String p : paths) {
            File f = new File(p);
            if (f.exists()) return p;
        }
        return null;
    }

    private Process startSuProcess(String suPath) throws Exception {
        if (suPath != null) {
            return Runtime.getRuntime().exec(new String[]{suPath});
        }
        try {
            return Runtime.getRuntime().exec("su");
        } catch (Exception e) {
            return Runtime.getRuntime().exec(new String[]{
                "/system/bin/sh", "-c",
                "for b in /data/adb/ksu/bin/su /data/adb/ap/bin/su /data/adb/magisk/su /system/bin/su /system/xbin/su /sbin/su; do [ -x \"$b\" ] && exec \"$b\"; done; exec su"
            });
        }
    }

    private int parsePidFromLine(String line) {
        if (line == null) return -1;
        String[] parts = line.trim().split("\\s+");
        int firstNum = -1;
        int secondNum = -1;

        for (String part : parts) {
            if (part.matches("\\d+")) {
                int val = Integer.parseInt(part);
                if (firstNum == -1) {
                    firstNum = val;
                } else {
                    secondNum = val;
                    break;
                }
            }
        }
        return (secondNum > 0) ? secondNum : firstNum;
    }

    private String runRootAndInject(String cheatSoPath) {
        StringBuilder sb = new StringBuilder();
        int targetPid = -1;

        try {
            String suPath = findSu();
            sb.append("su: ").append(suPath != null ? suPath : "auto").append("\n");

            Process p = startSuProcess(suPath);
            DataOutputStream os = new DataOutputStream(p.getOutputStream());
            os.writeBytes("id\n");
            os.writeBytes("setenforce 0\n");
            os.writeBytes("ps -A | grep '[c]om.b3bl1.standfade' | awk '{print $1, $2}' | head -n 1\n");
            os.writeBytes("exit\n");
            os.flush();

            BufferedReader outR = new BufferedReader(new InputStreamReader(p.getInputStream()));
            BufferedReader errR = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            String line;
            while ((line = outR.readLine()) != null) {
                sb.append(line).append("\n");
                int pid = parsePidFromLine(line);
                if (pid > 0) {
                    targetPid = pid;
                }
            }
            while ((line = errR.readLine()) != null) {
                sb.append("ERR: ").append(line).append("\n");
            }
            p.waitFor();
        } catch (Exception e) {
            sb.append("SU_EX: ").append(e.getMessage()).append("\n");
        }

        if (targetPid <= 0) {
            sb.append("PID not resolved from root shell.\n");
            return sb.toString();
        }

        sb.append("Target PID: ").append(targetPid).append("\n");
        try {
            sb.append(runInjector(targetPid, cheatSoPath));
        } catch (Exception e) {
            sb.append("JNI_EX: ").append(e.getMessage()).append("\n");
        }
        return sb.toString();
    }
}
