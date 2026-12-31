package fun.chaincaptain.speaker;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioPlaybackCaptureConfiguration;
import android.media.AudioRecord;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.util.Random;

/**
 * Captures what other apps play (AudioPlaybackCapture, Android 10+) and sends it to the Chain Captain's Speaker
 * tile as RTP: L16 (16-bit big-endian PCM), 48 kHz, mono, 640 samples per packet, UDP port 46000. Same stream as
 * the Mac and Linux senders.
 */
public class SenderService extends Service {
    static final String TAG = "CaptainSpeaker";
    static final int RATE = 48000, SAMPLES = 640, PORT = 46000;
    static volatile boolean running = false;
    static volatile String target = "";
    MediaProjection projection;
    volatile InetAddress found;                    // the Captain, found with Android's service discovery
    NsdManager nsd;
    NsdManager.DiscoveryListener discovery;
    AudioRecord rec;
    Thread worker;

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null || running) return START_NOT_STICKY;
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("speaker", "Captain Speaker", NotificationManager.IMPORTANCE_LOW));
        Notification n = new Notification.Builder(this, "speaker").setContentTitle("Sending sound to the Chain Captain")
                .setSmallIcon(android.R.drawable.ic_lock_silent_mode_off).build();
        startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);   // must come before getMediaProjection
        MediaProjectionManager mpm = getSystemService(MediaProjectionManager.class);
        projection = mpm.getMediaProjection(intent.getIntExtra("code", 0), intent.getParcelableExtra("data"));
        if (projection == null) { stopSelf(); return START_NOT_STICKY; }
        projection.registerCallback(new MediaProjection.Callback() {
            @Override public void onStop() { stopSelf(); }
        }, new Handler(Looper.getMainLooper()));
        String host = intent.getStringExtra("host");
        target = host == null || host.isEmpty() ? "captain.local" : host;
        AudioPlaybackCaptureConfiguration cfg = new AudioPlaybackCaptureConfiguration.Builder(projection)
                .addMatchingUsage(AudioAttributes.USAGE_MEDIA).addMatchingUsage(AudioAttributes.USAGE_GAME)
                .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN).build();
        AudioFormat fmt = new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_IN_MONO).build();
        int min = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        try {
            rec = new AudioRecord.Builder().setAudioFormat(fmt).setBufferSizeInBytes(Math.max(min, RATE * 2 / 5))
                    .setAudioPlaybackCaptureConfig(cfg).build();
        } catch (SecurityException e) { Log.e(TAG, "no RECORD_AUDIO", e); stopSelf(); return START_NOT_STICKY; }
        rec.startRecording();
        running = true;
        if (target.endsWith(".local")) startDiscovery(target.substring(0, target.length() - 6));
        worker = new Thread(new Runnable() { @Override public void run() { send(); } }, "captain-sender");
        worker.start();
        return START_NOT_STICKY;
    }

    void send() {
        short[] pcm = new short[SAMPLES];
        byte[] pkt = new byte[12 + SAMPLES * 2];
        int seq = new Random().nextInt(65536), ts = new Random().nextInt();
        int ssrc = new Random().nextInt();
        pkt[0] = (byte) 0x80;                       // RTP version 2
        pkt[1] = 96;                                // dynamic payload type (L16/48000/1)
        pkt[8] = (byte) (ssrc >> 24); pkt[9] = (byte) (ssrc >> 16); pkt[10] = (byte) (ssrc >> 8); pkt[11] = (byte) ssrc;
        InetAddress addr = null;
        long lastResolve = 0, lastLog = 0, sent = 0;
        int peak = 0;
        try (DatagramSocket sock = new DatagramSocket()) {
            while (running) {
                int n = 0;
                while (n < SAMPLES && running) {
                    int r = rec.read(pcm, n, SAMPLES - n);
                    if (r < 0) { running = false; break; }
                    n += r;
                }
                if (!running) break;
                long now = System.currentTimeMillis();
                if (addr == null && found != null && target.endsWith(".local")) addr = found;   // discovered _rtp._udp
                if (addr == null && now - lastResolve > 3000) {
                    lastResolve = now;
                    // Android TV 14 can't resolve ".local" names through DNS, so .local names come from discovery;
                    // anything else (an IP or a normal host name) resolves directly.
                    if (!target.endsWith(".local")) {
                        try { addr = InetAddress.getByName(target); } catch (Exception e) { Log.w(TAG, "can't resolve " + target); }
                    } else Log.w(TAG, "looking for the Captain (_rtp._udp) on the network...");
                }
                pkt[2] = (byte) (seq >> 8); pkt[3] = (byte) seq;
                pkt[4] = (byte) (ts >> 24); pkt[5] = (byte) (ts >> 16); pkt[6] = (byte) (ts >> 8); pkt[7] = (byte) ts;
                for (int i = 0; i < SAMPLES; i++) {
                    pkt[12 + 2 * i] = (byte) (pcm[i] >> 8); pkt[13 + 2 * i] = (byte) pcm[i];
                    peak = Math.max(peak, Math.abs(pcm[i]));
                }
                if (now - lastLog > 5000) {                 // for `adb logcat -s CaptainSpeaker`
                    lastLog = now;
                    Log.i(TAG, "to " + (addr == null ? "(nobody yet)" : addr.getHostAddress()) + ": " + sent
                            + " packets, peak level " + peak + (peak < 64 ? " (silence: is the app blocking capture?)" : ""));
                    peak = 0;
                }
                seq = (seq + 1) & 0xFFFF;
                ts += SAMPLES;
                if (addr != null) {
                    try { sock.send(new DatagramPacket(pkt, pkt.length, addr, PORT)); sent++; }
                    catch (Exception e) { addr = null; }    // network changed: resolve again
                }
            }
        } catch (Exception e) {
            Log.e(TAG, "sender stopped", e);
        }
    }

    /** The Captain announces "_rtp._udp" (instance "captain"); resolve it to its address. */
    void startDiscovery(final String name) {
        nsd = getSystemService(NsdManager.class);
        discovery = new NsdManager.DiscoveryListener() {
            @Override public void onDiscoveryStarted(String t) { }
            @Override public void onDiscoveryStopped(String t) { }
            @Override public void onStartDiscoveryFailed(String t, int e) { Log.w(TAG, "discovery failed " + e); }
            @Override public void onStopDiscoveryFailed(String t, int e) { }
            @Override public void onServiceLost(NsdServiceInfo s) { }
            @Override public void onServiceFound(NsdServiceInfo s) {
                if (!s.getServiceName().toLowerCase().startsWith(name.toLowerCase())) return;
                nsd.resolveService(s, new NsdManager.ResolveListener() {
                    @Override public void onResolveFailed(NsdServiceInfo i, int e) { Log.w(TAG, "resolve failed " + e); }
                    @Override public void onServiceResolved(NsdServiceInfo i) {
                        found = i.getHost();
                        Log.i(TAG, "found the Captain at " + found.getHostAddress());
                    }
                });
            }
        };
        nsd.discoverServices("_rtp._udp", NsdManager.PROTOCOL_DNS_SD, discovery);
    }

    @Override public void onDestroy() {
        running = false;
        if (nsd != null && discovery != null) { try { nsd.stopServiceDiscovery(discovery); } catch (Exception ignored) { } }
        try { if (worker != null) worker.join(500); } catch (InterruptedException ignored) { }
        if (rec != null) { rec.stop(); rec.release(); }
        if (projection != null) projection.stop();
        super.onDestroy();
    }
}
