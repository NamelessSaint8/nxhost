package org.nx2a;

import android.app.Activity;
import android.app.AlertDialog;
import android.text.InputFilter;
import android.text.InputType;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import java.nio.charset.StandardCharsets;

public final class NativeTextInput {
    private NativeTextInput() {}

    private static native void complete(long request, byte[] text);

    public static void request(Activity activity, long request, String title, String hint,
                               String initial, int maximum, int byteLimit) {
        activity.runOnUiThread(() -> {
            if (activity.isFinishing() || activity.isDestroyed()) {
                complete(request, null);
                return;
            }

            EditText input = new EditText(activity);
            input.setSingleLine(true);
            input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            input.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
            input.setHint(hint);
            input.setFilters(new InputFilter[]{new InputFilter.LengthFilter(maximum)});
            input.setText(initial);
            input.setSelection(input.length());
            AlertDialog dialog = new AlertDialog.Builder(activity)
                    .setTitle(title)
                    .setView(input)
                    .setPositiveButton("Send", null)
                    .setNegativeButton("Cancel", null)
                    .create();
            dialog.setOnDismissListener(closed -> complete(request, null));
            Runnable send = () -> {
                String text = input.getText().toString();
                byte[] bytes = text.getBytes(StandardCharsets.UTF_8);
                if (bytes.length > byteLimit) {
                    input.setError("Command is too long");
                    return;
                }
                if (text.indexOf('\n') >= 0 || text.indexOf('\r') >= 0 || text.indexOf(0) >= 0) {
                    input.setError("Enter one line at a time");
                    return;
                }
                complete(request, bytes);
                dialog.dismiss();
            };
            input.setOnEditorActionListener((view, action, event) -> {
                if (action != EditorInfo.IME_ACTION_DONE) return false;
                send.run();
                return true;
            });
            try {
                Window window = dialog.getWindow();
                if (window != null) {
                    window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE
                            | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
                }
                input.requestFocus();
                dialog.show();
                dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view -> send.run());
            } catch (WindowManager.BadTokenException error) {
                complete(request, null);
            }
        });
    }
}
