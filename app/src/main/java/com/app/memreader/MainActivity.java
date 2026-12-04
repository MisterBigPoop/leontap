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
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;

public class MainActivity extends AppCompatActivity {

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
            String out = runInRootShell(cheatSoPath);
            runOnUiThread(() -> logView.append("\n" + out));
        }).start());
    }

    private String extractInjectorBin() throws Exception {
        File outFile = new File(getFilesDir(), "injector_bin");
        try (InputStream in = getAssets().open("injector_bin");
             FileOutputStream fos = new FileOutputStream(outFile)) {
            byte[] buf = new byte[8192];
            int len;
            while ((len = in.read(buf)) > 0) {
                fos.write(buf, 0, len);
            }
            fos.flush();
        }
        outFile.setExecutable(true, false);
        return outFile.getAbsolutePath();
    }

    private String findSu() {
        String[] paths = {
            "/data/adb/ksu/bin/su",
            "/data/adb/ap/bin/su",
            "/data/adb/magisk/su",
            "/system/bin/su",
            "/system/xbin/su"
        };
        for (String p : paths) {
            if (new File(p).exists()) return p;
        }
        return "su";
    }

    private String runInRootShell(String cheatSoPath) {
        StringBuilder sb = new StringBuilder();
        try {
            String localBinPath = extractInjectorBin();
            String suBin = findSu();
            Process p = Runtime.getRuntime().exec(new String[]{suBin});
            DataOutputStream os = new DataOutputStream(p.getOutputStream());

            os.writeBytes("id\n");
            os.writeBytes("setenforce 0\n");
            os.writeBytes("[ -e /proc/sys/kernel/yama/ptrace_scope ] && echo 0 > /proc/sys/kernel/yama/ptrace_scope\n");
            os.writeBytes("PID=$(pidof com.b3bl1.standfade || ps -A | grep '[c]om.b3bl1.standfade' | awk '{print $2}')\n");
            os.writeBytes("PID=$(echo \"$PID\" | awk '{print $1}')\n");
            os.writeBytes("echo \"PID=$PID\"\n");
            os.writeBytes("cp \"" + cheatSoPath + "\" /data/local/tmp/libcheat.so && chmod 755 /data/local/tmp/libcheat.so\n");
            os.writeBytes("cp \"" + localBinPath + "\" /data/local/tmp/injector_bin && chmod 755 /data/local/tmp/injector_bin\n");
            os.writeBytes("if [ -n \"$PID\" ] && [ -x /data/local/tmp/injector_bin ]; then /data/local/tmp/injector_bin \"$PID\" /data/local/tmp/libcheat.so; else echo \"NO_PID_OR_BIN\"; fi\n");
            os.writeBytes("exit\n");
            os.flush();

            BufferedReader outR = new BufferedReader(new InputStreamReader(p.getInputStream()));
            BufferedReader errR = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            String line;
            while ((line = outR.readLine()) != null) sb.append(line).append("\n");
            while ((line = errR.readLine()) != null) sb.append("ERR: ").append(line).append("\n");
            p.waitFor();
        } catch (Exception e) {
            sb.append("EX: ").append(e.getMessage()).append("\n");
        }
        return sb.toString();
    }
}
