package com.smartrefresh9rt.lsp;

import de.robv.android.xposed.IXposedHookLoadPackage;
import de.robv.android.xposed.callbacks.XC_LoadPackage;

public final class XposedEntry implements IXposedHookLoadPackage {
    @Override
    public void handleLoadPackage(XC_LoadPackage.LoadPackageParam lpparam) {
        if ("com.android.settings".equals(lpparam.packageName)) {
            SettingsHooks.install(lpparam.classLoader);
        } else if ("android".equals(lpparam.packageName)) {
            SystemServerHooks.install(lpparam.classLoader);
        }
    }
}
