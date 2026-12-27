// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

// Host-JDK replay of the display-relative gravity vector and gyro rates.
public final class FlightTiltTest {
    private static long now=1_000_000_000L;
    private static void check(boolean ok,String reason){if(!ok)throw new AssertionError(reason);}
    private static void near(float v,float expected){
        check(Math.abs(v-expected)<.004f,"expected="+expected+" measured="+v);
    }
    private static void feed(FlightTilt t,int r,double side,double pitch,double yawRate,
                             double pitchRate,double bankRate,int samples){
        double a=Math.toRadians(side),b=Math.toRadians(pitch);
        double x=-Math.sin(a),y=Math.cos(a)*Math.sin(b),z=Math.cos(a)*Math.cos(b);
        double rate=-Math.toRadians(yawRate),roll=Math.toRadians(bankRate);
        double wx=rate*x+Math.toRadians(pitchRate);
        double wy=rate*y+roll*Math.cos(b),wz=rate*z-roll*Math.sin(b);
        double[] dx={x,y,-x,-y},dy={y,-x,-y,x},gx={wx,wy,-wx,-wy},gy={wy,-wx,-wy,wx};
        for(int i=0;i<samples;i++){
            now+=10_000_000;
            t.gravity(now,(float)(9.81*dx[r]),(float)(9.81*dy[r]),(float)(9.81*z),r);
            t.gyro(now,(float)gx[r],(float)gy[r],(float)wz,r);
        }
    }
    private static void hold(FlightTilt t,int r,double side,double pitch,int samples){
        feed(t,r,side,pitch,0,0,0,samples);
    }
    private static void centered(FlightTilt t){
        near(t.roll(now,true),0);near(t.pitch(now),0);near(t.yaw(now,true),0);
    }
    public static void main(String[] args){
        for(int r=0;r<4;r++){
            for(int p:new int[]{-10,0,35,70,90,115,175}){
                FlightTilt t=new FlightTilt();
                t.configure(false,0,0);
                hold(t,r,5,p,15);check(!t.ready(now),"premature auto zero");
                hold(t,r,5,p,35);check(t.ready(now),"auto zero");
                for(int i=0;i<3000;i++){
                    feed(t,r,5+1.9*Math.sin(i*.12),p+.85*Math.sin(i*.28),1.1,0,0,1);
                    centered(t);
                }
                for(int sign:new int[]{1,-1}){
                    feed(t,r,5+sign*28,p,0,0,sign*40,65);
                    near(t.roll(now,true),sign);near(t.pitch(now),0);near(t.yaw(now,true),0);
                    near(t.yaw(now,false),sign);near(t.roll(now,false),0);
                    feed(t,r,5,p+sign*19,0,sign*50,0,65);
                    near(t.roll(now,true),0);near(t.pitch(now),-sign);near(t.yaw(now,true),0);
                    feed(t,r,5,p,sign*60,0,0,65);
                    near(t.roll(now,true),0);near(t.pitch(now),0);near(t.yaw(now,true),sign);
                    near(t.yaw(now,false),0);near(t.roll(now,false),sign);
                    hold(t,r,5,p,1000);
                    near(t.yaw(now,true),sign);near(t.roll(now,false),0);
                    feed(t,r,5,p,-sign*30,0,0,130);
                    hold(t,r,5,p,30);centered(t);
                    // The same 16-degree displacement must give the same
                    // sustained output, including after re-centering.
                    for(int speed:new int[]{4,16,80,160}){
                        feed(t,r,5,p,sign*speed,0,0,1600/speed);
                        hold(t,r,5,p,1000);
                        near(t.yaw(now,true),sign*.6f);
                        near(t.roll(now,false),0);
                        feed(t,r,5,p,-sign*40,0,0,40);
                        hold(t,r,5,p,50);centered(t);
                    }
                    feed(t,r,5+sign*28,p-sign*19,-sign*60,15,30,65);
                    near(t.roll(now,true),sign);near(t.pitch(now),sign);near(t.yaw(now,true),-sign);
                    near(t.yaw(now,false),sign);near(t.roll(now,false),-sign);
                    hold(t,r,5,p,65);near(t.yaw(now,true),-sign);
                    feed(t,r,5,p,sign*60,0,0,65);
                    hold(t,r,5,p,65);centered(t);
                }
                t.calibrate();
                feed(t,r,5,p,45,0,0,100);
                check(t.calibrating()&&!t.ready(now),"accepted calibration during horizontal turn");
                for(int i=0;i<30;i++)hold(t,r,i,p,1);
                check(t.calibrating()&&!t.ready(now),"accepted moving calibration");
                hold(t,r,-4,p-8,85);
                check(!t.calibrating()&&t.ready(now),"manual calibration incomplete");centered(t);
                float s=t.sideCenter(),v=t.pitchCenter();
                t=new FlightTilt();t.configure(true,s,v);
                hold(t,r,-4,p-8,2);centered(t);
                hold(t,r,24,p-8,55);near(t.roll(now,true),1);near(t.pitch(now),0);near(t.yaw(now,true),0);
                now+=500_000_000L;
                check(!t.ready(now),"stale sample valid");centered(t);
                t.gravity(now,Float.NaN,0,0,r);check(!t.ready(now),"invalid sample accepted");
                t.configure(false,0,0);hold(t,r,4,p,60);centered(t);
            }
            System.out.println("THREE_AXES rotation="+r+" poses=7 idleSecondsPerPose=30 roll=ok pitch=ok yaw=ok simultaneous=ok mapping=both heldYaw=10s rates=4,16,80,160 center=ok manual=ok motionRejected=1 stale=ok");
        }
    }
}
