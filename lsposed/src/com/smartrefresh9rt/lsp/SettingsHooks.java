package com.smartrefresh9rt.lsp;

import android.content.Context;
import android.os.Bundle;
import de.robv.android.xposed.XC_MethodHook;
import de.robv.android.xposed.XC_MethodReplacement;
import de.robv.android.xposed.XposedBridge;
import de.robv.android.xposed.XposedHelpers;
import java.util.ArrayList;
import java.util.Arrays;

public final class SettingsHooks {
    private static final String TAG = "SmartRefresh9RT[Settings]: ";

    // Native OxygenOS string resource IDs from Settings.apk (with English fallbacks)
    private static final int RES_DEFAULT = 2132020413; // "Default"
    private static final int RES_AUTO = 2132026912;    // "Auto-select"
    private static final int RES_60HZ = 2132026910;    // "60 Hz"
    private static final int RES_120HZ = 2132026907;   // "120 Hz"

    // rateId 5 is unused by OnePlus 9RT hardware; we reuse it for per-app dynamic Auto (60/120 Hz)
    static final int RATE_ID_DEFAULT = 0;
    static final int RATE_ID_AUTO = 5;
    static final int RATE_ID_60 = 2;
    static final int RATE_ID_120 = 3;
    private static final int[] APP_RATE_IDS = {RATE_ID_DEFAULT, RATE_ID_AUTO, RATE_ID_60, RATE_ID_120};

    private SettingsHooks() {}

    public static void install(ClassLoader cl) {
        hookAutoFeatureFlag(cl);
        hookRefreshRateFragment(cl);
        hookAppRefreshPreference(cl);
    }

    // Unhides OxygenOS's native Auto-select option keeping all original names, summaries, and search entries
    private static void hookAutoFeatureFlag(ClassLoader cl) {
        try {
            XposedHelpers.findAndHookMethod(
                "com.oplus.settings.utils.SysFeatureUtils",
                cl,
                "isScreenRateRefreshAsAuto",
                XC_MethodReplacement.returnConstant(Boolean.TRUE)
            );
            XposedBridge.log(TAG + "enabled SysFeatureUtils.isScreenRateRefreshAsAuto");
        } catch (Throwable t) {
            XposedBridge.log(TAG + "failed hooking SysFeatureUtils: " + t);
        }
    }

    // Keeps OxygenOS's native "App-specific refresh rate" sub-page enabled in all 3 universal modes
    private static void hookRefreshRateFragment(ClassLoader cl) {
        Class<?> fragClass = XposedHelpers.findClassIfExists(
            "com.oplus.settings.feature.display.ScreenRefreshRateFragment", cl
        );
        if (fragClass == null) {
            XposedBridge.log(TAG + "ScreenRefreshRateFragment not found");
            return;
        }

        XC_MethodHook unlockHook = new XC_MethodHook() {
            @Override
            protected void afterHookedMethod(MethodHookParam param) {
                unlockAppSpecificCategory(param.thisObject);
            }
        };

        try {
            XposedHelpers.findAndHookMethod(fragClass, "onCreate", Bundle.class, unlockHook);
            XposedHelpers.findAndHookMethod(fragClass, "refreshOtherPref", int.class, unlockHook);
            Class<?> prefClass = XposedHelpers.findClass("androidx.preference.Preference", cl);
            XposedHelpers.findAndHookMethod(fragClass, "onPreferenceTreeClick", prefClass, unlockHook);
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook ScreenRefreshRateFragment failed: " + t);
        }
    }

    private static void unlockAppSpecificCategory(Object fragment) {
        try {
            Object cat = XposedHelpers.getObjectField(fragment, "mScreenRefreshAppCategory");
            if (cat != null) {
                XposedHelpers.callMethod(cat, "setVisible", true);
                XposedHelpers.callMethod(cat, "setEnabled", true);
            }
        } catch (Throwable t) {
            XposedBridge.log(TAG + "unlockAppSpecificCategory error: " + t);
        }
    }

    // Offers [Default, Auto-select, 60 Hz, 120 Hz] and fixes first-tap popup anchoring
    private static void hookAppRefreshPreference(ClassLoader cl) {
        Class<?> appPrefClass = XposedHelpers.findClassIfExists(
            "com.oplus.settings.feature.display.refreshhigh.ScreenRefreshAppPreference", cl
        );
        if (appPrefClass == null) {
            XposedBridge.log(TAG + "ScreenRefreshAppPreference not found");
            return;
        }

        try {
            XposedHelpers.findAndHookMethod(appPrefClass, "getRefreshArray", new XC_MethodHook() {
                @Override
                protected void afterHookedMethod(MethodHookParam param) {
                    ArrayList<Integer> list = new ArrayList<>(Arrays.asList(
                        APP_RATE_IDS[0], APP_RATE_IDS[1], APP_RATE_IDS[2], APP_RATE_IDS[3]
                    ));
                    XposedHelpers.setObjectField(param.thisObject, "mSupportRefreshRateList", list);
                    param.setResult(resolveLabels(param.thisObject));
                }
            });

            XposedHelpers.findAndHookMethod(appPrefClass, "getOverrideRefreshRate", int.class, new XC_MethodHook() {
                @Override
                protected void beforeHookedMethod(MethodHookParam param) {
                    String[] labels = resolveLabels(param.thisObject);
                    int overrideId = ((Integer) param.args[0]) >> 4;
                    if (overrideId == RATE_ID_AUTO) {
                        param.setResult(labels[1]);
                    } else if (overrideId == RATE_ID_60) {
                        param.setResult(labels[2]);
                    } else if (overrideId == RATE_ID_120) {
                        param.setResult(labels[3]);
                    } else {
                        param.setResult(labels[0]);
                    }
                }
            });

            XposedBridge.hookAllConstructors(appPrefClass, new XC_MethodHook() {
                @Override
                protected void afterHookedMethod(MethodHookParam param) {
                    try {
                        String[] labels = resolveLabels(param.thisObject);
                        String[] values = (String[]) XposedHelpers.getObjectField(
                            param.thisObject, "mSupportRefreshRateValue");
                        if (values != null && values.length == labels.length) {
                            System.arraycopy(labels, 0, values, 0, labels.length);
                        }
                        XposedHelpers.callMethod(param.thisObject, "setEntryValues", (Object) labels.clone());
                        XposedHelpers.callMethod(param.thisObject, "refreshUiData");
                    } catch (Throwable t) {
                        XposedBridge.log(TAG + "ctor cleanup failed: " + t);
                    }
                }
            });

            // Re-enable PreciseClickHelper immediately on bind so tap #1 opens right where you tapped
            Class<?> holderCls = XposedHelpers.findClass("androidx.preference.PreferenceViewHolder", cl);
            XposedHelpers.findAndHookMethod(appPrefClass, "onBindViewHolder", holderCls, new XC_MethodHook() {
                @Override
                protected void afterHookedMethod(MethodHookParam param) {
                    try {
                        Boolean enabled = (Boolean) XposedHelpers.getObjectField(param.thisObject, "mEnabled");
                        if (Boolean.TRUE.equals(enabled)) {
                            XposedHelpers.callMethod(param.thisObject, "setMenuShowEnabled", true);
                        }
                    } catch (Throwable t) {
                        XposedBridge.log(TAG + "onBindViewHolder anchor fix failed: " + t);
                    }
                }
            });

            // Prevent 144Hz DC dimming dialog when index 3 (now 120 Hz) is selected on 4-item list
            XposedHelpers.findAndHookMethod(appPrefClass, "showDCDialog", new XC_MethodHook() {
                @Override
                protected void beforeHookedMethod(MethodHookParam param) {
                    param.setResult(null);
                }
            });

            XposedBridge.log(TAG + "hooked ScreenRefreshAppPreference ([Default, Auto-select, 60 Hz, 120 Hz])");
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook ScreenRefreshAppPreference failed: " + t);
        }
    }

    private static String[] resolveLabels(Object prefObj) {
        String def = "Default";
        String auto = "Auto-select";
        String hz60 = "60 Hz";
        String hz120 = "120 Hz";
        try {
            Context ctx = (Context) XposedHelpers.getObjectField(prefObj, "mContext");
            if (ctx != null) {
                def = safeGetString(ctx, RES_DEFAULT, def);
                auto = safeGetString(ctx, RES_AUTO, auto);
                hz60 = safeGetString(ctx, RES_60HZ, hz60);
                hz120 = safeGetString(ctx, RES_120HZ, hz120);
            }
        } catch (Throwable ignored) {}
        return new String[]{def, auto, hz60, hz120};
    }

    private static String safeGetString(Context ctx, int resId, String fallback) {
        try {
            String s = ctx.getString(resId);
            return (s != null && !s.isEmpty()) ? s : fallback;
        } catch (Throwable ignored) {
            return fallback;
        }
    }
}
