package com.smartrefresh9rt.lsp;

import android.view.Display;
import de.robv.android.xposed.XC_MethodHook;
import de.robv.android.xposed.XposedBridge;
import de.robv.android.xposed.XposedHelpers;

public final class SystemServerHooks {
    private static final String TAG = "SmartRefresh9RT[Sys]: ";
    private static final String POLICY_CLS = "com.android.server.wm.OplusRefreshRatePolicyImpl";
    private static final String DMD_CLS = "com.android.server.display.mode.DisplayModeDirector";
    private static final String DC_CLS = "com.android.server.wm.DisplayContent";
    private static final String AR_CLS = "com.android.server.wm.ActivityRecord";

    private SystemServerHooks() {}

    public static void install(ClassLoader cl) {
        Class<?> policyClass = XposedHelpers.findClassIfExists(POLICY_CLS, cl);
        if (policyClass == null) {
            XposedBridge.log(TAG + "OplusRefreshRatePolicyImpl not found");
            return;
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "onSystemReady", new XC_MethodHook() {
                @Override
                protected void afterHookedMethod(MethodHookParam param) {
                    RefreshEngine.attach(param.thisObject, cl);
                }
            });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook onSystemReady failed: " + t);
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "updateCurrentSettingMode",
                int.class, boolean.class, new XC_MethodHook() {
                    @Override
                    protected void afterHookedMethod(MethodHookParam param) {
                        RefreshEngine eng = RefreshEngine.get();
                        if (eng != null) {
                            eng.onSettingModeChanged((Integer) param.args[0]);
                        }
                    }
                });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook updateCurrentSettingMode failed: " + t);
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "getPreferredModeId",
                float.class, int.class, new XC_MethodHook() {
                    @Override
                    protected void afterHookedMethod(MethodHookParam param) {
                        RefreshEngine eng = RefreshEngine.get();
                        if (eng == null || !eng.shouldControlDisplay()) return;
                        Display.Mode target = eng.computeTargetMode();
                        if (target != null) param.setResult(target.getModeId());
                    }
                });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook getPreferredModeId failed: " + t);
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "getPreferredMaxRefreshRate",
                float.class, new XC_MethodHook() {
                    @Override
                    protected void afterHookedMethod(MethodHookParam param) {
                        RefreshEngine eng = RefreshEngine.get();
                        if (eng == null || !eng.shouldControlDisplay()) return;
                        Display.Mode target = eng.computeTargetMode();
                        if (target != null) param.setResult(target.getRefreshRate());
                    }
                });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook getPreferredMaxRefreshRate failed: " + t);
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "getPreferredMinRefreshRate",
                float.class, new XC_MethodHook() {
                    @Override
                    protected void afterHookedMethod(MethodHookParam param) {
                        RefreshEngine eng = RefreshEngine.get();
                        if (eng == null || !eng.shouldControlDisplay()) return;
                        Display.Mode target = eng.computeTargetMode();
                        if (target != null) param.setResult(target.getRefreshRate());
                    }
                });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook getPreferredMinRefreshRate failed: " + t);
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "setDisplayConfigSpecs",
                Display.Mode.class, StringBuilder.class, new XC_MethodHook() {
                    @Override
                    protected void beforeHookedMethod(MethodHookParam param) {
                        RefreshEngine eng = RefreshEngine.get();
                        if (eng == null || !eng.shouldControlDisplay() || eng.isApplyingByUs()) return;
                        Display.Mode target = eng.computeTargetMode();
                        if (target != null) {
                            param.args[0] = target;
                            eng.recordTargetApplied(target);
                        }
                    }
                });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook setDisplayConfigSpecs failed: " + t);
        }

        XC_MethodHook overrideHook = new XC_MethodHook() {
            @Override
            protected void afterHookedMethod(MethodHookParam param) {
                RefreshEngine eng = RefreshEngine.get();
                if (eng != null) eng.onAppOverridesChanged();
            }
        };
        try {
            XposedHelpers.findAndHookMethod(policyClass, "setAppOverrideRefreshRate",
                String.class, int.class, int.class, overrideHook);
            XposedHelpers.findAndHookMethod(policyClass, "removeCustomizeRefreshRate",
                String.class, overrideHook);
            XposedHelpers.findAndHookMethod(policyClass, "removeAllCustomizeRefreshRate",
                overrideHook);
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook override change callbacks failed: " + t);
        }

        try {
            Class<?> dcClass = XposedHelpers.findClassIfExists(DC_CLS, cl);
            Class<?> arClass = XposedHelpers.findClassIfExists(AR_CLS, cl);
            if (dcClass != null && arClass != null) {
                XposedHelpers.findAndHookMethod(dcClass, "setFocusedApp", arClass, new XC_MethodHook() {
                    @Override
                    protected void afterHookedMethod(MethodHookParam param) {
                        RefreshEngine eng = RefreshEngine.get();
                        if (eng != null) eng.onFocusedAppChanged(param.args[0]);
                    }
                });
            }
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook setFocusedApp failed: " + t);
        }

        try {
            XposedHelpers.findAndHookMethod(policyClass, "getKeyguardRefreshRateId", new XC_MethodHook() {
                @Override
                protected void afterHookedMethod(MethodHookParam param) {
                    RefreshEngine eng = RefreshEngine.get();
                    if (eng != null && eng.isUniversal60Mode()) {
                        param.setResult(2);
                    }
                }
            });
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook getKeyguardRefreshRateId failed: " + t);
        }

        try {
            Class<?> dmdClass = XposedHelpers.findClassIfExists(DMD_CLS, cl);
            if (dmdClass != null) {
                XposedHelpers.findAndHookMethod(dmdClass, "getDesiredDisplayModeSpecs",
                    int.class, new XC_MethodHook() {
                        @Override
                        protected void afterHookedMethod(MethodHookParam param) {
                            if ((Integer) param.args[0] != 0) return;
                            RefreshEngine eng = RefreshEngine.get();
                            if (eng == null) return;
                            Display.Mode target = eng.getCachedTargetMode();
                            Object specs = param.getResult();
                            if (target == null || specs == null) return;
                            try {
                                float fps = target.getRefreshRate();
                                XposedHelpers.setIntField(specs, "baseModeId", target.getModeId());
                                XposedHelpers.setBooleanField(specs, "allowGroupSwitching", false);
                                lockRanges(XposedHelpers.getObjectField(specs, "primary"), fps);
                                lockRanges(XposedHelpers.getObjectField(specs, "appRequest"), fps);
                            } catch (Throwable ignored) {}
                        }
                    });
                XposedBridge.log(TAG + "hooked DisplayModeDirector.getDesiredDisplayModeSpecs");
            }
        } catch (Throwable t) {
            XposedBridge.log(TAG + "hook DisplayModeDirector failed: " + t);
        }

        XposedBridge.log(TAG + "installed all system_server hooks");
    }

    private static void lockRanges(Object ranges, float fps) {
        if (ranges == null) return;
        Object phys = XposedHelpers.getObjectField(ranges, "physical");
        Object rend = XposedHelpers.getObjectField(ranges, "render");
        if (phys != null) {
            XposedHelpers.setFloatField(phys, "min", fps);
            XposedHelpers.setFloatField(phys, "max", fps);
        }
        if (rend != null) {
            XposedHelpers.setFloatField(rend, "min", fps);
            XposedHelpers.setFloatField(rend, "max", fps);
        }
    }
}
