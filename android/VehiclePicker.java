// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.app.Activity;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.*;
import java.util.ArrayList;
import java.util.Locale;
import java.util.function.IntConsumer;

/** Local practice map tool. Never constructed on stock maps. */
final class VehiclePicker extends LinearLayout {
    private static final int WHITE=0xfff3f3e7,DIM=0xffb8c3b6,ACCENT=0xffffd57e,INK=0xff17221f,LINE=0xff445449;
    private final Activity host;
    private final float scale;
    private final ArrayList<Row> all=new ArrayList<>(),filtered=new ArrayList<>();
    private final ArrayList<TextView> categories=new ArrayList<>();
    private final ListView list;
    private final TextView count,empty;
    private final EditText find;
    private String category="*";
    private final IntConsumer select;
    private final Rows adapter=new Rows();

    private static String simple(String text){
        return text.toLowerCase(Locale.ROOT).replaceAll("[\\s_()./\\-]+","");
    }
    private static String pretty(String token){return token.replace('_',' ');}
    private static final class Row {
        final int index,state;
        final String id,title,source,match;
        final boolean level,air;
        Row(int i,String[] data){
            index=i;id=data[0];title=pretty(data[1]);level=!data[2].equals("-");
            source=level?pretty(data[2]):"Mod default";state=Integer.parseInt(data[3]);air=data[4].equals("1");
            match=simple(id+" "+title+" "+source);
        }
    }
    private int u(int value){return Math.round(value*scale);}
    private GradientDrawable box(int color,int line){
        GradientDrawable d=new GradientDrawable();d.setColor(color);d.setCornerRadius(u(4));
        if(line!=0)d.setStroke(Math.max(1,u(1)),line);
        return d;
    }
    private TextView label(String text,int size,int color,boolean bold){
        TextView t=new TextView(host);t.setText(text);t.setGravity(Gravity.CENTER_VERTICAL);
        t.setTextSize(TypedValue.COMPLEX_UNIT_PX,u(size));t.setTextColor(color);
        if(bold)t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setSingleLine();t.setEllipsize(TextUtils.TruncateAt.END);t.setIncludeFontPadding(false);
        return t;
    }
    private LinearLayout bar(boolean vertical){
        LinearLayout l=new LinearLayout(host);l.setGravity(Gravity.CENTER_VERTICAL);
        l.setOrientation(vertical?VERTICAL:HORIZONTAL);return l;
    }
    private LayoutParams w(float weight,int height){return new LayoutParams(0,u(height),weight);}
    VehiclePicker(Activity context,String table,IntConsumer selected){
        super(context);host=context;select=selected;
        View root=host.getWindow().getDecorView();
        scale=Math.max(.75f,Math.min(root.getWidth()/846f,root.getHeight()/438f));
        String[] lines=table.split("\n");
        for(int i=1;i<lines.length;++i){
            String[] fields=lines[i].split("\t",-1);
            if(fields.length==5)all.add(new Row(i-1,fields));
        }
        setOrientation(VERTICAL);setBackgroundColor(0xf016201d);
        setPadding(u(36),u(14),u(36),u(12));setClickable(true);
        setFocusable(true);setFocusableInTouchMode(true);
        LinearLayout top=bar(false);
        TextView heading=label("Vehicles",24,WHITE,true);
        top.addView(heading,u(126),u(52));
        TextView info=label(lines[0].replace("\t","    /    "),15,DIM,false);
        top.addView(info,w(1,50));
        count=label("",15,ACCENT,true);count.setGravity(Gravity.CENTER);
        top.addView(count,u(117),u(46));
        TextView back=label("Back",16,WHITE,true);
        back.setGravity(Gravity.CENTER);back.setBackground(box(0xff37483e,LINE));
        back.setOnClickListener(v->select.accept(-1));top.addView(back,u(108),u(40));
        addView(top,-1,u(54));
        LinearLayout body=bar(false);body.setGravity(Gravity.TOP);
        ScrollView sidebar=new ScrollView(host);sidebar.setVerticalScrollBarEnabled(false);
        LinearLayout filters=bar(true);sidebar.addView(filters,-1,-2);body.addView(sidebar,u(158),-1);
        LinearLayout right=bar(true);right.setPadding(u(18),0,0,0);
        body.addView(right,new LayoutParams(0,-1,1));
        LinearLayout search=bar(false);search.setBackground(box(0xff0d1614,LINE));
        find=new EditText(host);find.setSingleLine(true);find.setBackground(null);
        find.setHint("Search by vehicle, ID or map");find.setHintTextColor(0xffa6b0a8);
        find.setTextColor(WHITE);find.setTextSize(TypedValue.COMPLEX_UNIT_PX,u(17));find.setPadding(u(16),0,0,0);
        find.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        find.setImeOptions(EditorInfo.IME_ACTION_SEARCH|EditorInfo.IME_FLAG_NO_EXTRACT_UI|EditorInfo.IME_FLAG_NO_FULLSCREEN);
        find.setOnEditorActionListener((view,action,event)->{hideKeyboard();return true;});
        search.addView(find,w(1,46));
        TextView clear=label("Clear",15,DIM,false);clear.setGravity(Gravity.CENTER);
        clear.setOnClickListener(v->{find.setText("");hideKeyboard();});
        search.addView(clear,u(72),u(46));right.addView(search,-1,u(46));
        list=new ListView(host);list.setDivider(null);list.setDividerHeight(u(3));
        list.setPadding(0,u(6),0,u(4));list.setClipToPadding(false);
        list.setAdapter(adapter);list.setOnItemClickListener((l,v,position,id)->{
            Row r=filtered.get(position);
            if(r.state>=2)select.accept(r.index);
            else Toast.makeText(host,r.state==0?"This vehicle is missing from the mod.":"Return to the game and wait for the vehicle to respawn.",Toast.LENGTH_SHORT).show();
        });
        right.addView(list,new LayoutParams(-1,0,1));
        empty=label("No matches. Try a shorter name or a different category.",16,DIM,false);
        empty.setGravity(Gravity.CENTER);right.addView(empty,new LayoutParams(-1,0,1));list.setEmptyView(empty);
        addView(body,new LayoutParams(-1,0,1));
        TextView guide=label("Tap a vehicle to enter  ·  Game paused while browsing  ·  Respawn in about 3 seconds",13,DIM,false);
        addView(guide,-1,u(30));
        for(String[] tab:new String[][]{{"*","All"},{"AW","Aircraft"},{"T","Tracked"},{"G","Ground"},{"F","Fixed guns"},{"S","Ships"},{"#","Map only"}}){
            int n=0;for(Row r:all)if(matches(r,tab[0]))++n;
            if(n==0)continue;
            TextView t=label(tab[1]+"   "+n,15,WHITE,true);t.setPadding(u(14),0,u(5),0);
            t.setTag(tab[0]);t.setOnClickListener(v->{category=(String)v.getTag();hideKeyboard();refresh();});
            LayoutParams lp=new LayoutParams(-1,u(42));lp.bottomMargin=u(5);filters.addView(t,lp);categories.add(t);
        }
        find.addTextChangedListener(new TextWatcher(){
            public void beforeTextChanged(CharSequence text,int start,int count,int after){}
            public void onTextChanged(CharSequence text,int start,int before,int count){}
            public void afterTextChanged(Editable text){refresh();}
        });
        refresh();requestFocus();
    }
    void hideKeyboard(){
        host.getSystemService(InputMethodManager.class).hideSoftInputFromWindow(find.getWindowToken(),0);
        find.clearFocus();requestFocus();
    }
    private boolean matches(Row row,String key){
        return key.equals("*")||(key.equals("#")?row.level:!row.id.isEmpty()&&key.indexOf(row.id.charAt(0))>=0);
    }
    private void refresh(){
        String query=simple(find.getText().toString());
        filtered.clear();int current=0;
        for(Row r:all)if(matches(r,category)&&r.match.contains(query)){
            if(r.state==3)current=filtered.size();
            filtered.add(r);
        }
        for(TextView tab:categories){
            boolean on=tab.getTag().equals(category);
            tab.setBackground(box(on?ACCENT:0xff283831,on?0:LINE));tab.setTextColor(on?INK:WHITE);
        }
        count.setText(filtered.size()+" / "+all.size());adapter.notifyDataSetChanged();
        list.setSelection(current);
    }
    private final class Rows extends BaseAdapter {
        public int getCount(){return filtered.size();}
        public Row getItem(int i){return filtered.get(i);}
        public long getItemId(int i){return filtered.get(i).index;}
        public View getView(int i,View reuse,ViewGroup container){
            Row r=getItem(i);
            LinearLayout line=(LinearLayout)reuse;
            if(line==null){
                line=bar(false);line.setLayoutParams(new AbsListView.LayoutParams(-1,u(56)));
                TextView id=label("",17,ACCENT,true);id.setTypeface(Typeface.MONOSPACE,Typeface.BOLD);
                id.setGravity(Gravity.CENTER);line.addView(id,u(87),-1);
                line.addView(label("",17,WHITE,true),w(1.15f,50));
                line.addView(label("",14,DIM,false),w(1,50));
                TextView state=label("",15,WHITE,true);state.setGravity(Gravity.CENTER);line.addView(state,u(115),-1);
            }
            line.setBackground(box(r.state==3?0xff425241:(i%2==0?0xff293932:0xff23322d),r.state==3?ACCENT:0));
            ((TextView)line.getChildAt(0)).setText(r.id);
            ((TextView)line.getChildAt(1)).setText(r.title);
            ((TextView)line.getChildAt(2)).setText(r.source);
            TextView state=(TextView)line.getChildAt(3);
            state.setText(r.state==0?"Missing":r.state==1?"Respawning":r.state==3?"Current":r.state==4?"Load & enter  ›":r.air?"Air start  ›":r.id.startsWith("W")?"Water start  ›":"Enter  ›");
            state.setTextColor(r.state<2?0xffe29582:r.state==3?ACCENT:0xffd7e9c7);
            return line;
        }
    }
}
