// Pandu RigStudio for Android: the native app (librigstudio.so, android_main) runs in this NativeActivity.
// This class only adds what C++ cannot do alone: the system file picker / "save as" (Storage Access Framework),
// the soft keyboard (an InputConnection that sends typed text to ImGui), and restarting the app.
package com.rigstudio.app;

import android.app.NativeActivity;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashMap;

public class RigActivity extends NativeActivity {
  static { System.loadLibrary("rigstudio"); }
  static native void nativeFiles(int req, String[] paths);
  static native void nativeSaveTarget(int req, String uri);
  static native void nativeText(String text);
  static native void nativeKey(int keyCode);
  static native void nativeToast(String message, boolean bad);
  static native void nativeInsets(int left, int top, int right, int bottom);

  private final HashMap<Integer, Boolean> saving = new HashMap<>();
  private KeyView keyView;

  @Override protected void onCreate(Bundle state) {
    super.onCreate(state);
    keyView = new KeyView(this);
    addContentView(keyView, new ViewGroup.LayoutParams(1, 1));
    // the native surface covers the whole window: tell the C++ layout which edges the system bars, the notch and
    // the keyboard take, so that nothing is drawn under them
    getWindow().getDecorView().setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
      public WindowInsets onApplyWindowInsets(View v, WindowInsets in) {
        int l, t, r, b;
        if (Build.VERSION.SDK_INT >= 30) {
          android.graphics.Insets s = in.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
          android.graphics.Insets k = in.getInsets(WindowInsets.Type.ime());
          l = s.left; t = s.top; r = s.right; b = Math.max(s.bottom, k.bottom);
        } else { l = in.getSystemWindowInsetLeft(); t = in.getSystemWindowInsetTop(); r = in.getSystemWindowInsetRight(); b = in.getSystemWindowInsetBottom(); }
        nativeInsets(l, t, r, b);
        return v.onApplyWindowInsets(in);
      }
    });
  }

  // ---------------------------------------------------------------- files
  public void openDocument(final int req, final int kind, final boolean multi) {
    runOnUiThread(new Runnable() { public void run() {
      Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
      i.addCategory(Intent.CATEGORY_OPENABLE); i.setType("*/*");
      if (multi) i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
      saving.put(req, false);
      try { startActivityForResult(i, req); } catch (Exception e) { saving.remove(req); nativeFiles(req, new String[0]); }
    } });
  }
  public void createDocument(final int req, final String name, final String mime) {
    runOnUiThread(new Runnable() { public void run() {
      Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
      i.addCategory(Intent.CATEGORY_OPENABLE); i.setType(mime); i.putExtra(Intent.EXTRA_TITLE, name);
      saving.put(req, true);
      try { startActivityForResult(i, req); } catch (Exception e) { saving.remove(req); nativeSaveTarget(req, null); }
    } });
  }
  @Override protected void onActivityResult(final int req, int result, final Intent data) {
    super.onActivityResult(req, result, data);
    Boolean save = saving.remove(req); if (save == null) return;
    if (save) { nativeSaveTarget(req, result == RESULT_OK && data != null && data.getData() != null ? data.getData().toString() : null); return; }
    final ArrayList<Uri> uris = new ArrayList<>();
    if (result == RESULT_OK && data != null) {
      if (data.getClipData() != null) for (int k = 0; k < data.getClipData().getItemCount(); k++) uris.add(data.getClipData().getItemAt(k).getUri());
      else if (data.getData() != null) uris.add(data.getData());
    }
    // copy into the app storage (the C++ code reads plain files); one folder per pick keeps textures next to the model
    new Thread(new Runnable() { public void run() {
      File dir = new File(getFilesDir(), "import/" + System.currentTimeMillis()); dir.mkdirs();
      ArrayList<String> paths = new ArrayList<>();
      for (Uri u : uris) {
        File out = new File(dir, displayName(u));
        try (InputStream in = getContentResolver().openInputStream(u); OutputStream o = new FileOutputStream(out)) { copy(in, o); paths.add(out.getAbsolutePath()); }
        catch (Exception e) { nativeToast("Could not read the file: " + out.getName(), true); }
      }
      nativeFiles(req, paths.toArray(new String[0]));
    } }).start();
  }
  public void copyToUri(final String file, final String uri) {
    new Thread(new Runnable() { public void run() {
      try (InputStream in = new FileInputStream(file); OutputStream o = getContentResolver().openOutputStream(Uri.parse(uri), "wt")) { copy(in, o); new File(file).delete(); nativeToast("Saved", false); }
      catch (Exception e) { nativeToast("Could not save the file", true); }
    } }).start();
  }
  private String displayName(Uri u) {
    String name = null;
    try (Cursor c = getContentResolver().query(u, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) { if (c != null && c.moveToFirst()) name = c.getString(0); } catch (Exception e) { }
    if (name == null || name.isEmpty()) { name = u.getLastPathSegment(); if (name == null) name = "file"; int s = name.lastIndexOf('/'); if (s >= 0) name = name.substring(s + 1); }
    return name.replace('/', '_').replace('\\', '_');
  }
  private static void copy(InputStream in, OutputStream o) throws java.io.IOException { byte[] b = new byte[1 << 16]; int n; while ((n = in.read(b)) > 0) o.write(b, 0, n); }

  // ---------------------------------------------------------------- keyboard
  public void showKeyboard(final boolean show) {
    runOnUiThread(new Runnable() { public void run() {
      InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
      if (show) { keyView.setFocusableInTouchMode(true); keyView.requestFocus(); imm.showSoftInput(keyView, 0); }
      else imm.hideSoftInputFromWindow(keyView.getWindowToken(), 0);
    } });
  }
  static class KeyView extends View {
    KeyView(Context c) { super(c); setFocusable(true); setFocusableInTouchMode(true); }
    @Override public boolean onCheckIsTextEditor() { return true; }
    @Override public InputConnection onCreateInputConnection(EditorInfo info) {
      info.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS; info.imeOptions = EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_FULLSCREEN;
      return new BaseInputConnection(this, false) {
        @Override public boolean commitText(CharSequence t, int pos) { nativeText(t.toString()); return true; }
        @Override public boolean deleteSurroundingText(int before, int after) { for (int k = 0; k < before; k++) nativeKey(KeyEvent.KEYCODE_DEL); for (int k = 0; k < after; k++) nativeKey(KeyEvent.KEYCODE_FORWARD_DEL); return true; }
        @Override public boolean sendKeyEvent(KeyEvent e) {
          if (e.getAction() == KeyEvent.ACTION_DOWN) { int u = e.getUnicodeChar(); if (e.getKeyCode() == KeyEvent.KEYCODE_DEL || e.getKeyCode() == KeyEvent.KEYCODE_ENTER || e.getKeyCode() == KeyEvent.KEYCODE_FORWARD_DEL) nativeKey(e.getKeyCode()); else if (u > 0) nativeText(new String(Character.toChars(u))); }
          return true;
        }
        @Override public boolean performEditorAction(int action) { nativeKey(KeyEvent.KEYCODE_ENTER); return true; }
      };
    }
  }

  // ---------------------------------------------------------------- new session: start again
  public void restartApp() {
    runOnUiThread(new Runnable() { public void run() {
      Intent i = getPackageManager().getLaunchIntentForPackage(getPackageName());
      if (i != null) { i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK); startActivity(i); }
      finishAffinity(); System.exit(0);
    } });
  }
}
