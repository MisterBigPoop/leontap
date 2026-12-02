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
        String injectorPath = nativeDir + "/libinjector.so";
        String cheatSoPath = nativeDir + "/libcheat.so";

        btnInject.setOnClickListener(v -> new Thread(() -> {
            String output = runRootCheck(injectorPath, "com.b3bl1.standfade", cheatSoPath);
            runOnUiThread(() -> logView.append("\n" + output));
        }).start());
    }

    private String runRootCheck(String injectorSo, String pkg, String cheatSo) {
        StringBuilder sb = new StringBuilder();
        try {
            Process p = Runtime.getRuntime().exec("su");
            DataOutputStream os = new DataOutputStream(p.getOutputStream());
            os.writeBytes("setenforce 0\n");
            os.writeBytes("ls -la \"" + injectorSo + "\" \"" + cheatSo + "\"\n");
            os.writeBytes("pidof " + pkg + "\n");
            os.writeBytes("exit\n");
            os.flush();

            BufferedReader reader = new BufferedReader(new InputStreamReader(p.getInputStream()));
            BufferedReader errReader = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            String line;
            while ((line = reader.readLine()) != null) sb.append(line).append("\n");
            while ((line = errReader.readLine()) != null) sb.append("ERR: ").append(line).append("\n");
            p.waitFor();
        } catch (Exception e) {
            sb.append("Exception: ").append(e.getMessage());
        }
        return sb.toString();
    }
}
