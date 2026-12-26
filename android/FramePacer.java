// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.Context;
import android.os.Build;
import android.os.PerformanceHintManager;
import android.util.Log;
import android.view.Choreographer;

// Only the most recent display pulse is useful. A slow frame can span
// several pulses without building up a queue of additional render jobs.
final class FramePacer implements Choreographer.FrameCallback {
    private boolean active;
    private long latest,last,due;
    private int oldLimit;
    private Hints hints;

    synchronized void enable(boolean value){
        if(active==value)return;
        active=value;latest=last=due=0;
        Choreographer c=Choreographer.getInstance();
        if(active)c.postFrameCallback(this);
        else{c.removeFrameCallback(this);notifyAll();}
    }
    @Override public synchronized void doFrame(long time){
        if(!active)return;
        latest=time;notifyAll();
        Choreographer.getInstance().postFrameCallback(this);
    }
    synchronized boolean await(int limit,int refresh,long previous){
        if(!active)return false;
        if(oldLimit!=limit){oldLimit=limit;due=0;}
        // The UI thread can be busy. Don't delay an already overdue frame
        // waiting for a display notification that may arrive much later.
        int rate=limit>0?Math.min(limit,refresh):refresh;
        long end=previous+1_000_000_000L/Math.max(1,rate);
        while(active&&(latest<=last||latest+500_000L<due)){
            long remaining=end-System.nanoTime();
            if(remaining<=0){last=Math.max(last,end-500_000L);due=0;return false;}
            try{wait(remaining/1_000_000L,(int)(remaining%1_000_000L));}
            catch(InterruptedException e){Thread.currentThread().interrupt();return false;}
        }
        if(!active)return false;
        last=latest;
        if(limit>0){
            long period=1_000_000_000L/limit;
            due=(due==0||latest-due>=period?latest:due)+period;
        }
        return true;
    }
    // Called on the engine thread. Older releases never load Hints.
    void report(GameActivity ctx,int rate,long duration){
        if(Build.VERSION.SDK_INT<31||duration<=0||rate<=0)return;
        if(hints==null)hints=new Hints(ctx,rate,ctx.frameThreadsForHints());
        hints.report(rate,duration);
    }
    void release(){
        if(hints!=null){hints.close();hints=null;}
    }
    private static final class Hints {
        private PerformanceHintManager.Session session;
        private long target;
        Hints(Context ctx,int rate,int[] threads){
            try{
                PerformanceHintManager manager=ctx.getSystemService(PerformanceHintManager.class);
                if(manager==null)return;
                target=1_000_000_000L/rate;
                // One session for a match's rendering thread and persistent
                // helpers. The duration is wall time, never summed CPU time.
                if(threads==null||threads.length==0)threads=new int[]{android.os.Process.myTid()};
                session=manager.createHintSession(threads,target);
                if(session!=null)Log.i("OpenBF42","Frame hint group "+threads.length+" threads");
                // Leave frequency and core choice to the governor. At high
                // refresh the CPU also needs time for the GL submission burst.
                if(session!=null&&Build.VERSION.SDK_INT>=35)session.setPreferPowerEfficiency(rate<=90);
            }catch(RuntimeException e){close();Log.i("OpenBF42","Performance hints unavailable",e);}
        }
        void report(int rate,long duration){
            if(session==null)return;
            try{
                long period=1_000_000_000L/rate;
                if(period!=target){
                    session.updateTargetWorkDuration(period);target=period;
                    if(Build.VERSION.SDK_INT>=35)session.setPreferPowerEfficiency(rate<=90);
                }
                session.reportActualWorkDuration(duration);
            }catch(RuntimeException e){close();Log.i("OpenBF42","Performance hints stopped",e);}
        }
        void close(){
            if(session!=null){
                try{session.close();}catch(RuntimeException ignored){}
                session=null;
            }
        }
    }
}
