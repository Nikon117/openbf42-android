// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import java.io.*;
import java.util.Arrays;
import java.util.Comparator;

// Expose only the game's Mods tree to the Android system file picker. The
// app-specific directory remains writable without all-files permission.
public final class GameDocuments extends DocumentsProvider {
    static final String AUTHORITY="org.openbf42.mobile.mods";
    static final String ROOT="mods";
    private static final String[] ROOT_COLUMNS={Root.COLUMN_ROOT_ID,Root.COLUMN_DOCUMENT_ID,Root.COLUMN_FLAGS,
        Root.COLUMN_TITLE,Root.COLUMN_SUMMARY,Root.COLUMN_MIME_TYPES,Root.COLUMN_AVAILABLE_BYTES,Root.COLUMN_ICON};
    private static final String[] DOC_COLUMNS={Document.COLUMN_DOCUMENT_ID,Document.COLUMN_DISPLAY_NAME,
        Document.COLUMN_SIZE,Document.COLUMN_MIME_TYPE,Document.COLUMN_FLAGS,Document.COLUMN_LAST_MODIFIED};

    static File gameDirectory(Context context){
        File external=context.getExternalFilesDir(null);
        return external==null?new File(context.getFilesDir(),"Game"):new File(external,"OpenBF42");
    }
    private File root(){return new File(gameDirectory(getContext()),"Mods");}
    static boolean safeName(String name){
        return name!=null&&!name.isEmpty()&&!name.equals(".")&&!name.equals("..")
            &&name.indexOf('/')<0&&name.indexOf('\\')<0&&name.indexOf(0)<0;
    }
    private String id(File file) throws FileNotFoundException {
        try{
            String base=root().getCanonicalPath(),path=file.getCanonicalPath();
            if(path.equals(base))return ROOT;
            if(path.startsWith(base+File.separator))return ROOT+path.substring(base.length());
        }catch(IOException ignored){}
        throw new FileNotFoundException("Outside Mods");
    }
    private File resolve(String key) throws FileNotFoundException {
        File f=root();
        if(!ROOT.equals(key)){
            if(key==null||!key.startsWith(ROOT+"/"))throw new FileNotFoundException();
            for(String name:key.substring(ROOT.length()+1).split("/",-1)){
                if(!safeName(name))throw new FileNotFoundException();f=new File(f,name);
            }
        }
        if(!f.exists()||!key.equals(id(f)))throw new FileNotFoundException();
        return f;
    }
    @Override public boolean onCreate(){return true;}
    @Override public Cursor queryRoots(String[] projection){
        MatrixCursor c=new MatrixCursor(projection==null?ROOT_COLUMNS:projection);
        if(root().isDirectory()){
            c.newRow().add(Root.COLUMN_ROOT_ID,ROOT).add(Root.COLUMN_DOCUMENT_ID,ROOT)
             .add(Root.COLUMN_FLAGS,Root.FLAG_SUPPORTS_CREATE|Root.FLAG_LOCAL_ONLY|Root.FLAG_SUPPORTS_IS_CHILD)
             .add(Root.COLUMN_TITLE,"OpenBF42").add(Root.COLUMN_SUMMARY,"Mods")
             .add(Root.COLUMN_ICON,getContext().getApplicationInfo().icon)
             .add(Root.COLUMN_MIME_TYPES,"*/*").add(Root.COLUMN_AVAILABLE_BYTES,root().getUsableSpace());
        }
        return c;
    }
    private void add(MatrixCursor c,File file) throws FileNotFoundException {
        String key=id(file);
        int flags=file.isDirectory()?Document.FLAG_DIR_SUPPORTS_CREATE:Document.FLAG_SUPPORTS_WRITE;
        if(!ROOT.equals(key))flags|=Document.FLAG_SUPPORTS_RENAME|Document.FLAG_SUPPORTS_DELETE;
        String type=file.isDirectory()?Document.MIME_TYPE_DIR:
            file.getName().toLowerCase(java.util.Locale.ROOT).endsWith(".con")?"text/plain":"application/octet-stream";
        c.newRow().add(Document.COLUMN_DOCUMENT_ID,key).add(Document.COLUMN_DISPLAY_NAME,file.getName())
            .add(Document.COLUMN_SIZE,file.isDirectory()?null:file.length()).add(Document.COLUMN_MIME_TYPE,type)
            .add(Document.COLUMN_FLAGS,flags).add(Document.COLUMN_LAST_MODIFIED,file.lastModified());
    }
    @Override public Cursor queryDocument(String key,String[] projection) throws FileNotFoundException {
        MatrixCursor c=new MatrixCursor(projection==null?DOC_COLUMNS:projection);add(c,resolve(key));return c;
    }
    @Override public Cursor queryChildDocuments(String parent,String[] projection,String sort) throws FileNotFoundException {
        MatrixCursor c=new MatrixCursor(projection==null?DOC_COLUMNS:projection);
        File[] files=resolve(parent).listFiles();
        if(files!=null){
            Arrays.sort(files,Comparator.comparing(File::getName,String.CASE_INSENSITIVE_ORDER));
            for(File f:files)if(!f.getName().startsWith("."))add(c,f);
        }
        c.setNotificationUri(getContext().getContentResolver(),DocumentsContract.buildChildDocumentsUri(AUTHORITY,parent));
        return c;
    }
    @Override public boolean isChildDocument(String parent,String child){
        try{return id(resolve(child)).startsWith(id(resolve(parent))+"/");}catch(IOException e){return false;}
    }
    @Override public ParcelFileDescriptor openDocument(String key,String mode,CancellationSignal signal) throws FileNotFoundException {
        File f=resolve(key);
        if(!f.isFile())throw new FileNotFoundException();
        return ParcelFileDescriptor.open(f,ParcelFileDescriptor.parseMode(mode));
    }
    private void changed(String parent){
        getContext().getContentResolver().notifyChange(DocumentsContract.buildChildDocumentsUri(AUTHORITY,parent),null);
    }
    @Override public String createDocument(String parent,String mime,String name) throws FileNotFoundException {
        if(!safeName(name))throw new FileNotFoundException();
        File child=new File(resolve(parent),name);
        try{
            if(Document.MIME_TYPE_DIR.equals(mime)?child.mkdir():child.createNewFile()){
                changed(parent);return id(child);
            }
        }catch(IOException e){throw new FileNotFoundException(e.getMessage());}
        throw new FileNotFoundException("File already exists.");
    }
    @Override public String renameDocument(String key,String name) throws FileNotFoundException {
        if(ROOT.equals(key)||!safeName(name))throw new FileNotFoundException();
        File from=resolve(key),to=new File(from.getParentFile(),name);
        if(to.exists()||!from.renameTo(to))throw new FileNotFoundException("Could not rename this item.");
        changed(id(to.getParentFile()));return id(to);
    }
    @Override public void deleteDocument(String key) throws FileNotFoundException {
        if(ROOT.equals(key))throw new FileNotFoundException();
        File file=resolve(key);
        if(!file.delete())throw new FileNotFoundException("Empty the folder first.");
        changed(id(file.getParentFile()));
    }
}