// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import java.io.*;
import java.util.HashSet;
import java.util.Set;
import java.util.UUID;

// A SAF grant covers the one directory the player selected. Import into an
// isolated staging directory so an interrupted copy is never a playable mod.
final class ModImport {
    private final ContentResolver files;
    private final Uri tree;
    private final Set<String> directories=new HashSet<>();
    private final byte[] buffer=new byte[256*1024];
    private final String[] columns={Document.COLUMN_DOCUMENT_ID,Document.COLUMN_DISPLAY_NAME,Document.COLUMN_MIME_TYPE};
    ModImport(ContentResolver files,Uri tree){this.files=files;this.tree=tree;}
    private void copy(String node,File parent,int depth) throws IOException {
        if(depth>64||!directories.add(node))throw new IOException("Invalid folder structure.");
        Uri list=DocumentsContract.buildChildDocumentsUriUsingTree(tree,node);
        try(Cursor cursor=files.query(list,columns,null,null,null)){
            if(cursor==null)throw new IOException("Could not read the selected folder.");
            while(cursor.moveToNext()){
                String id=cursor.getString(0),name=cursor.getString(1);
                if(!GameDocuments.safeName(name))throw new IOException("Invalid file name.");
                if(name.startsWith("."))continue;
                File dest=new File(parent,name);
                if(Document.MIME_TYPE_DIR.equals(cursor.getString(2))){
                    if(!dest.mkdir())throw new IOException("Could not create folder "+name);
                    copy(id,dest,depth+1);
                }else{
                    if(!dest.createNewFile())throw new IOException("Duplicate mod file "+name);
                    try(InputStream in=files.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree,id));
                        FileOutputStream out=new FileOutputStream(dest)){
                        if(in==null)throw new IOException("Could not read "+name);
                        int read;while((read=in.read(buffer))!=-1)out.write(buffer,0,read);
                    }
                }
            }
        }
    }
    private static void clearStaging(File dir){
        File[] files=dir.listFiles();
        if(files!=null)for(File child:files)clearStaging(child);
        dir.delete();
    }
    String run(File game) throws IOException {
        String id=DocumentsContract.getTreeDocumentId(tree),name;
        Uri folder=DocumentsContract.buildDocumentUriUsingTree(tree,id);
        try(Cursor cursor=files.query(folder,columns,null,null,null)){
            if(cursor==null||!cursor.moveToFirst())throw new IOException("Could not read the mod name.");
            name=cursor.getString(1);
        }
        if(!GameDocuments.safeName(name)||name.startsWith("."))throw new IOException("Invalid folder name.");
        File mods=new File(game,"Mods"),dest=new File(mods,name);
        File[] prior=mods.listFiles();
        if(prior!=null)for(File dir:prior)if(dir.getName().equalsIgnoreCase(name))
            throw new IOException("A mod with this name already exists. No files were replaced.");
        File stage=new File(game,".install-"+UUID.randomUUID());
        if(!stage.mkdir())throw new IOException("Could not create a temporary folder.");
        boolean published=false;
        try{
            copy(id,stage,0);
            File[] con=stage.listFiles((dir,f)->f.equalsIgnoreCase("init.con"));
            if(con==null||con.length!=1||!con[0].isFile())throw new IOException("Select the mod folder that contains init.con.");
            if(dest.exists()||!stage.renameTo(dest))throw new IOException("Could not save the mod.");
            published=true;return name;
        }finally{if(!published)clearStaging(stage);}
    }
}
