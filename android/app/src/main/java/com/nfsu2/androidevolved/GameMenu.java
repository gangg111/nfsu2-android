package com.nfsu2.androidevolved;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;
import java.util.function.IntConsumer;
import java.util.function.Supplier;

/**
 * The overlay's menus, drawn like the game's own option screens (and the PC builder): a black frame
 * with the title in lime, a grey panel of rows (label on the left, value on the right, round arrow
 * buttons on the selected one, the green volume bar for amounts) and outlined buttons below it;
 * questions in the game's dialog (olive border, grey buttons). Laid out in a 1600x900 space scaled
 * to the screen and centred. Invisible and transparent to touches while nothing is open, so it can
 * sit over the touch controls in the same non-focusable window (a focusable one would take the
 * activity's focus and with it the controls).
 */
final class GameMenu extends View {
    static final class Item {
        final String label;
        Supplier<String> value;          // shown on the right; null for an action row
        Runnable left, right, activate;  // choice rows cycle with left/right; action rows activate
        Supplier<Float> amount;          // 0..1: a slider row with the green bar
        Consumer<Float> setAmount;
        float step;                      // a slider's step for the pad and the arrows (0: 5% and 10%)
        Supplier<Boolean> visible;       // null: always shown
        Supplier<Boolean> enabled;       // null: always; a disabled row is drawn greyed out and does nothing
        Item(String label) { this.label = label; }
        boolean choice() { return left != null || right != null; }
    }
    static final class Screen {
        final String title;
        final List<Item> items = new ArrayList<>();
        String[] buttons = new String[0];   // drawn top to bottom at the lower right
        IntConsumer pressed;                // index into buttons
        Screen(String title) { this.title = title; }
        Item add(String label) { Item item = new Item(label); items.add(item); return item; }
    }

    // Game palette (the same as the builder's).
    private static final int FRAME = 0xFF040404, PANEL = 0xFF7C7878, ROW_SELECTED = 0xFF404040, ROW_TEXT = 0xFF303030,
            LIME = 0xFFCCF08C, WHITE = 0xFFFCFCFC, CIRCLE = 0xFFA8A8A8, BUTTON_BORDER = 0xFF888888, BUTTON_FILL = 0xFF060604,
            DIALOG_BORDER = 0xFFC0D4A4, DIALOG_INNER = 0xFF686868, DIALOG_BUTTON = 0xFF585858, DIALOG_BUTTON_TEXT = 0xFF949494,
            TRACK = 0xFF60605E, GREEN = 0xFF68BA28, DISABLED = 0xFF5E5A5A, DISABLED_SELECTED = 0xFF6C6868;
    static final float W = 1600, H = 900;
    private static final float ROW_TOP = 196, ROW_H = 78, PANEL_BOTTOM = 740;

    private static Typeface semiBold, bold;
    static Typeface font(Context context, boolean heavy) {
        if (semiBold == null) {
            semiBold = Typeface.createFromAsset(context.getAssets(), "fonts/BarlowCondensed-SemiBoldItalic.ttf");
            bold = Typeface.createFromAsset(context.getAssets(), "fonts/BarlowCondensed-BoldItalic.ttf");
        }
        return heavy ? bold : semiBold;
    }

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final TextPaint text = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private Screen screen;
    private int row, pressedButton = -1, padButton = -1;   // padButton: the lower-right button a pad has selected
    private float scroll, scrollMax, dragStartY, scrollStart; private boolean dragging, sliding;
    // A question on top of the screen (or alone).
    private String dialogText; private String[] dialogButtons; private IntConsumer dialogChosen; private int dialogSelected;
    private Runnable onClose;
    private float scale = 1, offsetX, offsetY;

    GameMenu(Context context) {
        super(context);
        line.setStyle(Paint.Style.STROKE);
        text.setTypeface(font(context, false));
    }

    /** The rows shown now: a row can depend on another (sensitivity only with tilt steering on). */
    private List<Item> shown() {
        List<Item> list = new ArrayList<>();
        for (Item item : screen.items) if (item.visible == null || item.visible.get()) list.add(item);
        if (row >= list.size()) row = Math.max(0, list.size() - 1);
        return list;
    }

    boolean isOpen() { return screen != null || dialogText != null; }

    /** Shows a screen; onClose runs once when the menu is fully closed. */
    void open(Screen screen, Runnable onClose) {
        this.screen = screen; this.onClose = onClose; row = 0; scroll = 0; pressedButton = -1; padButton = -1;
        invalidate();
    }
    /** The same screen rebuilt (texts in another language): the selected row, scroll and close action stay. */
    void replace(Screen screen) {
        this.screen = screen; row = Math.min(row, Math.max(0, screen.items.size() - 1));
        invalidate();
    }
    /** A question with its buttons (the last one is the safe answer); over the open screen if any. */
    void ask(String message, String[] buttons, int selected, IntConsumer chosen) {
        dialogText = message; dialogButtons = buttons; dialogSelected = selected; dialogChosen = chosen; dialogLayout = null;
        invalidate();
    }
    void refresh() { invalidate(); }
    /** Takes the question away without an answer (it was settled elsewhere); the screen under it stays. */
    void dismissDialog() {
        dialogText = null; dialogChosen = null; promptField = false;
        invalidate();
        if (screen == null) close();
    }
    boolean dialogOpen() { return dialogText != null; }
    void close() {
        screen = null; dialogText = null;
        Runnable done = onClose; onClose = null;
        invalidate();
        if (done != null) done.run();
    }

    // ---- Layout ------------------------------------------------------------------------------------

    private static RectF rowRect(int i, float scroll) { return new RectF(92, ROW_TOP + i * ROW_H - scroll, 1430, ROW_TOP + (i + 1) * ROW_H - scroll); }
    private static RectF button(int i) { return new RectF(1150, 776 + i * 58, 1540, 824 + i * 58); }
    private static RectF leftArrow(RectF r) { return new RectF(786, r.top + 12, 840, r.bottom - 12); }
    private static RectF rightArrow(RectF r) { return new RectF(1370, r.top + 12, 1424, r.bottom - 12); }
    private static RectF valueArea(RectF r) { return new RectF(860, r.top, 1350, r.bottom); }
    // The dialog grows with its text (and the name field) and stays centred: laid out on demand,
    // since the prompt places its field before the first draw.
    private StaticLayout dialogLayout; private String dialogLaidOut;
    private final RectF dialogFrame = new RectF(), dialogInner = new RectF(), dialogField = new RectF();
    private float dialogTextTop, buttonsTop;
    private void layoutDialog() {
        if (dialogText == null || (dialogText.equals(dialogLaidOut) && dialogLayout != null)) return;
        text.setTypeface(font(getContext(), true)); text.setTextSize(44); text.setColor(WHITE);
        dialogLayout = StaticLayout.Builder.obtain(dialogText, 0, dialogText.length(), text, 1120)
                .setAlignment(Layout.Alignment.ALIGN_CENTER).setMaxLines(12).setEllipsize(android.text.TextUtils.TruncateAt.END).build();
        dialogLaidOut = dialogText;
        float content = Math.max(dialogLayout.getHeight(), promptField ? 0 : 110) + (promptField ? 100 : 0);
        float innerH = 30 + content + 30 + 85 + 20, frameH = 90 + innerH + 20, top = Math.max(10, (H - frameH) / 2);
        dialogFrame.set(180, top, 1420, top + frameH);
        dialogInner.set(200, top + 90, 1400, top + 90 + innerH);
        dialogTextTop = dialogInner.top + 30 + (promptField ? 0 : (content - dialogLayout.getHeight()) / 2);
        dialogField.set(260, dialogInner.top + 30 + dialogLayout.getHeight() + 20, 1340, dialogInner.top + 30 + dialogLayout.getHeight() + 100);
        buttonsTop = dialogInner.bottom - 20 - 85;
    }
    private RectF dialogButton(int i) {
        layoutDialog();
        float t = buttonsTop, b = buttonsTop + 85;
        if (dialogButtons.length == 1) return new RectF(560, t, 1040, b);
        if (dialogButtons.length == 3) { float l = 220 + i * 390; return new RectF(l, t, l + 370, b); }
        return i == 0 ? new RectF(220, t, 790, b) : new RectF(810, t, 1380, b);
    }
    /** Where a name field goes in a question dialog (the prompt places its EditText there). */
    RectF fieldRect() { layoutDialog(); return new RectF(dialogField); }
    float scale() { return scale; }
    float offsetX() { return offsetX; }
    float offsetY() { return offsetY; }

    // ---- Drawing -----------------------------------------------------------------------------------

    @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        scale = Math.min(w / W, h / H);
        offsetX = (w - W * scale) / 2; offsetY = (h - H * scale) / 2;
    }
    RectF toScreen(RectF r) { return new RectF(offsetX + r.left * scale, offsetY + r.top * scale, offsetX + r.right * scale, offsetY + r.bottom * scale); }

    @Override protected void onDraw(Canvas canvas) {
        if (!isOpen()) return;
        canvas.drawColor(0x9E000000);
        canvas.save(); canvas.translate(offsetX, offsetY); canvas.scale(scale, scale);
        if (screen != null) drawScreen(canvas);
        if (dialogText != null) drawDialog(canvas);
        canvas.restore();
    }

    private void drawScreen(Canvas canvas) {
        fill.setColor(FRAME); canvas.drawRoundRect(new RectF(60, 40, 1540, 760), 14, 14, fill);
        label(canvas, screen.title, 100, 95, 72, LIME, true, Paint.Align.LEFT, 1300);
        fill.setColor(PANEL); canvas.drawRoundRect(new RectF(80, 160, 1520, PANEL_BOTTOM), 20, 20, fill);
        scrollMax = Math.max(0, ROW_TOP + shown().size() * ROW_H + 30 - PANEL_BOTTOM);
        scroll = Math.max(0, Math.min(scroll, scrollMax));
        canvas.save(); canvas.clipRect(80, 170, 1520, PANEL_BOTTOM - 10);
        for (int i = 0; i < shown().size(); i++) {
            Item item = shown().get(i);
            RectF r = rowRect(i, scroll);
            boolean selected = i == row && padButton < 0;
            if (selected) { fill.setColor(ROW_SELECTED); canvas.drawRoundRect(r, 18, 18, fill); }
            boolean enabled = item.enabled == null || item.enabled.get();
            int color = !enabled ? (selected ? DISABLED_SELECTED : DISABLED) : selected ? LIME : ROW_TEXT;
            label(canvas, item.label, 130, r.centerY(), 46, color, false, Paint.Align.LEFT, item.value == null && item.amount == null ? 1280 : 640);
            RectF value = valueArea(r);
            if (item.amount != null) {
                RectF bar = barArea(item, r);
                volumeBar(canvas, new RectF(bar.left + 10, r.top, bar.right - 10, r.bottom), item.amount.get());
                if (item.value != null) label(canvas, item.value.get(), value.left + 60, r.centerY(), 46, color, false, Paint.Align.CENTER, 120);
            }
            else if (item.value != null) label(canvas, item.value.get(), value.centerX(), r.centerY(), 46, color, false, Paint.Align.CENTER, value.width());
            if (selected && enabled && (item.choice() || item.amount != null)) { arrow(canvas, leftArrow(r), -1); arrow(canvas, rightArrow(r), 1); }
        }
        canvas.restore();
        if (scrollMax > 0) {  // where the visible rows sit in the whole list
            float track = PANEL_BOTTOM - 10 - 180, total = track + scrollMax, thumb = Math.max(50, track * track / total);
            float y = 180 + (track - thumb) * scroll / scrollMax;
            fill.setColor(CIRCLE); canvas.drawRoundRect(new RectF(1490, y, 1502, y + thumb), 6, 6, fill);
        }
        for (int i = 0; i < screen.buttons.length; i++) {
            RectF b = button(i);
            fill.setColor(BUTTON_FILL); canvas.drawRoundRect(b, 12, 12, fill);
            line.setColor(BUTTON_BORDER); line.setStrokeWidth(4); canvas.drawRoundRect(inset(b, 2), 12, 12, line);
            if (i == padButton) { line.setColor(LIME); canvas.drawRoundRect(inset(b, 2), 12, 12, line); }
            int glyph = i == screen.buttons.length - 1 && padGlyph != null ? padGlyph.getAsInt() : 0;
            float centre = b.centerX();
            if (glyph != 0) {   // the pad's back button (B or circle) left of the label, the pair centred
                text.setTypeface(font(getContext(), true)); text.setTextSize(38);
                float width = Math.min(b.width() - 90, text.measureText(screen.buttons[i])), icon = 40, gap = 14;
                float start = b.centerX() - (icon + gap + width) / 2;
                backGlyph(canvas, glyph, start + icon / 2, b.centerY(), icon / 2);
                centre = start + icon + gap + width / 2;
            }
            label(canvas, screen.buttons[i], centre, b.centerY(), 38, i == pressedButton || i == padButton ? LIME : WHITE, true, Paint.Align.CENTER, b.width() - (glyph != 0 ? 90 : 20));
        }
    }

    private void drawDialog(Canvas canvas) {
        if (screen != null) { fill.setColor(0x9E000000); canvas.drawRect(0, 0, W, H, fill); }
        layoutDialog();
        fill.setColor(0xFF020202); canvas.drawRoundRect(dialogFrame, 20, 20, fill);
        line.setColor(DIALOG_BORDER); line.setStrokeWidth(5); canvas.drawRoundRect(inset(dialogFrame, 2.5f), 20, 20, line);
        fill.setColor(DIALOG_INNER); canvas.drawRoundRect(dialogInner, 16, 16, fill);
        text.setTypeface(font(getContext(), true)); text.setTextSize(44); text.setColor(WHITE);
        canvas.save(); canvas.translate(dialogInner.left + 40, dialogTextTop); dialogLayout.draw(canvas); canvas.restore();
        if (promptField) {
            RectF f = dialogField;
            fill.setColor(DIALOG_BUTTON); canvas.drawRoundRect(f, 12, 12, fill);
            line.setColor(LIME); line.setStrokeWidth(3); canvas.drawRoundRect(inset(f, 1.5f), 12, 12, line);
        }
        for (int i = 0; i < dialogButtons.length; i++) {
            RectF b = dialogButton(i);
            fill.setColor(i == dialogSelected ? ROW_SELECTED : DIALOG_BUTTON); canvas.drawRoundRect(b, 18, 18, fill);
            label(canvas, dialogButtons[i], b.centerX(), b.centerY(), 50, i == dialogSelected ? LIME : DIALOG_BUTTON_TEXT, false, Paint.Align.CENTER, b.width() - 30);
        }
    }
    boolean promptField;  // the dialog leaves room for a name field (GameMenu.prompt)

    private void label(Canvas canvas, String value, float x, float centerY, float size, int color, boolean heavy, Paint.Align align, float maxWidth) {
        text.setTypeface(font(getContext(), heavy)); text.setTextSize(size); text.setColor(color); text.setTextAlign(align);
        String shown = android.text.TextUtils.ellipsize(value, text, maxWidth, android.text.TextUtils.TruncateAt.END).toString();
        Paint.FontMetrics m = text.getFontMetrics();
        canvas.drawText(shown, x, centerY - (m.ascent + m.descent) / 2, text);
        text.setTextAlign(Paint.Align.LEFT);
    }
    /** The game's round arrow button: a thin circle with an arrow inside. */
    private void arrow(Canvas canvas, RectF r, int direction) {
        float cx = r.centerX(), cy = r.centerY(), radius = Math.min(r.width(), r.height()) / 2 - 2, s = radius * .5f, d = direction;
        line.setColor(CIRCLE); line.setStrokeWidth(3.5f);
        canvas.drawCircle(cx, cy, radius, line);
        canvas.drawLine(cx - s * d, cy, cx + s * d, cy, line);
        canvas.drawLine(cx + s * d, cy, cx + s * d - s * .7f * d, cy - s * .7f, line);
        canvas.drawLine(cx + s * d, cy, cx + s * d - s * .7f * d, cy + s * .7f, line);
    }
    /** Which back button a connected pad has: 0 none (touch only), 1 Xbox style B, 2 PlayStation circle. */
    java.util.function.IntSupplier padGlyph;
    private void backGlyph(Canvas canvas, int glyph, float cx, float cy, float radius) {
        if (glyph == 2) {   // PlayStation: the pinkish-red circle symbol on a dark button
            fill.setColor(0xFF1C1C1C); canvas.drawCircle(cx, cy, radius, fill);
            line.setColor(0xFFFF6E7E); line.setStrokeWidth(radius * .17f); canvas.drawCircle(cx, cy, radius * .5f, line);
        } else {            // Xbox: a red button with a white B
            fill.setColor(0xFFE0453A); canvas.drawCircle(cx, cy, radius, fill);
            // Centred on the letter's own outline: the font is italic and its metrics are not the glyph's.
            text.setTypeface(font(getContext(), true)); text.setTextSize(radius * 1.35f); text.setColor(WHITE); text.setTextAlign(Paint.Align.LEFT);
            android.graphics.Rect bounds = new android.graphics.Rect(); text.getTextBounds("B", 0, 1, bounds);
            canvas.drawText("B", cx - bounds.exactCenterX(), cy - bounds.exactCenterY(), text);
        }
    }
    /** The game's volume slider: dark track, green fill, white knob with a dark dot. */
    private void volumeBar(Canvas canvas, RectF area, float fraction) {
        float cy = area.centerY(), h = 20, inner = area.width() - 20;
        fill.setColor(TRACK); canvas.drawRoundRect(new RectF(area.left, cy - h / 2, area.right, cy + h / 2), h / 2, h / 2, fill);
        float x = area.left + 10 + inner * Math.max(0, Math.min(1, fraction));
        if (x > area.left + 12) { fill.setColor(GREEN); canvas.drawRoundRect(new RectF(area.left + 4, cy - h / 2 + 3, x, cy + h / 2 - 3), h / 2 - 3, h / 2 - 3, fill); }
        fill.setColor(WHITE); canvas.drawCircle(x, cy, 12, fill);
        fill.setColor(0xFF464646); canvas.drawCircle(x, cy, 5, fill);
    }
    private static RectF inset(RectF r, float by) { return new RectF(r.left + by, r.top + by, r.right - by, r.bottom - by); }

    // ---- Pad ---------------------------------------------------------------------------------------

    static final int PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_ACCEPT = 16, PAD_BACK = 32;
    /** One step from a pad: up and down move through the rows and on to the buttons below them, left and
     *  right change the value (sliders by 5%), accept activates the row or button, back presses the
     *  screen's last button (Back) or the dialog's safe answer. */
    void pad(int key) {
        if (dialogText != null) {
            if (key == PAD_LEFT) dialogSelected = Math.max(0, dialogSelected - 1);
            else if (key == PAD_RIGHT) dialogSelected = Math.min(dialogButtons.length - 1, dialogSelected + 1);
            else if (key == PAD_ACCEPT) choose(dialogSelected);
            else if (key == PAD_BACK) choose(dialogButtons.length - 1);
            invalidate(); return;
        }
        if (screen == null) return;
        List<Item> list = shown();
        if (key == PAD_BACK) { back(); invalidate(); return; }
        if (padButton >= 0 || list.isEmpty()) {
            if (padButton < 0) padButton = 0;
            if (key == PAD_UP) { if (padButton > 0) padButton--; else if (!list.isEmpty()) { padButton = -1; row = list.size() - 1; } }
            else if (key == PAD_DOWN) { if (padButton < screen.buttons.length - 1) padButton++; }
            else if (key == PAD_ACCEPT && padButton < screen.buttons.length && screen.pressed != null) { int b = padButton; screen.pressed.accept(b); }
        } else {
            Item item = list.get(row);
            boolean enabled = item.enabled == null || item.enabled.get();
            if (key == PAD_UP) { if (row > 0) row--; }
            else if (key == PAD_DOWN) { if (row < list.size() - 1) row++; else if (screen.buttons.length > 0) padButton = 0; }
            else if (enabled && key == PAD_LEFT) { if (item.amount != null) item.setAmount.accept(item.amount.get() - (item.step > 0 ? item.step : .05f)); else if (item.left != null) item.left.run(); }
            else if (enabled && key == PAD_RIGHT) { if (item.amount != null) item.setAmount.accept(item.amount.get() + (item.step > 0 ? item.step : .05f)); else if (item.right != null) item.right.run(); }
            else if (enabled && key == PAD_ACCEPT) { if (item.activate != null) item.activate.run(); else if (item.right != null) item.right.run(); }
            // Keep the selected row inside the panel.
            if (screen != null && padButton < 0) {
                float top = ROW_TOP + row * ROW_H, bottom = top + ROW_H;
                if (top - scroll < 180) scroll = top - 180;
                else if (bottom - scroll > PANEL_BOTTOM - 20) scroll = bottom - (PANEL_BOTTOM - 20);
                scroll = Math.max(0, scroll);
            }
        }
        invalidate();
    }
    private void back() {
        if (screen.buttons.length > 0 && screen.pressed != null) screen.pressed.accept(screen.buttons.length - 1);
        else close();
    }

    // ---- Touch -------------------------------------------------------------------------------------

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!isOpen()) return false;   // the controls underneath get it
        float x = (e.getX() - offsetX) / scale, y = (e.getY() - offsetY) / scale;
        int action = e.getActionMasked();
        if (dialogText != null) {
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE)
                for (int i = 0; i < dialogButtons.length; i++) if (dialogButton(i).contains(x, y)) { dialogSelected = i; invalidate(); }
            if (action == MotionEvent.ACTION_UP)
                for (int i = 0; i < dialogButtons.length; i++) if (dialogButton(i).contains(x, y)) { choose(i); break; }
            return true;
        }
        if (action == MotionEvent.ACTION_DOWN) {
            dragging = false; sliding = false; dragStartY = y; scrollStart = scroll; pressedButton = -1; padButton = -1;
            for (int i = 0; i < screen.buttons.length; i++) if (button(i).contains(x, y)) pressedButton = i;
            int hit = rowAt(x, y);
            if (hit >= 0) {
                row = hit;
                Item item = shown().get(hit);
                RectF r = rowRect(hit, scroll);
                if (item.amount != null && valueArea(r).contains(x, y)) { sliding = true; slide(item, r, x); }
            }
            invalidate();
        } else if (action == MotionEvent.ACTION_MOVE) {
            if (sliding) { Item item = shown().get(row); slide(item, rowRect(row, scroll), x); }
            else if (Math.abs(y - dragStartY) > 20 && scrollMax > 0) { dragging = true; scroll = Math.max(0, Math.min(scrollMax, scrollStart - (y - dragStartY))); invalidate(); }
        } else if (action == MotionEvent.ACTION_UP) {
            if (pressedButton >= 0 && button(pressedButton).contains(x, y)) {
                int b = pressedButton; pressedButton = -1; invalidate();
                if (screen.pressed != null) screen.pressed.accept(b);
                return true;
            }
            pressedButton = -1;
            int hit = rowAt(x, y);
            if (!dragging && !sliding && hit == row && hit >= 0) tapRow(shown().get(hit), rowRect(hit, scroll), x);
            invalidate();
        } else if (action == MotionEvent.ACTION_CANCEL) { pressedButton = -1; invalidate(); }
        return true;
    }
    private int rowAt(float x, float y) {
        if (y < 170 || y > PANEL_BOTTOM - 10 || x < 92 || x > 1430) return -1;
        int i = (int) Math.floor((y + scroll - ROW_TOP) / ROW_H);
        return i >= 0 && i < shown().size() ? i : -1;
    }
    private void tapRow(Item item, RectF r, float x) {
        if (item.amount != null) {
            if (leftArrow(r).contains(x, r.centerY())) item.setAmount.accept(item.amount.get() - (item.step > 0 ? item.step : .1f));
            else if (rightArrow(r).contains(x, r.centerY())) item.setAmount.accept(item.amount.get() + (item.step > 0 ? item.step : .1f));
        } else if (item.choice()) {
            // Like the builder and the game: the left arrow goes back, anything else forward.
            if (leftArrow(r).contains(x, r.centerY()) && item.left != null) item.left.run();
            else if (item.activate != null && !rightArrow(r).contains(x, r.centerY())) item.activate.run();   // a row with both: the arrows step, the rest activates
            else if (item.right != null) item.right.run();
        } else if (item.activate != null) item.activate.run();
        invalidate();
    }
    /** A slider's bar: the whole value area, or its right part when the row shows its number too. */
    private RectF barArea(Item item, RectF r) {
        RectF value = valueArea(r);
        return item.value == null ? value : new RectF(value.left + 120, value.top, value.right, value.bottom);
    }
    private void slide(Item item, RectF r, float x) {
        RectF bar = barArea(item, r);
        item.setAmount.accept((x - bar.left - 20) / (bar.width() - 40));
        invalidate();
    }
    private void choose(int index) {
        IntConsumer chosen = dialogChosen;
        dialogText = null; dialogChosen = null; promptField = false;
        invalidate();
        if (chosen != null) chosen.accept(index);
        if (screen == null && dialogText == null) close();
    }

    // ---- Name prompt -------------------------------------------------------------------------------

    interface Answer { void chosen(int button, String value); }
    /** Set while a prompt is up: its window holds the focus, which must not tear the controls down. */
    static boolean promptOpen;

    /**
     * The game's dialog with a text field. Typing needs a focusable window, so this one gets its own
     * popup above everything (the menus stay in the controls' window); it closes on any button.
     */
    static void prompt(android.app.Activity activity, String title, String hint, int maxLength, String[] buttons, Answer answer) {
        android.widget.FrameLayout root = new android.widget.FrameLayout(activity);
        GameMenu menu = new GameMenu(activity);
        root.addView(menu, new android.widget.FrameLayout.LayoutParams(-1, -1));
        android.widget.EditText field = new android.widget.EditText(activity);
        field.setSingleLine(); field.setHint(hint); field.setBackground(null);
        field.setTypeface(font(activity, false)); field.setTextColor(WHITE); field.setHintTextColor(0xFFB8B8B8);
        field.setGravity(android.view.Gravity.CENTER_VERTICAL); field.setPadding(0, 0, 0, 0);
        field.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE | android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        field.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(maxLength)});
        root.addView(field, new android.widget.FrameLayout.LayoutParams(1, 1));
        android.widget.PopupWindow window = new android.widget.PopupWindow(root, -1, -1, true);
        window.setClippingEnabled(false);
        window.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
        // The field sits in the dialog's field box, wherever the menu ends up on this screen.
        menu.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            RectF box = menu.toScreen(menu.fieldRect());
            android.widget.FrameLayout.LayoutParams p = new android.widget.FrameLayout.LayoutParams(
                    Math.round(box.width() - 40 * menu.scale), Math.round(box.height()));
            p.leftMargin = Math.round(box.left + 20 * menu.scale); p.topMargin = Math.round(box.top);
            field.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, 40 * menu.scale);
            field.setLayoutParams(p);
        });
        menu.promptField = true;
        menu.ask(title, buttons, 0, index -> { window.dismiss(); answer.chosen(index, field.getText().toString().trim()); });
        field.setOnEditorActionListener((v, action, event) -> { menu.choose(0); return true; });
        window.setOnDismissListener(() -> promptOpen = false);
        // Without the system bars, like the game window under it.
        root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        promptOpen = true;
        window.showAtLocation(activity.getWindow().getDecorView(), android.view.Gravity.TOP | android.view.Gravity.START, 0, 0);
        field.requestFocus();
        field.postDelayed(() -> {
            android.view.inputmethod.InputMethodManager ime =
                    (android.view.inputmethod.InputMethodManager) activity.getSystemService(Context.INPUT_METHOD_SERVICE);
            ime.showSoftInput(field, android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
        }, 150);
    }
}
