package com.app.memreader;

import android.os.Bundle;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import androidx.appcompat.app.AppCompatActivity;
import java.io.BufferedReader;
import java.io.DataOutputStream;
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

        String cheatSoPath = getApplicationInfo().nativeLibraryDir + "/libcheat.so";

        btnInject.setOnClickListener(v -> new Thread(() -> {
            String out = runRootAndInject(cheatSoPath);
            runOnUiThread(() -> logView.append("\n" + out));
        }).start());
    }

    private String runRootAndInject(String cheatSoPath) {
        StringBuilder sb = new StringBuilder();
        try {
            Process p = Runtime.getRuntime().exec("su");
            DataOutputStream os = new DataOutputStream(p.getOutputStream());
            os.writeBytes("id\n");
            os.writeBytes("setenforce 0\n");
            os.writeBytes("ps -A | grep standfade\n");
            os.writeBytes("exit\n");
            os.flush();

            BufferedReader outR = new BufferedReader(new InputStreamReader(p.getInputStream()));
            BufferedReader errR = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            String line;
            while ((line = outR.readLine()) != null) sb.append(line).append("\n");
            while ((line = errR.readLine()) != null) sb.append("ERR: ").append(line).append("\n");
            p.waitFor();
        } catch (Exception e) {
            sb.append("SU_EX: ").append(e.getMessage()).append("\n");
        }

        try {
            sb.append(runInjector("com.b3bl1.standfade", cheatSoPath));
        } catch (Exception e) {
            sb.append("JNI_EX: ").append(e.getMessage()).append("\n");
        }
        return sb.toString();
    }
}
