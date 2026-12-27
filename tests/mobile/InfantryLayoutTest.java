// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.SharedPreferences;
import java.lang.reflect.Proxy;
import java.util.HashMap;
import java.util.Map;
import static org.openbf42.mobile.MobileConfig.*;

// Host JVM test. Put android.jar on the class path for the two interfaces.
public final class InfantryLayoutTest {
    static void check(boolean ok,String detail){if(!ok)throw new AssertionError(detail);}
    public static void main(String[] args){
        Map<String,Object> saved=new HashMap<>();
        ClassLoader loader=InfantryLayoutTest.class.getClassLoader();
        Object editor=Proxy.newProxyInstance(loader,new Class[]{SharedPreferences.Editor.class},(obj,m,a)->{
            if(m.getName().equals("apply"))return null;
            if(!m.getName().startsWith("put"))throw new AssertionError(m.getName());
            saved.put((String)a[0],a[1]);return obj;
        });
        var prefs=(SharedPreferences)Proxy.newProxyInstance(loader,new Class[]{SharedPreferences.class},(obj,m,a)->{
            if(m.getName().equals("edit"))return editor;
            return saved.getOrDefault(a[0],a[1]);
        });
        saved.put("x6",.62f);saved.put("opacity17",70);saved.put("layout3.size6",75);
        var cfg=MobileConfig.load(prefs);
        var l=cfg.layouts[FOOT];
        check(l.x[CROUCH]==.62f&&l.opacity[RADIO]==70&&cfg.layouts[AIR].size[CROUCH]==75,"Old layout changed");
        check(cfg.vibration==50&&l.enabled[WALK]&&WALK==18,"New default");
        check(action(FOOT,WALK)==(1<<22)&&action(GROUND,LOOK)==65536,"Input bit mapping");
        for(int p=0;p<PROFILES;p++)check(applies(p,WALK,-1)==(p==FOOT),"Walk on wrong profile");
        for(int key:new int[]{JUMP,CROUCH}){
            check(action(GROUND,key)==ACTION[key]&&action(WATER,key)==ACTION[key],"LandSea pitch binding");
            check(action(AIR,key)!=ACTION[key]&&applies(AIR,key,0),"Flight yaw binding");
            check(!applies(FIXED,key,VERTICAL)&&applies(FOOT,key,0),"Unrelated pitch controls");
            for(int profile:new int[]{GROUND,WATER}){
                var layout=cfg.layouts[profile];
                check(!applies(profile,key,HAS_SEATS)&&applies(profile,key,HAS_SEATS|VERTICAL),"Pitch station visibility");
                for(float w:new float[]{960,1188,1440}){
                    float x=layout.left(key,w),y=layout.top(key,540);
                    check(layout.hit(x,y,w,540,VERTICAL,false,false)==key,"Missing up/down action");
                    check(layout.hit(x,y,w,540,0,false,false)!=key,"Hidden pitch key active");
                    check(layout.hit(x,y,w,540,VERTICAL,false,true)!=key,"Pitch key active after death");
                    check(layout.hit(x,y,w,540,-1,true,false)==key,"Cannot edit pitch key");
                }
            }
        }
        var lift=cfg.layouts[GROUND];
        lift.move(JUMP,351,216,960,540);lift.size[JUMP]=128;lift.opacity[JUMP]=61;lift.enabled[CROUCH]=false;
        new MobileConfig(cfg).save(prefs);
        var savedLift=MobileConfig.load(prefs).layouts[GROUND];
        check(savedLift.x[JUMP]==lift.x[JUMP]&&savedLift.y[JUMP]==lift.y[JUMP]&&savedLift.size[JUMP]==128&&
              savedLift.opacity[JUMP]==61&&!savedLift.enabled[CROUCH],"Lost vertical key layout");
        System.out.println("VERTICAL_LAYOUT_OK widths=3 inactive=hidden controls=retained editable=1");
        for(float w:new float[]{960,1188,1440}){
            float x=l.left(WALK,w),y=l.top(WALK,540);
            check(l.hit(x,y,w,540,0,false,false)==WALK,"Incorrect walk hit");
            check(l.hit(x,y,w,540,0,false,true)!=WALK,"Walk while dead");
            check(y+l.radius(WALK)<l.top(STICK,540)-l.radius(STICK),"Overlaps stick");
        }
        l.move(WALK,311,163,960,540);l.size[WALK]=140;l.opacity[WALK]=47;l.enabled[WALK]=false;
        new MobileConfig(cfg).save(prefs);
        var restored=MobileConfig.load(prefs).layouts[FOOT];
        check(restored.x[WALK]==l.x[WALK]&&restored.y[WALK]==l.y[WALK],"Position persistence");
        check(restored.size[WALK]==140&&restored.opacity[WALK]==47&&!restored.enabled[WALK],"Style persistence");
        check(restored.hit(311,163,960,540,0,false,false)!=WALK&&restored.hit(311,163,960,540,0,true,false)==WALK,"Hidden key edit");
        System.out.println("INFANTRY_LAYOUT_OK profiles=5 widths=3 old-layout=kept editable=1");
    }
}
