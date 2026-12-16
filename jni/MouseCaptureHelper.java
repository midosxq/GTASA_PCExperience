package com.pcexperience;

import android.app.Activity;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PointerIcon;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

public class MouseCaptureHelper implements View.OnCapturedPointerListener, View.OnGenericMotionListener {
    public static native void onMouseDelta(float dx, float dy, int buttons, float wheel);
    public static native void onEscapePressed();
    public static native void onKeyChar(char ch);

    private static final Handler sMainHandler = new Handler(Looper.getMainLooper());
    private static final MouseCaptureHelper sInstance = new MouseCaptureHelper();
    private static View sAttachedDecor = null;
    private static SurfaceView sAttachedSurface = null;
    private static Window sWrappedWindow = null;
    private static float sLastHoverX = Float.NaN;
    private static float sLastHoverY = Float.NaN;

    @Override
    public boolean onCapturedPointer(View view, MotionEvent event) {
        int action = event.getActionMasked();
        float dx = 0f;
        float dy = 0f;
        float wheel = 0f;
        if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_HOVER_MOVE) {
            dx = event.getX();
            dy = event.getY();
        } else if (action == MotionEvent.ACTION_SCROLL) {
            wheel = event.getAxisValue(MotionEvent.AXIS_VSCROLL);
        }
        onMouseDelta(dx, dy, event.getButtonState(), wheel);
        return true;
    }

    @Override
    public boolean onGenericMotion(View view, MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_MOUSE) == 0) {
            return false;
        }
        if (Build.VERSION.SDK_INT >= 26 && view.hasPointerCapture()) {
            return false;
        }
        int action = event.getActionMasked();
        float dx = 0f;
        float dy = 0f;
        float wheel = 0f;
        if (action == MotionEvent.ACTION_HOVER_MOVE || action == MotionEvent.ACTION_MOVE) {
            float relX = event.getAxisValue(MotionEvent.AXIS_RELATIVE_X);
            float relY = event.getAxisValue(MotionEvent.AXIS_RELATIVE_Y);
            if (relX != 0f || relY != 0f) {
                dx = relX;
                dy = relY;
            } else {
                float x = event.getX();
                float y = event.getY();
                if (!Float.isNaN(sLastHoverX) && !Float.isNaN(sLastHoverY)) {
                    dx = x - sLastHoverX;
                    dy = y - sLastHoverY;
                }
                sLastHoverX = x;
                sLastHoverY = y;
            }
        } else if (action == MotionEvent.ACTION_SCROLL) {
            wheel = event.getAxisValue(MotionEvent.AXIS_VSCROLL);
        } else if (action == MotionEvent.ACTION_HOVER_EXIT) {
            sLastHoverX = Float.NaN;
            sLastHoverY = Float.NaN;
        }
        onMouseDelta(dx, dy, event.getButtonState(), wheel);
        return true;
    }

    private static SurfaceView findSurfaceView(View v) {
        if (v instanceof SurfaceView) {
            return (SurfaceView) v;
        }
        if (v instanceof ViewGroup) {
            ViewGroup vg = (ViewGroup) v;
            for (int i = 0; i < vg.getChildCount(); i++) {
                SurfaceView sv = findSurfaceView(vg.getChildAt(i));
                if (sv != null) {
                    return sv;
                }
            }
        }
        return null;
    }

    private static void installWindowCallbackProxy(final Window win) {
        if (win == null || sWrappedWindow == win) return;
        final Window.Callback orig = win.getCallback();
        if (orig == null) return;
        sWrappedWindow = win;
        Window.Callback proxy = (Window.Callback) Proxy.newProxyInstance(
                Window.Callback.class.getClassLoader(),
                new Class<?>[]{Window.Callback.class},
                new InvocationHandler() {
                    @Override
                    public Object invoke(Object proxyObj, Method method, Object[] args) throws Throwable {
                        if ("dispatchKeyEvent".equals(method.getName()) && args != null && args.length == 1 && args[0] instanceof KeyEvent) {
                            KeyEvent ev = (KeyEvent) args[0];
                            int code = ev.getKeyCode();
                            if (code == KeyEvent.KEYCODE_ESCAPE) {
                                if (ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0) {
                                    onEscapePressed();
                                }
                                return Boolean.TRUE;
                            }
                            if (ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0) {
                                int uni = ev.getUnicodeChar();
                                if ((uni >= 'a' && uni <= 'z') || (uni >= 'A' && uni <= 'Z')) {
                                    onKeyChar((char) uni);
                                }
                            }
                        }
                        return method.invoke(orig, args);
                    }
                }
        );
        win.setCallback(proxy);
    }

    private static void ensureListenersOnUI(Activity act) {
        if (act == null) return;
        Window win = act.getWindow();
        if (win == null) return;
        installWindowCallbackProxy(win);

        View decor = win.getDecorView();
        if (decor == null) return;

        if (sAttachedDecor != decor) {
            sAttachedDecor = decor;
            if (Build.VERSION.SDK_INT >= 26) {
                decor.setOnCapturedPointerListener(sInstance);
            }
            decor.setOnGenericMotionListener(sInstance);
        }

        SurfaceView sv = findSurfaceView(decor);
        if (sv != null && sAttachedSurface != sv) {
            sAttachedSurface = sv;
            sv.setFocusable(true);
            sv.setFocusableInTouchMode(true);
            if (Build.VERSION.SDK_INT >= 26) {
                sv.setOnCapturedPointerListener(sInstance);
            }
            sv.setOnGenericMotionListener(sInstance);
        }
    }

    public static void attach(final Activity act) {
        if (act == null) return;
        sMainHandler.post(new Runnable() {
            @Override
            public void run() {
                try {
                    ensureListenersOnUI(act);
                } catch (Throwable ignored) {
                }
            }
        });
    }

    public static void setCaptureState(final Activity act, final boolean capture) {
        if (act == null) return;
        sMainHandler.post(new Runnable() {
            @Override
            public void run() {
                try {
                    ensureListenersOnUI(act);
                    Window win = act.getWindow();
                    if (win == null) return;
                    View decor = win.getDecorView();
                    if (decor == null) return;
                    SurfaceView sv = findSurfaceView(decor);

                    if (Build.VERSION.SDK_INT >= 24) {
                        PointerIcon icon = PointerIcon.getSystemIcon(
                                act, capture ? PointerIcon.TYPE_NULL : PointerIcon.TYPE_ARROW);
                        decor.setPointerIcon(icon);
                        if (sv != null) {
                            sv.setPointerIcon(icon);
                        }
                    }

                    if (Build.VERSION.SDK_INT >= 26) {
                        View target = (sv != null) ? sv : decor;
                        if (capture) {
                            target.setFocusable(true);
                            target.setFocusableInTouchMode(true);
                            target.requestFocus();
                            target.requestPointerCapture();
                        } else {
                            target.releasePointerCapture();
                            if (target != decor) {
                                decor.releasePointerCapture();
                            }
                        }
                    }
                } catch (Throwable ignored) {
                }
            }
        });
    }

    public static boolean hasCapture(Activity act) {
        if (act == null || Build.VERSION.SDK_INT < 26) return false;
        try {
            Window win = act.getWindow();
            if (win == null) return false;
            View decor = win.getDecorView();
            if (decor == null) return false;
            SurfaceView sv = findSurfaceView(decor);
            if (sv != null && sv.hasPointerCapture()) return true;
            return decor.hasPointerCapture();
        } catch (Throwable ignored) {
            return false;
        }
    }
}
