// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;
import android.content.SharedPreferences;
import java.lang.reflect.Proxy;
import java.util.*;
import static org.openbf42.mobile.MobileConfig.*;

// Runs with javac/java and the same Android platform jar as the APK.
// Only the persistent store is mocked. Layout and input math are production.
public final class MobileConfigTest {
    static void check(boolean ok,String problem){if(!ok)throw new AssertionError(problem);}
    public static void main(String[] args){
        Map<String,Object> values=new HashMap<>();
        values.put("x0",.67f);values.put("opacity0",57);values.put("gyro",2);values.put("bots",128);values.put("gyroGain",143);
        ClassLoader loader=MobileConfigTest.class.getClassLoader();
        Object editor=Proxy.newProxyInstance(loader,new Class[]{SharedPreferences.Editor.class},(p,m,a)->{
            if(m.getName().startsWith("put"))values.put((String)a[0],a[1]);
            return p;
        });
        SharedPreferences prefs=(SharedPreferences)Proxy.newProxyInstance(loader,new Class[]{SharedPreferences.class},
                (p,m,a)->m.getName().equals("edit")?editor:values.getOrDefault(a[0],a[1]));
        MobileConfig legacy=MobileConfig.load(prefs);
        check(legacy.layouts[FOOT].x[FIRE]==.67f&&legacy.layouts[FOOT].opacity[FIRE]==57&&legacy.gyro==2&&legacy.bots==128,"v11 migration");
        check(WALK==18&&PARACHUTE==19&&legacy.layouts[FOOT].enabled[PARACHUTE],"Preserve prior layout slots");
        check(action(FOOT,PARACHUTE)==(1<<23)&&action(FOOT,JUMP)==4,"Independent parachute input");
        int simultaneous=action(FOOT,PARACHUTE)|action(FOOT,WALK)|action(FOOT,FIRE);
        check((int)(float)simultaneous==simultaneous,"JNI input precision");
        check(!applies(FOOT,PARACHUTE,0)&&applies(FOOT,PARACHUTE,CAN_DEPLOY),"Parachute visibility");
        for(int p:new int[]{GROUND,FIXED,AIR,WATER})
            check(!applies(p,PARACHUTE,-1),"Parachute in vehicle profile");
        for(int gain:legacy.gyroSensitivity)check(gain==143,"Legacy gyro migration");
        MobileConfig c=new MobileConfig();
        int cases=0;
        for(Layout l:c.layouts)for(float width:new float[]{820,960,1080,1188,1366}){
            for(int i=0;i<COUNT;i++){
                if(!applies(l.profile,i,-1))continue;
                float x=l.left(i,width),y=l.top(i,540);
                check(x>=l.radius(i)&&y>=l.halfHeight(i)&&x<=width-l.radius(i)&&y<=540-l.halfHeight(i),"Outside surface");
                check(l.hit(x,y,width,540,-1,false,false)==i,"Hit mismatch "+l.profile+" "+i);
                l.enabled[i]=false;
                check(l.hit(x,y,width,540,-1,false,false)!=i,"Disabled hit");
                check(l.hit(x,y,width,540,-1,true,false)==i,"Editor lost hidden control");
                l.reset(i);l.opacity[i]=0;
                check(l.hit(x,y,width,540,-1,false,false)!=i,"Invisible hit");
                l.reset(i);cases++;
            }
        }
        for(int mode:new int[]{GROUND,FIXED}){
            for(int i:new int[]{CROUCH,PRONE,JUMP})check(!applies(mode,i,HAS_SEATS),"Stance button on ordinary vehicle");
            check(action(mode,ALT)==2,"Secondary action");
        }
        // The occupancy pattern can change while a finger is down.
        // Exercise sparse IDs, relocated buttons and all permitted widths.
        SeatStrip strip=new SeatStrip();
        int seatCases=0;
        for(int ids=1;ids<=511;ids++){
            int allowed=ids&0x155;
            for(float width:new float[]{820,960,1188,1366})for(float x:new float[]{10,width/2,width-10})for(float y:new float[]{15,270,526}){
                strip.place(ids|(allowed<<9),x,y,width,540);
                check(strip.left>=0&&strip.left+strip.width<=width&&strip.top>=0&&strip.top+88<=540,"Seat strip bounds");
                check(strip.hit(x,y)==0,"Holding the seat button cannot choose a seat");
                int index=0;
                for(int i=1;i<=9;i++){
                    int bit=1<<(i-1);
                    check(strip.enabled(i)==((allowed&bit)!=0),"Seat available");
                    if((ids&bit)==0)continue;
                    float cx=strip.left+8+(index+.5f)*SeatStrip.CELL;
                    check(strip.hit(cx,strip.top+55)==i,"Sparse seat ID");
                    index++;
                }
                check(!strip.enabled(0)&&!strip.enabled(10),"Invalid seat number");
                check(strip.hit(strip.left+5,strip.top+55)==0,"Gutter is not a button");
                ++seatCases;
            }
        }
        System.out.println("Selectable seats "+seatCases);
        Layout plane=c.layouts[AIR];
        check(plane.left(FIRE,960)<480&&plane.left(ALT,960)<480,"Left aircraft controls");
        for(int size:new int[]{50,100,200}){
            plane.size[STICK]=size;
            float zero=plane.zero(540),travel=plane.rail();
            check(plane.throttleAt(zero,540)==0,"Neutral");
            check(plane.throttleAt(zero+.5f*travel,540)<-.99f,"Reverse");
            check(plane.throttleAt(zero-1.5f*travel,540)>.99f,"Full throttle");
            check(Math.abs(plane.throttleAt(zero-.75f*travel,540)-.5f)<.001f,"Half power");
        }
        MobileConfig draft=new MobileConfig(c);
        draft.layouts[FOOT].move(PARACHUTE,624,409,960,540);
        draft.layouts[FOOT].size[PARACHUTE]=127;
        draft.layouts[FOOT].opacity[PARACHUTE]=61;
        draft.layouts[FIXED].move(FIRE,275,331,960,540);draft.layouts[FIXED].enabled[USE]=false;
        draft.follow=true;draft.virtualKeys=false;draft.invertGyro=draft.invertTouch=true;
        for(int i=0;i<5;i++){
            draft.sensitivity[i]=42+i*33;
            draft.gyroSensitivity[i]=143+i*19;
        }
        draft.save(prefs);MobileConfig restored=MobileConfig.load(prefs);
        Layout foot=restored.layouts[FOOT];
        check(foot.size[PARACHUTE]==127&&foot.opacity[PARACHUTE]==61,"Saved parachute appearance");
        check(foot.hit(624,409,960,540,CAN_DEPLOY,false,false)==PARACHUTE,"Moved parachute hit");
        check(foot.hit(624,409,960,540,0,false,false)<0&&foot.hit(624,409,960,540,CAN_DEPLOY,false,true)<0,"Hidden parachute steals input");
        check(restored.follow&&!restored.virtualKeys&&restored.invertTouch&&restored.invertGyro,"Options");
        check(Arrays.equals(draft.gyroSensitivity,restored.gyroSensitivity),"Gyro channels");
        check(Arrays.equals(draft.sensitivity,restored.sensitivity),"Sensitivity");
        check(restored.layouts[FIXED].left(FIRE,960)==275&&!restored.layouts[FIXED].enabled[USE],"Layout options");
        check(c.layouts[FIXED].enabled[USE]&&c.layouts[FIXED].x[FIRE]<0&&restored.layouts[FOOT].x[FIRE]<0,"Layout isolation");
        System.out.println("PASS layouts=5 geometryCases="+cases+" throttleSizes=3 migration=1 sensitivityChannels=5");
    }
}
