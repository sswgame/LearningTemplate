/*
 * SWPadSensor.java — 패드에 달린 자이로를 읽습니다. NDK 의 ASensorManager 는 기기 본체 센서만 주고, 입력 장치의 센서는
 * InputDevice.getSensorManager()(API 31) 로만 얻습니다. C++ AndroidPadGyro 가 JNI 로 만들고 프레임마다 읽습니다.
 * 출처: https://developer.android.com/reference/android/view/InputDevice#getSensorManager()
 *
 * 스레드: open · read · close 는 게임 스레드가 부르고 센서 콜백은 주 스레드에 옵니다. 값은 이 객체의 잠금 안에서 읽고 씁니다.
 */
package com.swengine.engine;

import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Build;
import android.view.InputDevice;

public final class SWPadSensor implements SensorEventListener {
    private final SensorManager mManager;
    private final int mVendorId;
    /** 마지막 각속도(rad/s). 첫 표본 전에는 0 입니다. */
    private final float[] mRate = new float[3];

    private SWPadSensor(SensorManager manager, int vendorId) {
        mManager = manager;
        mVendorId = vendorId;
    }

    /** 입력 장치 deviceId 의 자이로를 켭니다. 옛 Android(API 31 아래)이거나 자이로가 없는 장치면 null 입니다. */
    public static SWPadSensor open(int deviceId) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            return null;
        }
        InputDevice device = InputDevice.getDevice(deviceId);
        if (device == null) {
            return null;
        }
        SensorManager manager = device.getSensorManager();
        Sensor gyroscope = manager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
        if (gyroscope == null) {
            return null;
        }
        SWPadSensor listener = new SWPadSensor(manager, device.getVendorId());
        return manager.registerListener(listener, gyroscope, SensorManager.SENSOR_DELAY_GAME) ? listener : null;
    }

    public int getVendorId() {
        return mVendorId;
    }

    public synchronized float[] read() {
        return mRate.clone();
    }

    public void close() {
        mManager.unregisterListener(this);
    }

    @Override
    public synchronized void onSensorChanged(SensorEvent event) {
        System.arraycopy(event.values, 0, mRate, 0, mRate.length);
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {
    }
}
