// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

// Gravity supplies side tilt and pitch. The projected gyro gives a
// relative heading for held yaw and a live rate for the optional roll axis.
final class FlightTilt {
    private static final long TIMEOUT=300_000_000L;
    private static final long AUTO_WAIT=320_000_000L, MANUAL_WAIT=650_000_000L;
    private int screen=-1;
    private static final long RATE_TIMEOUT=120_000_000L;
    private long last,start,lastRate;
    private float turnUp,turnOut,turnRate,heading,previousRate;
    private void resetTurn(){lastRate=0;turnRate=heading=previousRate=0;}
    private boolean manual,valid,capturing;
    private float centerSide,centerPitch,filteredSide,filteredPitch;
    private float firstSide,firstPitch,sumSide,sumPitch;
    private int count;

    void configure(boolean fixed,float side,float pitch){
        manual=fixed&&Float.isFinite(side)&&Float.isFinite(pitch)&&Math.abs(side)<70&&Math.abs(pitch)<=180;
        centerSide=side;centerPitch=pitch;reset();
    }
    void reset(){
        last=start=0;screen=-1;count=0;capturing=false;valid=manual;
        turnUp=turnOut=0;resetTurn();
    }
    void calibrate(){
        capturing=true;valid=false;start=0;count=0;resetTurn();
    }
    boolean calibrating(){return capturing;}
    boolean ready(long now){return valid&&last>0&&now-last<=TIMEOUT;}
    float sideCenter(){return centerSide;}
    float pitchCenter(){return centerPitch;}
    float progress(){
        return !capturing||start==0?0:Math.min(1f,(last-start)/(float)MANUAL_WAIT);
    }
    private static float wrap(float deg){
        return deg>180?deg-360:deg< -180?deg+360:deg;
    }
    private static float axis(float angle,float dead,float range){
        return Math.copySign(Math.max(0,Math.abs(angle)-dead)/(range-dead),angle);
    }
    // Yaw is a held axis for both layouts. Turning assigned to roll
    // retains the rate response used by existing profiles.
    float roll(long now,boolean tiltRoll){return tiltRoll?side(now):turn(now);}
    float yaw(long now,boolean tiltRoll){
        if(!tiltRoll)return side(now);
        if(!ready(now)||lastRate==0||now-lastRate>TIMEOUT)return 0;
        return Math.max(-1f,Math.min(1f,axis(heading,2.5f,25f)));
    }
    private float side(long now){return ready(now)?axis(filteredSide-centerSide,3f,28f):0;}
    private float turn(long now){
        return ready(now)&&lastRate!=0&&now-lastRate<=RATE_TIMEOUT?axis(turnRate,2.5f,60f):0;
    }
    void gyro(long time,float x,float y,float z,int rotation){
        if(screen!=rotation||last==0||time-last>TIMEOUT||time<=lastRate)return;
        if(!Float.isFinite(x)||!Float.isFinite(y)||!Float.isFinite(z))return;
        if(!valid){
            // Turning at constant elevation is invisible to the gravity sensor.
            if(x*x+y*y+z*z>.01f){start=0;count=0;}
            return;
        }
        float up=rotation==1?x:rotation==2?-y:rotation==3?-x:y;
        float rate=-(up*turnUp+z*turnOut)*57.29578f;
        long elapsed=time-lastRate;
        // Integrate in sensor time, independent of render cadence. Reject
        // stationary bias without subtracting a different amount of travel
        // on a slow outbound turn and a fast return. Clamp output, not travel.
        if(!Float.isFinite(rate))return;
        float moving=Math.abs(rate)<1.25f?0:Math.max(-540f,Math.min(540f,rate));
        if(lastRate==0||elapsed>TIMEOUT)resetTurn();
        if(lastRate!=0&&elapsed<=RATE_TIMEOUT)
            heading=wrap(heading+(previousRate+moving)*(.5e-9f*elapsed));
        else{turnRate=0;elapsed=10_000_000L;}
        previousRate=moving;
        lastRate=time;
        // Reject isolated spikes and settle promptly when the turn stops.
        float blend=(float)(1-Math.exp(-elapsed/34_000_000.0));
        turnRate+=blend*(Math.max(-180f,Math.min(180f,rate))-turnRate);
    }
    float pitch(long now){return ready(now)?axis(wrap(centerPitch-filteredPitch),1.7f,19f):0;}

    void gravity(long time,float x,float y,float z,int rotation){
        float right=x,up=y;
        switch(rotation){
            case 1:right=-y;up=x;break;
            case 2:right=-x;up=-y;break;
            case 3:right=y;up=-x;break;
        }
        // Elevation of the right edge and tilt about the screen's right
        // axis are independent of compass heading, including near horizontal.
        float norm=(float)Math.sqrt(right*right+up*up+z*z);
        if(!Float.isFinite(norm)||norm<7.5f||norm>12.1f||time<=last)return;
        // Project onto vertical in the screen-up / screen-normal plane.
        // Pure pitch and bank then have no yaw component. Bound the
        // projection as the screen's right edge approaches vertical.
        float projection=norm/Math.max(up*up+z*z,.25f*norm*norm);
        turnUp=up*projection;turnOut=z*projection;
        float side=(float)Math.toDegrees(Math.atan2(-right,Math.hypot(up,z)));
        float pitch=(float)Math.toDegrees(Math.atan2(up,z));
        long elapsed=time-last;
        if(last==0||elapsed>TIMEOUT||screen!=rotation){
            filteredSide=side;filteredPitch=pitch;resetTurn();
            start=0;count=0;valid=manual&&!capturing;
        }else{
            float weight=(float)(1-Math.exp(-elapsed/52_000_000.0));
            filteredSide+=weight*(side-filteredSide);
            filteredPitch=wrap(filteredPitch+weight*wrap(pitch-filteredPitch));
        }
        screen=rotation;last=time;
        if(valid)return;
        // Acquire a stable window, not the first sample after a seat change.
        if(Math.abs(side)>=70){start=0;count=0;return;}
        if(start==0||Math.abs(side-firstSide)>2.5f||Math.abs(wrap(pitch-firstPitch))>2.5f){
            firstSide=side;firstPitch=pitch;start=time;sumSide=sumPitch=0;count=0;
        }
        sumSide+=side;sumPitch+=wrap(pitch-firstPitch);++count;
        if(count<6||time-start<(capturing?MANUAL_WAIT:AUTO_WAIT))return;
        centerSide=sumSide/count;centerPitch=wrap(firstPitch+sumPitch/count);
        filteredSide=centerSide;filteredPitch=centerPitch;
        manual=capturing;capturing=false;valid=true;
    }
}
