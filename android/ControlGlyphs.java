// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.graphics.*;
import static org.openbf42.mobile.MobileConfig.*;

// The game and the layout editor render the very same controls. All paths
// are drawn in a 48-unit circle with the pivot at its centre.
final class ControlGlyphs {
    private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path=new Path();
    private Canvas c;
    private void line(float x,float y,float a,float b){c.drawLine(x,y,a,b,p);}
    private void circle(float x,float y,float r){c.drawCircle(x,y,r,p);}
    private void dot(float x,float y,float r){p.setStyle(Paint.Style.FILL);circle(x,y,r);p.setStyle(Paint.Style.STROKE);}
    private void arrow(float x,float y,float angle){
        c.save();c.translate(x,y);c.rotate(angle);line(-4,-4,0,0);line(-4,4,0,0);c.restore();
    }
    private void text(String t,float x,float y,float size){
        p.setStyle(Paint.Style.FILL);p.setTextAlign(Paint.Align.CENTER);p.setTextSize(size);
        c.drawText(t,x,y-(p.ascent()+p.descent())*.5f,p);p.setStyle(Paint.Style.STROKE);
    }
    private void icon(int profile,int key,int flags){
        switch(key){
            case FIRE:
                circle(0,0,9);dot(0,0,3.5f);
                for(int j=0;j<4;j++){line(0,-14,0,-9);c.rotate(90);}break;
            case ALT:
                if(profile==FOOT){
                    circle(0,0,10);dot(0,0,1.7f);
                    line(-14,0,-6,0);line(14,0,6,0);line(0,-14,0,-6);line(0,14,0,6);
                }else if((flags&PREVIEW)!=0){
                    path.reset();path.moveTo(-13,9);path.quadTo(-5,-16,12,-5);c.drawPath(path,p);
                    dot(-13,9,2);arrow(12,-5,28);line(2,8,13,8);line(8,3,8,13);
                }else{
                    circle(-4,-3,7);circle(4,3,7);
                    dot(-4,-3,2);dot(4,3,2);
                }break;
            case USE:
                if(profile!=FOOT){
                    line(1,-11,-10,-11);line(-10,-11,-10,11);line(-10,11,1,11);
                    line(-3,0,12,0);arrow(12,0,0);
                }else{
                    circle(0,0,11);line(-10,-3,10,-3);line(0,0,0,10);
                    line(-4,0,-8,5);line(4,0,8,5);dot(0,0,2);
                }break;
            case NEXT:case RELOAD:
                if(profile!=FOOT){
                    c.drawRoundRect(-9,-11,-2,0,2,2,p);line(-9,0,-9,7);line(-9,7,6,7);line(6,7,6,11);
                    if(key==NEXT){line(11,-5,3,-5);arrow(3,-5,180);}
                    else{line(2,-5,11,-5);arrow(11,-5,0);}
                }else if(key==NEXT){
                    line(-11,-5,11,-5);arrow(11,-5,0);line(11,5,-11,5);arrow(-11,5,180);
                }else{
                    c.drawArc(-10,-10,10,10,-40,290,false,p);arrow(-4,-9,-25);dot(0,0,2);
                }break;
            case PICK:
                if(profile!=FOOT){
                    c.drawRoundRect(-12,-7,12,10,3,3,p);line(-6,-8,-4,-11);line(-4,-11,4,-11);line(4,-11,6,-8);circle(0,1,4.5f);
                }else{
                    line(-12,3,-12,10);line(-12,10,12,10);line(12,10,12,3);
                    line(0,-12,0,4);line(-6,-2,0,4);line(6,-2,0,4);
                }break;
            case RADIO:
                c.drawRoundRect(-8,-6,8,12,2,2,p);line(-5,-6,-5,-14);
                line(-4,-1,4,-1);line(-4,3,4,3);dot(-4,8,1.4f);
                c.drawArc(-5,-16,5,-6,-72,100,false,p);
                c.drawArc(-1,-18,9,-4,-72,100,false,p);break;
            case LOOK:
                path.reset();path.moveTo(-14,0);path.quadTo(0,-17,14,0);path.quadTo(0,17,-14,0);
                c.drawPath(path,p);circle(0,0,4);break;
            case ZOOM:
                circle(-2,-2,9);line(5,5,12,12);line(-6,-2,2,-2);line(-2,-6,-2,2);break;
            case GEAR:
                line(-11,-10,11,-10);line(0,-10,0,1);line(-6,5,6,5);
                c.drawRoundRect(-11,0,-5,11,2,2,p);c.drawRoundRect(5,0,11,11,2,2,p);break;
            case JUMP:case CROUCH:
                if(profile==AIR||profile==WATER||profile==GROUND){
                    float a=profile==AIR?(key==JUMP?0:180):(key==JUMP?-90:90);
                    c.rotate(a);line(-10,0,10,0);arrow(10,0,0);arrow(2,0,0);c.rotate(-a);break;
                }
                if(key==JUMP){
                    dot(-1,-9,3);line(-2,-3,-4,5);line(-3,0,3,1);line(3,1,6,-3);
                    line(-3,-2,-8,-1);line(-8,-1,-11,3);line(-4,5,-10,10);line(-4,5,3,5);line(3,5,3,11);
                    line(10,0,10,-11);arrow(10,-11,-90);
                }else{
                    dot(0,-9,3.2f);line(-1,-4,-6,3);line(-4,0,3,1);line(3,1,9,-2);
                    line(-6,3,3,4);line(3,4,0,11);line(-6,3,-3,10);line(-3,10,-11,10);
                }break;
            case PARACHUTE:
                path.reset();path.moveTo(-14,-1);path.cubicTo(-13,-18,13,-18,14,-1);
                path.quadTo(9,-5,5,-1);path.quadTo(0,-5,-5,-1);path.quadTo(-9,-5,-14,-1);
                c.drawPath(path,p);
                line(-14,-1,-3,10);line(14,-1,3,10);line(-5,-1,-2,9);line(5,-1,2,9);
                c.drawRoundRect(-3,9,3,13,1,1,p);break;
            case WALK:
                dot(2,-10,3);line(1,-5,-2,3);line(0,-4,-6,-1);line(-6,-1,-8,3);
                line(0,-4,5,1);line(5,1,10,1);line(-2,3,4,6);line(4,6,6,12);
                line(-2,3,-5,9);line(-5,9,-10,11);break;
            case PRONE:
                dot(6,-5,3);line(-12,6,-4,2);line(-4,2,2,0);line(2,0,6,5);line(6,5,13,3);
                line(-12,10,13,10);break;
        }
    }
    void draw(Canvas canvas,Layout l,int key,int flags,float x,float y,float axesX,float axesY,boolean active,boolean editor){
        c=canvas;
        int alpha=editor?Math.max(34,l.opacity[key]):l.opacity[key];
        int fg=active?0xffffd982:0xfffaf9eb;
        if(editor&&!l.enabled[key])fg=0xffe78c74;
        float r=l.radius(key);
        p.setStrokeJoin(Paint.Join.ROUND);p.setStrokeCap(Paint.Cap.ROUND);
        p.setStyle(Paint.Style.FILL);p.setColor(active?0xff8c7537:0xff141b19);p.setAlpha((active?138:85)*alpha/100);
        boolean throttle=l.throttle(key);
        if(throttle)c.drawRoundRect(x-r,y-l.halfHeight(key),x+r,y+l.halfHeight(key),r,r,p);
        else circle(x,y,r);
        p.setStyle(Paint.Style.STROKE);p.setColor(fg);p.setAlpha((active?247:158)*alpha/100);p.setStrokeWidth(active?2.1f:1.25f);
        if(throttle){
            float a=l.rail(),zero=y+a*.5f,u=zero-axesY*a*(axesY>=0?1.5f:.5f);
            c.drawRoundRect(x-r,y-l.halfHeight(key),x+r,y+l.halfHeight(key),r,r,p);
            for(int j=-3;j<=9;j++){
                float ty=zero-j*a/6;float len=j==0?.72f:(j%3==0?.48f:.25f);
                line(x-len*r,ty,x+len*r,ty);
            }
            p.setColor(axesY<0?0xfff4aa77:0xffe9d489);p.setAlpha(232*alpha/100);
            p.setStrokeWidth(r*.14f);line(x,zero,x,u);
            p.setStyle(Paint.Style.FILL);c.drawRoundRect(x-r*.94f,u-r*.46f,x+r*.94f,u+r*.46f,r*.22f,r*.22f,p);
            p.setColor(0xff151b15);p.setAlpha(255*alpha/100);
            text(Math.round(axesY*100)+"%",x,u,r*.46f);
            p.setColor(0xfff9f5dd);p.setAlpha(224*alpha/100);
            text("+",x,y-a,r*.55f);text("−",x,y+a,r*.55f);return;
        }
        circle(x,y,r);
        if(key==STICK){
            float cx=x+axesX*r*.72f,cy=y-axesY*r*.72f;
            p.setAlpha(65*alpha/100);dot(cx,cy,r*.37f);
            p.setAlpha(205*alpha/100);circle(cx,cy,r*.37f);return;
        }
        p.setAlpha(236*alpha/100);
        if(header(key)){text(NAME[key],x,y,r*.56f);return;}
        c.save();c.translate(x,y);c.scale(r/24,r/24);p.setStrokeWidth(2.1f);icon(l.profile,key,flags);c.restore();
    }
}
