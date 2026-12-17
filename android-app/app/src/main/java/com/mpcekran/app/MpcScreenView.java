package com.mpcekran.app;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

/**
 * Renders the 320x240 MPC Sample display with pixel-sharp nearest-neighbor scaling
 * (or optional bilinear smoothing). Supports direct touch gestures:
 *  - Swipe = Encoder turn (+/-)
 *  - Tap   = Encoder push
 */
public final class MpcScreenView extends View {

    public interface GestureListener {
        void onEncoderStep(int delta);
        void onEncoderPush();
    }

    private final Paint bmpPaint = new Paint();
    private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Rect srcRect = new Rect();
    private final RectF dstRect = new RectF();

    private Bitmap currentBitmap;
    private boolean smooth = false;
    private GestureListener listener;

    private float lastX, lastY, accum;
    private boolean moved;

    public MpcScreenView(Context context) {
        super(context);
        bmpPaint.setFilterBitmap(false);
        bmpPaint.setDither(false);

        borderPaint.setStyle(Paint.Style.STROKE);
        borderPaint.setColor(Color.parseColor("#2C3240"));
        borderPaint.setStrokeWidth(3f);

        textPaint.setColor(Color.parseColor("#8A93A6"));
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTextSize(34f);
    }

    public void setGestureListener(GestureListener listener) {
        this.listener = listener;
    }

    public void setSmooth(boolean smooth) {
        this.smooth = smooth;
        bmpPaint.setFilterBitmap(smooth);
        invalidate();
    }

    public boolean isSmooth() {
        return smooth;
    }

    public void setFrame(Bitmap bmp) {
        this.currentBitmap = bmp;
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        int vw = getWidth();
        int vh = getHeight();
        canvas.drawColor(Color.parseColor("#050608"));

        Bitmap b = currentBitmap;
        if (b != null && !b.isRecycled()) {
            int bw = b.getWidth();
            int bh = b.getHeight();
            float scale = Math.min((float) (vw - 8) / bw, (float) (vh - 8) / bh);
            float dw = bw * scale;
            float dh = bh * scale;
            float left = (vw - dw) * 0.5f;
            float top = (vh - dh) * 0.5f;
            srcRect.set(0, 0, bw, bh);
            dstRect.set(left, top, left + dw, top + dh);
            canvas.drawBitmap(b, srcRect, dstRect, bmpPaint);
        } else {
            textPaint.setTextSize(Math.max(24f, Math.min(vw, vh) * 0.055f));
            canvas.drawText("Čeka MPC Sample (USB-C)...", vw * 0.5f, vh * 0.5f, textPaint);
        }

        canvas.drawRect(1.5f, 1.5f, vw - 1.5f, vh - 1.5f, borderPaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        float dp = getResources().getDisplayMetrics().density;
        float stepPx = 22f * dp;

        switch (ev.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                lastX = ev.getX();
                lastY = ev.getY();
                accum = 0f;
                moved = false;
                return true;

            case MotionEvent.ACTION_MOVE:
                float dx = ev.getX() - lastX;
                float dy = ev.getY() - lastY;
                lastX = ev.getX();
                lastY = ev.getY();
                accum += dx + dy;
                if (Math.abs(accum) >= stepPx) {
                    int steps = (int) (accum / stepPx);
                    accum -= steps * stepPx;
                    moved = true;
                    performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
                    if (listener != null) listener.onEncoderStep(steps);
                }
                return true;

            case MotionEvent.ACTION_UP:
                if (!moved && listener != null) {
                    performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    listener.onEncoderPush();
                }
                return true;

            case MotionEvent.ACTION_CANCEL:
                return true;
        }
        return super.onTouchEvent(ev);
    }
}
