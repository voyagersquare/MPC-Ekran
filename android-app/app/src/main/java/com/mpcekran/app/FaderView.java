package com.mpcekran.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

/**
 * Tactile MPC Fader view (MIDI CC 20; 0..127).
 * Automatically adapts between vertical (landscape/tablet) and horizontal (portrait/phone).
 */
public final class FaderView extends View {

    public interface OnValueChangeListener {
        void onValueChanged(int value);
    }

    private final Paint cardPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint capPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint linePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    private boolean horizontal = false;
    private int value = 100;
    private long lastUserTouchMs = 0;
    private OnValueChangeListener listener;

    public FaderView(Context context) {
        super(context);
        cardPaint.setColor(Color.parseColor("#161920"));
        trackPaint.setColor(Color.parseColor("#0A0C10"));
        fillPaint.setColor(Color.parseColor("#88E52B3B"));
        capPaint.setColor(Color.parseColor("#383E4E"));
        linePaint.setColor(Color.parseColor("#E52B3B"));
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setFakeBoldText(true);
    }

    public void setHorizontal(boolean horizontal) {
        this.horizontal = horizontal;
        invalidate();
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

        rect.set(0, 0, w, h);
        canvas.drawRoundRect(rect, 12 * dp, 12 * dp, cardPaint);

        float pct = value / 127f;
        textPaint.setTextSize(11 * dp);

        if (!horizontal) {
            textPaint.setColor(Color.parseColor("#8A93A6"));
            canvas.drawText("FADER", w * 0.5f, 18 * dp, textPaint);
            textPaint.setColor(Color.parseColor("#EEF1F6"));
            canvas.drawText(String.valueOf(value), w * 0.5f, h - 8 * dp, textPaint);

            float tTop = 26 * dp;
            float tBot = h - 24 * dp;
            float tLeft = w * 0.22f;
            float tRight = w * 0.78f;
            rect.set(tLeft, tTop, tRight, tBot);
            canvas.drawRoundRect(rect, 8 * dp, 8 * dp, trackPaint);

            float yPos = tBot - pct * (tBot - tTop);
            rect.set(tLeft + 2 * dp, yPos, tRight - 2 * dp, tBot - 2 * dp);
            canvas.drawRoundRect(rect, 6 * dp, 6 * dp, fillPaint);

            float capH = 22 * dp;
            float capTop = Math.max(tTop, Math.min(tBot - capH, yPos - capH * 0.5f));
            rect.set(tLeft - 2 * dp, capTop, tRight + 2 * dp, capTop + capH);
            canvas.drawRoundRect(rect, 6 * dp, 6 * dp, capPaint);

            float midY = capTop + capH * 0.5f;
            canvas.drawRect(tLeft + 4 * dp, midY - 1.5f * dp, tRight - 4 * dp, midY + 1.5f * dp, linePaint);
        } else {
            textPaint.setColor(Color.parseColor("#8A93A6"));
            canvas.drawText("FADER", 28 * dp, h * 0.5f + 4 * dp, textPaint);
            textPaint.setColor(Color.parseColor("#EEF1F6"));
            canvas.drawText(String.valueOf(value), w - 24 * dp, h * 0.5f + 4 * dp, textPaint);

            float tLeft = 58 * dp;
            float tRight = w - 48 * dp;
            float tTop = h * 0.22f;
            float tBot = h * 0.78f;
            rect.set(tLeft, tTop, tRight, tBot);
            canvas.drawRoundRect(rect, 8 * dp, 8 * dp, trackPaint);

            float xPos = tLeft + pct * (tRight - tLeft);
            rect.set(tLeft + 2 * dp, tTop + 2 * dp, xPos, tBot - 2 * dp);
            canvas.drawRoundRect(rect, 6 * dp, 6 * dp, fillPaint);

            float capW = 24 * dp;
            float capLeft = Math.max(tLeft, Math.min(tRight - capW, xPos - capW * 0.5f));
            rect.set(capLeft, tTop - 2 * dp, capLeft + capW, tBot + 2 * dp);
            canvas.drawRoundRect(rect, 6 * dp, 6 * dp, capPaint);

            float midX = capLeft + capW * 0.5f;
            canvas.drawRect(midX - 1.5f * dp, tTop + 4 * dp, midX + 1.5f * dp, tBot - 4 * dp, linePaint);
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        float dp = getResources().getDisplayMetrics().density;
        int action = ev.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) {
            getParent().requestDisallowInterceptTouchEvent(true);
            float ratio;
            if (!horizontal) {
                float tTop = 26 * dp;
                float tBot = getHeight() - 24 * dp;
                ratio = 1f - (ev.getY() - tTop) / Math.max(1f, tBot - tTop);
            } else {
                float tLeft = 58 * dp;
                float tRight = getWidth() - 48 * dp;
                ratio = (ev.getX() - tLeft) / Math.max(1f, tRight - tLeft);
            }
            int nv = Math.max(0, Math.min(127, Math.round(ratio * 127f)));
            lastUserTouchMs = System.currentTimeMillis();
            if (nv != value || action == MotionEvent.ACTION_UP) {
                value = nv;
                invalidate();
                if (listener != null) listener.onValueChanged(value);
            }
            return true;
        }
        return super.onTouchEvent(ev);
    }
}
