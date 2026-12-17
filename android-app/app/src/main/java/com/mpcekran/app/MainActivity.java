package com.mpcekran.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Main Activity for MPC Ekran:
 *  - Full-screen immersive dark UI with keep-screen-on
 *  - Adapts seamlessly between tablet landscape (Xiaomi Pad SE 8.7)
 *    and phone portrait/landscape (Xiaomi 17T Pro)
 *  - Controls: ONLY B1, B2, B3 + Encoder (turn & push) + K1, K2, K3 + Fader
 */
public final class MainActivity extends Activity implements MpcClient.Callbacks {

    private static final String PREFS = "mpc_ekran_prefs";
    private static final String KEY_HOST = "host";
    private static final String DEFAULT_HOST = "192.168.155.1:7420";

    private UsbNetworkHelper usbNet;
    private MpcClient client;

    private View statusDot;
    private TextView statusLabel;
    private Button toggleCtrlBtn;
    private Button sharpBtn;

    private LinearLayout workspace;
    private LinearLayout centerCol;
    private LinearLayout bRow;
    private LinearLayout rightCol;
    private LinearLayout knobsRow;
    private LinearLayout encPanel;

    private MpcScreenView screenView;
    private FaderView faderView;
    private RotaryKnobView knobK1, knobK2, knobK3;
    private EncoderWheelView encoderWheel;

    private boolean controlsVisible = true;
    private boolean isPortrait = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        usbNet = new UsbNetworkHelper(this, available -> runOnUiThread(() -> {
            if (available && client != null) client.reconnectNow();
        }));
        client = new MpcClient(usbNet, this);

        SharedPreferences sp = getSharedPreferences(PREFS, MODE_PRIVATE);
        client.setHost(sp.getString(KEY_HOST, DEFAULT_HOST));

        setContentView(buildRootUi());
        applyOrientation(getResources().getConfiguration());
        enableImmersive();
    }

    @Override
    protected void onStart() {
        super.onStart();
        usbNet.start();
        client.start();
    }

    @Override
    protected void onStop() {
        super.onStop();
        client.stop();
        usbNet.stop();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) enableImmersive();
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyOrientation(newConfig);
        enableImmersive();
    }

    private void enableImmersive() {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController ctrl = getWindow().getInsetsController();
            if (ctrl != null) {
                ctrl.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                ctrl.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            //noinspection deprecation
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private GradientDrawable roundBg(int color, int strokeColor, int radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(radiusDp));
        if (strokeColor != 0) d.setStroke(dp(1), strokeColor);
        return d;
    }

    private View buildRootUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#0D0F13"));

        // ---- Top bar ----
        LinearLayout topBar = new LinearLayout(this);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setBackgroundColor(Color.parseColor("#161920"));
        topBar.setPadding(dp(12), dp(6), dp(12), dp(6));

        statusDot = new View(this);
        statusDot.setBackground(roundBg(Color.parseColor("#E52B3B"), 0, 6));
        LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(10), dp(10));
        dotLp.setMarginEnd(dp(8));
        topBar.addView(statusDot, dotLp);

        TextView title = new TextView(this);
        title.setText("MPC EKRAN");
        title.setTextColor(Color.parseColor("#EEF1F6"));
        title.setTextSize(13f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        LinearLayout.LayoutParams titleLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        titleLp.setMarginEnd(dp(10));
        topBar.addView(title, titleLp);

        statusLabel = new TextView(this);
        statusLabel.setText("Spajanje...");
        statusLabel.setTextColor(Color.parseColor("#8A93A6"));
        statusLabel.setTextSize(11f);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        topBar.addView(statusLabel, stLp);

        toggleCtrlBtn = makeTopButton("Kontrole");
        toggleCtrlBtn.setOnClickListener(v -> {
            controlsVisible = !controlsVisible;
            updateControlVisibility();
        });
        topBar.addView(toggleCtrlBtn);

        sharpBtn = makeTopButton("Oštro");
        sharpBtn.setOnClickListener(v -> {
            boolean sm = !screenView.isSmooth();
            screenView.setSmooth(sm);
            sharpBtn.setText(sm ? "Glatko" : "Oštro");
        });
        topBar.addView(sharpBtn);

        Button ipBtn = makeTopButton("IP");
        ipBtn.setOnClickListener(v -> showHostDialog());
        topBar.addView(ipBtn);

        root.addView(topBar, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        // ---- Workspace ----
        workspace = new LinearLayout(this);
        workspace.setPadding(dp(8), dp(8), dp(8), dp(8));

        // Fader
        faderView = new FaderView(this);
        faderView.setListener(val -> client.sendCc("fader", val));

        // Center column (B1/B2/B3 + Screen)
        centerCol = new LinearLayout(this);
        centerCol.setOrientation(LinearLayout.VERTICAL);

        bRow = new LinearLayout(this);
        bRow.setOrientation(LinearLayout.HORIZONTAL);
        bRow.addView(makeHoldButton("B1", "b1"), makeWeightLp(1f, 0, 4));
        bRow.addView(makeHoldButton("B2", "b2"), makeWeightLp(1f, 4, 4));
        bRow.addView(makeHoldButton("B3", "b3"), makeWeightLp(1f, 4, 0));

        LinearLayout.LayoutParams bRowLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(42));
        bRowLp.bottomMargin = dp(8);
        centerCol.addView(bRow, bRowLp);

        screenView = new MpcScreenView(this);
        screenView.setGestureListener(new MpcScreenView.GestureListener() {
            @Override
            public void onEncoderStep(int delta) {
                encoderWheel.nudgeAngle(delta);
                client.sendEncoder(delta);
            }

            @Override
            public void onEncoderPush() {
                client.sendButton("enc", "tap");
            }
        });
        centerCol.addView(screenView, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        // Right/Control column (K1..K3 + Encoder)
        rightCol = new LinearLayout(this);
        rightCol.setBackground(roundBg(Color.parseColor("#161920"), Color.parseColor("#2C3240"), 14));
        rightCol.setPadding(dp(8), dp(8), dp(8), dp(8));

        knobsRow = new LinearLayout(this);
        knobsRow.setOrientation(LinearLayout.HORIZONTAL);
        knobK1 = new RotaryKnobView(this, "K1");
        knobK2 = new RotaryKnobView(this, "K2");
        knobK3 = new RotaryKnobView(this, "K3");
        knobK1.setListener(v -> client.sendCc("k1", v));
        knobK2.setListener(v -> client.sendCc("k2", v));
        knobK3.setListener(v -> client.sendCc("k3", v));
        knobsRow.addView(knobK1, makeWeightLp(1f, 0, 3));
        knobsRow.addView(knobK2, makeWeightLp(1f, 3, 3));
        knobsRow.addView(knobK3, makeWeightLp(1f, 3, 0));

        encPanel = new LinearLayout(this);
        encPanel.setOrientation(LinearLayout.VERTICAL);
        encPanel.setGravity(Gravity.CENTER);
        encPanel.setBackground(roundBg(Color.parseColor("#1E222C"), Color.parseColor("#2C3240"), 12));
        encPanel.setPadding(dp(8), dp(6), dp(8), dp(6));

        TextView encLbl = new TextView(this);
        encLbl.setText("ENKODER");
        encLbl.setTextColor(Color.parseColor("#8A93A6"));
        encLbl.setTextSize(10f);
        encLbl.setTypeface(Typeface.DEFAULT_BOLD);
        encPanel.addView(encLbl);

        encoderWheel = new EncoderWheelView(this);
        encoderWheel.setListener(new EncoderWheelView.Listener() {
            @Override
            public void onStep(int delta) {
                client.sendEncoder(delta);
            }

            @Override
            public void onPush() {
                client.sendButton("enc", "tap");
            }
        });
        encPanel.addView(encoderWheel, new LinearLayout.LayoutParams(dp(86), dp(86)));

        LinearLayout stepRow = new LinearLayout(this);
        stepRow.setOrientation(LinearLayout.HORIZONTAL);
        Button minusBtn = makeStepButton("◀", -1);
        Button plusBtn = makeStepButton("▶", 1);
        stepRow.addView(minusBtn, makeWeightLp(1f, 0, 3));
        stepRow.addView(plusBtn, makeWeightLp(1f, 3, 0));
        LinearLayout.LayoutParams srLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(36));
        srLp.topMargin = dp(6);
        encPanel.addView(stepRow, srLp);

        root.addView(workspace, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        return root;
    }

    private void applyOrientation(Configuration cfg) {
        isPortrait = (cfg.orientation == Configuration.ORIENTATION_PORTRAIT);
        workspace.removeAllViews();
        rightCol.removeAllViews();

        if (!isPortrait) {
            // Landscape (Xiaomi Pad SE 8.7 & rotated phone)
            workspace.setOrientation(LinearLayout.HORIZONTAL);
            faderView.setHorizontal(false);

            LinearLayout.LayoutParams fLp = new LinearLayout.LayoutParams(dp(66), LinearLayout.LayoutParams.MATCH_PARENT);
            fLp.setMarginEnd(dp(8));
            workspace.addView(faderView, fLp);

            LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f);
            workspace.addView(centerCol, cLp);

            rightCol.setOrientation(LinearLayout.VERTICAL);
            LinearLayout.LayoutParams krLp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, dp(96));
            krLp.bottomMargin = dp(8);
            rightCol.addView(knobsRow, krLp);

            encoderWheel.setLayoutParams(new LinearLayout.LayoutParams(dp(94), dp(94)));
            rightCol.addView(encPanel, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

            LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(dp(186), LinearLayout.LayoutParams.MATCH_PARENT);
            rLp.setMarginStart(dp(8));
            workspace.addView(rightCol, rLp);
        } else {
            // Portrait (Xiaomi 17T Pro vertical)
            workspace.setOrientation(LinearLayout.VERTICAL);
            faderView.setHorizontal(true);

            LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f);
            cLp.bottomMargin = dp(8);
            workspace.addView(centerCol, cLp);

            rightCol.setOrientation(LinearLayout.HORIZONTAL);
            rightCol.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams krLp = new LinearLayout.LayoutParams(0, dp(104), 1f);
            krLp.setMarginEnd(dp(8));
            rightCol.addView(knobsRow, krLp);

            encoderWheel.setLayoutParams(new LinearLayout.LayoutParams(dp(68), dp(68)));
            rightCol.addView(encPanel, new LinearLayout.LayoutParams(dp(132), LinearLayout.LayoutParams.WRAP_CONTENT));

            LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            rLp.bottomMargin = dp(8);
            workspace.addView(rightCol, rLp);

            workspace.addView(faderView, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, dp(56)));
        }

        updateControlVisibility();
    }

    private void updateControlVisibility() {
        int vis = controlsVisible ? View.VISIBLE : View.GONE;
        faderView.setVisibility(vis);
        rightCol.setVisibility(vis);
        bRow.setVisibility(vis);
        toggleCtrlBtn.setBackground(roundBg(
                controlsVisible ? Color.parseColor("#1E222C") : Color.parseColor("#E52B3B"),
                Color.parseColor("#2C3240"), 8));
    }

    private LinearLayout.LayoutParams makeWeightLp(float w, int leftDp, int rightDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, w);
        lp.leftMargin = dp(leftDp);
        lp.rightMargin = dp(rightDp);
        return lp;
    }

    private Button makeTopButton(String text) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.parseColor("#EEF1F6"));
        b.setTextSize(12f);
        b.setBackground(roundBg(Color.parseColor("#1E222C"), Color.parseColor("#2C3240"), 8));
        b.setPadding(dp(10), dp(4), dp(10), dp(4));
        b.setMinimumHeight(0);
        b.setMinHeight(0);
        b.setMinimumWidth(0);
        b.setMinWidth(0);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, dp(32));
        lp.setMarginStart(dp(6));
        b.setLayoutParams(lp);
        return b;
    }

    private Button makeHoldButton(String label, String id) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextColor(Color.parseColor("#EEF1F6"));
        b.setTextSize(14f);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(roundBg(Color.parseColor("#1E222C"), Color.parseColor("#2C3240"), 10));
        b.setOnTouchListener((v, ev) -> {
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN) {
                v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                b.setBackground(roundBg(Color.parseColor("#E52B3B"), Color.parseColor("#FF5463"), 10));
                client.sendButton(id, "down");
                return true;
            } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                b.setBackground(roundBg(Color.parseColor("#1E222C"), Color.parseColor("#2C3240"), 10));
                client.sendButton(id, "up");
                return true;
            }
            return false;
        });
        return b;
    }

    private Button makeStepButton(String label, int delta) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextColor(Color.parseColor("#EEF1F6"));
        b.setTextSize(15f);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(roundBg(Color.parseColor("#12151C"), Color.parseColor("#2C3240"), 8));
        b.setPadding(0, 0, 0, 0);
        b.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
            encoderWheel.nudgeAngle(delta);
            client.sendEncoder(delta);
        });
        return b;
    }

    private void showHostDialog() {
        EditText input = new EditText(this);
        input.setSingleLine(true);
        SharedPreferences sp = getSharedPreferences(PREFS, MODE_PRIVATE);
        input.setText(sp.getString(KEY_HOST, DEFAULT_HOST));
        new AlertDialog.Builder(this)
                .setTitle("Adresa MPC Samplea")
                .setMessage("Zadano za USB-C: " + DEFAULT_HOST)
                .setView(input)
                .setPositiveButton("Spremi", (d, w) -> {
                    String host = input.getText().toString().trim();
                    if (host.isEmpty()) host = DEFAULT_HOST;
                    sp.edit().putString(KEY_HOST, host).apply();
                    client.setHost(host);
                })
                .setNegativeButton("Odustani", null)
                .show();
    }

    @Override
    public void onFrame(Bitmap bitmap) {
        runOnUiThread(() -> screenView.setFrame(bitmap));
    }

    @Override
    public void onStatus(boolean connected, boolean hooked, int w, int h, int k1, int k2, int k3, int fader) {
        runOnUiThread(() -> {
            if (connected) {
                int dotColor = hooked ? Color.parseColor("#27C96F") : Color.parseColor("#F5A623");
                statusDot.setBackground(roundBg(dotColor, 0, 6));
                statusLabel.setText(hooked
                        ? ("USB-C · " + w + "×" + h + (usbNet.hasUsbNetwork() ? " · ETH" : ""))
                        : "Samo ekran (čeka MIDI)");
                if (k1 >= 0) knobK1.syncFromDevice(k1);
                if (k2 >= 0) knobK2.syncFromDevice(k2);
                if (k3 >= 0) knobK3.syncFromDevice(k3);
                if (fader >= 0) faderView.syncFromDevice(fader);
            } else {
                statusDot.setBackground(roundBg(Color.parseColor("#E52B3B"), 0, 6));
                statusLabel.setText(usbNet.hasUsbNetwork()
                        ? "USB spojen · čeka MPC Ekran..."
                        : "Spoji MPC Sample USB-C kabelom");
            }
        });
    }
}
