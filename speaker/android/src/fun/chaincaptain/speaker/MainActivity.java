package fun.chaincaptain.speaker;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.media.projection.MediaProjectionManager;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Captain Speaker: sends this TV box's sound to an M5Stack Chain Captain (Speaker tile) over Wi-Fi. */
public class MainActivity extends Activity {
    static final int REQ_CAPTURE = 1, REQ_PERMS = 2;
    TextView status;
    EditText host;
    SharedPreferences prefs;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        prefs = getSharedPreferences("speaker", MODE_PRIVATE);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER);
        col.setPadding(80, 60, 80, 60);
        col.setBackgroundColor(Color.rgb(16, 24, 32));
        TextView title = new TextView(this);
        title.setText("Captain Speaker");
        title.setTextSize(34);
        title.setTextColor(Color.WHITE);
        TextView help = new TextView(this);
        help.setText("Plays this TV box's sound on the Chain Captain. Open the Speaker tile on the Captain, then press Start.\n"
                + "Apps that block audio capture (Netflix, Spotify, the YouTube app) send silence; SmartTube and most others work.");
        help.setTextSize(16);
        help.setTextColor(Color.rgb(184, 196, 214));
        help.setPadding(0, 20, 0, 30);
        host = new EditText(this);
        host.setText(prefs.getString("host", "captain.local"));
        host.setTextColor(Color.WHITE);
        host.setSingleLine(true);
        Button start = new Button(this), stop = new Button(this);
        start.setText("Start");
        stop.setText("Stop");
        status = new TextView(this);
        status.setTextSize(18);
        status.setTextColor(Color.rgb(126, 217, 87));
        status.setPadding(0, 30, 0, 0);
        for (android.view.View v : new android.view.View[]{title, help, host, start, stop, status}) col.addView(v);
        setContentView(col);
        start.setOnClickListener(new android.view.View.OnClickListener() {
            @Override public void onClick(android.view.View v) { begin(); }
        });
        stop.setOnClickListener(new android.view.View.OnClickListener() {
            @Override public void onClick(android.view.View v) {
                stopService(new Intent(MainActivity.this, SenderService.class));
                status.setText("Stopped");
            }
        });
        start.requestFocus();
        status.setText(SenderService.running ? "Sending to " + SenderService.target : "Stopped");
    }

    void begin() {
        prefs.edit().putString("host", host.getText().toString().trim()).apply();
        if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO,
                    android.Manifest.permission.POST_NOTIFICATIONS}, REQ_PERMS);
            return;
        }
        MediaProjectionManager mpm = getSystemService(MediaProjectionManager.class);
        startActivityForResult(mpm.createScreenCaptureIntent(), REQ_CAPTURE);
    }

    @Override public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        if (req == REQ_PERMS && res.length > 0 && res[0] == PackageManager.PERMISSION_GRANTED) begin();
        else status.setText("Needs the microphone permission (it records the box's own sound, not a mic)");
    }

    @Override protected void onActivityResult(int req, int code, Intent data) {
        if (req != REQ_CAPTURE) return;
        if (code != RESULT_OK || data == null) { status.setText("Capture not allowed"); return; }
        Intent svc = new Intent(this, SenderService.class)
                .putExtra("code", code).putExtra("data", data).putExtra("host", host.getText().toString().trim());
        startForegroundService(svc);
        status.setText("Sending to " + host.getText().toString().trim());
    }
}
