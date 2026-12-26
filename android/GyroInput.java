// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.Context;
import android.hardware.*;
import android.view.Display;
import android.view.Surface;

// Accumulate changes in orientation in sensor time, independent of frame rate.
// The engine consumes the accumulated angles on its next input tick.
final class GyroInput implements SensorEventListener {
    private final SensorManager manager;
    private final Sensor sensor,attitude;
    private final FlightTilt tilt=new FlightTilt();
    private boolean flying,attitudeRegistered;
    private final Display display;
    private boolean listening;
    private long last;
    private int rotation=-1;
    private float pitch,yaw,filteredH,filteredV;
    GyroInput(Context context,Display display){
        manager=context.getSystemService(SensorManager.class);
        sensor=manager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
        attitude=gravitySensor(manager);
        this.display=display;
    }
    static Sensor gravitySensor(SensorManager manager){
        Sensor fused=manager.getDefaultSensor(Sensor.TYPE_GRAVITY);
        return fused!=null?fused:manager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
    }
    boolean available(){return sensor!=null;}
    synchronized void calibration(MobileConfig c){
        tilt.configure(c.flightManual,c.flightCenterSide,c.flightCenterPitch);
    }
    void enable(boolean requested){enable(requested,false);}
    synchronized void enable(boolean requested,boolean flight){
        boolean enable=available()&&requested;
        flight&=enable;
        if(enable==listening&&flight==flying)return;
        reset();
        if(!enable){
            flying=listening=attitudeRegistered=false;
            manager.unregisterListener(this);return;
        }
        if(!listening)listening=manager.registerListener(this,sensor,10000);
        flying=flight&&listening;
        if(attitudeRegistered&&!flying){manager.unregisterListener(this,attitude);attitudeRegistered=false;}
        if(flying&&attitude!=null&&!attitudeRegistered)
            attitudeRegistered=manager.registerListener(this,attitude,10000);
    }
    synchronized void reset(){last=0;pitch=yaw=filteredH=filteredV=0;tilt.reset();}
    private static float deadZone(float v){
        return Math.copySign(Math.max(0f,Math.abs(v)-.005f),v);
    }
    @Override public synchronized void onSensorChanged(SensorEvent event){
        if(!listening)return;
        int r=display.getRotation();
        if(event.sensor==attitude){
            if(flying)tilt.gravity(event.timestamp,event.values[0],event.values[1],event.values[2],r);
            return;
        }
        if(flying)tilt.gyro(event.timestamp,event.values[0],event.values[1],event.values[2],r);
        float dt=(event.timestamp-last)*1e-9f;last=event.timestamp;
        if(rotation!=r||dt<=0||dt>.1f){
            rotation=r;pitch=yaw=filteredH=filteredV=0;return;
        }
        float x=event.values[0],y=event.values[1];
        if(!Float.isFinite(x)||!Float.isFinite(y))return;
        float horizontal,vertical;
        switch(r){
            case Surface.ROTATION_90:horizontal=-x;vertical=y;break;
            case Surface.ROTATION_270:horizontal=x;vertical=-y;break;
            case Surface.ROTATION_180:horizontal=y;vertical=x;break;
            default:horizontal=-y;vertical=-x;
        }
        float weight=dt/(dt+.012f);
        filteredH+=weight*(horizontal-filteredH);
        filteredV+=weight*(vertical-filteredV);
        yaw+=deadZone(filteredH)*dt*57.29578f;
        pitch+=deadZone(filteredV)*dt*57.29578f;
    }
    @Override public void onAccuracyChanged(Sensor sensor,int accuracy){}
    synchronized void sample(float[] data,MobileConfig c){
        // Native input selects the same current seat/zoom slot as touch.
        data[6]=yaw;
        data[7]=pitch*(c.invertGyro?-1:1);
        data[8]=available()?c.gyro:0;
        long now=android.os.SystemClock.elapsedRealtimeNanos();
        data[24]=flying?tilt.yaw(now,c.tiltRoll):0;
        data[25]=flying?tilt.pitch(now)*(c.invertGyro?-1:1):0;
        data[26]=flying&&tilt.ready(now)?1:0;
        data[27]=flying?tilt.roll(now,c.tiltRoll):0;
        pitch=yaw=0;
    }
}
