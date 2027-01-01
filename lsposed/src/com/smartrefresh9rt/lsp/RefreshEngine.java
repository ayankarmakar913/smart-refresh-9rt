package com.smartrefresh9rt.lsp;

import android.content.ContentResolver;
import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.Display;
import android.view.MotionEvent;
import de.robv.android.xposed.XposedBridge;
import de.robv.android.xposed.XposedHelpers;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

public final class RefreshEngine {
    private static final String TAG = "SmartRefresh9RT[Engine]: ";
    private static final String REFRESH_RATE_SETTING = "oplus_customize_screen_refresh_rate";

    private static final int SETTING_AUTO = 0;
    private static final int SETTING_60 = 2;
    private static final int SETTING_120 = 3;

    // Matches SettingsHooks.RATE_ID_AUTO (5) stored in OxygenOS's override list
    private static final int APP_OVERRIDE_NONE = 0;
    private static final int APP_OVERRIDE_AUTO = -2;

    // Fixed silent tuning (low-brightness guard permanently off)
    private static final int IDLE_TIMEOUT_MS = 2500;
    private static final int SCREEN_ON_BOOST_MS = 2000;

    private static volatile RefreshEngine sInstance;

    private final Context mContext;
    private final Object mPolicyImpl;
    private final Object mWmService;
    private final Object mDisplayContent;
    private final DisplayManager mDisplayManager;
    private final Handler mHandler;

    private Display.Mode mMode60;
    private Display.Mode mMode120;

    private volatile boolean mReady;
    private volatile int mSettingMode = SETTING_60;
    private volatile boolean mScreenOn = true;
    private volatile boolean mAodShowing;
    private volatile String mForegroundPkg = "";
    private volatile int mCurrentAppOverrideHz;
    private volatile long mActiveUntilMs;
    private volatile int mAppliedHz = -1;
    private volatile Display.Mode mCachedTargetMode;
    private final ThreadLocal<Boolean> mApplying = new ThreadLocal<>();

    private final Runnable mIdleCheckRunnable = this::evaluateAndApply;
    private final Runnable mTouchBoostRunnable = this::evaluateAndApply;

    public static RefreshEngine get() {
        return sInstance;
    }

    public static void attach(Object policyImpl, ClassLoader cl) {
        try {
            if (XposedHelpers.getIntField(policyImpl, "mDisplayId") != 0) return;
            Context ctx = (Context) XposedHelpers.getObjectField(policyImpl, "mContext");
            Object wm = XposedHelpers.getObjectField(policyImpl, "mWmService");
            Object dc = XposedHelpers.getObjectField(policyImpl, "mDisplayContent");
            if (ctx == null || wm == null || dc == null) return;

            if (sInstance != null) sInstance.destroy();
            RefreshEngine engine = new RefreshEngine(ctx, policyImpl, wm, dc);
            engine.init(cl);
            sInstance = engine;
        } catch (Throwable t) {
            XposedBridge.log(TAG + "attach failed: " + t);
        }
    }

    private RefreshEngine(Context ctx, Object policyImpl, Object wm, Object dc) {
        mContext = ctx;
        mPolicyImpl = policyImpl;
        mWmService = wm;
        mDisplayContent = dc;
        mDisplayManager = (DisplayManager) ctx.getSystemService(Context.DISPLAY_SERVICE);

        HandlerThread ht = new HandlerThread("SmartRefresh9RT");
        ht.start();
        mHandler = new Handler(ht.getLooper());
    }

    private void init(ClassLoader cl) {
        if (!discoverHardwareModes()) {
            XposedBridge.log(TAG + "native 60Hz & 120Hz modes not both present; staying inactive");
            return;
        }
        ContentResolver cr = mContext.getContentResolver();
        mSettingMode = Settings.Secure.getInt(cr, REFRESH_RATE_SETTING, SETTING_60);
        syncScreenState();
        syncForegroundPkg();
        mCurrentAppOverrideHz = queryAppOverrideHz(mForegroundPkg);

        registerPointerListener(cl);
        registerDisplayListener();

        mReady = true;
        XposedBridge.log(TAG + "ready! 60Hz=mode" + mMode60.getModeId()
            + " 120Hz=mode" + mMode120.getModeId()
            + " settingMode=" + mSettingMode);

        if (mScreenOn && !mAodShowing) {
            if (mSettingMode == SETTING_AUTO) {
                mActiveUntilMs = SystemClock.uptimeMillis() + SCREEN_ON_BOOST_MS;
            }
            mHandler.post(this::evaluateAndApply);
        }
    }

    private void destroy() {
        mReady = false;
        mHandler.removeCallbacksAndMessages(null);
        mHandler.getLooper().quitSafely();
    }

    private boolean discoverHardwareModes() {
        mMode60 = null;
        mMode120 = null;
        Display d = mDisplayManager != null ? mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY) : null;
        if (d == null) return false;
        for (Display.Mode m : d.getSupportedModes()) {
            float fps = m.getRefreshRate();
            // Strictly use native hardware-supported 60 Hz and 120 Hz modes only
            if (fps >= 59.0f && fps <= 61.0f && mMode60 == null) {
                mMode60 = m;
            } else if (fps >= 119.0f && fps <= 121.0f && mMode120 == null) {
                mMode120 = m;
            }
        }
        return mMode60 != null && mMode120 != null;
    }

    private void registerPointerListener(ClassLoader cl) {
        try {
            Class<?> listenerCls = XposedHelpers.findClass(
                "android.view.WindowManagerPolicyConstants$PointerEventListener", cl);
            Object proxy = Proxy.newProxyInstance(cl, new Class<?>[]{listenerCls}, new InvocationHandler() {
                @Override
                public Object invoke(Object p, Method method, Object[] args) {
                    String name = method.getName();
                    if ("onPointerEvent".equals(name) && args != null && args.length == 1 && args[0] instanceof MotionEvent) {
                        onPointerEvent((MotionEvent) args[0]);
                        return null;
                    }
                    if ("equals".equals(name) && args != null && args.length == 1) {
                        return p == args[0];
                    }
                    if ("hashCode".equals(name)) {
                        return System.identityHashCode(p);
                    }
                    if ("toString".equals(name)) {
                        return "SmartRefresh9RT-PointerEventListener";
                    }
                    return null;
                }
            });
            XposedHelpers.callMethod(mWmService, "registerPointerEventListener", proxy, Display.DEFAULT_DISPLAY);
            XposedBridge.log(TAG + "registered WMS PointerEventListener");
        } catch (Throwable t) {
            XposedBridge.log(TAG + "failed registering PointerEventListener: " + t);
        }
    }

    private void registerDisplayListener() {
        if (mDisplayManager == null) return;
        mDisplayManager.registerDisplayListener(new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int displayId) {}
            @Override public void onDisplayRemoved(int displayId) {}
            @Override
            public void onDisplayChanged(int displayId) {
                if (displayId != Display.DEFAULT_DISPLAY) return;
                boolean wasActive = mScreenOn && !mAodShowing;
                syncScreenState();
                boolean nowActive = mScreenOn && !mAodShowing;
                if (wasActive != nowActive) {
                    if (nowActive) {
                        mAppliedHz = -1;
                        if (mSettingMode == SETTING_AUTO) {
                            long boost = SystemClock.uptimeMillis() + SCREEN_ON_BOOST_MS;
                            if (boost > mActiveUntilMs) mActiveUntilMs = boost;
                        }
                        mHandler.post(RefreshEngine.this::evaluateAndApply);
                    } else {
                        mHandler.removeCallbacks(mIdleCheckRunnable);
                    }
                }
            }
        }, mHandler);
    }

    private void syncScreenState() {
        try {
            Display d = mDisplayManager != null ? mDisplayManager.getDisplay(Display.DEFAULT_DISPLAY) : null;
            if (d == null) return;
            int st = d.getState();
            if (st == Display.STATE_ON) {
                mScreenOn = true;
                mAodShowing = false;
            } else if (st == Display.STATE_DOZE || st == Display.STATE_DOZE_SUSPEND) {
                mScreenOn = false;
                mAodShowing = true;
            } else {
                mScreenOn = false;
                mAodShowing = false;
            }
        } catch (Throwable ignored) {}
    }

    private void syncForegroundPkg() {
        try {
            Object focus = XposedHelpers.getObjectField(mDisplayContent, "mCurrentFocus");
            if (focus != null) {
                Object pkg = XposedHelpers.callMethod(focus, "getOwningPackage");
                if (pkg instanceof String && !((String) pkg).isEmpty()) {
                    mForegroundPkg = (String) pkg;
                    return;
                }
            }
            Object app = XposedHelpers.getObjectField(mDisplayContent, "mFocusedApp");
            if (app != null) {
                Object pkg = XposedHelpers.getObjectField(app, "packageName");
                if (pkg instanceof String && !((String) pkg).isEmpty()) {
                    mForegroundPkg = (String) pkg;
                }
            }
        } catch (Throwable ignored) {}
    }

    private int queryAppOverrideHz(String pkg) {
        if (pkg == null || pkg.isEmpty()) return APP_OVERRIDE_NONE;
        try {
            Object rawObj = XposedHelpers.callMethod(mPolicyImpl, "getAppOverrideRefreshRate", pkg, SETTING_120);
            if (!(rawObj instanceof Integer)) return APP_OVERRIDE_NONE;
            int overrideRateId = ((Integer) rawObj) >> 4;
            if (overrideRateId == SettingsHooks.RATE_ID_AUTO) return APP_OVERRIDE_AUTO;
            if (overrideRateId == SETTING_120) return 120;
            if (overrideRateId == SETTING_60) return 60;
        } catch (Throwable ignored) {}
        return APP_OVERRIDE_NONE;
    }

    private boolean isDynamicAutoActive() {
        return mCurrentAppOverrideHz == APP_OVERRIDE_AUTO
            || (mCurrentAppOverrideHz == APP_OVERRIDE_NONE && mSettingMode == SETTING_AUTO);
    }

    private void onPointerEvent(MotionEvent ev) {
        if (!mReady || !mScreenOn || mAodShowing) return;
        if (!isDynamicAutoActive()) return;

        int act = ev.getActionMasked();
        if (act == MotionEvent.ACTION_HOVER_EXIT || act == MotionEvent.ACTION_CANCEL) return;

        mActiveUntilMs = SystemClock.uptimeMillis() + IDLE_TIMEOUT_MS;
        if (mAppliedHz != 120) {
            mHandler.removeCallbacks(mTouchBoostRunnable);
            mHandler.post(mTouchBoostRunnable);
        }
    }

    public boolean shouldControlDisplay() {
        if (!mReady || !mScreenOn || mAodShowing) {
            mCachedTargetMode = null;
            return false;
        }
        syncForegroundPkg();
        int ov = queryAppOverrideHz(mForegroundPkg);
        mCurrentAppOverrideHz = ov;
        boolean control = (ov != 0 || mSettingMode == SETTING_AUTO || mSettingMode == SETTING_60);
        if (!control) mCachedTargetMode = null;
        return control;
    }

    public boolean isUniversal60Mode() {
        return mReady && mSettingMode == SETTING_60;
    }

    public Display.Mode getCachedTargetMode() {
        if (!mReady || !mScreenOn || mAodShowing) return null;
        return mCachedTargetMode;
    }

    public boolean isApplyingByUs() {
        return Boolean.TRUE.equals(mApplying.get());
    }

    public void onSettingModeChanged(int mode) {
        mSettingMode = mode;
        mHandler.removeCallbacks(mIdleCheckRunnable);
        mAppliedHz = -1;
        if (mode == SETTING_AUTO && mScreenOn && !mAodShowing) {
            mActiveUntilMs = SystemClock.uptimeMillis() + SCREEN_ON_BOOST_MS;
        } else {
            mActiveUntilMs = 0L;
        }
        mHandler.post(this::evaluateAndApply);
    }

    public void onAppOverridesChanged() {
        mAppliedHz = -1;
        mHandler.post(this::evaluateAndApply);
    }

    public void onFocusedAppChanged(Object activityRecord) {
        if (activityRecord == null) return;
        try {
            Object pkgObj = XposedHelpers.getObjectField(activityRecord, "packageName");
            if (!(pkgObj instanceof String)) return;
            String pkg = (String) pkgObj;
            if (pkg.isEmpty() || pkg.equals(mForegroundPkg)) return;
            mForegroundPkg = pkg;
            if (!mReady || !mScreenOn || mAodShowing) return;
            if (mSettingMode == SETTING_AUTO || queryAppOverrideHz(pkg) == APP_OVERRIDE_AUTO) {
                long boost = SystemClock.uptimeMillis() + IDLE_TIMEOUT_MS;
                if (boost > mActiveUntilMs) mActiveUntilMs = boost;
            }
            mHandler.post(this::evaluateAndApply);
        } catch (Throwable ignored) {}
    }

    public Display.Mode computeTargetMode() {
        syncForegroundPkg();
        int ov = queryAppOverrideHz(mForegroundPkg);
        mCurrentAppOverrideHz = ov;

        // Priority 1: Per-app override ignores universal mode (Standard / High / Auto-select)
        Display.Mode target;
        if (ov == 120) {
            target = mMode120;
        } else if (ov == 60) {
            target = mMode60;
        } else if (ov == APP_OVERRIDE_AUTO || mSettingMode == SETTING_AUTO) {
            target = (SystemClock.uptimeMillis() < mActiveUntilMs) ? mMode120 : mMode60;
        } else if (mSettingMode == SETTING_120) {
            target = mMode120;
        } else {
            target = mMode60;
        }
        mCachedTargetMode = target;
        return target;
    }

    public void recordTargetApplied(Display.Mode target) {
        mCachedTargetMode = target;
        if (target == mMode120) mAppliedHz = 120;
        else if (target == mMode60) mAppliedHz = 60;
    }

    private void evaluateAndApply() {
        if (!mReady || !mScreenOn || mAodShowing) {
            mHandler.removeCallbacks(mIdleCheckRunnable);
            mCachedTargetMode = null;
            return;
        }

        syncForegroundPkg();
        int ov = queryAppOverrideHz(mForegroundPkg);
        mCurrentAppOverrideHz = ov;

        mHandler.removeCallbacks(mIdleCheckRunnable);

        if (ov == 120 || ov == 60) {
            Display.Mode target = (ov == 120) ? mMode120 : mMode60;
            mCachedTargetMode = target;
            if (ov != mAppliedHz) {
                applyMode(target, ov);
            }
            return;
        }

        if (ov == APP_OVERRIDE_AUTO || mSettingMode == SETTING_AUTO) {
            boolean boost = SystemClock.uptimeMillis() < mActiveUntilMs;
            int targetHz = boost ? 120 : 60;
            Display.Mode target = boost ? mMode120 : mMode60;
            mCachedTargetMode = target;
            if (boost) {
                long delay = Math.max(50L, mActiveUntilMs - SystemClock.uptimeMillis());
                mHandler.postDelayed(mIdleCheckRunnable, delay);
            }
            if (targetHz != mAppliedHz) {
                applyMode(target, targetHz);
            }
            return;
        }

        if (mSettingMode == SETTING_60) {
            // Strictly enforce 60 Hz in Standard mode (blocks keyguard/FOD 120 Hz wake spikes)
            mCachedTargetMode = mMode60;
            if (mAppliedHz != 60) {
                applyMode(mMode60, 60);
            }
            return;
        }

        // High (120 Hz): if we previously overrode a 60 Hz app, restore 120 Hz cleanly
        mCachedTargetMode = null;
        if (mAppliedHz != -1) {
            if (mAppliedHz != 120) {
                applyMode(mMode120, 120);
            }
            mAppliedHz = -1;
        }
    }

    private void applyMode(Display.Mode target, int targetHz) {
        mApplying.set(Boolean.TRUE);
        try {
            XposedHelpers.callMethod(mPolicyImpl, "setDisplayConfigSpecs", target, null);
            mAppliedHz = targetHz;
        } catch (Throwable t) {
            XposedBridge.log(TAG + "applyMode failed: " + t);
        } finally {
            mApplying.set(Boolean.FALSE);
        }
    }
}
