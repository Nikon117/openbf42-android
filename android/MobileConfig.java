// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.SharedPreferences;
import java.util.Arrays;

// Layout indices match TouchProfile. Native input bits are independent of
// button indices, so the same action can occupy different places in each seat.
final class MobileConfig {
    static final int FOOT=0,GROUND=1,FIXED=2,AIR=3,WATER=4,PROFILES=5;
    static final int FIRE=0,ALT=1,JUMP=2,USE=3,RELOAD=4,NEXT=5,CROUCH=6,PRONE=7,PICK=8,
        SPAWN=9,MAP=10,SCORE=11,STICK=12,SETTINGS=13,LOOK=14,GEAR=15,ZOOM=16,RADIO=17,WALK=18,PARACHUTE=19,COUNT=20;
    static final int HAS_SEATS=1,VERTICAL=2,PREVIEW=4,GEAR_UP=8,GEAR_DOWN=16,GEAR_FIXED=32,HAS_GEAR=64;
    static final int CAN_DEPLOY=1<<8; // On foot only. Vehicles pack the park bay number here.
    static final String[] PROFILE_NAMES={"Infantry","Ground","Fixed guns","Aircraft","Ships"};
    static final String[] NAME={"Fire","Aim","Jump","Use","Reload","Next weapon","Crouch","Prone","Pick up","Spawn","Map","Score","Joystick","Setup","Free look","Landing gear","Map zoom","Radio","Pace (Shift)","Parachute"};
    // The native bridge transports these masks as floats. Keep all bits below 24.
    static final int[] ACTION={1,2,4,8,16,32,64,128,256,1024,2048,4096,0,0,65536,32768,8192,2097152,1<<22,1<<23};
    static final float[] X={-91,-85,-46,-186,-187,-264,-120,-194,58,52,112,172,138,232,-291,-270,-188,58,138,-270};
    static final float[] Y={354,238,445,288,385,445,452,460,228,38,38,38,390,38,248,328,153,145,264,337};
    static final float[] R={43,30,27,30,26,27,26,25,27,24,24,24,69,24,27,27,19,23,26,34};
    static int clamp(int n,int lo,int hi){return Math.max(lo,Math.min(hi,n));}
    static boolean header(int i){return i==SETTINGS||i>=SPAWN&&i<=SCORE;}
    static boolean applies(int p,int i,int flags){
        if(header(i)||i==RADIO||i==ZOOM||i==FIRE||i==ALT||i==USE||i==PICK)return true;
        switch(i){
            case STICK:return p!=FIXED;
            case JUMP:case CROUCH:return p==FOOT||p==AIR||((p==GROUND||p==WATER)&&(flags&VERTICAL)!=0);
            case PRONE:case WALK:return p==FOOT;
            case PARACHUTE:return p==FOOT&&(flags&CAN_DEPLOY)!=0;
            case NEXT:case RELOAD:return p==FOOT||(flags&HAS_SEATS)!=0;
            case LOOK:return p==AIR||p==GROUND||p==WATER||p==FIXED;
            case GEAR:return p==AIR&&(flags&HAS_GEAR)!=0;
            default:return false;
        }
    }
    static String label(int p,int i,int flags){
        if(p==FOOT)return NAME[i];
        switch(i){
            case LOOK:return p==FIXED?"Look / sights":NAME[i];
            case FIRE:return "Primary fire";
            case ALT:return (flags&PREVIEW)!=0?"Aim preview":"Secondary fire";
            case PICK:return "Camera";
            case RELOAD:return "Next seat";
            case NEXT:return "Previous seat";
            case JUMP:return p==AIR?"Yaw right":p==GROUND?"Raise":"Surface";
            case CROUCH:return p==AIR?"Yaw left":p==GROUND?"Lower":"Dive";
            case USE:return "Exit";
            case STICK:return p==AIR?"Throttle":"Joystick";
            default:return NAME[i];
        }
    }
    static int action(int p,int i){
        if(p!=FOOT){
            if(i==PICK)return 16384;
            if(i==NEXT)return 262144;
            if(i==RELOAD)return 131072;
            if(p==AIR&&i==JUMP)return 524288;
            if(p==AIR&&i==CROUCH)return 1048576;
        }
        return ACTION[i];
    }
    // The two nine-bit sets describe actual numbered stations and the
    // targets admitted by the current PCO at the latest simulation step.
    static final class SeatStrip {
        static final float CELL=50f;
        int present,allowed;
        float left,top,width;
        void place(int mask,float x,float y,float w,float h){
            present=mask&511;
            allowed=(mask>>9)&present;
            width=CELL*Integer.bitCount(present)+16;
            left=Math.max(8,Math.min(w-width-8,x-width*.5f));
            top=y>=h*.5f?Math.max(8,y-146):Math.min(h-96,y+58);
        }
        boolean enabled(int n){return n>=1&&n<=9&&(allowed&(1<<(n-1)))!=0;}
        int hit(float x,float y){
            if(y<top+30||y>top+80||x<left+8||x>=left+width-8)return 0;
            int slot=(int)((x-left-8)/CELL);
            for(int i=1;i<=9;i++)if((present&(1<<(i-1)))!=0&&slot--==0)return i;
            return 0;
        }
    }
    static final class Layout {
        final int profile;
        final float[] x=new float[COUNT],y=new float[COUNT];
        final int[] size=new int[COUNT],opacity=new int[COUNT];
        final boolean[] enabled=new boolean[COUNT];
        Layout(int p){profile=p;resetAll();}
        void copyFrom(Layout src){
            for(int i=0;i<COUNT;i++){
                x[i]=src.x[i];y[i]=src.y[i];size[i]=src.size[i];opacity[i]=src.opacity[i];enabled[i]=src.enabled[i];
            }
        }
        void reset(int i){x[i]=y[i]=-1;size[i]=opacity[i]=100;enabled[i]=true;}
        void resetAll(){for(int i=0;i<COUNT;i++)reset(i);}
        float defaultX(int i){
            if(profile==AIR)switch(i){
                case FIRE:return 188;case ALT:return 268;case JUMP:return 257;case CROUCH:return 180;
                case STICK:return 70;case LOOK:return -93;case PICK:return -90;case GEAR:return -182;
                case NEXT:return -270;case RELOAD:return -196;case USE:return -270;
            }
            if(profile!=FOOT)switch(i){
                case NEXT:return -246;case RELOAD:return -176;case USE:return -275;case PICK:return -182;
                case LOOK:return -182;case CROUCH:return 255;case JUMP:return 254;
            }
            return X[i];
        }
        float defaultY(int i){
            if(profile==AIR)switch(i){
                case FIRE:return 244;case ALT:return 281;case JUMP:case CROUCH:return 413;
                case STICK:return 323;case PICK:return 238;case LOOK:return 342;case GEAR:return 242;
                case NEXT:case RELOAD:return 415;case USE:return 243;
            }
            if(profile!=FOOT)switch(i){
                case NEXT:case RELOAD:return 434;case USE:return 255;case PICK:return 239;
                case LOOK:return 331;case CROUCH:return 415;case JUMP:return 333;
            }
            return Y[i];
        }
        boolean throttle(int i){return profile==AIR&&i==STICK;}
        float radius(int i){return (throttle(i)?29:R[i])*size[i]/100f;}
        float halfHeight(int i){return throttle(i)?128*size[i]/100f:radius(i);}
        float left(int i,float width){
            float def=defaultX(i),p=x[i]<0?(def<0?width+def:def):x[i]*width;
            return Math.max(radius(i),Math.min(width-radius(i),p));
        }
        float top(int i,float height){
            float p=y[i]<0?defaultY(i):y[i]*height,r=halfHeight(i);
            return Math.max(r,Math.min(height-r,p));
        }
        void move(int i,float cx,float cy,float w,float h){
            float rx=radius(i),ry=halfHeight(i);
            x[i]=Math.max(rx,Math.min(w-rx,cx))/w;y[i]=Math.max(ry,Math.min(h-ry,cy))/h;
        }
        float rail(){return halfHeight(STICK)-radius(STICK)*.65f;}
        float zero(float height){return top(STICK,height)+rail()*.5f;}
        float throttleAt(float py,float height){
            float offset=zero(height)-py;
            if(Math.abs(offset)<radius(STICK)*.29f)return 0;
            return Math.max(-1,Math.min(1,offset/(rail()*(offset>0?1.5f:.5f))));
        }
        int hit(float px,float py,float w,float h,int flags,boolean editing,boolean dead){
            float best=Float.MAX_VALUE;int choice=-1;
            for(int i=0;i<COUNT;i++){
                if(!applies(profile,i,flags)||(!editing&&(!enabled[i]||opacity[i]==0||dead&&!header(i))))continue;
                float a=(px-left(i,w))/(radius(i)+5),b=(py-top(i,h))/(halfHeight(i)+5);
                float d=throttle(i)?Math.max(a*a,b*b):a*a+b*b;
                if(d<=1&&d<best){best=d;choice=i;}
            }
            return choice;
        }
    }
    final Layout[] layouts=new Layout[PROFILES];
    final int[] sensitivity=new int[5],gyroSensitivity=new int[5];
    int gyro,vibration=50,assist=50,quality=0,limit=0,bots=0;
    boolean invertTouch,invertGyro,fps,follow,virtualKeys=true;
    boolean flightManual,tiltRoll,flightAutoCenter=true;
    float flightCenterSide,flightCenterPitch;
    MobileConfig(){
        for(int p=0;p<PROFILES;p++)layouts[p]=new Layout(p);
        Arrays.fill(sensitivity,100);Arrays.fill(gyroSensitivity,100);
    }
    MobileConfig(MobileConfig src){
        this();
        for(int i=0;i<PROFILES;i++)layouts[i].copyFrom(src.layouts[i]);
        System.arraycopy(src.sensitivity,0,sensitivity,0,sensitivity.length);
        System.arraycopy(src.gyroSensitivity,0,gyroSensitivity,0,gyroSensitivity.length);
        gyro=src.gyro;vibration=src.vibration;assist=src.assist;quality=src.quality;limit=src.limit;bots=src.bots;
        tiltRoll=src.tiltRoll;flightAutoCenter=src.flightAutoCenter;
        flightManual=src.flightManual;flightCenterSide=src.flightCenterSide;flightCenterPitch=src.flightCenterPitch;
        invertTouch=src.invertTouch;invertGyro=src.invertGyro;fps=src.fps;follow=src.follow;virtualKeys=src.virtualKeys;
    }
    static MobileConfig load(SharedPreferences p){
        MobileConfig c=new MobileConfig();
        c.tiltRoll=p.getBoolean("flightTiltRoll",false);
        c.flightAutoCenter=p.getBoolean("flightAutoCenter",true);
        c.flightManual=p.getBoolean("flightManual",false);
        c.flightCenterSide=p.getFloat("flightCenterSide",0f);
        c.flightCenterPitch=p.getFloat("flightCenterPitch",0f);
        if(!Float.isFinite(c.flightCenterSide)||!Float.isFinite(c.flightCenterPitch)||
            Math.abs(c.flightCenterSide)>=70||Math.abs(c.flightCenterPitch)>180)c.flightManual=false;
        c.gyro=clamp(p.getInt("gyro",0),0,2);
        // Existing installs keep the previous gain in all five contexts.
        int legacy=p.getInt("gyroGain",100);
        for(int i=0;i<c.gyroSensitivity.length;i++)
            c.gyroSensitivity[i]=clamp(p.getInt("gyroGain"+i,legacy),10,300);
        c.vibration=clamp(p.getInt("vibration",50),0,100);
        c.assist=clamp(p.getInt("assist",50),0,100);
        c.quality=clamp(p.getInt("quality",0),0,2);
        c.limit=p.getInt("limit",0);c.bots=p.getInt("bots",0);
        if(c.bots!=128&&c.bots!=256)c.bots=0;
        if(c.limit!=30&&c.limit!=60&&c.limit!=0)c.limit=60;
        c.fps=p.getBoolean("fps",false);
        c.invertTouch=p.getBoolean("invertTouch",false);c.invertGyro=p.getBoolean("invertGyro",false);
        c.follow=p.getBoolean("follow",false);c.virtualKeys=p.getBoolean("virtualKeys",true);
        for(int i=0;i<c.sensitivity.length;i++)c.sensitivity[i]=clamp(p.getInt("gain"+i,100),10,300);
        for(Layout l:c.layouts)for(int i=0;i<COUNT;i++){
            String k=l.profile==FOOT?"":"layout"+l.profile+".";
            l.x[i]=p.getFloat(k+"x"+i,-1);l.y[i]=p.getFloat(k+"y"+i,-1);
            l.size[i]=clamp(p.getInt(k+"size"+i,100),50,200);
            l.opacity[i]=clamp(p.getInt(k+"opacity"+i,100),0,100);
            l.enabled[i]=p.getBoolean(k+"enabled"+i,true);
        }
        return c;
    }
    void save(SharedPreferences p){
        SharedPreferences.Editor e=p.edit().putInt("gyro",gyro).putInt("vibration",vibration)
            .putInt("assist",assist).putInt("quality",quality).putInt("limit",limit).putInt("bots",bots)
            .putBoolean("invertTouch",invertTouch).putBoolean("invertGyro",invertGyro).putBoolean("fps",fps)
            .putBoolean("follow",follow).putBoolean("virtualKeys",virtualKeys);
        e.putBoolean("flightTiltRoll",tiltRoll);
        e.putBoolean("flightAutoCenter",flightAutoCenter);
        e.putBoolean("flightManual",flightManual).putFloat("flightCenterSide",flightCenterSide)
            .putFloat("flightCenterPitch",flightCenterPitch);
        for(int i=0;i<sensitivity.length;i++)
            e.putInt("gain"+i,sensitivity[i]).putInt("gyroGain"+i,gyroSensitivity[i]);
        for(Layout l:layouts)for(int i=0;i<COUNT;i++){
            String k=l.profile==FOOT?"":"layout"+l.profile+".";
            e.putFloat(k+"x"+i,l.x[i]).putFloat(k+"y"+i,l.y[i]).putInt(k+"size"+i,l.size[i])
                .putInt(k+"opacity"+i,l.opacity[i]).putBoolean(k+"enabled"+i,l.enabled[i]);
        }
        e.apply();
    }
}
