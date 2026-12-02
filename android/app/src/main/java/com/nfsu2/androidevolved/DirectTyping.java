package com.nfsu2.androidevolved;

import android.content.Context;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

/**
 * Invisible text target for the system keyboard: every character typed goes straight into the game's
 * focused text field as WM_CHAR (8 = backspace), so there is no separate entry box. The game only reads
 * plain ASCII, so accented letters lose their accents (ł becomes l) and anything else is dropped.
 */
final class DirectTyping extends View {
    interface Sink { void characters(int[] codes); void enter(); }

    private final Sink sink;
    private String composing = "";   // text the keyboard is still composing, already sent to the game

    DirectTyping(Context context, Sink sink) {
        super(context); this.sink = sink;
        setFocusable(true); setFocusableInTouchMode(true);
    }

    @Override public boolean onCheckIsTextEditor() { return true; }

    @Override public InputConnection onCreateInputConnection(EditorInfo info) {
        info.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
        info.imeOptions = EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        composing = "";
        return new BaseInputConnection(this, false) {
            @Override public boolean commitText(CharSequence text, int position) { replace(text.toString()); composing = ""; return true; }
            @Override public boolean setComposingText(CharSequence text, int position) { replace(text.toString()); return true; }
            @Override public boolean finishComposingText() { composing = ""; return true; }
            @Override public boolean deleteSurroundingText(int before, int after) {
                if (before > 0) send(backspaces(before), "");
                return true;
            }
            @Override public boolean sendKeyEvent(KeyEvent event) {
                if (event.getAction() != KeyEvent.ACTION_DOWN) return true;
                int code = event.getKeyCode();
                if (code == KeyEvent.KEYCODE_DEL) send(backspaces(1), "");
                else if (code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER) sink.enter();
                else { int ch = event.getUnicodeChar(); if (ch > 0) send(new int[0], String.valueOf((char) ch)); }
                return true;
            }
            @Override public boolean performEditorAction(int action) { sink.enter(); return true; }
        };
    }

    /** Turns the composing text into {@code next}: erase what differs, then type the rest. */
    private void replace(String next) {
        int same = 0;
        while (same < composing.length() && same < next.length() && composing.charAt(same) == next.charAt(same)) ++same;
        send(backspaces(ascii(composing.substring(same)).length()), next.substring(same));
        composing = next;
    }

    private static int[] backspaces(int count) { int[] codes = new int[count]; java.util.Arrays.fill(codes, 8); return codes; }

    private void send(int[] erase, String text) {
        String typed = ascii(text);
        if (erase.length == 0 && typed.isEmpty()) return;
        int[] codes = java.util.Arrays.copyOf(erase, erase.length + typed.length());
        for (int i = 0; i < typed.length(); ++i) codes[erase.length + i] = typed.charAt(i);
        sink.characters(codes);
    }

    /** What the game can show: printable ASCII, accents stripped. */
    static String ascii(String text) {
        String plain = java.text.Normalizer.normalize(text.replace('ł', 'l').replace('Ł', 'L'), java.text.Normalizer.Form.NFD);
        StringBuilder out = new StringBuilder();
        for (int i = 0; i < plain.length(); ++i) { char c = plain.charAt(i); if (c >= 0x20 && c < 0x7f) out.append(c); }
        return out.toString();
    }
}
