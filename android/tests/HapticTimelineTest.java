// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import java.util.Arrays;

// Host-side checks for the exact envelopes sent to the Android vibrator.
public final class HapticTimelineTest {
    private static void check(boolean value,String reason){
        if(!value)throw new AssertionError(reason);
    }
    private static long duration(HapticTimeline.Pattern p){
        check(p!=null,"missing pattern");
        return Arrays.stream(p.timings()).sum();
    }
    private static int weight(HapticTimeline.Pattern p,boolean variable){
        int result=0;
        long[] times=p.timings();
        int[] levels=p.levels();
        check(times.length==levels.length,"incomplete pattern");
        for(int i=0;i<times.length;i++){
            int v=levels[i];check(times[i]>0,"empty segment");
            check(v>=0&&v<=255,"invalid amplitude");
            if(!variable&&times.length>1)check(times[i]>=128,"short driver preset");
            result+=(v<0?255:v)*times[i];
        }
        return result;
    }
    public static void main(String[] argv){
        for(boolean variable:new boolean[]{false,true}){
            HapticTimeline t=new HapticTimeline();
            check(t.accept(0,1,0,variable)==null,"muted");
            check(t.accept(0,0,100,variable)==null,"non-shot vibrated");
            var light=t.accept(10,1,50,variable);
            var heavy=t.accept(50,2,50,variable);
            check(duration(light)==18&&duration(heavy)==128,"wrong shot duration");
            check(weight(heavy,variable)>weight(light,variable),"lost mounted intensity");
            check(t.accept(63,1,25,variable)==null&&t.end()==178,"a weak shot interrupted the tail");
            check(t.accept(75,0,80,variable)==null&&t.end()==178,"non-shot extended the tail");
            check(duration(t.accept(110,2,50,variable))==128,"rapid mounted fire");
            t.clear();
            check(t.end()==0,"clear");
            for(int action:new int[]{1,2}){
                int previous=0;
                for(int master:new int[]{10,25,50,75,100}){
                    t.clear();
                    var p=t.accept(2000,action,master,variable);
                    int value=weight(p,variable);
                    check(value>previous&&duration(p)==(action==2?128:18),"incorrect volume scaling");
                    previous=value;
                }
            }
            check(t.accept(2005,2,0,variable)==null&&t.end()==0,"master off");
        }
        System.out.println("HAPTIC_TIMELINE_OK shots only, variable and binary motors, rapid fire, gain, cancel");
    }
}
