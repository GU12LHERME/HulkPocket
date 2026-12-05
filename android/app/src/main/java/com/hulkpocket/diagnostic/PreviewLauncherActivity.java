package com.hulkpocket.diagnostic;
import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.widget.*;
import java.io.*;
import java.util.UUID;
import java.util.Properties;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipEntry;
import java.security.MessageDigest;

public final class PreviewLauncherActivity extends Activity {
    private TextView status;
    private Button discButton,moduleButton,playButton;
    private volatile boolean busy;
    private File root(){return getFilesDir();}
    private File disc(){return new File(root(),getPreferences(0).getString("disc","missing"));}
    private File module(){return new File(root(),getPreferences(0).getString("module","missing"));}
    // Format 2: the module ABI must equal this APK's (tools/module_abi.py), so a
    // module survives APK updates that keep the module-side contract. Format 1
    // (revision-bound) is accepted only for the APK's own revision or for a
    // revision whose tree was verified at build time to give the same ABI.
    static boolean compatible(String format,String revision,String abi){
        if("2".equals(format))return abi!=null&&abi.matches("[0-9a-f]{64}")&&BuildConfig.MODULE_ABI.equals(abi);
        if(!"1".equals(format)||revision==null||!revision.matches("[0-9a-f]{40}"))return false;
        if(BuildConfig.PREVIEW_REVISION.equals(revision))return true;
        for(String r:BuildConfig.LEGACY_MODULE_REVISIONS.split(","))if(r.equals(revision))return true;
        return false;
    }
    private void update(){
        boolean d=new File(disc(),"default.xbe").isFile(),m=module().isFile()&&
            compatible(getPreferences(0).getString("moduleFormat","1"),getPreferences(0).getString("moduleRevision",""),getPreferences(0).getString("moduleAbi",""));
        boolean matched=m&&d&&getPreferences(0).getString("discSha","").equals(getPreferences(0).getString("moduleXbe",""))&&
            !getPreferences(0).getString("discSha","").isEmpty();
        status.setText("Versão experimental • USA\nJogo: "+(d?"importado":"não importado")+"\nMódulo ARM64: "+(m?"importado":"não importado"));
        discButton.setEnabled(!busy);moduleButton.setEnabled(!busy);playButton.setEnabled(!busy&&matched);
        if(d&&m&&!matched)status.append("\nMódulo não corresponde ao XBE importado.");
    }
    @Override public void onCreate(Bundle b){
        super.onCreate(b);
        LinearLayout panel=new LinearLayout(this);panel.setOrientation(1);panel.setPadding(40,24,40,24);panel.setBackgroundColor(0xff000000);
        TextView title=new TextView(this);title.setText("HulkPocket");title.setTextSize(30);panel.addView(title);
        status=new TextView(this);panel.addView(status);
        discButton=new Button(this);discButton.setText("Importar pasta do jogo");panel.addView(discButton);
        moduleButton=new Button(this);moduleButton.setText("Importar HulkPocket-module.zip");panel.addView(moduleButton);
        CheckBox vulkan=new CheckBox(this);vulkan.setText("Vulkan (experimental)");vulkan.setEnabled(BuildConfig.VULKAN_PREVIEW);panel.addView(vulkan);
        CheckBox collect=new CheckBox(this);collect.setText("Coletar erros (não para; a imagem pode sair errada)");
        collect.setEnabled(BuildConfig.VULKAN_PREVIEW);panel.addView(collect);
        // Display options, kept between runs. The title supports 16:9 natively
        // (console widescreen flag); 60 fps lifts its 30 fps gameplay pacing.
        CheckBox widescreen=new CheckBox(this);widescreen.setText("Widescreen 16:9");
        widescreen.setChecked(getPreferences(0).getBoolean("widescreen",false));panel.addView(widescreen);
        CheckBox fps60=new CheckBox(this);fps60.setText("60 FPS (experimental; a jogabilidade pode mudar)");
        fps60.setChecked(getPreferences(0).getBoolean("fps60",false));panel.addView(fps60);
        CheckBox profile=new CheckBox(this);profile.setText("Profiling Vulkan (mede GPU; pode reduzir FPS)");profile.setEnabled(BuildConfig.VULKAN_PREVIEW);panel.addView(profile);
        CheckBox guestProfile=new CheckBox(this);guestProfile.setText("Profiling guest (amostra chamadas do runtime)");panel.addView(guestProfile);
        CheckBox swapchain=new CheckBox(this);swapchain.setText("Apresentação Vulkan direta (experimental)");swapchain.setEnabled(BuildConfig.VULKAN_PREVIEW);panel.addView(swapchain);
        CheckBox legacy=new CheckBox(this);legacy.setText("Vulkan anterior (comparação / fallback)");legacy.setEnabled(BuildConfig.VULKAN_PREVIEW);panel.addView(legacy);
        playButton=new Button(this);playButton.setText("Jogar");panel.addView(playButton);
        Button report=new Button(this);report.setText("Exportar último relatório");panel.addView(report);
        // RP6 9a978af: a save left by a crash during saving made the title's
        // drive thread crash at every boot (XCalculateSignature over-read).
        // Let the user clear the title's save tree; the directory itself stays.
        Button wipe=new Button(this);wipe.setText("Apagar saves do jogo");panel.addView(wipe);
        wipe.setOnClickListener(v->new android.app.AlertDialog.Builder(this).setTitle("Apagar saves")
            .setMessage("Apaga todos os saves e dados salvos do jogo neste aparelho. Não pode ser desfeito.")
            .setNegativeButton("Cancelar",null).setPositiveButton("Apagar",(a,c)->{
                int removed=wipeSaves();
                status.setText(removed<0?"Não foi possível apagar os saves.":"Saves apagados ("+removed+" itens).");
            }).show());
        report.setOnClickListener(v->{
            File f=new File(root(),"preview-report.txt");
            if(!f.isFile()){status.setText("Nenhum relatório disponível.");return;}
            Intent i=new Intent(Intent.ACTION_CREATE_DOCUMENT);i.setType("text/plain");i.putExtra(Intent.EXTRA_TITLE,"HulkPocket-preview.txt");startActivityForResult(i,12);
        });
        ScrollView scroll=new ScrollView(this);scroll.addView(panel);setContentView(scroll);
        discButton.setOnClickListener(v->startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE),10));
        moduleButton.setOnClickListener(v->new android.app.AlertDialog.Builder(this).setTitle("Módulo nativo local")
            .setMessage("Importe apenas o módulo ARM64 que você recompilou a partir da sua própria cópia e código confiável. Um módulo nativo executa código no aplicativo.")
            .setNegativeButton("Cancelar",null).setPositiveButton("Selecionar",(a,c)->{
                Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT);i.setType("*/*");i.addCategory(Intent.CATEGORY_OPENABLE);startActivityForResult(i,11);
            }).show());
        playButton.setOnClickListener(v->{
            Intent i=new Intent(this,GameActivity.class);i.putExtra("disc",disc().getAbsolutePath());i.putExtra("module",module().getAbsolutePath());
            i.putExtra("guest_opt",getPreferences(0).getString("moduleGuestOpt","unknown"));i.putExtra("module_sha",getPreferences(0).getString("moduleSha",""));
            i.putExtra("fvf",getPreferences(0).getString("moduleFvf",""));i.putExtra("vulkan",vulkan.isChecked());
            i.putExtra("collect",collect.isChecked()&&vulkan.isChecked());
            i.putExtra("vulkan_profile",profile.isChecked()&&vulkan.isChecked());i.putExtra("vulkan_legacy",legacy.isChecked()&&vulkan.isChecked());i.putExtra("guest_profile",guestProfile.isChecked());i.putExtra("vulkan_swapchain",swapchain.isChecked()&&vulkan.isChecked()&&!legacy.isChecked());
            getPreferences(0).edit().putBoolean("widescreen",widescreen.isChecked()).putBoolean("fps60",fps60.isChecked()).apply();
            i.putExtra("widescreen",widescreen.isChecked());i.putExtra("fps60",fps60.isChecked());startActivity(i);
        });
        update();
        automate(getIntent());
    }
    private static void remove(File f){
        File[] children=f.listFiles();if(children!=null)for(File child:children)remove(child);f.delete();
    }
    private static String safe(String name)throws IOException{
        if(name==null||name.isEmpty()||name.equals(".")||name.equals("..")||name.contains("/")||name.contains("\\")||name.indexOf(0)>=0)throw new IOException("Nome inválido");
        return name;
    }
    private long copied;private int files;
    private void copy(Uri uri,File out,long max,boolean readOnly)throws IOException{
        if(out.exists())throw new IOException("Arquivo duplicado");
        try(InputStream in=getContentResolver().openInputStream(uri);FileOutputStream dst=new FileOutputStream(out)){
            if(in==null)throw new IOException("Arquivo inacessível");
            if(readOnly&&!out.setReadOnly())throw new IOException("Não foi possível proteger módulo");
            byte[] buf=new byte[131072];int n;long count=0;
            while((n=in.read(buf))>0){count+=n;copied+=n;if(count>max||copied>10L*1024*1024*1024)throw new IOException("Limite de importação");dst.write(buf,0,n);}
            dst.getFD().sync();
        }
    }
    private void tree(Uri root,String id,File dir,int depth)throws IOException{
        if(depth>24||!dir.mkdir())throw new IOException("Diretório inválido");
        Uri children=DocumentsContract.buildChildDocumentsUriUsingTree(root,id);
        String[] columns={DocumentsContract.Document.COLUMN_DOCUMENT_ID,DocumentsContract.Document.COLUMN_DISPLAY_NAME,DocumentsContract.Document.COLUMN_MIME_TYPE};
        try(Cursor c=getContentResolver().query(children,columns,null,null,null)){
            if(c==null)throw new IOException("Pasta inacessível");
            while(c.moveToNext()){
                if(++files>20000)throw new IOException("Arquivos demais");
                String child=c.getString(0),name=safe(c.getString(1));File target=new File(dir,name);
                if(DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2)))tree(root,child,target,depth+1);
                else copy(DocumentsContract.buildDocumentUriUsingTree(root,child),target,5L*1024*1024*1024,false);
            }
        }
    }
    private static String sha(File f)throws Exception{
        MessageDigest digest=MessageDigest.getInstance("SHA-256");
        try(InputStream in=new FileInputStream(f)){byte[] b=new byte[131072];int n;while((n=in.read(b))>0)digest.update(b,0,n);}
        StringBuilder hex=new StringBuilder();for(byte v:digest.digest())hex.append(String.format(java.util.Locale.ROOT,"%02x",v&255));
        return hex.toString();
    }
    private Properties importBundle(Uri uri,File target)throws Exception{
        Properties p=new Properties();
        boolean meta=false,code=false;
        try(InputStream raw=getContentResolver().openInputStream(uri)){
            if(raw==null)throw new IOException("Pacote inacessível");
            try(ZipInputStream z=new ZipInputStream(raw)){
                ZipEntry e;byte[] b=new byte[131072];
                while((e=z.getNextEntry())!=null){
                    if(e.isDirectory())throw new IOException("Entrada de pacote inválida");
                    if(e.getName().equals("preview.properties")&&!meta){
                        ByteArrayOutputStream data=new ByteArrayOutputStream();int n;
                        while((n=z.read(b))>0){if(data.size()+n>4096)throw new IOException("Metadados muito grandes");data.write(b,0,n);}
                        p.load(new ByteArrayInputStream(data.toByteArray()));meta=true;
                    }else if(e.getName().equals("libhulk-code.so")&&!code){
                        try(FileOutputStream out=new FileOutputStream(target)){
                            if(!target.setReadOnly())throw new IOException("Não foi possível proteger módulo");
                            long count=0;int n;while((n=z.read(b))>0){count+=n;if(count>512L*1024*1024)throw new IOException("Módulo muito grande");out.write(b,0,n);}
                            out.getFD().sync();
                        }
                        code=true;
                    }else throw new IOException("Entrada desconhecida ou duplicada");
                    z.closeEntry();
                }
            }
        }
        if(!meta||!code||!compatible(p.getProperty("format"),p.getProperty("revision"),p.getProperty("module_abi"))||
           !p.getProperty("fvf","").matches("[0-9A-Fa-f]{8}")||!p.getProperty("xbe_sha256","").matches("[0-9a-f]{64}")||
           !p.getProperty("module_sha256","").equals(sha(target)))throw new IOException("Pacote inválido ou com ABI de módulo incompatível com o APK");
        if(!p.getProperty("guest_opt","unknown").matches("unknown|O2|O3"))throw new IOException("Variante guest inválida");
        byte[] h=new byte[20];try(DataInputStream in=new DataInputStream(new FileInputStream(target))){in.readFully(h);}
        if(h[0]!=127||h[1]!='E'||h[2]!='L'||h[3]!='F'||h[4]!=2||h[5]!=1||h[16]!=3||h[17]!=0||(h[18]&255)!=183||h[19]!=0)throw new IOException("Módulo não é ELF ARM64 compartilhado");
        return p;
    }
    private java.nio.file.Path saveRoot(){return new File(getFilesDir(),"preview-partition1/UDATA/56550039").toPath();}
    // Delete everything below the title save directory without following links.
    private int wipeSaves(){
        final java.nio.file.Path root=saveRoot();
        if(!java.nio.file.Files.isDirectory(root,java.nio.file.LinkOption.NOFOLLOW_LINKS))return 0;
        final int[] count={0};
        try{
            java.nio.file.Files.walkFileTree(root,new java.nio.file.SimpleFileVisitor<java.nio.file.Path>(){
                @Override public java.nio.file.FileVisitResult visitFile(java.nio.file.Path p,java.nio.file.attribute.BasicFileAttributes a)throws IOException{
                    java.nio.file.Files.delete(p);count[0]++;return java.nio.file.FileVisitResult.CONTINUE;
                }
                @Override public java.nio.file.FileVisitResult postVisitDirectory(java.nio.file.Path d,IOException e)throws IOException{
                    if(e!=null)throw e;
                    if(!d.equals(root)){java.nio.file.Files.delete(d);count[0]++;}
                    return java.nio.file.FileVisitResult.CONTINUE;
                }
            });
        }catch(IOException ex){return -1;}
        return count[0];
    }
    // Names, sizes and dates of the title save tree (no contents), for the report.
    private String saveTreeListing(){
        StringBuilder s=new StringBuilder("\nTitle save tree (UDATA/56550039):\n");
        final java.nio.file.Path root=saveRoot();
        if(!java.nio.file.Files.isDirectory(root,java.nio.file.LinkOption.NOFOLLOW_LINKS)){s.append("missing\n");return s.toString();}
        try{
            final int[] n={0};
            java.nio.file.Files.walkFileTree(root,new java.nio.file.SimpleFileVisitor<java.nio.file.Path>(){
                @Override public java.nio.file.FileVisitResult visitFile(java.nio.file.Path p,java.nio.file.attribute.BasicFileAttributes a){
                    if(n[0]++<200)s.append(root.relativize(p)).append(" size=").append(a.size()).append(" modified=").append(a.lastModifiedTime()).append('\n');
                    return java.nio.file.FileVisitResult.CONTINUE;
                }
                @Override public java.nio.file.FileVisitResult preVisitDirectory(java.nio.file.Path d,java.nio.file.attribute.BasicFileAttributes a){
                    if(!d.equals(root)&&n[0]++<200)s.append(root.relativize(d)).append("/ modified=").append(a.lastModifiedTime()).append('\n');
                    return java.nio.file.FileVisitResult.CONTINUE;
                }
            });
            if(n[0]==0)s.append("empty\n");
        }catch(IOException ex){s.append("unreadable: ").append(ex).append('\n');}
        return s.toString();
    }
    // Why the app's processes ended (Android 11+). A native crash or a kill by
    // the system leaves no line in the preview report (it is flushed every 2 s),
    // so the export appends the system's record: reason, description, memory
    // and, for native crashes, the tombstone text (bounded).
    private String exitHistory(){
        StringBuilder s=new StringBuilder();
        File note=new File(root(),"fault-note.txt");
        if(note.isFile()&&note.length()>0){
            s.append("\nNative fault note (written by the fault handler, ").append(new java.util.Date(note.lastModified())).append("):\n");
            try(InputStream in=new FileInputStream(note)){
                byte[] buf=new byte[16*1024];int total=0,n;
                while(total<buf.length&&(n=in.read(buf,total,buf.length-total))>0)total+=n;
                s.append(new String(buf,0,total,java.nio.charset.StandardCharsets.UTF_8));
            }catch(IOException ex){s.append("unreadable: ").append(ex).append('\n');}
        }
        s.append("\nProcess exit history (Android):\n");
        if(android.os.Build.VERSION.SDK_INT<30){s.append("unavailable before Android 11\n");return s.toString();}
        try{
            android.app.ActivityManager am=(android.app.ActivityManager)getSystemService(ACTIVITY_SERVICE);
            java.util.List<android.app.ApplicationExitInfo> exits=am.getHistoricalProcessExitReasons(null,0,3);
            for(android.app.ApplicationExitInfo e:exits){
                s.append("exit time=").append(new java.util.Date(e.getTimestamp())).append(" process=").append(e.getProcessName())
                 .append(" reason=").append(e.getReason()).append(" status=").append(e.getStatus())
                 .append(" importance=").append(e.getImportance()).append(" pss_kb=").append(e.getPss()).append(" rss_kb=").append(e.getRss())
                 .append(" description=").append(e.getDescription()).append('\n');
                if(e.getReason()==android.app.ApplicationExitInfo.REASON_CRASH_NATIVE||e.getReason()==android.app.ApplicationExitInfo.REASON_ANR){
                    try(InputStream trace=e.getTraceInputStream()){
                        if(trace!=null){
                            byte[] buf=new byte[64*1024];int total=0,n;
                            while(total<buf.length&&(n=trace.read(buf,total,buf.length-total))>0)total+=n;
                            s.append("trace (first ").append(total).append(" bytes):\n").append(new String(buf,0,total,java.nio.charset.StandardCharsets.UTF_8)).append('\n');
                        }
                    }
                }
            }
            if(exits.isEmpty())s.append("none recorded\n");
        }catch(Exception ex){s.append("unavailable: ").append(ex).append('\n');}
        return s.toString();
    }
    @Override protected void onActivityResult(int request,int result,Intent data){
        super.onActivityResult(request,result,data);
        if(result!=RESULT_OK||data==null||data.getData()==null||busy)return;
        Uri uri=data.getData();
        if(request==12){
            try(InputStream in=new FileInputStream(new File(root(),"preview-report.txt"));OutputStream out=getContentResolver().openOutputStream(uri,"wt")){
                if(out==null)throw new IOException("Destino inacessível");
                byte[] buf=new byte[8192];int n;while((n=in.read(buf))>0)out.write(buf,0,n);
                out.write((saveTreeListing()+exitHistory()).getBytes(java.nio.charset.StandardCharsets.UTF_8));
                status.setText("Relatório exportado.");
            }catch(IOException ex){status.setText(ex.toString());}return;
        }
        if(request!=10&&request!=11)return;
        busy=true;update();status.setText("Importando arquivos locais...");
        new Thread(()->{
            final String message=importSelection(request,uri);
            runOnUiThread(()->{busy=false;update();if(message!=null)status.setText("Erro: "+message);});
        },"hulk-import").start();
    }
    // Shared by the document pickers and automated runs; returns an error or null.
    private String importSelection(int request,Uri uri){
        File target=new File(root(),(request==10?"disc-":"module-")+UUID.randomUUID());
        try{
            copied=0;files=0;
            android.content.SharedPreferences.Editor edit=getPreferences(0).edit();
            if(request==10){
                tree(uri,DocumentsContract.getTreeDocumentId(uri),target,0);
                File xbe=new File(target,"default.xbe");
                if(!xbe.isFile())throw new IOException("Selecione a pasta que contém default.xbe");
                edit.putString("discSha",sha(xbe));
            }else{
                Properties p=importBundle(uri,target);
                edit.putString("moduleRevision",p.getProperty("revision"))
                    .putString("moduleFormat",p.getProperty("format")).putString("moduleAbi",p.getProperty("module_abi",""))
                    .putString("moduleXbe",p.getProperty("xbe_sha256")).putString("moduleFvf",p.getProperty("fvf"))
                    .putString("moduleGuestOpt",p.getProperty("guest_opt","unknown")).putString("moduleSha",p.getProperty("module_sha256"));
            }
            String key=request==10?"disc":"module";
            String old=getPreferences(0).getString(key,"");
            if(!edit.putString(key,target.getName()).commit())throw new IOException("Falha ao salvar seleção");
            if(old.startsWith(request==10?"disc-":"module-"))remove(new File(root(),old));
            return null;
        }catch(Exception ex){remove(target);return ex.getMessage()==null?ex.toString():ex.getMessage();}
    }
    private boolean matched(){
        boolean d=new File(disc(),"default.xbe").isFile(),m=module().isFile()&&
            compatible(getPreferences(0).getString("moduleFormat","1"),getPreferences(0).getString("moduleRevision",""),getPreferences(0).getString("moduleAbi",""));
        String discSha=getPreferences(0).getString("discSha","");
        return d&&m&&!discSha.isEmpty()&&discSha.equals(getPreferences(0).getString("moduleXbe",""));
    }
    @Override protected void onNewIntent(Intent i){super.onNewIntent(i);setIntent(i);automate(i);}
    // Automated runs driven over adb (tools/rp6.py), e.g.:
    //   am start -n com.hulkpocket.diagnostic/.PreviewLauncherActivity --es hulk_import_module <path>
    //     --ez hulk_autoplay true --ez hulk_vulkan true --es hulk_input_script 600:START --ei hulk_frame_limit 1800
    // The module must be inside this app's external files directory (adb-writable, app-private to other
    // apps); it goes through the same importBundle validation as the picker. Results: launcher-status.txt.
    private void automate(Intent i){
        if(i==null||(!i.hasExtra("hulk_import_module")&&!i.getBooleanExtra("hulk_autoplay",false)))return;
        final File out=getExternalFilesDir(null);
        final String module=i.getStringExtra("hulk_import_module");
        final boolean autoplay=i.getBooleanExtra("hulk_autoplay",false),vk=i.getBooleanExtra("hulk_vulkan",true);
        final String script=i.getStringExtra("hulk_input_script");final int frames=i.getIntExtra("hulk_frame_limit",0);
        final boolean collectRun=i.getBooleanExtra("hulk_collect",false);
        busy=true;update();status.setText("Execução automatizada...");
        new Thread(()->{
            String error=null;
            try{
                if(out==null)throw new IOException("Armazenamento externo do app indisponível");
                if(module!=null){
                    File f=new File(module).getCanonicalFile();
                    if(!f.getPath().startsWith(out.getCanonicalPath()+File.separator)||!f.isFile())
                        throw new IOException("Módulo fora da pasta do app: "+f);
                    error=importSelection(11,Uri.fromFile(f));
                }
                if(error==null&&autoplay&&!matched())error="Jogo e módulo não correspondem (importe a pasta do jogo e um módulo desta revisão)";
                String expectedSha=i.getStringExtra("hulk_expected_module_sha");
                if(error==null&&expectedSha!=null&&!expectedSha.equals(getPreferences(0).getString("moduleSha","")))
                    error="O módulo instalado difere do módulo esperado";
            }catch(IOException ex){error=ex.getMessage();}
            final String message=error;
            if(out!=null)try(FileWriter w=new FileWriter(new File(out,"launcher-status.txt"))){
                w.write("result="+(message==null?"ok":"error")+"\nrevision="+BuildConfig.PREVIEW_REVISION+"\nmodule_abi="+BuildConfig.MODULE_ABI+"\nmatched="+matched()+
                    (message==null?"":"\nerror="+message.replace('\n',' '))+"\n");
            }catch(IOException ignored){}
            runOnUiThread(()->{
                busy=false;update();
                if(message!=null){status.setText("Erro: "+message);return;}
                if(autoplay){
                    new File(out,"run-status.txt").delete();new File(out,"last-report.txt").delete();
                    Intent g=new Intent(this,GameActivity.class);g.putExtra("disc",disc().getAbsolutePath());g.putExtra("module",module().getAbsolutePath());
                    g.putExtra("guest_opt",getPreferences(0).getString("moduleGuestOpt","unknown"));g.putExtra("module_sha",getPreferences(0).getString("moduleSha",""));
                    g.putExtra("fvf",getPreferences(0).getString("moduleFvf",""));g.putExtra("vulkan",vk&&BuildConfig.VULKAN_PREVIEW);
                    if(script!=null)g.putExtra("input_script",script);if(frames>0)g.putExtra("frame_limit",frames);
                    g.putExtra("pad_mode",i.getIntExtra("hulk_pad_mode",0));
                    g.putExtra("dim",i.getBooleanExtra("hulk_dim",false));
                    g.putExtra("vulkan_profile",i.getBooleanExtra("hulk_vulkan_profile",false));g.putExtra("vulkan_legacy",i.getBooleanExtra("hulk_vulkan_legacy",false));g.putExtra("guest_profile",i.getBooleanExtra("hulk_guest_profile",false));g.putExtra("vulkan_swapchain",i.getBooleanExtra("hulk_vulkan_swapchain",false));
                    g.putExtra("diagnostic",true);g.putExtra("collect",collectRun&&vk&&BuildConfig.VULKAN_PREVIEW);
                    startActivity(g);
                }
            });
        },"hulk-automation").start();
    }
}
