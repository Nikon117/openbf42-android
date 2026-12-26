// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.Build;
import android.os.SystemClock;
import android.os.VibrationAttributes;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;

// Main-thread owner. Send a complete, non-repeating waveform per change.
final class PhoneHaptics {
    private final Vibrator motor;
    private final boolean amplitude;
    private final AudioAttributes game=new AudioAttributes.Builder()
        .setUsage(AudioAttributes.USAGE_GAME).build();
    private final HapticTimeline timeline=new HapticTimeline();
    private volatile int generation;
    private volatile boolean ready;
    @SuppressWarnings("deprecation")
    PhoneHaptics(Context context){
        Vibrator device=null;
        boolean adjustable=false;
        try{
            if(Build.VERSION.SDK_INT>=31){
                VibratorManager manager=context.getSystemService(VibratorManager.class);
                if(manager!=null)device=manager.getDefaultVibrator();
            }else device=context.getSystemService(Vibrator.class);
            if(device!=null&&device.hasVibrator()){
                adjustable=device.hasAmplitudeControl();ready=true;
            }
        }catch(RuntimeException ex){Log.w("OpenBF42","Vibration unavailable",ex);}
        motor=device;amplitude=adjustable;
    }
    boolean available(){return ready;}
    int generation(){return generation;}
    void cancel(){
        generation++;
        if(ready&&timeline.end()>SystemClock.uptimeMillis())try{motor.cancel();}catch(RuntimeException ignored){}
        timeline.clear();
    }
    @SuppressWarnings("deprecation")
    void pulse(int fire,int master){
        if(!ready)return;
        if(master<=0){cancel();return;}
        HapticTimeline.Pattern pattern=timeline.accept(SystemClock.uptimeMillis(),fire,master,amplitude);
        if(pattern==null)return;
        try{
            VibrationEffect effect=VibrationEffect.createWaveform(pattern.timings(),pattern.levels(),-1);
            if(Build.VERSION.SDK_INT>=33)motor.vibrate(effect,VibrationAttributes.createForUsage(VibrationAttributes.USAGE_MEDIA));
            else motor.vibrate(effect,game);
        }catch(RuntimeException ex){
            cancel();ready=false;Log.w("OpenBF42","Vibration disabled for this session",ex);
        }
    }
}
