/*
 * SWMemoryWatcher.java — 메모리 부족 단계(onTrimMemory)를 네이티브 창에 넘깁니다. NativeActivity 는 onLowMemory 만 앱 명령으로 주고
 * (API 34 부터는 그것도 오지 않는다) 단계는 주지 않습니다.
 * 출처: https://developer.android.com/reference/android/content/ComponentCallbacks2
 *
 * 스레드: attach · detach 는 게임 스레드가 부르고 콜백은 주 스레드에 옵니다. detach 가 돌아오면 네이티브 메서드를 더 부르지 않습니다.
 */
package com.swengine.engine;

import android.app.Activity;
import android.content.ComponentCallbacks2;
import android.content.res.Configuration;

public final class SWMemoryWatcher implements ComponentCallbacks2 {
    private final Activity mActivity;
    private final long mNativeWindow;
    private boolean mAttached = true;

    private SWMemoryWatcher(Activity activity, long nativeWindow) {
        mActivity = activity;
        mNativeWindow = nativeWindow;
    }

    public static SWMemoryWatcher attach(Activity activity, long nativeWindow) {
        SWMemoryWatcher watcher = new SWMemoryWatcher(activity, nativeWindow);
        activity.registerComponentCallbacks(watcher);
        return watcher;
    }

    public synchronized void detach() {
        mAttached = false;
        mActivity.unregisterComponentCallbacks(this);
    }

    @Override
    public synchronized void onTrimMemory(int level) {
        if (mAttached) {
            nativeTrimMemory(mNativeWindow, level);
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
    }

    @Override
    public void onLowMemory() {
        // NativeActivity 가 APP_CMD_LOW_MEMORY 로 준다
    }

    private static native void nativeTrimMemory(long nativeWindow, int level);
}
