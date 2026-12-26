// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import java.util.Arrays;

// A finite envelope shared by successive shots. Android replaces the
// previous effect on vibrate(), so preserve its unheard tail on overlap.
// Times are milliseconds on the UI thread's monotonic clock.
final class HapticTimeline {
    private static final int LIGHT_MS=18,HEAVY_MS=128;
    private long start;
    private int length;
    private int[] energy=new int[0];
    void clear(){start=0;length=0;}
    long end(){return start+length;}
    static final class Pattern {
        private long[] durations=new long[24];
        private int[] amplitudes=new int[24];
        private int size;
        private void add(int ms,int power){
            if(ms<=0)return;
            if(size>0&&amplitudes[size-1]==power){durations[size-1]+=ms;return;}
            if(size==durations.length){
                durations=Arrays.copyOf(durations,size*2);
                amplitudes=Arrays.copyOf(amplitudes,size*2);
            }
            durations[size]=ms;amplitudes[size++]=power;
        }
        long[] timings(){return Arrays.copyOf(durations,size);}
        int[] levels(){return Arrays.copyOf(amplitudes,size);}
    }
    private boolean merge(int first,int last,int power){
        if(power==0)return false;
        boolean changed=false;
        for(int i=first;i<last;i++)if(energy[i]<power){energy[i]=power;changed=true;}
        return changed;
    }
    Pattern accept(long now,int fire,int master,boolean adjustable){
        if(master<=0){clear();return null;}
        final float limit=255f*Math.min(100,master)/100f;
        int shot=fire==2?HEAVY_MS:fire==1?LIGHT_MS:0;
        if(shot==0)return null;
        int spent=(int)Math.min(length,Math.max(0L,now-start));
        int keep=length-spent;
        int size=Math.max(keep,shot);
        if(energy.length<size)energy=Arrays.copyOf(energy,size);
        if(keep>0)System.arraycopy(energy,spent,energy,0,keep);
        Arrays.fill(energy,keep,size,0);
        start=now;length=keep;
        boolean changed=false;
        if(shot==LIGHT_MS)changed=merge(0,shot,Math.round(limit));
        if(shot==HEAVY_MS){
            changed=merge(0,40,Math.round(limit));
            changed|=merge(40,86,Math.round(limit*.72f));
            changed|=merge(86,shot,Math.round(limit*.41f));
        }
        // Do not interrupt a stronger effect that already covers the event.
        if(!changed)return null;
        length=size;
        while(length>0&&energy[length-1]==0)--length;
        Pattern result=new Pattern();
        if(adjustable){
            for(int i=0;i<length;){
                int j=i+1;
                while(j<length&&energy[j]==energy[i])j++;
                result.add(j-i,energy[i]);i=j;
            }
        }else{
            // Some vendor drivers replace every short segment with a fixed
            // preset. Use contiguous, coarser steps with no artificial gaps.
            // Forward the requested levels: vendor scaling may still work
            // even if generic amplitude control is unavailable.
            int peak=0;
            for(int i=0;i<length;i++)peak=Math.max(peak,energy[i]);
            result.add(length,peak);
        }
        return result;
    }
}
