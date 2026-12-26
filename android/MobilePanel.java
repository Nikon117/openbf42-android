// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.Context;
import android.graphics.*;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import java.util.ArrayList;
import static org.openbf42.mobile.MobileConfig.*;

// Editor and settings use a private draft. Saving swaps the entire configuration
// once, so simulation input never observes a half-moved control.
final class MobilePanel extends View implements SensorEventListener {
    interface Host {void closeSettings(MobileConfig value);}
    private int profile,page;
    private final ControlGlyphs glyphs=new ControlGlyphs();
    private final String nativeSize;
    private final Host host;
    private final boolean gyroAvailable;
    private final SensorManager sensors;
    private final Sensor gravity,gyroscope;
    private final FlightTilt preview=new FlightTilt();
    private boolean observing,finishedCalibration;
    private final int currentHz,maximumHz;
    private final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG);
    private static final int PAPER=0xfff2f1e1, DIM=0xffb8c0b1, GOLD=0xffe6ca80, INK=0xff171b16,
        BASE=0xf8171c19, TILE=0xff303830, GREEN=0xffbacc91, LINE=0xff424b40;
    private MobileConfig draft,backup;
    private int selected=STICK,dragged=-1,owner=-1;
    private float scale,w,h,offsetX,offsetY;
    private boolean layout,lower,gyroTab;
    private interface Action {void run(float fraction);}
    private static final class Area {
        final RectF box;final boolean slider;final Action action;
        Area(RectF box,boolean slider,Action action){this.box=box;this.slider=slider;this.action=action;}
    }
    private final ArrayList<Area> areas=new ArrayList<>();
    private Area tracking;
    private final RectF panel=new RectF();
    private Canvas canvas;
    MobilePanel(Context context,MobileConfig current,boolean gyro,int currentHz,int maximumHz,
                String nativeSize,int profile,Host host){
        super(context);draft=new MobileConfig(current);gyroAvailable=gyro;this.host=host;
        this.nativeSize=nativeSize;this.profile=profile;
        sensors=context.getSystemService(SensorManager.class);
        gravity=GyroInput.gravitySensor(sensors);
        gyroscope=sensors.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
        if(profile==AIR&&gyro){page=2;gyroTab=true;}
        this.currentHz=currentHz;this.maximumHz=maximumHz;
        setClickable(true);
        setContentDescription("Mobile settings and control layout");
    }
    void back(){
        if(layout){draft=backup;layout=false;tracking=null;dragged=owner=-1;updatePreview();invalidate();}
        else host.closeSettings(null);
    }
    private void save(){
        if(!preview.calibrating())host.closeSettings(draft);
    }
    private void updatePreview(){
        boolean enable=page==2&&!layout&&isAttachedToWindow()&&hasWindowFocus()&&gyroAvailable&&gravity!=null;
        if(enable==observing)return;
        if(enable){
            preview.configure(draft.flightManual,draft.flightCenterSide,draft.flightCenterPitch);
            observing=sensors.registerListener(this,gravity,SensorManager.SENSOR_DELAY_GAME)
                &&sensors.registerListener(this,gyroscope,SensorManager.SENSOR_DELAY_GAME);
            if(!observing)sensors.unregisterListener(this);
        }else{
            sensors.unregisterListener(this);
            observing=false;preview.reset();
        }
        invalidate();
    }
    @Override public void onWindowFocusChanged(boolean focus){super.onWindowFocusChanged(focus);updatePreview();}
    @Override protected void onAttachedToWindow(){super.onAttachedToWindow();updatePreview();}
    @Override protected void onDetachedFromWindow(){
        sensors.unregisterListener(this);observing=false;super.onDetachedFromWindow();
    }
    @Override public void onAccuracyChanged(Sensor sensor,int accuracy){}
    @Override public void onSensorChanged(SensorEvent event){
        if(!observing||getDisplay()==null)return;
        if(event.sensor==gyroscope){
            preview.gyro(event.timestamp,event.values[0],event.values[1],event.values[2],getDisplay().getRotation());
            postInvalidateOnAnimation();
            return;
        }
        if(event.sensor!=gravity)return;
        boolean pending=preview.calibrating();
        preview.gravity(event.timestamp,event.values[0],event.values[1],event.values[2],getDisplay().getRotation());
        if(pending&&!preview.calibrating()){
            draft.flightManual=true;
            draft.flightCenterSide=preview.sideCenter();draft.flightCenterPitch=preview.pitchCenter();
            finishedCalibration=true;
        }
        postInvalidateOnAnimation();
    }
    private void selectPage(int value){
        page=value;if(value==2)gyroTab=true;
        updatePreview();
    }
    private void block(float x,float y,float width,float height,float radius,int color){
        pen.setStyle(Paint.Style.FILL);pen.setColor(color);
        canvas.drawRoundRect(x,y,x+width,y+height,radius,radius,pen);
    }
    private void text(String str,float x,float mid,float size,int color,boolean bold,Paint.Align align){
        pen.setStyle(Paint.Style.FILL);pen.setTextAlign(align);
        pen.setColor(color);pen.setFakeBoldText(bold);pen.setTextSize(size);
        canvas.drawText(str,x,mid-(pen.ascent()+pen.descent())*.5f,pen);
        pen.setFakeBoldText(false);
    }
    private void centered(String label,float x,float y,float size,float width,int color,boolean bold){
        pen.setTextSize(size);
        pen.setFakeBoldText(bold);
        float measured=pen.measureText(label);
        if(measured>width)size*=width/measured;
        text(label,x,y,size,color,bold,Paint.Align.CENTER);
    }
    private void title(String s,float x,float y){text(s,x,y,16,PAPER,false,Paint.Align.LEFT);}
    private void small(String s,float x,float y){text(s,x,y,13,DIM,false,Paint.Align.LEFT);}
    private void area(float x,float y,float width,float height,boolean slider,Action a){
        areas.add(new Area(new RectF(x,y,x+width,y+height),slider,a));
    }
    private void button(float x,float y,float width,float height,String label,boolean primary,Runnable action){
        block(x,y,width,height,5,primary?GOLD:TILE);
        centered(label,x+width/2,y+height/2,16,width-14,primary?INK:PAPER,primary);
        area(x,y,width,height,false,v->action.run());
    }
    private void choices(float x,float y,float width,int selected,String[] options,java.util.function.IntConsumer set){
        block(x,y,width,42,6,TILE);
        float step=width/options.length;
        for(int i=0;i<options.length;i++){
            boolean active=i==selected;
            if(active)block(x+i*step+3,y+3,step-6,36,4,GREEN);
            centered(options[i],x+(i+.5f)*step,y+21,15,step-18,active?INK:PAPER,active);
            final int index=i;
            area(x+i*step,y,step,42,false,v->set.accept(index));
        }
    }
    private void toggle(float x,float mid,float width,String name,boolean checked,Runnable set){
        title(name,x,mid);
        float edge=x+width-48;
        block(edge,mid-12,48,24,12,checked?GREEN:LINE);
        pen.setColor(checked?INK:PAPER);canvas.drawCircle(edge+(checked?36:12),mid,9,pen);
        area(x,mid-21,width,42,false,v->set.run());
    }
    private void slider(float x,float mid,float width,float f,Action action){
        block(x,mid-3,width,6,3,LINE);block(x,mid-3,width*f,6,3,GOLD);
        pen.setColor(GOLD);canvas.drawCircle(x+width*f,mid,10,pen);
        area(x,mid-18,width,36,true,action);
    }
    private void level(String label,float x,float y,int n,int min,int max,java.util.function.IntConsumer setter){
        title(label,x,y);
        text(n+"%",x+225,y,16,GOLD,true,Paint.Align.RIGHT);
        slider(x+8,y+28,209,(n-min)/(float)(max-min),v->setter.accept(Math.round(min+v*(max-min))));
    }
    private void axisPreview(float x,float y,String label,String negative,String positive,float value){
        value=Math.min(1f,Math.max(-1f,value));
        title(label,x,y);
        float middle=x+190;
        text(negative,x+84,y,14,DIM,false,Paint.Align.RIGHT);
        text(positive,x+296,y,14,DIM,false,Paint.Align.LEFT);
        block(middle-91,y-4,182,8,4,LINE);
        if(value!=0)block(middle+Math.min(0,value*91),y-4,Math.abs(value)*91,8,4,GOLD);
        block(middle-1,y-13,2,26,1,PAPER);
        pen.setColor(Math.abs(value)<.005f?GREEN:GOLD);
        canvas.drawCircle(middle+91*value,y,7,pen);
        text(Math.round(100*Math.abs(value))+"%",x+350,y-17,13,GOLD,true,Paint.Align.RIGHT);
    }
    private void flightSettings(float x,float y){
        final long now=SystemClock.elapsedRealtimeNanos();
        final boolean pending=preview.calibrating();
        title("Neutral position",x,y+148);
        text(draft.flightManual?"Manual":"Auto on entry",x+350,y+148,15,GREEN,true,Paint.Align.RIGHT);
        title("Mode",x,y+415);
        choices(x+88,y+394,262,draft.flightAutoCenter?0:1,new String[]{"Auto-level","Manual"},v->draft.flightAutoCenter=v==0);
        if(!observing){
            small("Flight sensors are unavailable on this device.",x,y+186);
            small("Flight mode also applies to touch controls.",x,y+218);return;
        }
        small("Hold your phone sideways at a comfortable angle.",x,y+179);
        float gain=draft.gyroSensitivity[4]*.01f;
        axisPreview(x,y+210,"Roll","Left","Right",preview.roll(now,draft.tiltRoll)*gain);
        axisPreview(x,y+247,"Yaw","Left","Right",preview.yaw(now,draft.tiltRoll)*gain);
        axisPreview(x,y+284,"Pitch","Up","Down",preview.pitch(now)*gain*(draft.invertGyro?-1:1));
        if(pending){
            block(x,y+304,350,4,2,LINE);
            block(x,y+304,350*preview.progress(),4,2,GREEN);
        }
        String status=pending?"Hold still while calibrating…":!preview.ready(now)?"Waiting for the phone to steady…":
            finishedCalibration?"Calibrated. Tap Save to apply.":draft.flightManual?"Manual center set. Recalibrate as needed.":"Your phone calibrates when you enter an aircraft.";
        text(status,x,y+324,14,GREEN,true,Paint.Align.LEFT);
        button(x,y+347,170,40,pending?"Restart":"Set neutral",true,()->{
            finishedCalibration=false;preview.calibrate();
        });
        button(x+180,y+347,170,40,"Restore auto",false,()->{
            finishedCalibration=false;draft.flightManual=false;
            draft.flightCenterSide=draft.flightCenterPitch=0;
            preview.configure(false,0,0);
        });
    }
    private void settings(){
        final float x=(w-796)/2,y=(h-514)/2,l=x+25,r=x+414;
        block(x,y,796,514,13,BASE);
        block(l,y+23,4,22,1,GOLD);
        text("Mobile Settings",l+17,y+34,22,PAPER,true,Paint.Align.LEFT);
        text("OPENBF42    /    ANDROID",x+770,y+34,12,GREEN,true,Paint.Align.RIGHT);
        block(l,y+61,746,1,0,LINE);block(x+397,y+79,1,355,0,LINE);
        choices(l,y+77,350,page,new String[]{"Controls","Video & Bots","Flight"},this::selectPage);
        if(page==0){
            toggle(l,y+145,350,"On-screen controls",draft.virtualKeys,()->draft.virtualKeys=!draft.virtualKeys);
            title("Joystick",l,y+192);
            choices(l+106,y+171,244,draft.follow?1:0,new String[]{"Fixed","Floating"},v->draft.follow=v==1);
            toggle(l,y+238,350,"Invert touch Y-axis",draft.invertTouch,()->draft.invertTouch=!draft.invertTouch);
            block(l,y+262,350,1,0,LINE);
            title("Gyro",l,y+294);
            if(gyroAvailable){
                choices(l+80,y+273,270,draft.gyro,new String[]{"Off","Always","Aim only"},v->draft.gyro=v);
                toggle(l,y+339,350,"Invert gyro Y-axis",draft.invertGyro,()->draft.invertGyro=!draft.invertGyro);
            }else{
                small("No sensor detected",l+172,y+294);
                small("Gyro controls require a gyroscope.",l,y+333);
            }
            title("Aim assist",l,y+383);
            text(draft.assist==0?"Off":draft.assist+"%",l+350,y+383,16,GOLD,true,Paint.Align.RIGHT);
            slider(l+9,y+414,332,draft.assist/100f,v->draft.assist=Math.round(v*100));
        }else if(page==2)flightSettings(l,y);
        else{
            title("Resolution",l,y+145);
            text(nativeSize,l+350,y+145,14,GREEN,false,Paint.Align.RIGHT);
            choices(l,y+166,350,draft.quality,new String[]{"Native","Auto","Performance"},v->draft.quality=v);
            title("Frame limit",l,y+236);
            text("Display  "+currentHz+" Hz",l+350,y+236,14,GREEN,false,Paint.Align.RIGHT);
            choices(l,y+255,350,draft.limit==30?0:draft.limit==60?1:2,new String[]{"30 FPS","60 FPS","Max "+maximumHz+" Hz"},v->draft.limit=new int[]{30,60,0}[v]);
            toggle(l,y+323,350,"Show FPS",draft.fps,()->draft.fps=!draft.fps);
            title("Solo / co-op bots",l,y+367);
            small("Next round",l+254,y+367);
            choices(l,y+387,350,draft.bots==128?1:draft.bots==256?2:0,new String[]{"Game default","128","256"},v->draft.bots=v==1?128:v==2?256:0);
        }
        choices(r,y+77,250,gyroTab?1:0,new String[]{"Touch Sensitivity","Gyro Sensitivity"},v->gyroTab=v==1);
        final int[] gains=gyroTab?draft.gyroSensitivity:draft.sensitivity;
        button(r+259,y+77,97,42,"Reset",false,()->java.util.Arrays.fill(gains,100));
        final String[] names={gyroTab?"Infantry look":"Infantry swipe","Infantry aim","Ground & naval","Fixed guns","Aircraft"};
        for(int i=0;i<names.length;i++){
            final int k=i;float mid=y+148+i*46;
            text(names[i],r+4,mid,14,PAPER,false,Paint.Align.LEFT);
            slider(r+125,mid,161,(gains[i]-10)/290f,f->{
                int value=10+Math.round(f*290);
                gains[k]=Math.abs(value-100)<=3?100:value;
            });
            text(gains[i]+"%",r+355,mid,15,GOLD,true,Paint.Align.RIGHT);
        }
        block(r,y+360,356,1,0,LINE);
        if(page==2){
            title("Side tilt",r+4,y+388);
            choices(r+125,y+367,231,draft.tiltRoll?1:0,new String[]{"Yaw","Roll"},v->draft.tiltRoll=v==1);
            small((draft.tiltRoll?"Turn to yaw":"Turn to roll")+(draft.flightAutoCenter?"  ·  Auto-level on release":"  ·  Keep momentum on release"),r+4,y+426);
        }else{
            title("Shot vibration",r+4,y+389);
            slider(r+125,y+389,161,draft.vibration/100f,f->draft.vibration=Math.round(f*100));
            text(draft.vibration==0?"Off":draft.vibration+"%",r+355,y+389,15,GOLD,true,Paint.Align.RIGHT);
            if(gyroTab)small("Open Flight to set your neutral position.",r+4,y+423);
            else small("Vibrates when you fire. Set to 0% to turn it off.",r+4,y+423);
        }
        block(l,y+447,746,1,0,LINE);
        button(l,y+458,169,43,"Edit layout",false,()->{
            backup=new MobileConfig(draft);layout=true;lower=false;selectProfile(profile);updatePreview();
        });
        small(PROFILE_NAMES[profile],l+185,y+480);
        button(x+511,y+458,119,43,"Cancel",false,this::back);
        button(x+644,y+458,127,43,preview.calibrating()?"Calibrating…":"Save",!preview.calibrating(),this::save);
    }
    private void selectProfile(int p){
        profile=p;selected=p==FIXED?FIRE:STICK;
    }
    private void nextKey(int step){
        do{selected=(selected+step+COUNT)%COUNT;}while(!applies(profile,selected,-1));
    }
    private void editor(){
        Layout l=draft.layouts[profile];
        for(int i=0;i<COUNT;i++)if(applies(profile,i,-1)){
            float cx=l.left(i,w),cy=l.top(i,h);
            glyphs.draw(canvas,l,i,0,cx,cy,0,0,i==selected,true);
            if(!l.enabled[i]){
                pen.setStyle(Paint.Style.STROKE);pen.setStrokeWidth(2);pen.setColor(0xffde8270);
                float r=l.radius(i)*.7f;canvas.drawLine(cx-r,cy+r,cx+r,cy-r,pen);
            }
        }
        float x=(w-426)/2,y=lower?h-262:9;
        panel.set(x,y,x+426,y+253);
        block(x,y,426,253,10,BASE);
        choices(x+11,y+9,404,profile,PROFILE_NAMES,this::selectProfile);
        button(x+12,y+60,37,34,"‹",false,()->nextKey(-1));
        centered(label(profile,selected,0),x+110,y+77,15,108,GOLD,true);
        button(x+171,y+60,37,34,"›",false,()->nextKey(1));
        button(x+220,y+60,87,34,lower?"Move up":"Move down",false,()->lower=!lower);
        button(x+317,y+60,97,34,"Reset key",false,()->l.reset(selected));
        level("Size",x+21,y+116,l.size[selected],50,200,v->l.size[selected]=v);
        level("Opacity",x+21,y+173,l.opacity[selected],0,100,v->l.opacity[selected]=v);
        toggle(x+266,y+122,143,"Enabled",l.enabled[selected],()->l.enabled[selected]=!l.enabled[selected]);
        button(x+264,y+150,150,35,"Reset layout",false,l::resetAll);
        button(x+265,y+199,70,40,"Cancel",false,this::back);
        button(x+343,y+199,71,40,"Save",true,this::save);
        small(l.throttle(selected)?"Throttle holds. Slide to 0 to stop.":"Drag to move. Red means disabled.",x+20,y+232);
    }
    @Override protected void onDraw(Canvas c){
        canvas=c;areas.clear();
        c.drawColor(layout?0x4d050905:0xb4080b08);
        c.scale(scale,scale);
        if(layout)editor();else settings();
        canvas=null;
    }
    @Override protected void onSizeChanged(int width,int height,int ow,int oh){
        scale=Math.min(height/540f,width/820f);w=width/scale;h=height/scale;
    }
    private void adjust(float x){
        float v=(x-tracking.box.left)/tracking.box.width();
        tracking.action.run(Math.max(0,Math.min(1,v)));
    }
    @Override public boolean onTouchEvent(MotionEvent e){
        int action=e.getActionMasked(),i=e.getActionIndex();
        if(action==MotionEvent.ACTION_DOWN){
            owner=e.getPointerId(i);tracking=null;dragged=-1;
            float x=e.getX(i)/scale,y=e.getY(i)/scale;
            for(Area a:areas)if(a.box.contains(x,y)){
                tracking=a;if(a.slider)adjust(x);invalidate();return true;
            }
            if(layout&&!panel.contains(x,y)){
                Layout l=draft.layouts[profile];
                float dx=x-l.left(selected,w),dy=y-l.top(selected,h);
                int key=dx*dx+dy*dy<=l.radius(selected)*l.radius(selected)?selected:l.hit(x,y,w,h,-1,true,false);
                if(key>=0){
                    dragged=selected=key;
                    offsetX=x-l.left(key,w);offsetY=y-l.top(key,h);
                }
            }
        }else if(action==MotionEvent.ACTION_CANCEL){tracking=null;owner=dragged=-1;}
        else if(action==MotionEvent.ACTION_MOVE){
            int j=e.findPointerIndex(owner);if(j<0)return true;
            float x=e.getX(j)/scale,y=e.getY(j)/scale;
            if(tracking!=null&&tracking.slider)adjust(x);
            if(dragged>=0)draft.layouts[profile].move(dragged,x-offsetX,y-offsetY,w,h);
        }else if((action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_POINTER_UP)&&e.getPointerId(i)==owner){
            float x=e.getX(i)/scale,y=e.getY(i)/scale;
            if(dragged>=0)draft.layouts[profile].move(dragged,x-offsetX,y-offsetY,w,h);
            if(tracking!=null&&(tracking.slider||tracking.box.contains(x,y)))adjust(x);
            tracking=null;owner=dragged=-1;
        }
        invalidate();return true;
    }
}
