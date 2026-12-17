package com.mpcekran.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

/**
 * Tactile Encoder jog wheel:
 *  - Drag smoothly to send relative CC 100 steps (+1 / -1)
 *  - Tap to push the encoder (Note 111)
 */
public final class EncoderWheelView extends View {

    public interface Listener {
        void onStep(int delta);
        void onPush();
    }

    private final Paint wheelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint ringPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint dotPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private float angleDeg = 0f;
    private boolean pressed = false;
    private float lastX, lastY, accum;
    private boolean moved;
    private Listener listener;

    public EncoderWheelView(Context context) {
        super(context);
        wheelPaint.setColor(Color.parseColor("#232834"));
        wheelPaint.setStyle(Paint.Style.FILL);

        ringPaint.setStyle(Paint.Style.STROKE);
        ringPaint.setColor(Color.parseColor("#485064"));

        dotPaint.setColor(Color.parseColor("#E52B3B"));
        dotPaint.setStyle(Paint.Style.FILL);

        textPaint.setColor(Color.parseColor("#A5AEBF"));
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setFakeBoldText(true);
    }

    public void setListener(Listener listener) {
        this.listener = listener;
    }

    public void nudgeAngle(int delta) {
        angleDeg += delta * 18f;
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float dp = getResources().getDisplayMetrics().density;
        float cx = getWidth() * 0.5f;
        float cy = getHeight() * 0.5f;
        float r = Math.min(cx, cy) - 4 * dp;
        if (r <= 4) return;

        ringPaint.setStrokeWidth(2.5f * dp);
        ringPaint.setColor(pressed ? Color.parseColor("#E52B3B") : Color.parseColor("#485064"));

        canvas.drawCircle(cx, cy, r, wheelPaint);
        canvas.drawCircle(cx, cy, r, ringPaint);

        double rad = Math.toRadians(angleDeg - 90.0);
        float dx = cx + (float) Math.cos(rad) * (r * 0.68f);
        float dy = cy + (float) Math.sin(rad) * (r * 0.68f);
        canvas.drawCircle(dx, dy, 4.2f * dp, dotPaint);

        textPaint.setTextSize(Math.max(10 * dp, r * 0.28f));
        canvas.drawText("PUSH", cx, cy + textPaint.getTextSize() * 0.35f, textPaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        float dp = getResources().getDisplayMetrics().density;
        float stepPx = 15f * dp;

        switch (ev.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                getParent().requestDisallowInterceptTouchEvent(true);
                pressed = true;
                moved = false;
                lastX = ev.getX();
                lastY = ev.getY();
                accum = 0f;
                invalidate();
                return true;

            case MotionEvent.ACTION_MOVE:
                float d = (ev.getX() - lastX) - (ev.getY() - lastY);
                lastX = ev.getX();
                lastY = ev.getY();
                accum += d;
                if (Math.abs(accum) >= stepPx) {
                    int steps = (int) (accum / stepPx);
                    accum -= steps * stepPx;
                    moved = true;
                    angleDeg += steps * 18f;
                    performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
                    invalidate();
                    if (listener != null) listener.onStep(steps);
                }
                return true;

            case MotionEvent.ACTION_UP:
                pressed = false;
                invalidate();
                if (!moved && listener != null) {
                    performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    listener.onPush();
                }
                return true;

            case MotionEvent.ACTION_CANCEL:
                pressed = false;
                invalidate();
                return true;
        }
        return super.onTouchEvent(ev);
    }
}
