package com.mpcekran.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

/**
 * Tactile vertical-drag rotary knob for K1, K2, and K3 (MIDI CC 16, 17, 18; 0..127).
 */
public final class RotaryKnobView extends View {

    public interface OnValueChangeListener {
        void onValueChanged(int value);
    }

    private final String label;
    private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint arcPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint needlePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF arcRect = new RectF();
    private final RectF cardRect = new RectF();

    private int value = 64;
    private float startY;
    private int startVal;
    private long lastUserTouchMs = 0;
    private OnValueChangeListener listener;

    public RotaryKnobView(Context context, String label) {
        super(context);
        this.label = label;

        bgPaint.setColor(Color.parseColor("#1E222C"));
        bgPaint.setStyle(Paint.Style.FILL);

        trackPaint.setColor(Color.parseColor("#2C3240"));
        trackPaint.setStyle(Paint.Style.STROKE);
        trackPaint.setStrokeCap(Paint.Cap.ROUND);

        arcPaint.setColor(Color.parseColor("#E52B3B"));
        arcPaint.setStyle(Paint.Style.STROKE);
        arcPaint.setStrokeCap(Paint.Cap.ROUND);

        needlePaint.setColor(Color.parseColor("#EEF1F6"));
        needlePaint.setStrokeCap(Paint.Cap.ROUND);

        textPaint.setTextAlign(Paint.Align.CENTER);
    }

    public void setListener(OnValueChangeListener listener) {
        this.listener = listener;
    }

    public void syncFromDevice(int v) {
        if (v < 0 || v > 127) return;
        if (System.currentTimeMillis() - lastUserTouchMs < 900) return;
        if (this.value != v) {
            this.value = v;
            invalidate();
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        int w = getWidth();
        int h = getHeight();
        float dp = getResources().getDisplayMetrics().density;

        cardRect.set(2 * dp, 2 * dp, w - 2 * dp, h - 2 * dp);
        canvas.drawRoundRect(cardRect, 10 * dp, 10 * dp, bgPaint);

        float labelSize = Math.max(10 * dp, Math.min(w, h) * 0.14f);
        textPaint.setTextSize(labelSize);
        textPaint.setColor(Color.parseColor("#8A93A6"));
        textPaint.setFakeBoldText(true);
        canvas.drawText(label, w * 0.5f, labelSize + 5 * dp, textPaint);

        float valSize = Math.max(11 * dp, Math.min(w, h) * 0.15f);
        textPaint.setTextSize(valSize);
        textPaint.setColor(Color.parseColor("#EEF1F6"));
        canvas.drawText(String.valueOf(value), w * 0.5f, h - 6 * dp, textPaint);

        float topY = labelSize + 10 * dp;
        float botY = h - valSize - 10 * dp;
        float avail = Math.max(16 * dp, Math.min(w - 16 * dp, botY - topY));
        float cx = w * 0.5f;
        float cy = (topY + botY) * 0.5f;
        float r = avail * 0.44f;

        float stroke = Math.max(3.5f * dp, r * 0.22f);
        trackPaint.setStrokeWidth(stroke);
        arcPaint.setStrokeWidth(stroke);
        needlePaint.setStrokeWidth(Math.max(2.2f * dp, r * 0.12f));

        arcRect.set(cx - r, cy - r, cx + r, cy + r);
        canvas.drawArc(arcRect, 135f, 270f, false, trackPaint);
        float sweep = (value / 127f) * 270f;
        canvas.drawArc(arcRect, 135f, sweep, false, arcPaint);

        double rad = Math.toRadians(135.0 + sweep);
        float nx = cx + (float) Math.cos(rad) * (r * 0.72f);
        float ny = cy + (float) Math.sin(rad) * (r * 0.72f);
        canvas.drawLine(cx, cy, nx, ny, needlePaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        float dp = getResources().getDisplayMetrics().density;
        switch (ev.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                getParent().requestDisallowInterceptTouchEvent(true);
                startY = ev.getY();
                startVal = value;
                lastUserTouchMs = System.currentTimeMillis();
                return true;

            case MotionEvent.ACTION_MOVE:
                float dy = startY - ev.getY();
                int nv = Math.max(0, Math.min(127, Math.round(startVal + (dy / (1.4f * dp)))));
                lastUserTouchMs = System.currentTimeMillis();
                if (nv != value) {
                    value = nv;
                    invalidate();
                    if (listener != null) listener.onValueChanged(value);
                }
                return true;

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                lastUserTouchMs = System.currentTimeMillis();
                if (listener != null) listener.onValueChanged(value);
                return true;
        }
        return super.onTouchEvent(ev);
    }
}
